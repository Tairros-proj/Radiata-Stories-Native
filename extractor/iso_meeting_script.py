"""Link the first-control branch of the Rose Cochon meeting (500/7).

The field controller hands over before the two knocks. The event owns both
the hall and the interior, and ends by ordering the tutorial battle. No
dialogue, motion lengths, waypoints or event timing are supplied by the port.
"""
import math
import struct

from export_native_field_mesh import export as field_mesh
from native_combat_placement import spawn_point
from native_event_script import EventCompiler
from native_scene_assets import animation, require
from native_scene_script import name_at, number
from native_story_assets import native_instruction as ins
from radiata_archive import member, unpack_asset


def first_visit(rows):
    """Specialize only the two 466:3 == 3 skips; keep all live dialogue tests."""
    checks = [r for r in rows if r['opcode'] == 2 and r['operands'][1:] == [0x201d2, 3]]
    require(len(checks) == 2, 'Changed meeting entry/exit tests')
    targets = []
    for row in checks:
        branch = row['operands'][0]
        require(not row['flags'] and branch >> 24 == 1, 'Unexpected first-visit branch')
        targets.append(row['byte_offset'] + 4 * (4 + (branch & 0xffffff)))
    by_offset = {r['byte_offset']: r for r in rows}
    require(len(by_offset) == len(rows) and list(by_offset) == sorted(by_offset) and
            all(t in by_offset for t in (*targets, targets[1]-4)),
            'Missing or unordered meeting branch targets')
    begin, alternate = (by_offset[t] for t in targets)
    require(begin['opcode'] == 0x40 and begin['operands'] == [182] and
            alternate['opcode'] == 3 and alternate['operands'] == [4] and
            by_offset[targets[1]-4]['opcode'] == 0, 'Changed meeting branch destinations')
    # Retain the scheduler boundaries of both untaken branches, including the
    # frame before the screen overlay. The alternate continuation is dead.
    return [dict(r, opcode=0xf, operands=[]) if r in checks else r
            for r in rows if r['byte_offset'] < targets[1]]


def door_anchors(disc, area, destination, point):
    """Resolve the trigger strip, handle marker and linear hall camera rail."""
    raw = disc.resource(area + 206)
    lines = field_mesh(raw, area).decode('ascii').splitlines()
    _, _, entries, links, _ = lines[0].split()
    start = 1 + int(entries)
    end = start + int(links)
    contact, = [int(k) for k, dest, _ in (line.split() for line in lines[start:end])
                if int(dest) == destination]
    points = set()
    for line in lines[end:]:
        kind, trigger, *xyz = line.split()
        if int(kind) == 0 and int(trigger) == contact:
            vertices = iter(map(float, xyz))
            points.update(zip(vertices, vertices, vertices))
    require(len(points) == 4, 'Expected a four-corner door strip')
    # No field controller survives into this standalone scene. Start in the
    # center of the actual contact, not at the subsequent handle marker.
    origin = [sum(axis)/len(points) for axis in zip(*sorted(points))]
    stand = spawn_point(unpack_asset(member(raw, 5)), point)
    x, _, z = stand['position']
    target = [x, origin[1], z]
    tracks = animation(unpack_asset(member(raw, 4)), retain_unsupported=True)

    def rail(name):
        ch, = [ch for track in tracks if track['node'] == name
               for ch in track['channels'] if ch['property'] == 'position']
        a, b = ch['keys']
        delta = [y-x for x, y in zip(a['value'], b['value'])]
        require(ch['interpolation'] == 'hermite' and a['time'] == 0 and
                all(math.dist(v, delta) < .001 for v in (a['outgoing'], b['incoming'])),
                'Door camera requires a linear rail')
        return a['value'], delta, b['time']

    eye, de, duration = rail('RailCam01')
    aim, da, span = rail('RailCam01Target')
    require(span == duration and any(da), 'Changed door camera span')
    t = sum((x-y)*v for x, y, v in zip(origin, aim, da))/sum(v*v for v in da)
    t = min(1, max(0, t))
    return (origin, target, stand['rotation'][1],
            [x+t*v for x, v in zip(eye, de)], [x+t*v for x, v in zip(aim, da)])


