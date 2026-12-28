"""Compile bounded, same-side reinforcement actions from BCB, FAS and EVD.

The motion sidecar owns *attempts*, not damage. Each one rechecks the
active team and can fail independently. The helper task belongs to the
summoned actor, not to the caller or to the adjacent effect actor.
"""
import struct
from field_event_reader import commands
from native_combat_behavior import behavior
from native_combat_motion_events import motion_combat_commands
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


def attempts(rows, duration):
    """Recognize the complete gated sequence, including failed-slot cleanup."""
    frames = []
    binding = None
    for i, row in enumerate(rows):
        if row['opcode'] != 0xd2 or row['header'] >> 16 & 255:
            continue
        block = rows[i-1:i+15]
        expected = [(2,0),(0xd2,0),(2,0),(0x20,65),(0x14,0),(2,0),(0x22,1),
                    (0xd2,9),(0xd2,13),(2,0),(0x21,1),(2,0),(0x30,97),
                    (0xd0,1),(4,18),(15,0)]
        age = row['frame_marker']
        require(row['phase']=='frame' and 0 <= age < duration and
                all(r['frame_marker']==age for r in block) and
                [(r['opcode'],r['header']>>16&255) for r in block]==expected,
                'Unsupported reinforcement command sequence')
        w = [r['operands'] for r in block]
        # 2ca070/2c9fd0: test flag 8001 (live battle), then compare the
        # same-team query with the authored ceiling. A null spawn handle
        # or failed marker search must never become a body at the origin.
        require(w[:2]==[[0x1000030,8001,0],[0x03ee0001]] and
                len(w[2])==3 and w[2][:2]==[0x200002a,0x400003ee] and
                1<w[2][2]<=10 and len(w[3])==5 and w[3][1:3]==[7,0x10001] and
                w[3][3]>>16==1 and w[3][4]>>8==0x10c and
                w[4:14]==[[0x110,1006,17],[0x200001c,1006,0],[9959],
                         [9959,0x03ef0001],[9959,0x03ef0000],[0x82000005,1007,0],
                         [9959,1],[11],[9959,0x10000,1007],[9959,0xffffffff,0xffffffff]] and
                len(w[14])==2 and w[14][0]>>16==4 and w[14][1]==9959 and not w[15],
                'Changed reinforcement count, branch or placement policy')
        desc = (w[3][0], w[2][2], w[3][3]&65535, w[3][4]&255, w[14][0]&65535)
        require(binding is None or binding==desc, 'Ambiguous helper dispatch')
        binding = desc
        frames.append(age)
    require(0<len(frames)<=16 and frames==sorted(set(frames)) and
            sum(r['opcode']==0xd2 for r in rows)==3*len(frames) and
            not any(r['opcode']==0xa0 for r in rows), 'Unresolved call or attack')
    return binding, frames


