"""Bounded offline internal/external Kods members, shared by native exporters.

External tables are separate source assets, not runtime pointer maps. Slot
order/zero-length placeholders follow the original descriptor; no magic scan.
Format reference: pinned RadiataModdingTool (see THIRD_PARTY_ASSETS.txt).
"""
from functools import lru_cache
import struct
from extract_radiata_assets import decompress


def members(data, descriptor=None):
    # Public callers may edit the result. A private single-slot lookup can
    # borrow the index instead of rebuilding or copying all 3,050 offsets.
    return _index(data, descriptor).copy()


def _index(data, descriptor):
    table = data if descriptor is None else descriptor
    if len(table) < 8 or table[:4] != b'Kods':
        raise ValueError('Expected Kods member table')
    control, = struct.unpack_from('<I', table, 4)
    count, shift, mode = control & 65535, control >> 16 & 15, control >> 20 & 3
    if not 0 < count <= 16384 or mode > 1 or control & 0x80000000:
        raise ValueError('Unsupported Kods member layout')
    if bool(control & 0x40000000) != (descriptor is not None):
        raise ValueError('External Kods requires its explicit resource descriptor')
    unit = 2 if mode else 4
    header = 8 + count * unit * (2 if control & 0x20000000 else 1)
    if header > len(table):
        raise ValueError('Truncated Kods descriptor')
    base = header if descriptor is None else 0
    # The offset table, payload extent and layout completely determine
    # the spans. Never retain or hash the (sometimes 90 MiB) whole bank.
    if count <= 4096 and isinstance(table, (bytes, bytearray)):
        return _cached_spans(bytes(table[8:8+count*unit]), count, unit, shift, base, len(data))
    return _spans(table[8:8+count*unit], count, unit, shift, base, len(data))


def _spans(offsets, count, unit, shift, base, extent):
    sentinel = (1 << (unit * 8)) - 1
    starts = []
    for raw in struct.unpack(f'<{count}{"H" if unit == 2 else "I"}', offsets):
        start = None if raw == sentinel else base + (raw << shift)
        if start is not None and not base <= start <= extent:
            raise ValueError('Kods member outside resource')
        starts.append(start)
    valid = [(i, at) for i, at in enumerate(starts) if at is not None] + [(count, extent)]
    result = {}
    for (i, begin), (_, end) in zip(valid, valid[1:]):
        if end < begin:
            raise ValueError('Kods members are not in physical order')
        if end > begin:
            result[i] = (begin, end)
    return result


_cached_spans = lru_cache(maxsize=16)(_spans)


def motion_bank(data):
    """Expand backward aliases in internal paired FAS/command tables.

    A motion may share another clip's skeleton but use its own commands.
    In that case the preceding command ends at the next *physical* entry.
    Do not relax member-order validation for normal or external archives.
    """
    if len(data) < 8 or data[:4] != b'Kods':
        return data
    count, mode = struct.unpack_from('<HH', data, 4)
    header = 8 + 4*count
    if mode != 4 or count % 2 or count > 16384 or header > len(data):
        return data
    starts = struct.unpack_from(f'<{count}I', data, 8)
    physical, owners = {}, {}
    prev = -1
    for i, at in enumerate(starts):
        if at == 0xffffffff:
            continue
        if at < prev:
            if at not in physical or (physical[at] ^ i) & 1:
                raise ValueError('Invalid motion bank alias')
            owners[i] = physical[at]
            continue
        physical[at] = i
        prev = at
    if not owners:
        return data
    table = bytearray(data)
    for alias in owners:
        struct.pack_into('<I', table, 8+4*alias, 0xffffffff)
    spans = members(table)
    out = table[:header]
    for i, at in enumerate(starts):
        if at == 0xffffffff:
            continue
        struct.pack_into('<I', out, 8+4*i, (len(out)-header)//16)
        if i in spans or i in owners:
            begin, end = spans[owners.get(i, i)]
            if i in owners and (end-begin) % 16:
                raise ValueError('Unaligned motion bank alias')
            out.extend(data[begin:end])
    return bytes(out)


def member(data, slot, descriptor=None):
    slots = _index(data, descriptor)
    if slot not in slots:
        raise ValueError(f'Absent/empty Kods slot {slot}')
    start, end = slots[slot]
    return data[start:end]


def keyed_slot(descriptor, identity):
    """Exact external keyed lookup (original 0x304c00, full-bit mask).

    The last offset is an end sentinel, not a resource. Reject duplicate keys
    rather than silently selecting the first ambiguous asset.
    """
    if len(descriptor)<8 or descriptor[:4]!=b'Kods':
        raise ValueError('Expected keyed Kods descriptor')
    control,=struct.unpack_from('<I',descriptor,4)
    count,mode=control&65535,control>>20&3
    if control&0xe0000000!=0x60000000 or not 2<=count<=16384 or mode>1:
        raise ValueError('Unsupported keyed Kods descriptor')
    unit=2 if mode else 4
    if 8+count*unit*2>len(descriptor):raise ValueError('Truncated keyed Kods descriptor')
    if type(identity) is not int or not 0<=identity<(1<<(unit*8)):
        raise ValueError('Invalid keyed identity')
    keys=struct.unpack_from('<'+str(count)+('H' if mode else 'I'),descriptor,8+count*unit)
    matches=[i for i,k in enumerate(keys[:-1]) if k==identity]
    if len(matches)!=1:raise ValueError(f'Missing/ambiguous keyed resource {identity}')
    return matches[0]


def _decode(data):
    result, following = decompress(data)
    if following:
        raise ValueError('Explicit chained asset extraction required')
    return result


# Repeated character descriptors, schedules and event packets dominate
# conversions. Cache by immutable content, never by path or resource ID.
# Limit both input and decoded size: at most 16 MiB retained per worker.
_decode_small = lru_cache(maxsize=32)(_decode)


def unpack_asset(data):
    if data[:3] not in (b'SLZ', b'SLE'):
        return data
    if type(data) is bytes and 16 <= len(data) <= 262144 and struct.unpack_from('<I', data, 8)[0] <= 262144:
        return _decode_small(data)
    return _decode(data)