class MeetingCompiler(EventCompiler):
    qualified_banks = True
    path_namespace = 'meeting/'

    def guard_setup(self):
        """Carry the active field resident across the hallway scene cut."""
        actor, model, clip, position, yaw = self.guard
        who = self.actor(actor)
        require(any(m['actor'] == actor and m['model'] == model and m['bank_slot'] == 0
                    and m['clip'] == clip for m in self.motions), 'Missing resident idle')
        return [ins('select_model', who, [model]), ins('enable', who, [1, 0]),
                ins('position', who, numbers=position), ins('rotation', who, numbers=[0, yaw, 0]),
                ins('request_motion', f'cast/{actor}/{model}/base/{clip}', [1, -1], [0, 0, 1, 0])]

    def one(self, c):
        op, f, w = c['opcode'], c['flags'], c['operands']

        def seq(*commands):
            commands[-1]['batch'] = c['batch']
            return list(commands)

        def service(name, *args):
            return seq(ins('service', name, args))

        if c['byte_offset'] == self.start:
            # The source enters with the field player already loaded. Select
            # this same model before the first frame so the knock blends out
            # of the idle pose, not an invisible actor or a bind pose.
            loaded = super().one(dict(self.player_load, batch=True))
            graph = f'cast/1/{self.selected[1]}'
            return [ins('enable', f'Map/{self.background}', [1, 0]),
                    ins('position', 'StoryCamera', numbers=self.eye),
                    ins('position', 'StoryAim', numbers=self.aim),
                    ins('camera', 'StoryCamera'),
                    *loaded, ins('enable', self.actor(1), [1, 0]),
                    ins('position', self.actor(1), numbers=self.origin),
                    ins('rotation', self.actor(1), numbers=[0, self.yaw, 0]),
                    ins('motion_state', graph+'#idle', [1, 0, 0, 1], [1, 0]),
                    *self.guard_setup()] + super().one(c)
        if op == 0x44 and self.background == 386:
            return [ins('unload_actor', self.actor(self.guard[0]))] + super().one(c)
        if c is self.player_load:
            return service('motion_resident', 1, self.selected[1], 3)
        if 'knock' in c:
            socket, clip = c['knock']
            require(socket in self.skeleton(9900), 'Missing knock socket')
            return service('field_effect', self.identity(9900), clip)
        if op == 0x75 and f in (0x41, 0x82):
            if f == 0x41:
                require(w[0] == 0x600000 and w[3:] == [9900], 'Unexpected knock audio owner')
            else:
                socket = name_at(struct.pack('<4I', *w[3:]), 0)
                require(w[0] == 0x800000 and socket in self.nodes[str(self.background)],
                        'Missing door sound owner')
            # Both sources are in front of the listener; common SE cues use
            # centered pan until the scene mixer accepts spatial sources.
            return service('sound_effect', 0x280000, w[1], w[2], 64)
        if op == 0x2d and f == 1 and w[1] in (0x11093, 0x1309b):
            require(w[2] == w[4] == 0 and w[5:] == [self.point], 'Changed marker turn')
            yaw = (math.atan2(self.target[0]-self.origin[0], self.target[2]-self.origin[2])
                   if w[1] == 0x11093 else self.yaw)
            return seq(ins('turn', self.actor(w[0]), numbers=[0, yaw, 0, number(w[3]), 0]))
        if op == 3 and f == 0 and w[0] in (0xc0006, 0x60006):
            actor = self.actor(w[1])
            waits = [ins('wait_turn', actor)]
            if w[0] & 0x20000:
                waits.append(ins('wait_position', actor))
            return seq(*waits)
        if op == 0x30 and f == 0x61 and w[1:] == [0x10002, self.point]:
            # Same grounded walk speed as the native field graph, at rate 1.
            ticks = math.ceil(math.dist(self.origin, self.target)/(140/60))
            return seq(ins('position_keys', self.actor(w[0]), [1, 1], [ticks, *self.target]))
        if op == 0x2d and f == 1 and w[1] == 0x10098 and w[2] == 0:
            return seq(ins('turn', self.actor(w[0]), numbers=[0, number(w[3]), 0, self.rate, 0]))
        if op == 0x2d and w[1] & 65535 in (0x291, 0x29f):
            require(w[2] == 0, 'Nonzero head yaw offset')
            return super().one(dict(c, operands=[w[0], w[1] & ~0x80, *w[3:]]))
        if op == 0x52 and f == 13 and len(w) == 7 and not w[6]:
            return super().one(dict(c, flags=5, operands=w[:6]))
        if op == 0x32 and f == 1 and w[1:3] == [0x40, 0] and len(w) == 4:
            return seq(ins('opacity', self.actor(w[0]), numbers=[number(w[3])]))
        if op == 0x62 and f == 0:
            require(w[0] & 0xffffff == 0xfe7 and w[1:] == [
                0x40000000, 0, 0xff10fec0, 0, 0x1e00280, 0, 0x3f800000, 0x3f800000, 0, 0],
                'Expected full-screen, untextured black overlay')
            return service('overlay_bind', w[0] >> 24, 0)
        if op == 0x6a and f == 16 and w[0] == 0x40030001 and w[3:] == [1]:
            ticks, delta = map(number, w[1:3])
            require(int(ticks) == ticks and int(delta) == delta and
                    0 <= ticks <= 65535 and -128 <= delta <= 128, 'Invalid overlay ramp')
            return service('overlay_opacity', int(ticks), int(delta))
        if op == 0x63 and f == 0 and w == [0x10001]:
            return service('overlay_release', w[0] & 65535)
        if op == 0x17 and w[0] == 1139:
            command, = super().one(c)
            require(command['name'] == 'battle_actor', 'Unexpected battle-only participant')
            return [dict(command, name='battle_guest')]
        if op == 0xa and f == 6 and not w:
            return service('battle_ready')
        return super().one(c)