def selection(data):
    """Reduce the category-3 leaves of the two reachable BCB profiles.

    This is not a generic interpreter. Follow the jump to the availability
    check and require the exact selector and state target for every range.
    """
    rows = behavior(data)['instructions']
    def check(i, op, flags, operands):
        require(i<len(rows) and (rows[i]['opcode'],rows[i]['flags'],rows[i]['operands'])==
                (op,flags,operands), 'Changed reinforcement decision path')
    def compare(i, prefix):
        require(i<len(rows) and len(rows[i]['operands'])==3,'Missing decision bound')
        value = rows[i]['operands'][2]
        check(i,0x1007,1,[*prefix,value])
        return value
    def roll(draw, start, leaf, group):
        check(draw,6,0,[0,100])
        lower = compare(start,[0x04ff0006,0xff0005])
        check(start+1,0x1007,1,[0x03ff0106,0xff0005,100])
        check(start+2,0x1005,0,[0xff0006,0xff0106])
        check(start+3,0x1009,0,[rows[leaf]['offset'],0xff0006])
        check(leaf,0x2016,5,[7,0xfffffffe])
        check(leaf+1,0x1007,1,[0xff0006,0xff0005,1])
        check(leaf+2,0x1009,4,[rows[leaf+6]['offset'],0xff0006])
        check(leaf+3,0x1000,1,[0xff0001,103])
        check(leaf+4,0x1000,1,[0xff0101,0])
        check(leaf+5,4,0,[0x30000|group])
        require(0<lower<100,'Invalid reinforcement roll')
        return lower
    # The single-state profile enters the same range/cluster policy
    # directly. It has no HP switch or low-health exception.
    single = bool(rows) and rows[0]['opcode']==4
    require(len(rows)>(263 if single else 436),'Truncated reinforcement behavior')
    if single:
        check(0,4,0,[0])
        hp = 0
    else:
        check(5,0x2016,5,[0,0xfffffffe])
        check(7,0x1002,1,[0xff0006,1])
        hp = compare(8,[0x04ff0106,0xff0006])
        check(13,0x1007,1,[0x03ff0206,0xff0006,hp])
        check(17,4,0,[0])
        check(19,4,0,[1])
    # 3d65b8..6790 sets condition 2 when a cluster reaches the authored
    # minimum count. 3d6a60 latches it, 3dc20c exposes it in result 1.
    watch = 12 if single else 31
    alert = rows[watch]['operands']
    require(len(alert)==4 and alert[:2]==[2,0] and 0<alert[3]<=5,'Invalid cluster watch')
    check(watch,0x2026,0x75,alert)
    radius, = struct.unpack('<f',struct.pack('<I',alert[2]))
    if single:
        rows = [None]*112 + rows
    check(201,0x2027,1,[2])
    check(202,0x1007,1,[0xff0006,0xff0105,0])
    check(203,0x1009,4,[rows[298]['offset'],0xff0006])
    near, far = (compare(i,[0x03ff0106,0xff0005]) for i in (206,210))
    for i in (204,298):
        check(i,0x201b,0,[0xff0004])
        check(i+1,0x1007,1,[0x04ff0006,0xff0005,0])
        check(i+2,0x1007,1,[0x03ff0106,0xff0005,near])
        check(i+5,0x1007,1,[0x04ff0006,0xff0005,near])
        check(i+6,0x1007,1,[0x03ff0106,0xff0005,far])
    require(0<near<far<65536 and 0<radius<65536,'Invalid call thresholds')
    thresholds=(alert[3],radius,hp,near,far,roll(214,227,249,0),roll(256,269,291,0),
                roll(308,317,335,0),roll(342,351,369,0))
    if single:
        return (*thresholds,100)
    # Property 6 is zero for a primary melee plus category-3 utility.
    check(382,0x2016,5,[6,0xfffffffe])
    check(383,0x1007,1,[0xff0006,0xff0005,0])
    check(385,0x201b,0,[0xff0004])
    check(386,0x1007,1,[0x03ff0006,0xff0005,near])
    require(0<hp<100 and 0<near<far<65536 and 0<radius<65536,'Invalid call thresholds')
    return (*thresholds,roll(388,401,430,1))


def markers(src):
    # Dispatcher 34fe90[d2]: 2dbab0 -> 3b6c60(-2) includes the caller.
    # 2dc0c4 selects the complete marker interval; disabled RLF entries
    # fail the subsequent 2735b0 probe. The active map supplies the poses.
    start, base = struct.unpack_from('<II',src.elf,52+32+4)
    def word(address):
        return struct.unpack_from('<I',src.elf,start+address-base)[0]
    require(all(word(addr)==value for addr,value in (
        (0x350bb0,0x2db810),(0x2dbab0,0x2405fffe),(0x2dbdf8,0x0c0eda94),
        (0x2dbe00,0x0c0edac0),(0x2dc0ac,0x24020001),(0x2dc1e0,0x0c048e7c),(0x2dc428,0x0c09cd6c),
        (0x2dc44c,0x0c0efad4),(0x2bb87c,0x2483ffe2),(0x2bb8ac,0x2463fe78),
        (0x2bb8bc,0x2463fe79))), 'Changed helper query or motion mapper')
    first, past = word(0x2dc0c4), word(0x2dc0e0)
    require(first>>16==0x2403 and past>>16==0x2862 and
            0<(past&65535)-(first&65535)<=32,'Unsupported reinforcement markers')
    return first&65535,past&65535


