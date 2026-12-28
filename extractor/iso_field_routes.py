"""Compile native district routes and interactions straight from the US disc."""
from pathlib import Path
import json
import shlex
import struct

from export_native_field_district import BASE_MAPS, ADDED, resident_rows, room_name, verify_routes
from export_native_field_doors import door_catalog, door_events, f32, facing, mesh_data, sequence
from export_native_field_mesh import export as field_mesh
from export_native_field_visibility import compile_visibility, display_boxes
import field_event_reader as field
from extract_radiata_resources import character_resource_id
from iso_source import Disc
from native_actor_assets import character_component
from native_dialogue_assets import alphabet
from native_scene_assets import empty_mesh_record, records, require, scene_graph_layout, unpack
from radiata_archive import member, members, unpack_asset

TALK = 'Config/field-talk.txt'
KNOCKS = 'Config/field-knocks.txt'
DOORS = 'Config/field-doors.txt'
EVENTS = 'Config/field-events.txt'
FIELDS = 'Config/trainee-fields.txt'
FACING = 'Config/field-facing.txt'
MEETING_FACING = 'Config/meeting-facing.txt'
SUMMONS_FACING = 'Config/summons-facing.txt'
SUPPORTS = 'Config/field-supports.txt'
AMBIENT = 'Config/trainee-ambient.txt'
MUSIC = 'Config/trainee-field-music.txt'
ROAD_FLAGS = 'Config/escort-flags.txt'
ROAD_KICKS = 'Config/escort-kicks.txt'
ROAD_KNOCKS = 'Config/escort-knocks.txt'
EARTH_DOORS = 'Config/escort-doors.txt'
EARTH_LIFTS = 'Config/escort-lifts.txt'


def recipes():
    return (TALK, KNOCKS, DOORS, EVENTS, FIELDS, FACING, MEETING_FACING, SUMMONS_FACING, SUPPORTS, AMBIENT, MUSIC,
            ROAD_FLAGS, ROAD_KICKS, ROAD_KNOCKS, EARTH_DOORS, EARTH_LIFTS)


def earth_doors(disc):
    # Tunnel switches are map events, not residence hinges.
    for area in range(20,41):
        raw = disc.resource(area+206)
        labels = map_nodes(unpack_asset(member(raw, 3)), area, [])
        points, faces = mesh_data(field_mesh(raw,area).decode('ascii').splitlines())
        yield from door_events(area, labels, raw, points, faces)
    for _, _, _, doors, _ in report_rooms(disc):
        yield from doors


def _report_rows(raw):
    table = unpack_asset(member(raw,1))
    count, start = struct.unpack_from('<II',table,8)
    require(table[:4]==b'RBAD' and start+40*count<=len(table),'Invalid hall route table')
    for i in range(count):
        flag,value,*other,mode,destination,trigger,slot=struct.unpack_from('<9IHBB',table,start+40*i)
        if not trigger:
            continue
        require(not any(other) and mode in (0,1,0x81), 'Changed hall route condition')
        yield trigger,slot,destination&1023,flag,value,mode


def report_gates(disc):
    """Retain the ordered RBAD overlays for the active report milestone.

    The passage through the east tower is open on these flags. The second-
    floor shortcut isn't. A later branch of the same EVD must not supply
    the warning for Jack's first return.
    """
    from iso_mission_script import _warning_branch
    from iso_scenes import REPORT_FIELDS
    for area in REPORT_FIELDS:
        raw=disc.resource(area+206)
        earlier={}
        tasks=unpack_asset(member(raw,2))
        for trigger,slot,dest,flag,value,mode in _report_rows(raw):
            prior=earlier.setdefault(trigger,[])
            if flag in (4706,4707):
                require(not dest and slot and mode==0x81 and value==0 and
                        all(key in (4708,1665) and not test for key,test in prior),
                        'Changed report gate priority')
                cue,guards=_warning_branch(list(field.commands(member(tasks,slot))),248)
                yield (area,trigger,flag,0,cue,cue), [*prior,*guards]
            # A later override can only match when every earlier one failed.
            if mode:
                prior.append((flag,value if mode==0x81 else 1-value))


