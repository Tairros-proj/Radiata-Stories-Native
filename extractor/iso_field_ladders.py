"""Compile RBAD-bound climbing actions and their equipment-dependent clips."""
import struct

from export_native_field_doors import f32, mesh_data
from export_native_field_mesh import export
from field_event_reader import commands
from iso_source import Disc
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


TABLE = 'Config/escort-ladders.txt'


def recipes():
    return (TABLE,)


def banks(bank):
    rows = [(o, f, w) for _, o, f, _, w in commands(member(bank, 0))]
    selection, = [i for i, (o, f, w) in enumerate(rows) if (o, f, w) == (20, 0, [0x210, 1000, 0x170026ac])]
    _, branch, first, skip, second = rows[selection:selection+5]
    require(branch[:2] == (2, 0) and branch[2][:2] == [0x2000006, 1000] and skip == (2, 0, [4]),
            'Unknown ladder bank condition')
    for o, f, w in (first, second):
        require((o, f) == (32, 1) and w[:2] == [9900, 8] and w[2] >> 16 == 1, 'Unknown ladder bank')
    return branch[2][2], (first[2][2] & 65535, second[2][2] & 65535)


def sequence(rows, destination):
    motions = [(f, w) for o, f, w in rows if o == 0x23 and w[0] == 7 and w[1] >> 24 == 2]
    if not any(f == 0x30 for f, _ in motions):
        return
    require([f for f, w in motions] == [0x12]*2 + [0x30]*2 + [0x10]*2, 'Unknown climbing sequence')
    require((5, 0x83, [0x30000, 4]) in rows and (20, 0, [0x210, 1009, 0x2c000000]) in rows,
            'Missing ladder interaction or speed test')
    require(((0x44, 0x33, []) in rows) == bool(destination), 'Unexpected ladder transfer')
    points = tuple(w[1] for o, f, w in rows if (o, f, w[0] if w else None) == (0x30, 0x60, 4))
    require(len(points) == 3 and (5, 0x89, [points[1] << 24, 0x25a00000]) in rows,
            'Unknown ladder approach or facing mode')
    # Event slot 2: mount, repeating traverse, dismount. Both speed
    # branches must describe the same clip sequence and cycle count.
    clips = tuple(w[1] & 0xffffff for _, w in motions[::2])
    blend = -f32(motions[0][1][2])
    loops = motions[2][1][3]
    require(0 < loops < 100 and 0 <= blend <= 30, 'Invalid ladder timing')
    for j, rate in enumerate((1., 2.)):
        (_, a), (_, b), (_, c) = motions[j::2]
        require(tuple(w[1] & 0xffffff for w in (a, b, c)) == clips and -f32(a[2]) == blend and
                b[3] == loops and f32(a[3]) == f32(b[2]) == f32(c[2]) == rate, 'Changed ladder motion')
    return points, clips, blend, loops


def bindings(disc):
    from iso_scenes import WALKABLE_MAPS
    for area in sorted(WALKABLE_MAPS):
        raw = disc.resource(area+206)
        table = unpack_asset(member(raw, 1))
        count, start = struct.unpack_from('<II', table, 8)
        require(table[:4] == b'RBAD' and start+40*count <= len(table), 'Invalid field route table')
        bank = unpack_asset(member(raw, 2))
        slots = members(bank)
        for n in range(count):
            *condition, dest, trigger, task = struct.unpack_from('<9IHBB', table, start+40*n)
            # Some RLF contacts have no local EVD (248:3/4). They must
            # not become climb requests by treating a contact ID as code.
            if not task or task not in slots:
                continue
            result = sequence([(o, f, w) for _, o, f, _, w in commands(member(bank, task))], dest)
            if not result:
                continue
            points, clips, blend, loops = result
            markers, faces = mesh_data(export(raw, area).decode('ascii').splitlines())
            require(not any(condition) and trigger in faces and all(p in markers for p in points),
                    'Conditional or unbound ladder')
            item, codes = banks(bank)
            yield area, trigger, points, item, codes, clips, blend, loops, dest


def motion_keys(disc):
    return {(1, 3, code, clip) for _, _, _, _, codes, clips, *_ in bindings(disc)
            for code in codes for clip in clips}


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unknown ladder output')
    if not wanted:
        return
    records = []
    for area, trigger, points, item, codes, clips, blend, loops, dest in bindings(Disc(iso)):
        keys = [f'"cast/1/3/event-{code:04x}/"' for code in codes]
        records.append(' '.join(map(str, (area, trigger, *points, item, *keys, *clips, blend, loops,
                                          dest & 1023, dest >> 10))))
    out = output / TABLE
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(('\n'.join([f'RADIATA_FIELD_LADDERS_V1 {len(records)}', *records, ''])).encode('ascii'))
