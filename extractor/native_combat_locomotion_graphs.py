"""Import the source family-3, fifty-clip battle locomotion state family.

This is deliberately separate from ordinary family-1 scene locomotion, whose
stride is thirty. The bounded graph covers variant zero: neutral, travel start,
alternating strides and phase-correct stops. Status variants, external action
overrides and rate changes belong to the request owner, not this asset graph.
"""
import math
import struct

from native_scene_assets import require
from native_motion_graphs import edge, compile_graph


def source_battle_tables(elf):
    h = struct.unpack_from('<16sHHIIIIIHHHHHH', elf)
    require(h[0][:6] == b'\x7fELF\x01\x01', 'Expected source ELF32')
    segments = [struct.unpack_from('<8I', elf, h[5] + i*h[9]) for i in range(h[10])]
    def read(address, length):
        for s in segments:
            if s[0] == 1 and s[2] <= address and address+length <= s[2]+s[4]:
                return elf[s[1]+address-s[2]:s[1]+address-s[2]+length]
        raise ValueError('Missing source battle locomotion table')
    # 2bb1b0 selects family3 manager+3a0; its mapper+14 vtable is1562b0.
    require(struct.unpack('<I', read(0x1562c8, 4))[0] == 0x2bd630,
            'Unreviewed battle locomotion mapper')
    require(struct.unpack('<I', read(0x2bd678, 4))[0] == 0x2442fc40,
            'Unreviewed battle locomotion table address')
    rows = []
    for i in range(8):
        pointer, flags, notify, next_state, next_sub, pad = struct.unpack(
            '<IHBBBB2x', read(0x34fc40+i*12, 12))
        require(0x34fbd0 <= pointer <= 0x34fc30 and pointer % 16 == 0,
                'Unreviewed battle locomotion action table')
        require(pad == 0, 'Unreviewed battle locomotion row padding')
        rows.append(dict(flags=flags, notify=notify, next=next_state, next_sub=next_sub,
                         actions=[list(read(pointer+j*3, 3)) for j in range(3)]))
    require([r['flags'] for r in rows] == [0,2,1,1,1,1,1,0] and
            [r['next'] for r in rows] == [255,255,3,4,3,1,1,1] and
            [r['next_sub'] for r in rows] == [0,0,255,255,255,0,0,0],
            'Unreviewed battle locomotion row policy')
    require([r['actions'][:2] for r in rows] == [
        [[1,0,0],[3,0,0]], [[1,1,10],[2,0,0]],
        [[1,2,10],[2,1,4]], [[6,4,0],[4,5,4]],
        [[5,4,0],[3,5,4]], [[0,0,0],[0,0,0]],
        [[0,0,0],[0,0,0]], [[0,0,0],[0,0,0]]],
        'Unreviewed battle locomotion transitions')
    return dict(family=3, stride=50, rows=rows)


def battle_availability(clips):
    """Five source metadata bytes, as built by2bc010 from member existence.

    These are capabilities, not an assertion that a variant is selected.
    """
    require(all(type(c) is int and 0 <= c <= 255 for c in clips), 'Invalid battle clip index')
    result = []
    for variant in range(5):
        base = 50*variant
        start = 16 if base+2 in clips else 0
        strides = 1 if base+4 in clips else 2 if base+3 in clips else 0
        stops = (4 if base+5 in clips else 0) | (8 if base+6 in clips else 0)
        result.append(start | strides | stops)
    return result


def rcad_turn_rate(data):
    """29dcb0's negative-rate default from the selected model's RCAD+0c."""
    require(len(data) >= 16 and data[:4] == b'RCAD', 'Invalid turn configuration')
    rate = struct.unpack_from('<f', data, 12)[0]
    require(math.isfinite(rate) and 0 <= rate <= math.pi,
            'Unsupported authored turn rate')
    return rate


def import_battle_locomotion(clips, tables):
    """clips maps actual bank clip indices to native immutable motion keys.

    Generic across actors and equipment-selected banks. No actor IDs, walking
    velocities or fabricated clip identities are used. Only variant0 is built.
    """
    require(tables.get('family') == 3 and tables.get('stride') == 50,
            'Battle locomotion requires the family3 fifty-clip mapper')
    require(1 in clips and 3 in clips, 'Battle locomotion needs neutral and first stride')
    require(all(isinstance(v, str) and v for v in clips.values()), 'Invalid native motion key')
    availability = battle_availability(clips)
    rows = tables['rows']
    names = {1:'idle', 2:'walk/start', 3:'walk/left', 4:'walk/right',
             5:'walk/stop-left', 6:'walk/stop-right'}
    actions = {'idle':1, 'walk':2}
    def transition(current, action, forced=False):
        requested = actions[action]
        row = rows[0 if forced else current]
        state, flags, blend = row['actions'][requested-1]
        if state == 0:
            require(current in (5,6), 'Unresolved battle locomotion action')
            if action == 'idle':
                return edge('idle', boundary=True)
            e = transition(1, action)
            e['boundary'] = True
            return e
        # 2bd3f0..2420: persistent same-variant travel does not restart a
        # finite start, stride or stop. Stops finish before a renewed start.
        if not forced and rows[current]['flags'] & 1 and requested == 2:
            if current in (2,3,4):
                return edge(names[current])
            e = transition(1, action)
            e['boundary'] = True
            return e
        # 2bc890: missing start => first stride with four-tick root preblend;
        # missing second stride => first stride. This is not clip30+offset.
        if state == 2 and not availability[0] & 16:
            state, flags, blend = 3, 1, 4
        if state == 4 and availability[0] & 3 == 2:
            state = 3
        if state in (5,6):
            stops = (availability[0] >> 2) & 3
            if stops == 0:
                state, flags, blend = 1, 2, 10
            elif stops == 1:
                state, flags, blend = 5, 2, 10
            elif stops == 2:
                state = 6
                if not flags & 4:
                    flags, blend = 0, 0
            # Both stops: defer to the current stride boundary, retaining its
            # opposite-foot stop. 2bcfa0 clears boundary flag and resolves it.
        require(state in names and state in clips, 'Unresolved battle locomotion destination')
        return edge(names[state], blend if flags & 3 else 0,
                    bool(flags & 4), bool(flags & 1))

    states = {}
    for state in range(1,7):
        if state not in clips:
            continue
        next_state = rows[state]['next']
        if next_state == 255:
            natural = edge(names[state])
        else:
            require(rows[state]['next_sub'] in (0,255), 'Unresolved battle successor variant')
            if next_state == 4 and availability[0] & 3 == 2:
                next_state = 3
            require(next_state in clips, 'Unresolved natural battle locomotion successor')
            natural = edge(names[next_state])
        states[names[state]] = dict(motion=clips[state], next=natural,
            actions={action:transition(state, action) for action in actions})
    graph = dict(format='radiata.motion-graph.v1', states=states,
        entries={action:transition(0, action, True) for action in actions}, resumes={},
        source=dict(family='battle-locomotion', source_family=3, stride=50, variant=0,
                    availability=availability, clips=sorted(clips),
                    requests={'idle':1, 'walk':2}, limitations=[
            'Only variant0; alternate neutral and status variants are not mapped.',
            'External coordinator blend overrides must be explicit request inputs.',
            'Rate changes must update active playback without resetting phase.',
            'This graph neither steers nor tests map collision or attack contact.']))
    compile_graph(graph)
    return graph