def report_rooms(disc):
    """Resolve both normal hinges and prompt-only contacts on castle floors.

    The first applicable RBAD task can supply just the facing test and a
    response. It is not a hinge. Conversely a cinematic trigger can have
    an RBAD destination without ever requesting the door motion.
    """
    from iso_scenes import REPORT_FIELDS
    for area in REPORT_FIELDS:
        raw=disc.resource(area+206)
        points,faces=mesh_data(field_mesh(raw,area).decode('ascii').splitlines())
        labels=map_nodes(unpack_asset(member(raw,3)),area,[])
        tasks=unpack_asset(member(raw,2))
        doors,contacts=[],[]
        selected=set()
        tests={}
        for trigger,slot,dest,flag,_,mode in _report_rows(raw):
            if not slot or trigger not in faces or trigger in selected:
                # Some local tasks have no reachable RLF contact or hinge.
                continue
            rows=[(op,f,w) for _,op,f,_,w in field.commands(member(tasks,slot))]
            if not dest:
                calls=[(op,f,w) for op,f,w in rows if op in (4,6)]
                if not mode and calls==[(6,0,[810]),(4,0x81,[7])]:
                    contacts.append((trigger,81000+calls[-1][2][0],*facing(rows,trigger,points)))
                    selected.add(trigger)
                elif flag in (4706,4707) and any((op,f)==(5,0x89) for op,f,_ in rows):
                    # The barrier is a Confirm interaction here. Stairs and
                    # open passages lacking 05:89 stay walk-on contacts.
                    tests[trigger]=facing(rows,trigger,points)
                continue
            if mode or not any((o,f)==(0x23,2) and w[0]==7 for o,f,w in rows):
                continue
            require(any((o,f)==(0x20,1) and w==[9900,8,0x10803]
                        for _,o,f,_,w in field.commands(member(tasks,0))), 'Missing hall door bank')
            door=sequence(member(tasks,slot),area,trigger,points,labels)
            orientation=facing(rows,trigger,points)
            if trigger in tests:
                from math import remainder, tau
                yaw,limit=tests.pop(trigger)
                require(abs(remainder(yaw-orientation[0],tau))<.001 and limit==orientation[1],
                        'Report restriction changes door facing')
            doors.append(dict(map=area,slot=slot,facing=orientation,**door))
            selected.add(trigger)
        contacts.extend((trigger,0,*angles) for trigger,angles in tests.items())
        yield area,points,tasks,doors,contacts


def automatic_gate(area, task, bank, raw):
    """Compile the occupied-volume loop, lock and both collision edges.

    EVD task 218 has additional, unrelated code after its return. Stop at the
    return rather than turning the adjacent chapter dispatches into door logic.
    """
    from iso_mission_visual import collision_overlay
    rows = []
    for pc,op,f,_,args in field.commands(member(bank,task)):
        rows.append((op,f,args))
        if not op:
            break
    lock = 0
    if rows[0][:2] == (4,3):
        # Dova checks the guard before starting the common pressure task.
        branch, lock, value = rows[0][2]
        require(branch >> 24 == 0x81 and 0 < lock < 8192 and not value and
                rows[1] == (5,0x81,[lock,0]) and (branch & 0xffffff) in members(bank),
                'Changed gate guard condition')
        rows = rows[2:]
    require(len(rows) == 17 and rows[0] == (0x14,0,[0x210,1000,0x27000000])
            and rows[1] == (5,2,[1000,0]) and rows[3] == (2,0,[0x8a00000a,0x3000000,0x80000000])
            and rows[5] == (2,0,[16]) and rows[10] == (15,0,[])
            and rows[11] == (2,0,[0x0bfffffb,0x93000000,1000]) and rows[-1] == (0,0,[]),
            'Changed automatic gate occupancy program')
    group, = rows[2][2]
    require(rows[2] == rows[12] == (0x48,0,[group]) and rows[9] == (0x48,0x80,[group]),
            'Unbalanced automatic gate collision toggles')
    label = rows[6][2][1:5]
    name = struct.pack('<4I',*label).split(b'\0')[0].decode('ascii')
    bindings = map_nodes(unpack_asset(member(raw,3)),area,[])
    require(name in bindings, 'Missing automatic gate mover')
    markers = []
    for i in (4,6,13):
        op,f,w = rows[i]
        require((op,f)==(0x45,11) and len(w)==7 and w[:5]==[18,*label], 'Changed gate clip')
        markers.append(tuple(map(f32,w[5:])))
    first,mid = markers[1]
    last = markers[2][1]
    require(markers[0]==(mid,mid) and markers[2]==(mid,last) and 0<first<mid<last<=65535
            and all(x.is_integer() for x in (first,mid,last)), 'Mismatched gate endpoints')
    _,cue,volume,*_ = rows[7][2]
    require(rows[7]==rows[14]==(0x75,0x82,[0x880000,cue,volume,*label])
            and rows[8]==rows[15]==(3,1,[0x8001000a,*label]) and cue and 0<volume<=127,
            'Missing automatic gate sound or completion wait')
    solids = collision_overlay(unpack_asset(member(raw,5)),group,(0x80,0xc4))
    return dict(map=area,trigger=task,node=bindings[name],group=group,lock=lock,
                markers=tuple(map(int,(first,mid,last))),sound=(area,cue),volume=volume,faces=solids)


