"""Compile scripted doorway contacts and motion waits for native fields.

Only RBAD connections whose EVD requests the door actor, scenery clip and
fade are interactive. Keep direct links passive; a nearby scenery node or a
matching trigger on the reverse side is not evidence of an opening event.
"""
import argparse
import json
import math
import struct
from pathlib import Path

from export_native_field_district import WORK, ROOT, TASK, read, verify_routes
from field_event_reader import commands
from native_actor_assets import bind_clip, event_bank
from native_motion_requests import transition_policies
from native_scene_assets import compile_scene, require
from radiata_archive import member, unpack_asset

OUTPUT = ROOT / 'work/native-fixes-20261213/doors'
JACK = TASK / 'actors/all'
q = json.dumps


def f32(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def mesh(path):
    return mesh_data(path.read_text().splitlines())


def mesh_data(lines):
    magic, _, count, exits, _ = lines[0].split()
    require(magic == 'RADIATA_FIELD_MESH_V1', 'Unsupported field mesh')
    points = {int(r[0]): r[1:] for r in (l.split() for l in lines[1:1+int(count)])}
    faces = {}
    for line in lines[1+int(count)+int(exits):]:
        kind, contact, coords = line.split(' ', 2)
        if kind == '0':
            faces.setdefault(int(contact), []).append(coords)
    return points, faces


def facing(rows, trigger, points):
    """Resolve the active door task's first facing test, before its body.

    US CheckCondition 09 (2c8e94..2c94bc) encodes the half-angle in
    two-degree steps, and an absolute or point-relative yaw in 32nds.
    The comparison is independent of the subsequent turn/knock target.
    """
    tests = [w for op, f, w in rows if (op, f) == (5, 0x89)]
    require(tests and any(op == 5 and f == 0x83 and w in ([0x20000, 4], [0x30000, 4])
                          for op, f, w in rows), 'Missing door interaction conditions')
    subject, packed = tests[0]
    bits = packed >> 16
    mode, steps, offset = bits & 0xf000, (bits >> 5) & 127, bits & 31
    require(not subject & 0xffffff and not packed & 0xfffc and 0 < steps <= 90,
            'Invalid door facing condition')
    yaw = offset * math.tau / 32
    if mode == 0xa000:
        point = (subject >> 24) | ((packed & 3) << 8)
        if point == 1010:  # Current doorway: alternate entry if present.
            point = trigger + 250 if trigger + 250 in points else trigger
        require(point in points, 'Missing door facing point')
        yaw += float(points[point][3])
    else:
        require(not mode and not subject and not packed & 3, 'Unknown door facing mode')
    return math.remainder(yaw, math.tau), math.radians(steps * 2)


def sequence(code, number, trigger, points, bindings):
    rows = [(op, flags, w) for _, op, flags, _, w in commands(code)]
    start, = [j for j, (op, f, w) in enumerate(rows) if (op, f) == (0x23, 2) and w[0] == 7]
    # Earlier point pairs belong to the knock / blocked branch, not entry.
    target = [w[1] for op, f, w in rows[:start] if (op, f) == (0x30, 0x60) and w[0] == 2][-1]
    require((0x30, 0x60, [4, target]) in rows[:start], 'Unresolved doorway alignment')
    def at(i, op, flags=0):
        a, b, w = rows[start+i]
        require((a, b) == (op, flags), 'Changed door event structure')
        return w
    wait, duration = at(-1, 3)
    _, request, blend = at(0, 0x23, 2)
    jump, variable, contact = at(4, 2)
    bank, cue, volume, *name = at(5, 0x75, 0x82)
    policy, *action, first, last = at(6, 0x45, 0x0f)
    fade, = at(14, 0x67)
    require(wait == 1 and request >> 24 == 2 and (jump, variable) == (0x87fffffb, 0x40450000)
            and name == action and policy == 32770 and volume == 64
            and bank in (0x800000, 0x880000) and at(8, 2) == [0x08000003, 0, 0]
            and fade >> 16 == 19 and at(15, 0x76, 0x40) == [fade & 65535]
            and not at(17, 0x44, 0x33), 'Unsupported door script variant')
    node = struct.pack('<4I', *name).rstrip(b'\0').decode('ascii')
    require(node in bindings, 'Missing door hinge')
    clip = request & 0xffffff
    sound = (number if bank == 0x880000 else 0, cue)
    return dict(trigger=trigger, node=bindings[node], clip=clip, stand=points[target],
                settle=int(f32(duration)), blend=int(abs(f32(blend))), contact=contact,
                first=f32(first), last=f32(last), fade=fade & 65535, sound=sound)


def events(number, bindings, maps, links=None):
    path = f'resources/file-{number+206:04d}.bin'
    raw, = [(d/path).read_bytes() for d in (TASK/'map', TASK/'map/adjacent', maps) if (d/path).is_file()]
    points, faces = mesh(maps/f'stage/Config/field-{number}-mesh.txt')
    yield from door_events(number, bindings, raw, points, faces, links)


def door_events(number, bindings, raw, points, faces, links=None):
    table, bank = (unpack_asset(member(raw, n)) for n in (1, 2))
    count, start = struct.unpack_from('<II', table, 8)
    require(table[:4] == b'RBAD' and start+40*count <= len(table), 'Changed route format')
    for j in range(count):
        destination, trigger, slot = struct.unpack_from('<HBB', table, start+40*j+36)
        if not trigger or not slot:
            continue
        if not destination:
            # Some closed doors have a notice instead of a destination.
            # Do not let their contact strip fire automatically while
            # walking. The dialogue gate remains the authority on access.
            if any(table[start+40*j:start+40*j+36]):
                continue
            calls = [(op, f, w) for _, op, f, _, w in commands(member(bank, slot)) if op in (6, 4)]
            if calls != [(6, 0, [810]), (4, 0x81, [7])]:
                continue
            slot = trigger
        require(any(op == 0x20 and f == 1 and w == [9900, 8, 0x10803]
                    for _, op, f, _, w in commands(member(bank, 0))), 'Missing model-03 door bank')
        door = sequence(member(bank, slot), number, trigger, points, bindings)
        if not destination:
            require(f'/EVA_DOOR{trigger:02d}@' in door['node'], 'Unresolved locked door')
        # The body supplies the actor and hinge. A higher-priority RBAD
        # branch may instead own the input test, even for a locked reply.
        active = slot if links is None else links[number, trigger][1]
        rows = [(op, f, w) for _, op, f, _, w in commands(member(bank, active))]
        require(faces.get(trigger), 'Door without a floor contact')
        yield dict(map=number, slot=slot, facing=facing(rows, trigger, points), **door)


def motion(clip):
    return f'cast/1/3/event-0803/{clip}'


def write_clips(numbers, write):
    index = (ROOT/'work/native-newgame-20261101/system-resources/file-0005.bin').read_bytes()
    bank = event_bank((JACK/'resources/file-1207.bin').read_bytes(), index, 1, 0x803)
    actor = read(JACK/'cast-cyclic2/actor-00001-model-03.json')
    model = unpack_asset(member((JACK/'cast-extracted/resolved/actor-00001-model-03.bin').read_bytes(), 1))
    lines = ['RADIATA_MOTIONS_V3', str(len(numbers))]
    for number in sorted(numbers):
        clip = bind_clip(actor, unpack_asset(member(bank, 2*number)), allow_incomplete=True, source_model=model)
        # Model 03 lacks a few optional morph targets. Do not discard an
        # animated expression or skeletal binding silently if the bank changes.
        for gap in clip['unresolved']['actor_animation']:
            channel = gap.get('channel', {})
            require(channel.get('property') == 'morph_weight' and
                    not any(any(k['value']) for k in channel['keys']), 'Missing door bone or expression')
        root, = [t for t in clip['tracks'] if t['node'] == 'MoveBox@1']
        require(any(c['property'] == 'position' for c in root['channels']) and
                all(k['value'] == [0, 0, 0, 1] for c in root['channels']
                    if c['property'] == 'quaternion' for k in c['keys']), 'Unsupported door root motion')
        clip.update(meshes=[], emitters=[], motion_only=True)
        for node in clip['nodes']:
            node['mesh'] = ''
        transition_policies(clip)
        path = f'Scenes/Trainee/Motions/actor-0001/model-03/event-0803-{number:03d}.rmotion'
        write(path, compile_scene(clip))
        lines.append(f'{q(motion(number))} "Actor/1:0" {q(path)} "MoveBox@1" "Actor/1:0/Model/3"')
    write('Config/field-door-motions.txt', ('\n'.join(lines)+'\n').encode())


def export(maps, out):
    files = []
    def write(path, data):
        dest = out/path
        dest.parent.mkdir(exist_ok=True, parents=True)
        dest.write_bytes(data)
        files.append(path)
    bindings = read(maps/'stage/bindings.json')
    _, links = verify_routes(maps)
    entries = [row for m in sorted(int(k) for k in bindings if k.isdigit())
               for row in events(m, bindings[str(m)], maps, links)]
    write_clips({r['clip'] for r in entries}, write)
    write('Config/field-doors.txt', door_catalog(entries))
    (out/'manifest.json').write_text(q(dict(files=files), indent=2)+'\n')
    print(f'{len(entries)} scripted field doors, {len(set(r["sound"] for r in entries))} sound bindings')


def door_catalog(entries, automatic=None, entry=None):
    version = 4 if entry is not None else (2 if automatic is None else 3)
    lines = [f'RADIATA_FIELD_DOORS_V{version} {len(entries)} "Actor/1:0"']
    for r in entries:
        values = (r['map'], r['trigger'], q(r['node']), q(motion(r['clip'])), *r['stand'],
                  r['settle'], r['blend'], r['contact'], r['first'], r['last'],
                  r['fade'], *r['sound'], *(format(v, '.9g') for v in r['facing']))
        lines.append(' '.join(map(str, values)))
    if automatic is not None:
        lines.append(str(len(automatic)))
        for r in automatic:
            values = (r['map'], r['trigger'], q(r['node']), r['group'], r['lock'],
                      *r['markers'], *r['sound'], r['volume'], len(r['faces']))
            lines.append(' '.join(map(str, values)))
            lines.extend(' '.join(format(x, '.9g') for x in face) for face in r['faces'])
    if entry is not None:
        require(automatic is not None,'Missing automatic gate section')
        lines.append(str(len(entry)))
        for r in entry:
            values=(r['map'],q(r['node']),*r['markers'],r['opens'],r['shuts'],*r['sound'],r['volume'],q(r['source']))
            lines.append(' '.join(map(str,values)))
    return ('\n'.join(lines)+'\n').encode()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--maps', type=Path, default=WORK)
    parser.add_argument('--output', type=Path, default=OUTPUT)
    args = parser.parse_args()
    export(args.maps, args.output)
