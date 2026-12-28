"""Compile first-trip field actors and their contact battle formations.

Header rows: map, packed field actor, model, XYZ + yaw (radians), spawn flag
(zero = none), active minutes [from,to) wrapping midnight (0→1440 all day),
music, battle identity, enemy count, exclusion radius (zero = none), arena.
A zero enemy count marks a noncombatant.
Enemy rows: actor, placement marker, entry halfword, variant byte, leader,
divisor and percent. Optional slots test (random // divisor) % 100 < percent.
Keep duplicate placement markers: two independent rolls can share a marker.
"""
import math
import struct
from functools import lru_cache

from extract_radiata_resources import character_resource_id
from field_event_reader import commands
from native_actor_assets import character_component
from native_combat_assets import battle_character, battle_setup
from native_scene_assets import require
from native_scene_script import number
from radiata_archive import member, members, unpack_asset


def case(rows, value):
    """Resolve a switch marker before reading one actor's initialization."""
    # Marker seek 0x0d:0a resumes immediately after the seek on a miss.
    # Accept only a verified fall-through into the first marker (possibly
    # via a zero-distance jump). Never choose a numerically nearby case.
    start = next((i+1 for i, (_, op, flags, _, w) in enumerate(rows)
                  if (op, flags, w) == (0xf0, 8, [value])), None)
    if start is None:
        seeks = [i+1 for i, (_, op, f, _, w) in enumerate(rows)
                 if op==13 and f==10 and w in ([1000],[1001])]
        require(len(seeks)==1,'Unresolved actor selector')
        i=seeks[0]
        if i<len(rows) and rows[i][1:3]==(2,0) and rows[i][4]==[0]:
            i+=1
        require(i<len(rows) and rows[i][1:3]==(0xf0,8),'Unsupported actor selector fallback')
        start=i+1
    end = next((i for i in range(start, len(rows)) if rows[i][1] == 0xf0), len(rows))
    return rows[start:end]


def formation(rows, value):
    """Read group 7's contact task (10) at the map-selected formation."""
    configs = [battle_setup(dict(opcode=op, flags=f, operands=w))
               for _, op, f, _, w in rows if op == 0x16]
    # The variant conditional changes battle options but not the formation,
    # map or music. The map sentinel means use the area's battle environment.
    require(configs and all(c['map'] == 65535 and c['battle_script'] == 1
                            and not c['event_file'] for c in configs), 'Changed road battle setup')
    music, identity = configs[0]['bgm'], configs[0]['opaque_final']
    require(all((c['bgm'], c['opaque_final']) == (music, identity) for c in configs),
            'Ambiguous road battle setup')
    selector, = (i for i, (_, op, f, _, w) in enumerate(rows)
                 if (op, f, w) == (0xd, 10, [1001]))
    require([(op, f, w) for _, op, f, _, w in rows[selector-5:selector]] ==
            [(0x17, 1, [9901+i, 150+i, 20, 0]) for i in range(5)],
            'Unexpected road party slots')
    roster = []
    if any(op==0xf0 and f==8 for _,op,f,_,_ in rows):
        segment = case(rows, value)
    else:
        # Some mine contacts supply a selector but task 10 has no case
        # labels: one shared group follows an optional zero-length jump.
        segment=rows[selector+1:]
        if segment[0][1]==2 and segment[0][-1]==[0]:segment=segment[1:]
        require(segment[0][1]==0x17 and segment[-3][1]==2 and segment[-3][-1]==[0]
                and segment[-2][1]==10,'Unknown default battle formation')
    i = 0
    while i < len(segment):
        _, op, f, _, w = segment[i]
        if op == 2 and len(w) == 1:
            break
        divisor, chance = 1, 100
        if op == 0x14:
            # Don't turn a conditional enemy into an unconditional one if the
            # RNG or branch pattern changes in another disc revision.
            guard = segment[i:i+6]
            require([(c[1], c[2]) for c in guard] == [(0x14, 0)]*3 +
                    [(2, 0), (0x17, 1), (15, 0)], 'Changed road reinforcement')
            draw, divide, modulo, skip, row, end = (c[4] for c in guard)
            require(draw == [0x110, 1000, 0] and divide[:2] == [0xf14, 1000] and
                    divide[2] > 0 and modulo == [0xf15, 1000, 100] and
                    skip[:2] == [0x2000005, 0x400003e8] and 0 < skip[2] < 100 and not end,
                    'Changed road reinforcement chance')
            divisor, chance = divide[2], skip[2]
            i += len(guard)
            op, f, w = 0x17, 1, row
        else:
            i += 1
        a = battle_character(dict(opcode=op, flags=f, operands=w))
        require(a['team'] == 1 and not a['entry_half1'] and not a['entry_reserved'] and
                a['leader_bits'] in (0, 1) and
                a['opaque_high'] in ((0x10000, 0x90000) if a['actor'] == 1156 else (0, 0x80000)),
                'Unexpected road enemy slot')
        roster.append((a['actor'], a['entry_half0'], a['entry_half2'], a['entry_byte3'],
                       a['leader_bits'], divisor, chance))
    require(roster and sum(a[4] for a in roster) == 1, 'Missing road battle leader')
    return music, identity, roster


def schedule(rows):
    # Only clock checks *before* the first display or motion gate activation;
    # later checks drive normal movement or sleep behaviour. Use the nominal
    # boundaries, without the actor's random +/- half hour of phase jitter.
    # A stationary creature may already be displayed by the field itself.
    end = next((i for i, r in enumerate(rows) if r[1] in (0x22, 0x23)), len(rows))
    tests = [w for _, op, _, _, w in rows[:end] if op == 2 and len(w) == 3 and
             w[1] & 0x40000000 and w[2] in (420, 1140)]
    if not tests:
        return 0, 1440
    first, second, third = tests[-3:]
    require(first[0] == 0x82000012 and second[0] == 0x2000018 and third[0] == 0x82000006
            and first[2] == third[2] != second[2] and first[1] == second[1] == third[1],
            'Unexpected road clock guard')
    # If the exclusion interval matches, the branch jumps past activation.
    require(any(op == 2 and w[0] >> 24 == 0x82 and w[1:] == [third[1] & 4095, 0]
                for _, op, _, _, w in rows[:end]), 'Unknown road clock branch')
    return second[2], first[2]