def automatic_gates(disc):
    from iso_scenes import WALKABLE_MAPS
    from native_combat_boundary import boundary
    for area in sorted(WALKABLE_MAPS):
        raw = disc.resource(area+206)
        bank = unpack_asset(member(raw,2))
        # Trigger numbers are RLF event payloads, not RBAD destinations.
        # A kick surface also owns a task, but never toggles a solid group.
        floor = unpack_asset(member(raw,5))
        contacts = set()
        for g in boundary(floor)['groups']:
            if g['flags'] & 0x8007 != 1:
                continue
            start = g['source_offset']
            count, = unpack(floor,start+4,'H')
            for i in range(count):
                p,q = unpack(floor,start+56+12*i,'HH')
                if 0 < (p or q) < 256:
                    contacts.add(p or q)
        for task in sorted(contacts & members(bank).keys()):
            if any(op==0x48 for _,op,_,_,_ in field.commands(member(bank,task))):
                yield automatic_gate(area,task,bank,raw)


def entry_gate(area, raw):
    """Map task 0 holds an authored marker before the first draw.

    A task-256 *definition* is not a clock subscription. The outer gates
    have two strokes in that slot but their entry programs never start it.
    Lift poses also use 0x45; they belong to their own selector, not here.
    """
    bank = unpack_asset(member(raw,2))
    if 256 not in members(bank):
        return None
    initial = [(op,f,w) for _,op,f,_,w in field.commands(member(bank,0))]
    holds = [(i,w) for i,(op,f,w) in enumerate(initial)
             if (op,f)==(0x45,11) and len(w)==7 and w[0]==30 and w[5]==w[6]]
    if not holds:
        return None
    mover = [(op,f,w) for _,op,f,_,w in field.commands(member(bank,256))]
    first, second = [w for op,f,w in mover if (op,f)==(0x45,11)]
    label = first[:5]
    require(len(first)==len(second)==7 and first[6]==second[5] and second[:5]==label
            and all(w[:5]==label for i,w in holds), 'Inconsistent entry gate strokes')
    marks = tuple(map(f32, (first[5],first[6],second[6])))
    require(0<marks[0]<marks[1]<marks[2]<=65535 and all(m.is_integer() for m in marks)
            and holds[0][1]==[*label,first[6],first[6]], 'Unexpected entry gate hold')
    name = struct.pack('<4I', *label[1:]).split(b'\0')[0].decode('ascii')
    bindings = map_nodes(unpack_asset(member(raw,3)),area,[])
    node = bindings[name]
    gate = dict(map=area,node=node,markers=tuple(map(int,marks)),opens=0,shuts=86400,
                sound=(0,0),volume=0,source='')
    if (4,3,[256]) not in initial:
        require(len(holds)==1, 'Unresolved inactive gate condition')
        return gate
    # The castle task has *two* independent checks (before opening or
    # at/after closing). Compare both targets to the alternate pose.
    i,w = holds[0]
    (lower,upper) = initial[i-3:i-1]
    flag, = initial[i+2][2]
    require(len(holds)==2 and holds[1]==(i+3,[*label,second[6],second[6]])
            and initial[i-1]==(0x10,0,[flag|65536]) and initial[i+1:i+3]==[(2,0,[10]),(0x10,0,[flag])]
            and lower[:2]==upper[:2]==(2,0) and lower[2][:2]==[0x84000010,0x40000007]
            and upper[2][:2]==[0x0400000c,0x40000007], 'Unexpected entry gate clock')
    times = [w[0] for op,f,w in mover if (op,f)==(0xf0,9)]
    require(len(times)==2 and 0<=times[0]<times[1]<86400 and
            [t*60 for t in times]==[lower[2][2],upper[2][2]], 'Mismatched gate clock units')
    (owner,cue,gain,*source), = [w for op,f,w in mover if (op,f)==(0x75,0x82)]
    require(owner&0xffffff==0x880000 and (3,1,[0x8001000a,*label[1:]]) in mover
            and (0x76,0x41,[owner>>8 & 0xff0000]) in mover, 'Unpaired timed gate sound')
    anchor=struct.pack('<4I',*source).split(b'\0')[0].decode('ascii')
    return dict(gate,opens=times[0],shuts=times[1],sound=(area,cue),volume=gain,source=bindings[anchor])


