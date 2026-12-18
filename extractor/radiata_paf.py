"""Read bounded original PAF1 UI animation tracks offline; never linked to gameplay."""

import hashlib
import struct

from radiata_archive import member, unpack_asset


PAF_HASH = 'fbc5a991fa8d0b5eec48bdde019298b211026659d28ca760a33a511e03aca973'


def load_animation_bank(resources):
    descriptor = member((resources / 'file-0005.bin').read_bytes(), 10)
    bank = unpack_asset(member((resources / 'file-0203.bin').read_bytes(), 4, descriptor))
    if hashlib.sha256(bank).hexdigest() != PAF_HASH:
        raise ValueError('Unknown battle animation bank')
    return bank


def frames(data):
    """PAF1 frames: doubly linked in 32-bit words, final link is zero."""
    if len(data) < 28 or data[:4] != b'PAF1':
        raise ValueError('Missing PAF1 header')
    duration, slots, last = struct.unpack_from('<HHI', data, 8)
    at, previous, tick = 16, 0, -1
    while at + 12 <= len(data):
        t, count, prev, link = struct.unpack_from('<HHII', data, at)
        end = at + link * 4 if link else len(data)
        if not (tick < t < duration and count <= slots and prev == previous
                and at + 12 <= end <= len(data) and (link or at == 16 + last * 4)):
            raise ValueError('Invalid PAF1 frame chain')
        yield t, count, data[at+12:end]
        if not link:
            return
        at, previous, tick = end, link, t
    raise ValueError('Missing last PAF1 frame')


def apply_frame(payload, count, sprites, selector, *, menu=False):
    """Apply one verified PAF1 frame to caller-owned sprite properties.

    Each property has a two-bit mode (absent, absolute, delta). Reject
    unobserved combinations rather than lose alignment for later sprites.
    Single-material tracks supply the expected selector; mixed tracks pass
    None and receive each binding in row['selector'] for their own validation.
    """
    pos, seen = 0, set()

    def take(fmt):
        nonlocal pos
        n = struct.calcsize('<' + fmt)
        if pos + n > len(payload):
            raise ValueError('Truncated PAF1 property')
        values = struct.unpack_from('<' + fmt, payload, pos)
        pos += n
        return values

    for _ in range(count):
        slot, mask = take('II')
        if slot in seen or slot >= len(sprites) or not (menu and mask == 0x5415) and mask not in {
                0x55555, 0x55155, 0x151555, 0x4010, 0x100010, 0x9000,
                0x10, 0x20, 0x40, 0x41, 0x110, 0x1000, 0x5000, 0x5001, 0x5110, 0x8020,
                0x4000, 0x8000, 0x4001, 0x8001, 0x100000}:
            raise ValueError('Unsupported or duplicate PAF1 sprite')
        seen.add(slot)
        row = sprites[slot]
        if mask & 1:
            take('II')  # draw-state flags
        if mask & 4:
            take('I')  # draw order
        if mask & 0x10:
            row['xy'] = take('2h')
        if mask & 0x20:
            if 'xy' not in row:
                raise ValueError('Position delta before initial value')
            row['xy'] = tuple(a + b for a, b in zip(row['xy'], take('2h')))
        if mask & 0x40:
            row['uv'] = take('2H')
        if mask & 0x100:
            row['pivot'] = take('2h')
        if mask & 0x400:
            row['wh'] = take('2H')
        if mask & 0x1000:
            row['scale'] = take('2f')
        if mask & 0x4000:
            row['left'] = row['right'] = take('4B')
            row.pop('corners', None)
        if mask & 0x8000:
            if 'left' not in row or 'right' not in row:
                raise ValueError('Color delta without an initial color')
            delta = take('4b')
            # The Hits label/brush apply one signed alpha change to all
            # four independent colors. Never flatten their gradients.
            if 'corners' in row:
                row['corners'] = tuple(tuple(a+b for a,b in zip(c,delta)) for c in row['corners'])
            for side in ('left', 'right'):
                row[side] = tuple(a+b for a,b in zip(row[side],delta))
        if mask & 0x40000:
            binding = take('4B')
            turn, = take('f')
            if (turn and not menu) or (selector is not None and binding != selector):
                raise ValueError('Different texture selector')
            if menu:
                row['turn'] = turn
            if selector is None:
                row['selector'] = binding
        if mask & 0x100000:
            corners = tuple(take('4B') for _ in range(4))
            row['left'], row['right'] = corners[:2]
            if corners[:2] != corners[2:]:
                if selector is not None:
                    raise ValueError('Non-horizontal color gradient')
                row['corners'] = corners
    if pos != len(payload):
        raise ValueError('Trailing PAF1 properties')
    return seen