def placement(start, task):
    pos = next((w for _, op, f, _, w in start if (op, f) == (0x30, 0x80)), None)
    if pos:
        rot, = (w for _, op, f, _, w in start if (op, f) == (0x2d, 0))
        require(len(pos) == 4 and len(rot) == 7 and rot[0] == 0x101c8,
                'Unexpected field creature pose')
        return (*map(number, pos[1:]), number(rot[5]))
    # Flying actors are positioned by their patrol task, not by map task 99.
    i = next(i for i, r in enumerate(task) if r[1:3] == (0x30, 0x80))
    x, y, z = map(number, task[i][4][1:])
    path = next(w for _, op, f, _, w in task[i:] if (op, f) == (0x28, 16))
    tx, _, tz, _ = struct.unpack('<4h', struct.pack('<2I', *path[:2]))
    return x, y, z, math.atan2(tx-x, tz-z)


def spawns(disc):
    """Join map task 99's actor loads, motion selectors and RCP flags."""
    from iso_scenes import ROAD_CAST, ROAD_MAPS
    bound = set()
    for area in ROAD_MAPS:
        tasks = unpack_asset(member(disc.resource(area+206), 2))
        arena, = (w[1] for _, op, f, _, w in commands(member(tasks, 0))
                  if (op, f) == (0x4c, 0) and w[0] == 8)
        rows = list(commands(member(tasks, 99)))
        loads = {w[0]: (w[2] & 255, w[3] & 65535) for _, op, f, _, w in rows
                 if (op, f) == (0x20, 1) and len(w) >= 4 and w[1] & 1 and 1000 <= w[0] & 65535 < 1500}
        for i, (pc, op, flags, _, words) in enumerate(rows):
            if (op, flags) != (0x15, 1) or words[0] not in loads:
                continue
            actor = words[0]
            model, slot = loads[actor]
            end = next((j for j in range(i+1, len(rows)) if rows[j][1] == 0x15), len(rows))
            block = rows[i:end]
            call = next(j for j, r in enumerate(block) if r[1] == 4 and r[4] == [0xff0001])
            params = {w[1]: w[2] for _, op, f, _, w in block[:call]
                      if op == 0x14 and w[0] == 0xf10}
            flag = next((w[0] for _, op, _, _, w in block[call:] if op == 0xe0), 0)
            # Check enclosing forward story guards against the first visit
            # (flags clear); the actor's own availability flag is dynamic.
            guards = [v for at, code, _, _, v in rows[:i] if code == 2 and len(v) == 3 and
                      v[0] >> 24 in (1, 129) and v[1] < 8192 and
                      v[0] & 0xffffff < 0x800000 and at+16+4*(v[0] & 0xffffff) > pc]
            if any((v[0] >> 24 == 1) == (v[2] == 0) for v in guards if v[1] != flag):
                continue
            require(not flag or any(v[1:] == [flag, 0] and v[0] >> 24 == 1 for v in guards),
                    'Missing road spawn guard')
            bound.add((actor, model))
            yield area, actor, model, slot, flag, params, block[:call], arena
    require(bound == set(ROAD_CAST), 'Road script and scene model mismatch')


def _appointments(rows, maps):
    """Yield the map, seconds interval, motion bank, call kind and EVD task.

    F0/9 carries one scheduler flag above the seconds field. C4 changes
    the group-2 motion slot, *not* the group-7 schedule script selector.
    C1 and C4 persist across boundaries that change only the activity.
    """
    pending = None
    area = slot = start = None
    for _, op, f, _, w in rows:
        if (op, f) == (0xf0, 9):
            now = w[0] & 0x7ffff
            if pending:
                require(start < now <= 86399, 'Unexpected itinerary order')
                yield area, start, (86400 if now == 86399 else now), slot, *pending
                pending = None
            start = now
        elif (op, f) == (0xc1, 2):
            area = w[0]
        elif (op, f) == (0xc4, 0):
            slot = w[0] >> 16
        elif op == 4 and f in (2, 4) and area in maps:
            require(not pending and start is not None and w[0] >> 16 == 255,
                    'Ambiguous field schedule call')
            pending = f, w[0] & 65535
    require(not pending, 'Unterminated field schedule')


def _activity(rows, slot, moving):
    """Keep a route or a steady pose; ignore child prop transforms (30/81).

    The first pose often introduces an activity. The following F0/10 block
    repositions its owner for the repeating work/sleep cycle, which is what
    a player entering mid-shift sees.
    """
    if moving:
        path, = (w for _, op, f, _, w in rows if op == 0x28 and f in (0, 2, 16))
        require(len(path) >= 6 and len(path) % 3 == 0, 'Invalid resident itinerary route')
        points = [struct.unpack('<4h', struct.pack('<2I', *path[i:i+2]))[:3]
                  for i in range(0, len(path), 3)]
        x, _, z = points[0]
        yaw = math.atan2(points[1][0]-x, points[1][2]-z)
        return (*points[0], yaw), 0, 0, points
    poses = [i for i, (_, op, f, _, _) in enumerate(rows) if (op, f) == (0x30, 128)]
    require(poses, 'Missing scheduled resident placement')
    start = poses[-1]
    task = rows[start:]
    pos = task[0][-1]
    rot = next(w for _, op, f, _, w in task if (op, f) == (0x2d, 0))
    require(len(pos) == 4 and rot[0] == 0x101c8, 'Unknown resident orientation')
    pose = (*map(number, pos[1:]), number(rot[5]))
    motions = [(f, w[1]) for _, op, f, _, w in task if op == 0x23 and f in (0, 2, 32)]
    pick = next((m for f, m in motions if f == 32), motions[0][1] if motions else 1)
    require(pick >> 24 in (0, 2), 'Unknown resident motion family')
    if pick >> 24 == 2:
        require(0 < slot < 1024, 'Unknown resident motion selector')
        return pose, 0x800 | slot, pick & 0xffffff, []
    return pose, 0, 0, []