def entry_gates(disc):
    from iso_scenes import WALKABLE_MAPS
    for area in sorted(WALKABLE_MAPS):
        gate=entry_gate(area,disc.resource(area+206))
        if gate:
            yield gate


def entry_holds(disc, sources):
    """Scene transfers also run static entry clips before explicit takeovers."""
    result = {}
    for area in {r['operands'][0] for rows in sources.values() for r in rows if r['opcode']==0x40}:
        gate=entry_gate(area,disc.resource(area+206))
        if gate and not gate['sound'][1]:
            result[area]=(gate['node'],gate['markers'][1])
    return result


def lines(rows):
    return ('\n'.join(rows)+'\n').encode('utf8')


def lift_trip(code, label):
    """Call empty platform (then return), or board, ride and disembark."""
    rows = [(op, flags, w) for _, op, flags, _, w in field.commands(code)]
    def get(index, op, flags=0):
        require(0 <= index < len(rows) and rows[index][:2] == (op, flags), 'Changed lift action sequence')
        return rows[index][2]
    tagged, value = get(0, 5, 1)
    variable = tagged & 65535
    require(tagged >> 16 == 2 and variable and not value, 'Unknown lift state check')
    # The three approaches differ in gait, not in their boarding point.
    moves = [w for op, f, w in rows if (op, f) == (0x28, 3)]
    require(len(moves) == 4 and all(len(w) == 4 and w[0] == 9900 and w[2] == 65536 for w in moves)
            and len({w[1] for w in moves[:3]}) == 1 and
            [w[3] for w in moves] == [0x32003e8, 0x42003e8, 0x52003e8, 0x42003e8], 'Changed lift approach')
    board, land = moves[0][1], moves[-1][1]
    require([w[-1] for op, f, w in rows if (op, f) == (0x2d, 1)] == [land], 'Changed lift exit')
    legs = []
    for i, (op, flags, w) in enumerate(rows):
        if (op, flags) != (0x45, 11):
            continue
        require(len(w) == 7 and w[0] == 30 and w[1:5] == label and get(i-2, 16, 2) == [variable]
                and get(i+1, 3, 1) == [0x1000a, *label] and get(i+2, 0x76, 0x41) == [0xff0006],
                'Changed lift motion or wait')
        start, stop = get(i-1, 0x75), get(i+3, 0x75)
        require(len(start) == len(stop) == 4 and start == [0xff880000, start[1], 100, 64]
                and stop == [0xfe880000, stop[1], 100, 64],
                'Unknown lift sound')
        write, = get(i+4, 16, 2)
        first, last = map(f32, w[5:])
        require((first, last) in ((1, 3), (3, 5)), 'Changed lift marker pair')
        floor = 2 if first == 1 else 1
        require(write == (floor << 16 | variable), 'Lift marker disagrees with arrival floor')
        legs.append((floor, start[1], stop[1]))
    require(len(legs) == 2 and legs[0][0] + legs[1][0] == 3 and legs[0][1:] == legs[1][1:] and
            get(6, 2) == [0x100001f, tagged, legs[0][0]], 'Changed lift call or ride')
    floor, start, stop = legs[0]
    return floor, board, land, variable, start, stop