def entrance(src, helper, taskbank, rig, task):
    evd = member(unpack_asset(member(src.component(helper,7,taskbank),2)),task)
    enter = [(op,f,w) for _,op,f,_,w in commands(evd)]
    require(len(enter)==6 and enter[0][:2]==(0x32,0) and len(enter[0][2])==4 and
            enter[0][2][:1]==[0x60] and enter[0][2][2:]==[0,0x3f800000] and
            0<enter[0][2][1]<65536 and enter[1:]==[(0x2b,64,[0]),(0x23,0,[7,31]),
            (3,0,[0x100006,0]),(0xd0,2,[9961,0x1010102,0xff0101]),(0,0,[])],
            'Unsupported reinforcement entrance')
    # 2d3c18 state selector 31 -> family 3 state 1, NOT clip 31.
    start, base = struct.unpack_from('<II',src.elf,52+32+4)
    state = enter[2][2][1]
    idle,variant = struct.unpack_from('<BB',src.elf,start+0x34fe78+2*(state-30)-base)
    require((idle,variant)==(1,0) and 2*idle in members(src.component(helper,3,rig)),'Missing helper idle state')
    return idle,enter[0][2][1]


def calls(src):
    from iso_mission_visual import ROAD_BATTLE, road_fighters
    from iso_scenes import ROAD_SLOTS
    first,past = markers(src)
    # Patrol calls are scoped to the RoadBattle scene. Challenge guards'
    # 27/28 commands use D2/0,9,13, not the D2/4 reinforcement scheduler.
    enemies = sorted({(a&65535,m,k) for a,m,k in road_fighters(src,ROAD_BATTLE) if 1000<=a&65535<2000})
    lines = []
    for actor,model,slot in enemies:
        bank = src.component(actor,3,slot)
        for i in members(bank):
            if not i%2:
                continue
            rows = motion_combat_commands(unpack_asset(member(bank,i)))['commands']
            if not any(r['opcode']==0xd2 for r in rows):
                continue
            clip = i//2
            fas = unpack_asset(member(bank,i-1))
            at, = struct.unpack_from('<I',fas,12)
            duration, = struct.unpack_from('<f',fas,at+28)
            require(fas[:4]==b'FAS\0' and fas[at:at+4]==b'HFAS' and duration.is_integer()
                    and 0<duration<65536,'Invalid helper action duration')
            (helper,cap,taskbank,rig,task),frames = attempts(rows,duration)
            require(helper==actor and model==1 and rig==slot and cap<=ROAD_SLOTS[helper],
                    'Unbound reinforcement formation')
            actions = techniques(unpack_asset(member(unpack_asset(src.read(183)),actor)))['sections']
            require(len(actions)==1 and actions[0]['selectors']==[0,0,0] and
                    [(a['action'],a['metadata'][2]) for a in actions[0]['actions']]==[(25,0),(clip,5)],
                    'Changed category-three caller profile')
            idle,fade = entrance(src,helper,taskbank,rig,task)
            policy = selection(src.component(actor,8,1))
            lines.append(' '.join(map(str,(actor,clip,int(duration),helper,cap,idle,fade,
                                           *policy,first,past,len(frames),*frames))))
    require(lines,'Missing road reinforcement action')
    return ('\n'.join([f'RADIATA_ROAD_CALLS_V1 {len(lines)}',*lines])+'\n').encode('ascii')