def assignment(program, actor, flags):
    """Evaluate the first-visit equality branches of a resource-184 actor.

    The actor's setup prologue initializes scratch registers. The four
    equality tests that follow it address global story flags, *not* daily
    clock times. Fail on new forms rather than assuming timetable 1.
    """
    code = {pc: (op, f, w) for pc, op, f, _, w in commands(program)}
    require(code[0x74] == (5, 1, [0x20305, 2]), 'Changed schedule prologue')
    pc = 0x80
    while True:
        op, f, w = code[pc]
        if (op, f) == (0xc0, 1):
            require(len(w) == 2 and w[0] == actor and w[1] >> 16 == 1, 'Invalid schedule owner')
            return w[1] & 65535
        require((op, f) == (2, 0) and len(w) == 3 and w[0] >> 24 == 1 and
                0 < w[0] & 0xffffff < 0x800000 and w[1] < 8192, 'Unknown schedule branch')
        pc += 16
        if flags.get(w[1], 0) == w[2]:
            pc += 4 * (w[0] & 0xffffff)


def _exclusions(program, actor):
    """Only unconditional early exits before any branch or assignment.

    Resource 184 uses 05/01 to stop on equality (2cd580 -> 2ca180 ->
    2ce030). This is not a clock test. Alternate branches can bypass
    later checks, so don't lift them to all of an actor's jobs. Likewise
    leave unlinked chapter flags (e.g. 1018) to their own schedulers.
    """
    from iso_mission_script import RESIDENT_STORY_FLAGS
    rows = list(commands(program))
    preamble = next((r for r in rows if r[0]==0x74), None)
    require(preamble and preamble[1:3]==(5,1) and preamble[4] in ([0x20305,1],[0x20305,2]),
            'Changed resident selector prologue')
    pc = 0x80
    for offset,op,mode,_,words in rows:
        if offset < pc:
            continue
        if (op,mode)!=(5,1):
            break
        require(offset==pc and len(words)==2,'Unexpected resident exclusion')
        flag, value = words
        if flag in RESIDENT_STORY_FLAGS:
            require(value in (0,1),'Non-binary resident gate')
            yield actor, flag, value
        pc += 12
    require(any(op==0xc0 and mode==1 and words==[actor,0x10001]
                for _,op,mode,_,words in rows),'Missing default resident assignment')


def vendors(disc):
    """All-day shops belong in FieldPlayer's interactive resident list."""
    from iso_field_routes import interaction_profiles
    from iso_scenes import ROAD_VENDORS, FIELD_MAPS, model
    from native_combat_geometry import decode_geometry
    index = disc.resource(5)
    event = unpack_asset(member(disc.resource(186), 501, member(index, 0)))
    begin = member(unpack_asset(member(event, 1)), 0)
    flags = {w[0] & 65535: w[0] >> 16 for _, op, f, _, w in commands(begin)
             if (op, f) == (0x10, 0) and len(w) == 1}

    def radius(component):
        geometry = decode_geometry(unpack_asset(member(component, 2)))
        owner, = (node for node in geometry['owners']
                  if node['name'] == 'MoveAtr' and node['flags'] & 16 and node['first_shape'] >= 0)
        shape = geometry['shapes'][owner['first_shape']]
        require(shape['kind'] == 1 and shape['radius'] > 0, 'Unknown vendor collider')
        return shape['radius']

    player = radius(model(disc, index, 1, 3))
    for actor, variant in ROAD_VENDORS:
        slot = assignment(member(disc.resource(184), actor), actor, flags)
        schedules = unpack_asset(member(disc.resource(185), actor, member(index, 7)))
        entry, = _appointments(commands(member(schedules, slot)), FIELD_MAPS)
        area, start, stop, bank, kind, tag = entry
        require((start, stop, kind) == (0, 86400, 2), 'Vendor is not on duty all day')
        tasks = character_component(disc.resource(character_resource_id(actor)), index, actor, 7, slot)
        body = list(commands(member(member(tasks, 2), tag)))
        pose, code, _, _ = _activity(body, bank, False)
        idle, = (w[1] for _, op, f, _, w in body if (op, f) == (0x23, 0))
        require(not code and idle == 1 and (actor, slot) == (304, 2), 'Unlinked vendor interaction')
        component = model(disc, index, actor, variant)
        camera = struct.unpack_from('<3f', unpack_asset(member(component, 0)), 0x18)
        row = (f'{area} "Actor/{actor}:0" {variant} "cast/{actor}/{variant}/base/{idle}" ' +
               ' '.join(map(str, (*pose, radius(component) + player, actor * 100 + slot, *camera))))
        yield from interaction_profiles(disc, [row])


def elder_assignment(disc,index):
    """The elder's all-day stay at home replaces (not supplements) his ordinary day."""
    from iso_scenes import WALKABLE_MAPS
    actor = 163
    code = {p:(o,f,w) for p,o,f,_,w in commands(member(disc.resource(184),actor))}
    require(code[0xb4]==(2,0,[0x1000008,272,1]) and code[0xc4]==(0xc0,1,[actor,0x10001])
            and code[0xe4]==(0xc0,1,[actor,0x50003]), 'Changed elder scheduler')
    slot = code[0xe4][2][1]&65535
    schedules = unpack_asset(member(disc.resource(185),actor,member(index,7)))
    shift, = _appointments(commands(member(schedules,slot)),WALKABLE_MAPS)
    area,start,stop,model,kind,task = shift
    require((area,start,stop,model,kind)==(23,0,86400,1,2),'Changed elder assignment')
    tasks = character_component(disc.resource(character_resource_id(actor)),index,actor,7,slot)
    script = list(commands(member(member(tasks,2),task)))
    pose,code_id,clip,route = _activity(script,model,False)
    require(any((op,f)==(0x26,0x14) for _,op,f,_,_ in script) and not (code_id or clip or route),
            'Changed elder support or idle')
    return (area,actor,model,start,stop,pose,code_id,clip,route),script,slot,tasks