def lift_row(area, raw):
    bank = unpack_asset(member(raw, 2))
    startup = list(field.commands(member(bank, 0)))
    clips = [(pc, w) for pc, op, flags, _, w in startup if (op, flags) == (0x45, 11)
             and len(w) == 7 and struct.pack('<4I', *w[1:5]).startswith(b'EVA_elv')]
    if not clips:
        return None
    label = clips[0][1][1:5]
    name = struct.pack('<4I', *label).rstrip(b'\0').decode('ascii')
    nodes = map_nodes(unpack_asset(member(raw, 3)), area, [])
    require(name in nodes, 'Missing lift scene node')
    trips = {k:lift_trip(member(bank, k), label) for k in (100, 101)}
    (lo, board1, upper, variable, start, stop), (hi, board2, lower, *other) = sorted(trips.values())
    require((lo, hi) == (1, 2) and [variable, start, stop] == other, 'Mismatched lift legs')
    points, faces = mesh_data(field_mesh(raw, area).decode('ascii').splitlines())
    require(lower in faces and upper in faces and {lower, upper, board1, board2} <= points.keys()
            and float(points[board1][1]) < float(points[board2][1])
            and all(abs(float(points[c][1])-float(points[b][1])) < 20 for c, b in ((lower, board1), (upper, board2))),
            'Missing lift platform or landing')
    # The zero-state jump is relative to the next instruction in words.
    # One mine entry poses the lift unconditionally and shares a variable
    # with its neighbour. Keep that separate from the saved-floor branch.
    floors = {}
    for pc, w in clips:
        require(w[0] == 30 and w[1:5] == label and w[5] == w[6] and f32(w[5]) in (1, 3), 'Changed lift pose')
        floors[pc] = 1 if f32(w[5]) == 1 else 2
    if len(clips) == 1:
        default = forced = floors[clips[0][0]]
    else:
        tagged = 0x20000 | variable
        jumps = {w[2]:pc+16+4*(w[0]&0xffffff) for pc, op, f, _, w in startup if op == 2 and not f
                 and len(w) == 3 and w[0] >> 24 == 1 and w[1] == tagged}
        require(len(floors) == 2 and set(jumps) == {0, 1, 2} and jumps[0] in floors and
                all(floors.get(jumps[k]) == k for k in (1, 2)), 'Unresolved saved lift position')
        default, forced = floors[jumps[0]], 0
    table = unpack_asset(member(raw, 1))
    count, offset = unpack(table, 8, 'II')
    require(table[:4] == b'RBAD' and offset + 40*count <= len(table), 'Invalid lift route table')
    contacts = {(trigger, task) for destination, trigger, task in
                (unpack(table, offset+40*i+36, 'HBB') for i in range(count)) if not destination and task}
    expected = {(lower if trip[0] == 1 else upper, k) for k, trip in trips.items()}
    # 460 starts posed at the top but the RBAD has only one inverted
    # trigger. Export both physical landings from the two EVD legs; do
    # not infer either disembarkation point from the RBAD task number.
    require(contacts == expected or (forced == 2 and contacts == {(upper, 100)}
                                    and expected == {(lower, 100), (upper, 101)}), 'Changed lift task binding')
    return (f'{area} {json.dumps(nodes[name])} {variable} {default} {lower} {upper} '
            f'{board1} {board2} {start} {stop} {forced}')


def earth_lifts(disc):
    from iso_scenes import WALKABLE_MAPS
    rows = [row for area in sorted(WALKABLE_MAPS) if (row := lift_row(area, disc.resource(area+206)))]
    require(rows, 'No lift sequences found')
    return lines([f'RADIATA_FIELD_LIFTS_V1 {len(rows)}', *rows])


def sound_rows(disc):
    """Share identical cue programs in the same CSM sound module.

    Core rooms kept separate owners; later rooms reuse the last matching
    core cue, then the first new sound in the expanded district.
    """
    ambient, music = [], []
    bindings = {}
    for area in (*sorted(BASE_MAPS), *ADDED):
        raw = disc.resource(area+206)
        tasks = unpack_asset(member(raw, 2))
        cue, = [w[0] & 65535 for _, op, _, _, w in field.commands(member(tasks, 0)) if op == 0x70]
        if cue != 6:
            music.append(f'{area} {cue}')
        bank = None
        for _, op, flags, _, words in field.commands(member(tasks, 298)):
            if op == 0:
                break
            mode, key, volume, pan, *_ = words
            require(op == 0x75 and flags in (0, 130) and mode >> 16 == 0x88 and
                    volume >> 16 in (0,12), 'Unsupported map sound')
            if flags == 130:
                pan = 64  # Native mixer centers positional map ambience.
            if bank is None:
                bank = unpack_asset(member(raw, 9))
            start = 32 + unpack(bank, 36+4*key, 'I')[0]
            size, = unpack(bank, start, 'I')
            require(0 < size <= len(bank)-start, 'Invalid map sequence')
            sequence = bank[start:start+size]
            if area in BASE_MAPS or sequence not in bindings:
                bindings[sequence] = (area, key)
            owner, sample = bindings[sequence]
            ambient.append(f'{area} {owner} {sample} {volume & 65535} {pan}')
    return ambient, music