def knock_effects(rows):
    """Fold temporary hand props into the same effect owner as field doors."""
    i = 0
    while i < len(rows):
        c = rows[i]
        if c['opcode'] != 2 or c['operands'][0] >> 24 != 14:
            yield c
            i += 1
            continue
        block = rows[i:i+9]
        require([(r['opcode'], r['flags']) for r in block] == [
            (2, 0), (0x20, 1), (0x22, 1), (0x30, 0x33), (0x2d, 1),
            (0x23, 1), (0x35, 17), (0x75, 0x41), (0x83, 0)] and
            all(r['batch'] for r in block), 'Unsupported event effect lifetime')
        test, load, show, mount, turn, motion, release, _, beat = (r['operands'] for r in block)
        prop = load[0]
        require(test == [0xe000021, prop, 0] and load == [0x90fad, 33, 0x10001, 0x11401]
                and show == [prop] and mount[:3] == [prop, 0, 9900]
                and mount[7:] == [0, 0, 0x40c00000] and turn == [prop, 0x101c9, 0, 0, 0]
                and motion == [prop, 7, 0x4000003] and release == [prop, 18, 0, 0]
                and beat == [0xa00b4], 'Changed knock contact recipe')
        socket = name_at(struct.pack('<4I', *mount[3:7]), 0)
        require(socket == 'HandBox_R', 'Unexpected knock socket')
        yield dict(c, knock=(socket, motion[2] & 0xffffff))
        yield block[7]
        i += len(block)


def compile_meeting(disc, rows, models, motions, nodes, dialogue):
    from iso_meeting_visual import hall_guard
    from iso_scenes import model
    from native_combat_locomotion_graphs import rcad_turn_rate

    rows = list(knock_effects(first_visit(rows)))
    compiler = MeetingCompiler(models, motions, nodes, dialogue, {9900: 1})
    compiler.background = 386
    compiler.start = rows[0]['byte_offset']
    compiler.player_load = next(r for r in rows if r['opcode'] == 0x20 and r['operands'][0] == 1)
    compiler.guard = hall_guard(disc)
    compiler.point, = (r['operands'][2] for r in rows if r['opcode'] == 0x30 and r['flags'] == 0x61)
    room, = (r['operands'][0] for r in rows if r['opcode'] == 0x40)
    compiler.origin, compiler.target, compiler.yaw, compiler.eye, compiler.aim = door_anchors(
        disc, compiler.background, room, compiler.point)
    jack = model(disc, disc.resource(5), 1, 3)
    compiler.rate = rcad_turn_rate(unpack_asset(member(jack, 0)))
    return compiler.compile(rows)