def _jobs_with_bank(disc, index, *, include_slot=False):
    """Join global default schedules with character activity/route tasks.

    Do not union later alternate schedules: this would put NPCs in multiple
    areas at the same time, including actors unlocked by future events.
    """
    from iso_scenes import ROAD_RESIDENTS, EARTH_CAST, FIELD_MAPS, WALKABLE_MAPS
    source = disc.resource(185)
    descriptor = member(index, 7)
    found = set()
    for actor, (begin, end) in members(source, descriptor).items():
        bank = unpack_asset(source[begin:end])
        if 1 not in members(bank):
            continue
        initial = member(bank, 1)
        if not initial.startswith(b'EVD\x01'):
            continue
        tasks = None
        # Party departures select their own schedule bank in the event script.
        maps = WALKABLE_MAPS if 163 <= actor <= 176 or actor == 263 else FIELD_MAPS
        for area, start, stop, slot, kind, tag in _appointments(commands(initial), maps):
            if tasks is None:
                raw = disc.resource(character_resource_id(actor))
                tasks = character_component(raw, index, actor, 7, 1)
            body = member(member(tasks, 2 if kind == 2 else 0), tag)
            script = list(commands(body))
            pose, code, clip, route = _activity(script, slot, kind == 4)
            found.add((actor, 1))
            # A final gesture can be a pair of sequential, non-looped
            # clips on the *same* anchor, separated by a completion wait.
            # The incoming clip belongs to the shift edge, not its loop.
            lead = _lead(script, slot) if not route else None
            if lead and lead[-1]:
                clip = lead[-1]
            entry = (area, actor, 1, start, stop, pose, code, clip, route), script, lead
            yield (*entry, slot) if include_slot else entry
    require(found == set(ROAD_RESIDENTS + EARTH_CAST), 'Missing scheduled field actor binding')


def _lead(rows, slot):
    """Initial placement and motion before the first wait-for-completion.

    F0/10 are task phases, not clip durations. A resident loaded midway
    through a shift uses its settled pose directly. At a live boundary
    the entry phase has its own anchor, then yields to the second phase.
    """
    poses = [i for i, (_, op, f, _, _) in enumerate(rows) if (op, f) == (0x30, 128)]
    requests = [(i, w[1]) for i, (_, op, _, _, w) in enumerate(rows)
                if op == 0x23 and w[1] >> 24 == 2]
    if not requests:
        return None
    follow = 0
    if len(poses) == 1:
        if len(requests) != 2 or requests[0][1] == requests[1][1]:
            return None
        follow = requests[1][1] & 0xffffff
        boundary = requests[1][0]
    else:
        boundary = poses[1]
    first, word = requests[0]
    require(0 < slot < 1024 and poses[0] < first < boundary and
            all(value == word for i, value in requests if i < boundary) and
            any(op == 3 and w == [0x10006, 0] for _, op, _, _, w in rows[first:boundary]),
            'Unexpected field shift prelude')
    pose, code, clip, _ = _activity(rows[:boundary], slot, False)
    return code, clip, pose, follow


def _jobs(disc, index):
    for job, script, _ in _jobs_with_bank(disc, index):
        yield job, script


def activity_leads(disc, index):
    for i, (job, _, lead) in enumerate(_jobs_with_bank(disc, index)):
        if lead:
            code, clip, pose, hold = lead
            yield i, job[1], job[2], code, clip, pose, bool(hold)


def _prop_children(script):
    return {w[0] for _, op, f, _, w in script
            if op == 0x26 and f in (5, 7, 0x25) and 2001 <= w[0] & 65535 <= 2250}


def activity_bridges(disc, index):
    """Middle phases of multi-step work and carried-prop walk clips."""
    for job, script, lead, slot in _jobs_with_bank(disc, index, include_slot=True):
        if not _prop_children(script):
            continue
        code = 0x800 | slot
        for _, op, f, _, w in script:
            if op == 0x23 and w[1] >> 24 == 2:
                clip = w[1] & 0xffffff
                if clip != job[7] and (not lead or clip != lead[1]):
                    require(0 < slot < 1024, 'Missing motion bank for carried prop')
                    yield job[1], job[2], code, clip


def residents(disc, index):
    for job, _ in _jobs(disc, index):
        yield job


def activity_cycles(disc, index):
    """Timed alternations: work, transition, secondary work, transition."""
    for i, (job, rows) in enumerate(_jobs(disc, index)):
        loops = [k for k, (_,op,f,_,w) in enumerate(rows) if (op,f)==(0x23,32)]
        if len(loops)<2:
            continue
        body = rows[loops[0]+1:loops[-1]]
        motions = [w[1]&0xffffff for _,op,f,_,w in body if (op,f)==(0x23,0) and w[1]>>24==2]
        if not motions:
            continue
        draws = [w[2] for _,op,f,_,w in body if op==0x14 and w[0]==0xf10 and w[1] in (1000,1001)]
        require(len(motions)==4 and motions[0]==job[7] and len(draws)==4 and
                sum(op==2 and w==[0x82fffff1,1000,0] for _,op,_,_,w in body)==2 and
                sum(op==0x14 and w==[0x115,1002,1001] for _,op,_,_,w in body)==2,
                'Unknown work alternation')
        a,b,c,e = draws
        require(0<a<b and 0<c<e, 'Invalid activity repeat range')
        yield i, job[1], job[2], job[6], motions[0], a, b-a, motions[1], motions[2], c, e-c, motions[3]


def _bone(words):
    return struct.pack('<4I', *words).partition(b'\0')[0].decode('ascii')