def map_nodes(data, area, nodes):
    """Collect just the FSS metadata needed by native camera and hinge bindings."""
    table = list(records(data))
    (base, _, end), = (r for r in table if r[1] == b'FSS\0')
    offsets, _ = scene_graph_layout(data, base, end)
    drawable = {p for p, kind, limit in table if kind == b'FPS\0' and
                not empty_mesh_record(data, p, limit)}
    root = len(nodes)
    prefix = f'Map/{area}'
    nodes.append(dict(name=prefix, parent=-1))
    bindings = {}
    for i, p in enumerate(offsets):
        header, parent, resource, flags = unpack(data, p+2, 'HIII')
        label = data[p+header:p+header+16].partition(b'\0')[0].decode('shift_jis')
        name = f'{prefix}/{label or "unnamed"}@{i}'
        bindings[label] = name
        require(not i or parent < i, 'Invalid room hierarchy')
        nodes.append(dict(name=name, parent=root+1+parent if i else root,
                          mesh=(flags >> 24 == 1 and resource in drawable),
                          source_render_words=unpack(data, p+16, '4I')))
    return bindings


def starter_residents():
    """Bind slots in the initial room and hall to their owning task and dialogue.

    The final columns are the native interaction radius, dialogue lookup,
    and collision profile. Coordinates, direction, and clip come from EVD.
    """
    for area, actor, task, clip_at, bank, profile in (
        (163, 96, 'a/96/2/2/1', 0xa4, 'event-0801', '65 9602 -67 84 319'),
        (163, 6555726, 'm/163/99', 0xf4, 'event-1401', '0 0 0 0 0'),
        (165, 6554664, 'a/1064/13/2/1', 0x58, 'base', '52 10640 -67 89 314'),
    ):
        rows = list(field.commands(field.source(task)))
        point, = [w[1:] for _, op, flags, _, w in rows if (op, flags) == (0x30, 0x80)]
        yaw, = [f32(w[5]) for _, op, flags, _, w in rows if (op, flags) == (0x2d, 0)]
        request, = [w[1] for pc, op, _, _, w in rows if pc == clip_at and op == 0x23]
        require(request >> 24 == {'event-0801': 2, 'event-1401': 4, 'base': 0}[bank],
                'Unexpected resident motion bank')
        key = f'cast/{actor}/1/{bank}/{request & 0xffffff}'
        position = ' '.join(f'{f32(w):g}' for w in point)
        # Hall yaw uses the native catalog's seven-decimal truncation.
        angle = f'{int(yaw*1e7)/1e7:.7f}' if area == 165 else f'{yaw:g}'
        yield (f'{area} "Actor/{actor & 65535}:{actor >> 16}" 1 "{key}" '
               f'{position} {angle} {profile}')


def interaction_profiles(disc, cast):
    """Use each resident model's RCAD talk bounds, not its collision radius."""
    descriptor = disc.resource(5)
    profiles = {}
    for row in cast:
        _, actor, model, *_ = shlex.split(row)
        identity = int(actor.removeprefix('Actor/').split(':')[0])
        key = identity, int(model)
        if key not in profiles:
            component = character_component(disc.resource(character_resource_id(identity)),
                                            descriptor, identity, 0, int(model))
            data = unpack_asset(member(component, 0))
            require(len(data) >= 0x9c and data[:4] == b'RCAD', 'Missing resident profile')
            reach, low, high, dx, dz = struct.unpack_from('<5h', data, 0x92)
            require(reach > 0 and low <= high and dx == dz == 0, 'Unsupported resident talk bounds')
            profiles[key] = f'{reach} {low} {high}'
        yield f'{row} {profiles[key]}'


