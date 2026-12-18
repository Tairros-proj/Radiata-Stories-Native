"""Offline authored battle spawn decoding, independent of actor identity.

Resident 2735b0/2b3cc0 reads the map RLF2 point table; battle 3a57c0
passes order half0 as its point index. No fallback origin or camera is invented.
"""
import hashlib
import struct

from native_scene_assets import require


def _f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def spawn_point(rlf, index):
    require(len(rlf) >= 16 and rlf[:4] == b'RLF2', 'Expected decoded RLF2 map data')
    require(type(index) is int and 0 < index < 65535, 'Automatic/absent spawn requires runtime resolution')
    table, = struct.unpack_from('<I', rlf, 12)
    require(table >= 16 and table + 8 <= len(rlf), 'Missing/truncated RLF2 point table')
    count, = struct.unpack_from('<I', rlf, table)
    require(count <= (len(rlf)-table-8)//12 and index < count, 'Truncated/out-of-range RLF2 point')
    offset = table + 8 + 12*index
    values = struct.unpack_from('<6h', rlf, offset)
    require(not values[3] & 0x8000, 'Disabled source spawn point')
    # Source immediate bits, followed by single-precision multiplication. Do
    # not use a double-precision pi approximation to derive exported angles.
    unit = struct.unpack('<f', struct.pack('<I', 0x3ac90fdb))[0]
    return dict(index=index, position=list(values[:3]),
                rotation=[_f32(float(v)*unit) for v in values[3:]],
                rotation_source_units=list(values[3:]), source_offset=offset,
                source_sha256=hashlib.sha256(rlf[offset:offset+12]).hexdigest())


def fighter_visual(entry, rlf):
    """Resolve explicit model/spawn fields from native_combat_assets entries.

    Model0 invokes source roster/default selection and is intentionally not
    accepted here. Source runtime may adjust special ground-relative actors;
    those actor flags need separate certification by the caller.
    """
    actor = entry.get('actor')
    model = entry.get('entry_byte3')
    require(type(actor) is int and 0 < actor < 0x1000000, 'Invalid battle actor identity')
    require(type(model) is int and 0 < model <= 255, 'Implicit battle model requires source resolution')
    require(entry.get('entry_reserved') == 0, 'Unknown battle model control byte')
    return dict(actor=actor, model=model, spawn=spawn_point(rlf, entry.get('entry_half0')),
                remaining_order_fields=dict(half1=entry.get('entry_half1'),half2=entry.get('entry_half2')))