def _prop_track(rows, children, skeleton, models, bank, job, lead, slot, anchors):
    """Join EVD waits on a hand's control channel to its HFAS motion keys.

    A shift may start with a lead animation, or jump to the second placement
    when arriving mid-shift. Phase setup runs only once: a jump back to the
    motion must not reset the previous iteration's props.
    """
    from native_scene_assets import animation

    stops = [i for i, r in enumerate(rows) if r[1:3] == (0xf0, 10) and r[4][0] not in (0, 10000)]
    if stops and not any(r[1] == 0x23 for r in rows[:stops[0]]):
        stops.pop(0)
    if lead and lead[-1]:
        stops.append(next(i for i, r in enumerate(rows) if r[1] == 0x23 and
                          r[4][1] == 0x2000000 + lead[-1]))
    require(len(stops) < 3 and bool(stops) == bool(lead), 'Unexpected prop phase count')
    sections = [rows[a:b] for a,b in zip([0,*stops], [*stops,len(rows)])]
    blend, cues, state = [0, 0, 0], [], {}
    bridge, carry = 0, 0
    for phase, part in zip(([0,1,2] if len(sections)==3 else [0,2] if lead else [2]), sections):
        # Actors may request the same clip through two mutually exclusive
        # paths. The normal path has no negative seek/blend command.
        motions = [r for r in part if r[1] == 0x23]
        loop, pc, tracks, duration = False, None, (), 0
        if motions:
            pc, _, flags, _, args = motions[0]
            require(args[0] in (2,6,7) and args[1] >> 24 == 2 and
                    all(r[4][1] == args[1] for r in motions) and
                    ((flags == 0 and len(args) == 2) or (flags == 2 and len(args) == 3)
                     or (flags == 32 and args[2:] == [0xffffffff])), 'Unknown prop motion policy')
            clip = args[1] & 0xffffff
            if phase == 1:
                bridge = clip
            elif job[8]:
                carry = clip
            else:
                require(clip == (lead[1] if not phase else job[7]), 'Unexpected prop motion')
            if flags == 2:
                blend[phase] = number(args[2])
            loop = flags == 32
            data = unpack_asset(member(bank, clip*2))
            at, = struct.unpack_from('<I', data, 12)
            # The animation can have a trailing annotation outside the HFAS.
            end = at + 16 + struct.unpack_from('<I', data, at+4)[0]
            duration, = struct.unpack_from('<f', data, at+28)
            tracks = animation(data[:end], retain_unsupported=True)
        marker, frame = 0, -1
        # In a two-motion sequence with no second placement, direct entry
        # into the second clip inherits the first clip's terminal bindings.
        pending = dict.fromkeys(state)

        def flush():
            for child, preserve in pending.items():
                binding = state[child]
                mount, show = binding.get('mount'), binding['show']
                require(not preserve or show, 'Invalid prop handoff')
                mode = ((3 if mount else 4) if preserve else (2 if mount else 5) if show
                        else 1 if mount else 0)
                cues.append((phase, marker, frame, child, models[child], mode,
                             mount or '-', *binding['pos'], *binding['rot']))
            pending.clear()

        for i, (addr, op, f, _, w) in enumerate(part):
            if op == 0xf0 and f == 15:
                break  # task teardown, not part of the repeated motion
            if addr == pc:
                flush()
                frame = 0
            elif op == 0x36 and _bone(w[1:]).startswith('HandBox'):
                flush()
                wait = [r[4] for r in part[i+1:i+4]]
                require(f == 2 and w[0] == 0xe0001 and
                        [r[1:3] for r in part[i+1:i+4]] == [(2, 0), (2, 0), (15, 0)] and
                        wait[0][:2] == [0x2000002, 0x40000001] and wait[1:] == [[0xfffff4], []],
                        'Unexpected resident prop control wait')
                marker = wait[0][2]
                times = [k['time'] for t in tracks if t['node'] == _bone(w[1:])
                         for c in t['channels'] if c['property'] == 'control' and c['axis'] == 0
                         for k in c['keys'] if k['value'] == [marker]]
                require(times and frame < min(times) <= duration, 'Unresolved resident prop marker')
                frame = min(times)
            elif op == 3 and not carry:
                flush()
                require(w == [0x10006, 0], 'Unexpected prop motion wait')
                marker, frame = -1, duration
            elif op == 2 and len(w) == 1 and w[0] & 0x800000 and w[0] != 0xfffff4 and not carry:
                require(addr + 8 + 4*(w[0]-0x1000000) == pc-4 and
                        any(r[:3] == (pc-4, 0xc3, 0x98) for r in part),
                        'Unexpected prop loop target')
                loop = True
            elif w and w[0] in children:
                child = w[0]
                binding = state.setdefault(child, {})
                pending.setdefault(child, False)
                if op == 0x22 and f in (0x41, 0x81, 0xc1):
                    binding['show'] = f == 0x41
                elif op == 0x26 and f in (5, 7, 0x25):
                    require(f != 7 or w[1] == job[1], 'Unresolved resident prop owner')
                    binding['mount'] = skeleton[_bone(w[-4:])]
                elif op == 0x26 and f in (0x15, 0x35):
                    binding['mount'] = anchors[_bone(w[1:])]
                elif op == 0x27 and f in (1, 0x11):
                    binding['mount'] = None
                    pending[child] = f == 0x11
                elif (op, f) == (0x30, 0x81) and len(w) == 5 and w[1] == 0:
                    pending[child] = False
                    binding['pos'] = tuple(map(number, w[2:]))
                elif (op, f) == (0x32, 1) and w[1:3] == [0x80000140, 0]:
                    require(number(w[3]) in (0, 1), 'Unexpected prop gate')
                    binding['show'] = bool(number(w[3]))
                elif (op, f) == (0x2d, 1) and len(w) == 8 and w[1:5] == [0x101c8, 0, 0, 0]:
                    binding['rot'] = tuple(map(number, w[5:]))
                else:
                    require((op, f, w[1:]) == (0x3b, 1, [0x41000000]),
                            'Unexpected resident prop command')
        flush()
        require(phase == 2 or not loop, 'Looping resident lead motion')
    return (*blend, int(loop), 0x800 | slot, bridge, carry), cues