def field_rows(disc, bindings):
    def room(area):
        return disc.resource(area+206)
    def program(actor, slot):
        return field.source(f'a/{actor}/{slot}/2/1')
    cast = [*starter_residents(), *resident_rows(program, room)]
    letters = alphabet(disc.resource(26))
    # The older starter room panel predates the scene compiler's map order.
    rooms = (163, 165, 164, 203, 219, *ADDED)
    rows = [f'RADIATA_FIELDS_V2 {len(rooms)} {len(cast)} 6 "Actor/1:0" 3 "cast/1/3" 2.3333333 8']
    for area in rooms:
        raw = room(area)
        labels = bindings[str(area)]
        camera, = [value for key, value in labels.items()
                   if key.startswith('RailCam') and key[7:].isdigit()]
        hidden = []
        if area == 163:
            hidden = [labels[key] for key in ('ADummy01', 'door-flam', 'kabe02', 'EVA_DOOR03')]
        elif area in ADDED:
            startup = member(unpack_asset(member(raw, 2)), 0)
            for _, op, flags, _, w in field.commands(startup):
                if (op, flags) == (0x47, 0x43):
                    prefix = struct.pack('<4I', *w).split(b'\0')[0].decode('ascii')
                    hidden.extend(value for key, value in labels.items() if key.startswith(prefix))
        label = json.dumps(room_name(raw, letters))
        row = f'{area} {label} "{camera}" {len(hidden)}'
        if area == 163:
            rows.append(row)
            row = ''
        rows.append(row + ''.join(f' "{name}"' for name in hidden))
    return rows + list(interaction_profiles(disc, cast))


def first_control_routes(disc):
    from iso_dialogue import EVENTS, trainee_commands
    def resource(area):
        return disc.resource(area+206)
    def has_meshes(area):
        data = unpack_asset(member(resource(area), 3))
        return any(kind == b'FPS\0' and not empty_mesh_record(data, p, end)
                   for p, kind, end in records(data))
    rows = [c for i in EVENTS['trainee'] for c in trainee_commands(field.source(f'e/500/{i}/0'))]
    return verify_routes(None, commands=rows, resource=resource, has_meshes=has_meshes)


def route_flags(disc, areas):
    """Bind a save-only field task to its interaction surface and resident actor."""
    output = []
    for area in areas:
        data = disc.resource(206+area)
        tasks = unpack_asset(member(data, 2))
        controls = list(field.commands(member(tasks, 99)))
        for _, op, flags, _, args in controls:
            if (op, flags) != (32, 1) or args[0] & 65535 != 2126:
                continue
            # Model 2 in the inn is the bed, not its animated save flag.
            if args[1] != 33:
                continue
            actor, _, model, bank = args
            model &= 65535
            bank &= 65535
            start, = [i for i, (_, o, _, _, w) in enumerate(controls) if o == 21 and w == [actor]]
            placement = controls[start+1:start+7]
            position, = [w[1:] for _, o, s, _, w in placement if (o, s) == (48, 128)]
            yaw, = [w[5] for _, o, _, _, w in placement if o == 45]
            contacts = {int(r.split()[1]) for r in field_mesh(data, area).decode().splitlines()
                        if r.startswith('1 ') and len(r.split()) == 11}
            matches = []
            for trigger in sorted(contacts):
                task = trigger & 255
                if task < 100 or task > 199:
                    continue
                program = list(field.commands(member(tasks, task)))
                clips = [w[2] & 65535 for _, o, _, _, w in program
                         if o == 35 and len(w) >= 3 and w[0] == actor]
                if clips == [1, 2, 3, 1]:
                    matches.append(trigger)
            require(matches and (area == 29 or len(matches) == 1), 'Unexpected save flag contacts')
            transform = ' '.join(format(f32(v), '.9g') for v in [*position, yaw])
            for contact in matches:
                output.append(f'{area} {contact} "Actor/{actor & 65535}:{actor >> 16}" {model} '
                              f'"cast/{actor}/{model}/event-{bank:04x}/" {transform}')
    return lines([f'RADIATA_SAVE_FLAGS_V1 {len(output)}', *output])