def tools(disc, index, jobs, timed, parents, placements):
    """Resolve equipment and task-local hand props per itinerary interval.

    C0 is hide, 80 is show; the actor's active tool can therefore differ
    between walking to work and walking home on the very same map.
    """
    from story_event_reader import inventory
    from iso_scenes import ROAD_TOOLS, actor_name, model
    from iso_scripts import node_bindings
    from native_actor_assets import event_bank
    from native_equipment_assets import equipment_visuals
    startup = unpack_asset(member(disc.resource(186), 800, member(index, 0)))
    bootstrap = inventory(member(unpack_asset(member(startup, 2)), 0))['instructions']
    items = unpack_asset(disc.resource(23))
    available = set(ROAD_TOOLS)
    allocated = {}

    @lru_cache(None)
    def skeleton(actor, variant):
        part = model(disc, index, actor, variant)
        return node_bindings(unpack_asset(member(part, 1)), f'{actor_name(actor)}/Model/{variant}')

    @lru_cache(None)
    def equipment(actor, category):
        visual, = equipment_visuals(bootstrap, items, actor, category=category)['visuals']
        instances = []
        for entry in visual['attachments']:
            prop = entry['actor']
            instance = sum(1 for key in allocated if key[0] == prop)
            identity = (prop | instance << 16, entry['model'])
            allocated[prop, actor, entry['slot']] = identity
            instances.append((*identity, entry['mount']))
        return instances

    @lru_cache(None)
    def locals_on_map(area):
        task = member(unpack_asset(member(disc.resource(area + 206), 2)), 99)
        return {w[0]:w[2] & 255 for _, op, f, _, w in commands(task)
                if (op, f) == (0x20, 1) and w[1] & 1}

    @lru_cache(None)
    def anchors(area):
        data = unpack_asset(member(disc.resource(area+206), 3))
        return node_bindings(data, f'Map/{area}')

    used, maps = set(), set()
    for job_id, (job, script, lead, slot) in enumerate(jobs):
        area, actor, variant = job[:3]
        categories = {}
        children = {}
        for _, op, f, _, w in script:
            if op == 0x1a:
                require(f in (0x80, 0xc0) and len(w) == 1 and w[0] == 1 << 24,
                        'Unsupported field equipment command')
                categories[w[0] >> 24] = f == 0x80
            # Static map-local tool, unlike props with timed hand transfers.
            elif op == 0x26 and f == 5 and 3001 <= w[0] & 65535 <= 3186:
                children[w[0]] = struct.pack('<4I', *w[1:]).partition(b'\0')[0].decode('ascii')
        parent = {(f,_bone(w)) for _,op,f,_,w in script if op==0x26 and f in (0x14,0x34)}
        if parent:
            (mode,key), = parent
            require(not job[8], 'Moving resident attached to fixture')
            parents.append((job_id, ('local:' if mode==0x14 else '')+anchors(area)[key]))
        props = _prop_children(script)
        if props:
            maps.add(area)
            models = locals_on_map(area)
            require(all((p, models[p]) in available for p in props), 'Missing timed prop model')
            used.update((p, models[p]) for p in props)
            bank = event_bank(disc.resource(character_resource_id(actor)), index, actor, 0x800 | slot)
            header, cues = _prop_track(script, props, skeleton(actor, variant), models, bank, job,
                                       lead, slot, anchors(area))
            timed.append(((job_id, *header, len(cues)), cues))
        bindings = [(*gear, (0,)*6) for c, show in categories.items() if show
                    for gear in equipment(actor, c)]
        for child, bone in children.items():
            def args(code, mode):
                row, = (w for _, op, f, _, w in script if (op, f, w[:1]) == (code, mode, [child]))
                return row[1:]
            pos, rot = args(0x30, 0x81), args(0x2d, 1)
            require(pos[0] == 0x10000 and rot[:4] == [0x101c8, 0, 0, 0]
                    and args(0x22, 0x41) == [], 'Unknown tool transform')
            bindings.append((child, locals_on_map(area)[child], bone, tuple(map(number, pos[1:] + rot[4:]))))
        for prop, slot, mount, transform in bindings:
            require((prop, slot) in available, 'Missing field tool model')
            used.add((prop, slot))
            yield job_id, prop, slot, skeleton(actor, variant)[mount], *transform
    require(used == available, 'Unreferenced field tool model')
    # A prop can start on the table before its owner clocks in. Task 99
    # placements are per map; actor instance numbers repeat across rooms.
    for area in sorted(maps):
        task = member(unpack_asset(member(disc.resource(area + 206), 2)), 99)
        rows = list(commands(task))
        for i, (_, op, f, _, w) in enumerate(rows):
            if (op,f) != (0x15,1) or (w[0], locals_on_map(area).get(w[0])) not in used:
                continue
            prop = w[0]
            if rows[i+1][1:3] in ((0x22, 0), (0x22, 0xc0)):
                continue
            require([r[1:3] for r in rows[i+1:i+5]] ==
                    [(0x22, 0x40), (0x3b, 0), (0x30, 0x80), (0x2d,0)], 'Unknown work prop rest pose')
            binding = rows[i+5]
            attach = binding[1:3] in ((0x26,0x34), (0x26,0x14))
            mount = anchors(area)[_bone(binding[4])] if attach else '-'
            placements.append((area, prop, locals_on_map(area)[prop], mount,
                               int(attach and binding[2] == 0x34),
                               *map(number, rows[i+3][4][1:]+rows[i+4][4][-3:])))


def waiting_party(disc):
    """Extract the party's field doubles, distinct from the encounter loads.

    Task 99 selects the doubles in-line. The same positions are restored
    by the scene compiler at the gate, but the field must also show them
    *before* the transition, and retire them after that story guard clears.
    """
    from iso_scenes import ROAD_MAPS, ROAD_ROSTER
    models = dict(ROAD_ROSTER)
    for area in ROAD_MAPS:
        tasks = unpack_asset(member(disc.resource(area+206), 2))
        rows = list(commands(member(tasks, 99)))
        loaded = {w[0]: w[2] & 255 for _, op, f, _, w in rows
                  if (op, f) == (0x20, 1) and len(w) == 3 and w[1] & 1}
        for i, (pc, op, flags, _, words) in enumerate(rows):
            if (op, flags) != (0x15, 1) or words[0] not in loaded:
                continue
            pose = rows[i+1:i+8]
            if pose[0][1] != 0x22:
                continue  # model only; this actor enters during the scene
            actor, model = words[0] & 65535, loaded[words[0]]
            if actor not in models:
                continue
            require(model == models[actor] and [r[1] for r in pose] ==
                    [0x22, 0x3b, 0x30, 0x2d, 0x2b, 0x23, 0x2f] and pose[5][-1] == [1,1],
                    'Unknown waiting party placement')
            guard, = (v[1] for at, code, _, _, v in rows[:i]
                      if code == 2 and len(v) == 3 and v[0] >> 24 == 1 and
                      0 < v[1] < 8192 and v[2] == 0 and v[0] & 0xffffff < 0x800000
                      and at + 16 + 4*(v[0] & 0xffffff) > pc)
            yield area, actor, model, 0, 86400, placement(pose, ()), 0, 0, [], guard