def district(disc, wanted):
    result = {}
    if EARTH_LIFTS in wanted:
        result[EARTH_LIFTS] = earth_lifts(disc)
        wanted = wanted - {EARTH_LIFTS}
        if not wanted:
            return result
    if EARTH_DOORS in wanted:
        result[EARTH_DOORS] = door_catalog(list(earth_doors(disc)),list(automatic_gates(disc)),
                                           list(entry_gates(disc)))
        wanted = wanted - {EARTH_DOORS}
        if not wanted:
            return result
    if wanted.intersection((ROAD_KICKS, ROAD_KNOCKS)):
        from iso_road_fixtures import road_kicks, road_knocks
        if ROAD_KICKS in wanted:
            result[ROAD_KICKS] = road_kicks(disc)
        if ROAD_KNOCKS in wanted:
            result[ROAD_KNOCKS] = road_knocks(disc)
        wanted = wanted - {ROAD_KICKS, ROAD_KNOCKS}
        if not wanted:
            return result
    if ROAD_FLAGS in wanted:
        result[ROAD_FLAGS] = route_flags(disc, (500, 8, 1, 10, 3, 49, 20, 29, 13, 173, 60, 314))
        wanted = wanted - {ROAD_FLAGS}
        if not wanted:
            return result
    for path,group in ((MEETING_FACING,'Meeting'),(SUMMONS_FACING,'Summons')):
        if path not in wanted:
            continue
        from iso_scenes import GROUPS
        nodes = []
        for area in GROUPS[group][0]:
            map_nodes(unpack_asset(member(disc.resource(area+206), 3)), area, nodes)
        result[path] = compile_visibility(dict(nodes=nodes))
    routes = first_control_routes(disc) if wanted.intersection((TALK, DOORS, KNOCKS, EVENTS)) else None
    if EVENTS in wanted:
        from native_field_access import access_gates
        entries = {}
        access_gates(routes, story=entries)
        require(entries, 'No reachable field event')
        # access_gates validates the test and the consume instruction
        # preceding 500/7. Keep the one-shot on later district visits.
        require(set(entries.values())=={(500,7)}, 'Uncharacterised district door condition')
        rows = [f'{area} {trigger} {group} {event} 107' for (area, trigger), (group, event) in sorted(entries.items())]
        result[EVENTS] = lines([f'RADIATA_FIELD_EVENTS_V2 {len(rows)}', *rows])
    if TALK in wanted:
        from export_native_field_pages import repeat_catalog
        result[TALK] = repeat_catalog(routes)
    if wanted.intersection((AMBIENT, MUSIC)):
        ambient, music = sound_rows(disc)
        result[AMBIENT] = lines(['RADIATA_FIELD_AMBIENT_V1', str(len(ambient)), *ambient])
        result[MUSIC] = lines([f'RADIATA_FIELD_MUSIC_V1 {len(music)}', *music])
    if wanted.issubset(result):
        return result
    scene = dict(nodes=[])
    bindings, doors, positions = {}, {}, {}
    for area in BASE_MAPS + ADDED:
        raw = disc.resource(area+206)
        data = unpack_asset(member(raw, 3))
        labels = bindings[str(area)] = map_nodes(data, area, scene['nodes'])
        if wanted.intersection((DOORS, KNOCKS)):
            points, faces = mesh_data(field_mesh(raw, area).decode('ascii').splitlines())
            positions[area] = points
            doors[area] = list(door_events(area, labels, raw, points, faces, routes[1]))
    if DOORS in wanted:
        result[DOORS] = door_catalog([d for area in sorted(doors) for d in doors[area]])
    if KNOCKS in wanted:
        from export_native_field_knocks import phases, contacts, knock_rows
        from native_actor_assets import event_bank
        bank = event_bank(disc.resource(1207), disc.resource(5), 1, 0x803)
        cues = list(phases(None, bindings, doors=doors, positions=positions))
        (number, _), = {seq for seq, _ in cues}
        result[KNOCKS] = lines(knock_rows(cues, list(contacts(number, bank))))
    if FACING in wanted:
        boxes = [area for area, _ in display_boxes(scene, [], disc=disc)]
        result[FACING] = compile_visibility(scene) + lines([' '.join(map(str, (len(boxes), *boxes)))])
    if wanted.intersection((FIELDS, SUPPORTS)):
        rows = field_rows(disc, bindings)
        result[FIELDS] = lines(rows)
        if SUPPORTS in wanted:
            from export_native_field_supports import resolve_supports
            support = list(resolve_supports(bindings, rows))
            result[SUPPORTS] = lines([f'RADIATA_FIELD_SUPPORTS_V1 {len(support)}', *support])
    return result


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    require(not wanted.difference(recipes()), 'Unknown field route path')
    if not wanted:
        return
    disc = Disc(iso)
    previous = field._disc
    previous_root = field.ROOT
    try:
        field.set_disc(disc)
        result = district(disc, wanted)
    finally:
        field.set_disc(previous, workspace=previous_root)
    for name in sorted(wanted):
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as target:
            target.write(result[name])