def home_flight(task):
    """Compile the relative-turn, timed glide/hover and return-to-origin loop.

    Task 1 has both a home loop and separate alert/sleep code. Only take
    gait 12 in the loop: a later speed change belongs to pursuit. The EVD
    distance handler (2c99f8..2c9aa4) compares XYZ for these local-1011
    tests; the radius against Jack in map task 99 is a different condition.
    """
    stop = next(i for i, (_, op, _, _, w) in enumerate(task)
                if op == 0x2d and w[0] == 0x1109b)
    body = [(op, f, w) for _, op, f, _, w in task[:stop]]
    pick, = (i for i, row in enumerate(body) if row == (0x14, 0, [0xf15,1006,22]))
    require(body[pick-1] == (0x14, 0, [0x110,1006,0]) and
            body[pick+1] == (0x0d, 10, [1006]), 'Unknown flight heading draw')
    step, turn = map(number, body[pick+3][2][1:3])
    require(0 < turn <= step < math.pi/11, 'Invalid flight turn increment')
    for i in range(22):
        at = pick+2+3*i
        op, f, w = body[at+1]
        require(body[at] == (0xf0, 8, [i]) and (op,f) == (0x2d,0) and
                len(w) == 4 and w[0] == 0x1109f and not w[3] and number(w[2]) == turn and
                abs(number(w[1])-step*(i%11+1)*(1 if i<11 else -1)) < 1e-6 and
                body[at+2][0] == 2, 'Changed relative heading sequence')
    draws = [i for i, r in enumerate(body) if r == (0x14,0,[0x110,1007,0])]
    require(len(draws) == 3, 'Missing flight timer')
    duration = body[draws[0]+1][2][2]
    for i in draws:
        require(0 < duration <= 3600 and body[i+1:i+5] == [
            (0x14,0,[0xf10,1006,duration]), (0x14,0,[0xf12,1006,0]),
            (0x14,0,[0x115,1007,1006]), (0x14,0,[0xf11,1007,0])],
            'Changed flight timer')
    moves = [w for op, f, w in body if (op,f) == (0x23,16)]
    require(len(moves) == 6 and all(w == moves[0] for w in moves) and
            moves[0][:2] == [6,12] and body[draws[0]+5] == (0x23,16,moves[0]) and
            body[draws[1]+5] == (0x23,0,[4,12]), 'Unknown flight gait')
    rate = number(moves[0][2])
    bounds = [(w[0] >> 24, w[2] >> 16 & 0x3fff) for op, f, w in body
              if op == 2 and len(w) == 3 and w[1] == 0xf3000000 and
              w[2] & 0xc000ffff == 0x40000003]
    limit, arrival = bounds[0][1], bounds[-1][1]
    require(0 < rate <= 16 and 0 < arrival < limit < 4096 and
            bounds == [(0x86,limit),(6,limit),(0x86,arrival),(0x86,arrival)] and
            any(op == 0x2d and w[0] == 0x11093 and w[-1] == 1011 and number(w[2]) == turn
                for op, f, w in body), 'Unknown airborne home test')
    return rate, arrival, limit, step, turn, duration


def entry_actors(rows):
    """LOAD and START candidates reachable from the normal map task entry.

    US interpreter 2cdc90: branch offsets are signed words after operands.
    Follow both outcomes for dynamic conditions but never fall through an
    unconditional jump. Keep skipped data without promoting it to a spawn.
    """
    instructions = {pc: (op, f, words) for pc, op, f, _, words in rows}
    seen, todo = set(), [12]
    loads, starts = set(), set()
    while todo:
        pc = todo.pop()
        if pc in seen:
            continue
        require(pc in instructions, 'Invalid map population branch')
        seen.add(pc)
        op, f, words = instructions[pc]
        if not op:
            continue
        require(op not in (1, 13), 'Unresolved task 99 dispatch')
        after = pc + 4 * (1 if op >= 240 else len(words) + 1)
        if op == 2:
            require(len(words) in (1, 3) and bool(words[0] >> 24) == (len(words) == 3),
                    'Unknown map population condition')
            delta = (words[0] & 0x7fffff) - (words[0] & 0x800000)
            todo.append(after + delta*4)
            if len(words) == 1:
                continue
        if f == 1 and op in (0x20, 0x15):
            (loads if op == 0x20 else starts).add(words[0])
        todo.append(after)
    return loads & starts


def check_formation_models(roster, bindings):
    # A zero roll admits every optional slot. At runtime monster instances
    # are numbered per species in order of admission, starting at 100.
    counts = {}
    for enemy, _, _, variant, *_ in roster:
        instance = counts.get(enemy, 100)
        counts[enemy] = instance + 1
        require((enemy | instance << 16, variant or 1) in bindings,
                f'Missing road fighter {enemy}:{instance} model {variant or 1}')


def road_encounters(disc, index):
    from iso_scenes import ROAD_ENEMIES
    bindings = set(ROAD_ENEMIES)
    @lru_cache(None)
    def airborne_speed(actor, model):
        from native_scene_assets import animation
        part = character_component(disc.resource(character_resource_id(actor)), index, actor, 0, model)
        bank = unpack_asset(member(part, 4))
        require(2*151 in members(bank), 'Missing airborne idle')
        tracks = animation(unpack_asset(member(bank, 2*153)), retain_unsupported=True)
        channel, = (c for t in tracks if t['node']=='MoveBox' for c in t['channels']
                    if c['property']=='position')
        begin, end = channel['keys'][0], channel['keys'][-1]
        speed = (end['value'][2]-begin['value'][2])/(end['time']-begin['time'])
        require(0 < speed < 100, 'Invalid airborne stride')
        return speed

    @lru_cache(None)
    def actor_tasks(actor, slot):
        part = character_component(disc.resource(character_resource_id(actor)), index, actor, 7, slot)
        return member(part, 2)

    @lru_cache(None)
    def reachable(area):
        bank = unpack_asset(member(disc.resource(area + 206), 2))
        return entry_actors(commands(member(bank, 99)))

    records, airborne, dormant = [], [], []
    for area, actor, model, slot, flag, params, start, arena in spawns(disc):
        if actor not in reachable(area):
            dormant.append((area, actor))
        routines = actor_tasks(actor & 65535, slot)
        task = list(commands(member(routines, 1)))
        if params.get(1000):
            task = case(task, params[1000])
        pose = placement(start, task)
        # EVD gait 12 is the group-5 (base 151/153) flight family. A
        # patrol specifies the same end point for walk/run/fly alternatives;
        # take only the authored flight leg. Without a waypoint, resolve
        # the home patrol instead of treating the actor as stationary.
        paths = [w for _, op, f, _, w in task if (op,f)==(0x28,16) and len(w)==3 and w[2]>>24==12]
        initial = next((w for _, op, _, _, w in task if op==0x23), None)
        if paths or initial==[5,12]:
            endpoint = pose[:3]
            limit = step = turn = duration = 0
            if paths:
                flight, = paths
                x,y,z,reserved,rate,arrival,_ = struct.unpack('<hhhHHBB',struct.pack('<3I',*flight))
                require(not reserved and rate > 0, 'Invalid flight waypoint')
                endpoint = x,y,z
                rate /= 1000
            else:
                rate, arrival, limit, step, turn, duration = home_flight(task)
            speed = airborne_speed(actor & 65535, model)
            airborne.append((area, actor, speed, rate, arrival, *endpoint, limit, step, turn, duration))
        # 2c9830..2c9ac0 tests Jack against the spawn vector in local 1011.
        # Rejecting a near spawn is separate from the random population roll.
        radius = 0
        for i, (_, op, _, _, w) in enumerate(start):
            if op == 2 and w[0] >> 24 == 0x86:
                expected = [[0xf50, 1011 | (axis << 24), int(coord) & 0xffffffff]
                            for axis, coord in enumerate(pose[:3])]
                require(w[:2] == [0x86000002, 0xf30026ac] and w[2] & 0xc000ffff == 0x40000003
                        and [c[4] for c in start[i-3:i]] == expected and start[i+1][1] == 2,
                        'Unknown player exclusion test')
                radius = (w[2] >> 16) & 0x3fff
        music, identity, roster = 0, 0, []
        if params.get(1001):
            music, identity, roster = formation(list(commands(member(routines, 10))), params[1001])
            check_formation_models(roster, bindings)
        records.append(((area, actor, model, *pose, flag, *schedule(task),
                         music, identity, len(roster), radius, arena), roster))
    out = [f'RADIATA_ROAD_ENCOUNTERS_V1 {len(records)}']
    for header, roster in records:
        out.extend(' '.join(map(str, row)) for row in (header, *roster))
    out.append(f'RADIATA_ROAD_FLIGHTS_V2 {len(airborne)}')
    out.extend(' '.join(map(str, row)) for row in airborne)
    out.append(f'RADIATA_ROAD_DORMANT_V1 {len(dormant)}')
    out.extend(f'{area} {actor}' for area, actor in dormant)
    appointments = list(_jobs_with_bank(disc, index, include_slot=True))
    jobs = [(*r, 0) for r, *_ in appointments]
    from iso_earth_story import leisure
    for job,script,bank,_ in leisure(disc,index):
        jobs.append((*job,272))
        appointments.append((job,script,None,bank))
    job,script,bank,_ = elder_assignment(disc,index)
    jobs.append((*job,272))
    appointments.append((job,script,None,bank))
    jobs.extend(waiting_party(disc))
    out.append(f'RADIATA_ROAD_RESIDENTS_V2 {len(jobs)}')
    for area, actor, model, start, stop, pose, code, clip, route, guard in jobs:
        out.append(' '.join(map(str, (area, actor, model, start, stop, *pose,
                                     code, clip, len(route), guard))))
        out.extend(' '.join(map(str, point)) for point in route)
    leads = list(activity_leads(disc, index))
    out.append(f'RADIATA_ROAD_LEADS_V1 {len(leads)}')
    for job, _, _, code, clip, pose, hold in leads:
        out.append(' '.join(map(str, (job, code, clip, *pose, int(hold)))))
    cycles = list(activity_cycles(disc, index))
    out.append(f'RADIATA_ROAD_CYCLES_V1 {len(cycles)}')
    for i, actor, model, *cycle in cycles:
        out.append(' '.join(map(str, (i, *cycle))))
    timed, parents, placements = [], [], []
    bindings = list(tools(disc, index, appointments, timed, parents, placements))
    out.append(f'RADIATA_ROAD_TOOLS_V1 {len(bindings)}')
    out.extend(' '.join(map(str, row)) for row in bindings)
    out.append(f'RADIATA_ROAD_PROPS_V1 {len(timed)}')
    for header, cues in timed:
        out.extend(' '.join(map(str, row)) for row in (header, *cues))
    out.append(f'RADIATA_ROAD_PARENTS_V1 {len(parents)}')
    out.extend(' '.join(map(str, row)) for row in parents)
    out.append(f'RADIATA_ROAD_PLACEMENTS_V1 {len(placements)}')
    out.extend(' '.join(map(str, row)) for row in placements)
    selectors = disc.resource(184)
    owners = sorted({actor for _,actor,*_,guard in jobs if not guard})
    exclusions = [row for actor in owners for row in _exclusions(member(selectors,actor),actor)]
    out.append(f'RADIATA_ROAD_EXCLUSIONS_V1 {len(exclusions)}')
    out.extend(' '.join(map(str, row)) for row in exclusions)
    return ('\n'.join(out)+'\n').encode('ascii')


def populations(raw, needed):
    """RCP groups span maps. Keep the *entire* pool, including off-route
    entries; pruning those entries changes the likelihood of a local spawn.
    Field overlay 3813d0 initializes target counts, 381300 shuffles eligible
    groups and 381a90 selects the next unoccupied flag from a random start.
    """
    require(len(raw) >= 12 and raw[:8] == b'RCP\0\x01\x01\x01\0', 'Unknown population data')
    count, = struct.unpack_from('<I', raw, 8)
    at, covered, seen = 12, set(), set()
    for _ in range(count):
        require(at + 8 <= len(raw), 'Truncated population record')
        key, shuffle, refill, total, active = struct.unpack_from('<HBBHH', raw, at)
        at += 8
        end = at + 2*((total+1) & ~1)
        require(total > 0 and end <= len(raw), 'Truncated population flags')
        flags = struct.unpack_from(f'<{total}H', raw, at)
        at = end
        local = needed.intersection(flags)
        if not local:
            continue
        require(0 < active <= total and shuffle in (0,1) and refill in (0,1,2,129,130)
                and key not in seen and len(set(flags)) == total and min(flags) > 0 and
                max(flags) < 8192 and not local.intersection(covered),
                'Ambiguous road population')
        seen.add(key)
        covered.update(local)
        yield key, shuffle, refill, total, active, *flags
    require(covered == needed, 'Missing road population flags')


def road_populations(disc):
    needed = {s[4] for s in spawns(disc) if s[4]}
    rows = [' '.join(map(str, row)) for row in populations(disc.resource(182), needed)]
    return ('\n'.join([f'RADIATA_ROAD_POPULATIONS_V1 {len(rows)}', *rows])+'\n').encode('ascii')
