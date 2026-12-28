"""Summoned effects: keep authored actor animation, placement and sound clocks separate."""
from native_actor_assets import bind_clip
from native_combat_motion_events import motion_combat_commands
from native_scene_assets import bind_world_particles, compile_scene, require
from radiata_archive import member, unpack_asset, members, motion_bank
import math
import struct

CATALOG = 'Config/roadbattle-casts.txt'
DUEL_CATALOG = 'Config/duel-casts.txt'
SUPPORT = 'Config/party-homing.txt'
# Port bindings. Slots 2/3 are the flight and burst in the shared projectile
# script; 4136 has no renderable model, only its independently positioned FX.
FLIGHT = (4018, 4020, 4023, 4025, 4028, 4052, 4244, 4245, 4266)
# These shots carry their individual transform in the flight schedule,
# shared by the hit volume and the tracked visual, not in the cast asset.
VOLLEYS = {(1159,26,4244)}
CLIPS = {a: (2, 0 if a == 4028 else 3) for a in FLIGHT}
CLIPS.update({4078: (1, 2), 4097: (1, 0), 4045: (1, 0), 4046: (3, 0), 4070: (1, 0)})
CLIPS.update({4026:(1,2), 4074:(1,2), 4084:(1,0), 4246:(1,0)})
CLIPS.update({4034:(1,3),4043:(1,0),4050:(1,0)})
CLIPS.update({4077:(1,0)})
CLIPS.update({4068:(1,0),4072:(1,2),4099:(1,2)})
# Condition controllers spawn their effect directly, not via a weapon
# motion. Paralyze's onset follows the affected actor's LOOK socket.
AILMENT_CLIPS = {4003: (1, 0)}
CLIPS.update(AILMENT_CLIPS)
UTILITY_SPRITES=(4068,4072)
CAST_PARTICLES = (4026,4043,4074,4084)
# 4046/1 is already produced by the duel recipe. The visible launch is
# separate from the 4046/3 secondary visual on Baade's invisible projectile.
SUPPORT_CLIPS = {62<<16|4043:(5,0)}
# These fighters share the projectile's clips, not its launch anchor. Read
# each owner's transform from its own motion, keeping the generic row intact.
OWNER_CLIPS = {1046<<16|4046:(1,0),
               1054<<16|4084:CLIPS[4084],
               **{owner<<16|4020:CLIPS[4020] for owner in (210,211,1156)},
               **SUPPORT_CLIPS}
DUEL_CLIPS = {4020:CLIPS[4020], 4021:(2,3), 4046:(1,0), 4071:(1,0), 4266:CLIPS[4266]}
DUEL_CLIPS.update({4028:CLIPS[4028],4050:CLIPS[4050],4084:(2,0)})
OFFSETS = {
    4003: (0x400, 0x1380),
    4018: (0x4000, 0x4700, 0x5080),
    4020: (0x1580, 0x2300),
    4023: (0x7980, 0x300, 0x4d80),
    4025: (0x6f00, 0x300, 0x4d80),
    4026: (0x400, 0x6300, 0x8980),
    4028: (0x1a00,0x3f80),
    4034: (0x1300,0x4980,0x7380,0xc900),
    4043: (0x1480, 0x3a00),
    4045: (0xa80,),
    4046: (0x5600, 0xae80, 0xc580, 0x300),
    4050: (0x300,0x2d80),
    4052: (0xc80, 0x2680,0x3380),
    4068: (0x300,0x3080),
    4072: (0x300,0x2380),
    4070: (0x1a00,),
    4074: (0x300,0x1e80),
    4077: (0x300,),
    4078: (0x300,),
    4084: (0x2e00, 0x9180),
    4097: (0x1b80, 0x8700, 0xe100),
    4099: (0x300,),
    4244: (0x300, 0x4300),
    4245: (0xb00, 0x6f80, 0x5400),
    4246: (0x600,),
    4266: (0x480,0x2a80),
}
MATERIALS = {
    f'actor-{a:05d}-model-01/member-0001/decoded-0000/embedded-fis-{off:08x}':
    f'Textures/Mission/actor-{a:05d}-model-01/material-{off:08x}.png'
    for a, offsets in OFFSETS.items() for off in offsets
}
DUEL_OFFSETS = {4020:OFFSETS[4020], 4021:(0x480,0x1e80,0x2b80), 4046:OFFSETS[4046], 4071:(0x1000,),4266:OFFSETS[4266]}
DUEL_OFFSETS.update({a:OFFSETS[a] for a in (4028,4050,4084)})
DUEL_MATERIALS = {
    f'actor-{a:05d}-model-01/member-0001/decoded-0000/embedded-fis-{off:08x}':
    f'Textures/Mission/actor-{a:05d}-model-01/material-{off:08x}.png'
    for a, offsets in DUEL_OFFSETS.items() for off in offsets
}


def path(actor, clip):
    return f'Combat/Effects/Casts/{actor:04d}-{clip:02d}.rscene' if clip else ''


def recipes():
    return {CATALOG, SUPPORT, *(path(a, n) for a, clips in CLIPS.items() for n in clips if n),
            *(path(k&65535,n) for k,clips in SUPPORT_CLIPS.items() for n in clips if n)}


def duel_recipes():
    return {DUEL_CATALOG, *(path(a,n) for a,clips in DUEL_CLIPS.items() for n in clips if n)} - recipes()


def _motions(src,actor):
    bank = src.component(actor, 5, 1)
    return motion_bank(bank) if actor==4043 else bank


def _effect_commands(src,actor):
    from field_event_reader import commands
    return {at:(op,args) for at,op,_,_,args in commands(member(member(src.component(actor,7,1),2),1))}


def cues(src, actor, selection=CLIPS):
    if actor==4034:
        from iso_recruit_flights import auxiliary_task
        op,flags,args=auxiliary_task(src,actor)[220]
        require((op,flags)==(0x75,0x40) and args[0]==0,'Unrecognized equipment launch sound')
        yield 0,args[1],args[2],0
    if actor==4050:
        # 4028's projectile event plays burst audio on the new owner.
        op,args = _effect_commands(src,4028)[0x178]
        require(op==0x75 and args[0]==0 and args[3]==9962, 'Unbound impact sound')
        yield 0,args[1],args[2],0
    bank = _motions(src,actor)
    key = 2*selection[actor][0]+1
    if key not in members(bank):
        return
    for command in motion_combat_commands(unpack_asset(member(bank, key)))['commands']:
        if command['opcode'] == 0x75:
            flags, cue, packed = command['operands']
            require(flags == 0x600000 and packed & 65535 <= 255, 'Unrecognized cast sound')
            tick = command['frame_marker']
            yield 0 if tick==-999 else tick, cue, packed & 65535, packed >> 16


def utility_layers(src):
    """Follow one-shot category-3 layers, independently of damage and summons."""
    from iso_recruit_flights import _commands,_duration,_floats
    from iso_recruits import move_set
    from native_combat_techniques import techniques
    table=unpack_asset(src.read(183))
    for actor,clip in ((6,27),(137,26),(288,26)):
        sections=techniques(unpack_asset(member(table,actor)))['sections']
        page,=(p for p in sections if p['selectors'] in ([0,0,0],[0,1,0]))
        require(move_set(page)[clip]==3,'Unexpected utility category')
        bank=src.component(actor,3,1)
        rows=_commands(bank,clip)
        begin,=(i for i,r in enumerate(rows) if r['opcode']==0x20 and r['operands'][1]==17)
        spawn=rows[begin]
        effect=spawn['operands'][0]
        age=spawn['frame_marker']
        end=next(i for i in range(begin+1,len(rows)) if rows[i]['opcode']==15)
        init={r['opcode']:r['operands'] for r in rows[begin+1:end]}
        first,second=CLIPS[effect]
        require(init[0x23]==[9962,7,0x3000000+first,0x3f800000,0] and
                init[0x35]==[9962,0x12,0,0] and init[0x30][:2]==[9962,0] and
                init[0x2a]==[9962,0x12100001,*init[0x30][2:],0,0,0] and
                init[0x32][:4]==[9962,0xa0000800,0,0x746f6f52] and
                init[0x2d][:2]==[9962,0xffff31c9],'Unsupported utility attachment')
        detach=next((r['frame_marker'] for r in rows[end:] if r['opcode']==0x2a and
                     r['operands']==[9962,0]),_duration(bank,clip))
        if second:
            release,=(r['frame_marker'] for r in rows[end:] if r['opcode']==0x23 and
                      r['operands']==[9953,3,0x3000000+second])
            require(age<release<=detach,'Invalid utility release')
        else:
            release=min(detach,age+_duration(src.component(effect,5,1),first))
        yield (actor<<16|effect), (*_floats(init[0x30][2:]),*_floats(init[0x32][-3:]),
                *_floats(init[0x2d][2:5]),release-age,actor,clip,age), (detach-release if second else 0)


# 370c70 dispatch: channel -> FAS slot, LCTP parameter and component range.
# 2236e8, 223cc8, 223dd8, 223e8c, 223f3c, 224598, 224cdc, 224da8,
# 2251d0, 225290, 225350, 2254e8 and 22589c. Keep RGBA lanes independent.
BIRTH_FIELDS={
    0x60:(0x1f,'box_half_extents',None,0,3),
    0x70:(0x27,'velocity','mean',0,3),0x72:(0x28,'velocity','spread',0,3),
    0x74:(0x29,'velocity','mean',0,1),0x76:(0x2a,'velocity','spread',0,1),
    0x88:(0x33,'acceleration','mean',0,3),
    0x9c:(0x3d,'color','mean',3,1),0x9e:(0x3e,'color','spread',0,3),
    0xaa:(0x44,'scale','mean',0,1),0xac:(0x45,'scale','spread',0,1),
    0xae:(0x46,'scale_velocity','mean',0,1),
    0xb2:(0x48,'color_velocity','mean',0,3),0xbc:(0x4d,'color_acceleration',None,3,1),
}


def cast_birth_controls(obj):
    """Fold constant controller lanes into this clip, sampling animated ones at birth."""
    for gap in obj['unresolved'].get('actor_animation',[]):
        owners=[e for e in obj['emitters'] if e['node'].split('@')[0]==gap.get('node')]
        if not owners or 'channel' not in gap:continue
        e,=owners
        c=gap['channel']
        kind=c['source_type']
        require(kind in BIRTH_FIELDS,'Unbound cast particle controller')
        slot,field,part,offset,width=BIRTH_FIELDS[kind]
        raw=bytes.fromhex(c['source_payload'])
        fmt='<12f' if width==3 else '<4f'
        require(c['source_flags']==slot<<24 and not c['source_binding_flags'] and
                2<=c['source_key_count']<=4096 and len(raw)==c['source_key_count']*struct.calcsize(fmt),
                'Invalid cast birth curve')
        values=list(struct.iter_unpack(fmt,raw))
        require(all(all(map(math.isfinite,v)) and (width==1 or v[7]==v[11]==1) for v in values),
                'Malformed cast birth values')
        if kind in (0x70,0x72):require(e['velocity']['mode'] in (1,2,7),'Unsupported velocity control')
        if kind in (0x74,0x76):require(e['velocity']['mode'] in (4,7),'Unsupported radial control')
        # For mode 7, vector FAS 70/72 only writes vertical speed (223cb0).
        axes=(1,) if kind in (0x70,0x72) and e['velocity']['mode']==7 else range(width)
        for axis in axes:
            keys=[v if width==1 else (v[3],v[axis],v[axis+4],v[axis+8]) for v in values]
            require(keys[0][0]==0 and keys[-1][0]==obj['motion_duration'] and
                    all(a[0]<b[0] for a,b in zip(keys,keys[1:])),'Invalid cast birth clock')
            # Ignore only the first incoming and final outgoing tangent;
            # those belong to adjacent clips outside this interval.
            if all(a[1]==b[1] and a[3]==b[2]==0 for a,b in zip(keys,keys[1:])):
                target=e[field] if not part else e[field][part]
                if isinstance(target,list):target[offset+axis]=keys[0][1]
                else:e[field][part]=keys[0][1]
                continue
            if kind==0x70 and e['velocity']['mode']==2:lane=axis
            elif kind in (0x70,0x72) and e['velocity']['mode']==1:lane=(9 if kind==0x70 else 12)+axis
            elif kind==0x60 and e['source_modes']['shape'] in (7,8):lane=3+axis
            elif kind==0x70 and e['velocity']['mode']==7:lane=6
            elif kind==0x74 and e['velocity']['mode']==7:lane=7
            elif kind==0xaa:lane=8
            else:raise ValueError('Unbound animated birth field')
            track,=(t for t in obj['tracks'] if t['node']==e['node'])
            track['channels'].append(dict(property='control',axis=lane,interpolation='hermite',
                before='clamp',after='clamp',keys=[dict(time=t,value=[v],incoming=[i],outgoing=[o]) for t,v,i,o in keys]))


def support_flight(src):
    """Resolve D2 recipient selection, D0 payload and independent child task."""
    from iso_recruit_flights import _commands,_floats,_shape,_duration,event_commands
    from native_combat_techniques import techniques
    from iso_recruits import move_set
    actor,clip=62,27
    pages=techniques(unpack_asset(member(unpack_asset(src.read(183)),actor)))['sections']
    page,=(p for p in pages if p['selectors'] in ([0,0,0],[0,1,0]))
    action,=(a for a in page['actions'] if a['action']==clip)
    require(move_set(page)[clip]==3 and len(action['parameters'])==1 and
            action['parameters'][0]['effect_pairs'][0][0]==26,'Unbound support payload')
    rows=_commands(src.component(actor,3,1),clip)
    spawn,=(r for r in rows if r['opcode']==0x20)
    child,kind=spawn['operands'][:2]
    age=spawn['frame_marker']
    commands=[(r['opcode'],r['header']>>16&255,r['operands']) for r in rows if r['frame_marker']==age]
    # Read game variable zero (2c73cc -> 123ab0), take the remainder
    # (372b10[5] -> 2cc550), then fetch the indexed ally (2dbfe0).
    require(kind==19 and [(op,flags,w) for op,flags,w in commands if op==0xd2]==
            [(0xd2,0,[0x3e90001]),(0xd2,6,[0x3e903ea])] and
            [w for op,_,w in commands if op==0x14][:2]==[[0x110,1002,0],[0x115,1002,1001]],
            'Unrecognized support recipient')
    block={op:w for op,_,w in commands}
    require(block[0xd0]==[9962,9954,0x2ffffff,0xff0002ff] and
            block[0x2f]==[9962,0xc00000,0] and block[0x30][:2]==[9962,0] and
            block[4][0]>>16==4 and block[4][1]==9962,'Unrecognized support launch')
    def label(words):
        name=struct.pack('<4I',*words).split(b'\0')[0].decode('ascii')
        require(name and name.replace('_','').isalnum(),'Invalid support mount')
        return name
    port=label(block[0x30][2:])
    code=member(member(src.component(child,7,1),2),block[4][0]&65535)
    task={pc:(op,flags,w) for pc,op,flags,_,w in event_commands(code)}
    flight=task[0x30][2]
    head=task[0x5c][2]
    follow=task[0x8c][2]
    require(task[0x20]==(0x23,32,[7,0x3000000+CLIPS[child][0],0xffffffff]) and
            task[0x30][:2]==(0x2a,80) and flight[:3]==[5,0,0] and flight[4:6]==flight[7:9]==[0,0] and
            task[0x5c][:2]==(0x2d,2) and head[0]==0x121c9 and head[2:]==[0,0,9953] and
            task[0x74][:2]==(3,0) and task[0x74][2][0]==1 and
            task[0x80]==(0x2f,0,[0xc00000,0xc00000]) and task[0x8c][:2]==(0x2d,6) and
            follow[:4]==[0xffff11d1,0,0,0] and not follow[5] and follow[-1]==9953 and
            task[0xf0]==(2,0,[0x93ffffef,0x40000000,1]) and
            task[0x100]==(0x23,0,[7,0x3000000+CLIPS[child][1]]) and task[0x11c]==(0x29,4,[]),
            'Unbound support flight')
    received=task[0x150][2][0]
    burst=SUPPORT_CLIPS[actor<<16|received][0]
    require(task[0x150][:2]==(0x20,65) and task[0x19c]==(0x30,33,[9962,0,9953]) and
            task[0x21c]==(0x23,49,[9962,7,0x3000000+burst,0x3f800000,0]) and
            task[0x298]==(0xd1,9,[9961,9953]) and task[0x2ec]==(0xd1,8,[9953]),
            'Unbound support arrival')
    _,sphere=_shape(src,child)
    require(sphere['kind']==1 and max(map(abs,sphere['center']))<1e-4,'Unsupported support contact')
    speed,accel,limit,elevation,time,turn=_floats([*flight[3::3],head[1],task[0x74][2][1],follow[4]])
    require(time.is_integer() and 0<time<=120 and 0<speed<=limit and 0<accel and
            0<elevation<1.58 and 0<turn<1.58,'Invalid homing motion')
    return (actor,clip,age,child,received,port,label(follow[6:10]),speed,accel,limit,elevation,int(time),
            turn,sphere['radius'],_duration(_motions(src,child),CLIPS[child][1]),_duration(_motions(src,received),burst))


def particle_motion(model,base,motion,clip):
    """4099's two useful FAS tracks precede three undefined mesh controllers.

    Reject a changed layout. Do not repair NaN scales with invented values
    or relax the general animation reader. Keep the disc emitter tracks and
    their original linked HFAS duration, omitting only the malformed suffix.
    """
    invalid=struct.pack('<I',0xffc00000)*3
    nodes=base['nodes'][6:]
    require([n['source_name'] for n in nodes]==['light_slash02','light_slash01','light_ring01'] and
            all(model[n['source_node_offset']+68:n['source_node_offset']+80]==scale
                for n,scale in zip(nodes,(invalid,invalid,struct.pack('<I',0x7fc00000)*3)))
            and all(not n['mesh'] for n in base['nodes'][:6]),'Unexpected nonfinite cast mesh')
    if clip==2:
        header,=struct.unpack_from('<I',motion,12)
        count,channels=struct.unpack_from('<II',motion,header+16)
        first,second,*broken=struct.unpack_from('<5I',motion,header+48)
        require((count,channels,first,second)==(5,11,16,96) and motion[header:header+4]==b'HFAS',
                'Unknown support controller')
        for n,at,keys in zip(nodes,broken,(5,5,3)):
            require(motion[at:at+16].rstrip(b'\0')==n['source_name'].encode() and
                    struct.unpack_from('<HHI',motion,at+36)==(9,keys,16+48*keys) and
                    all(motion[p:p+12]==invalid for p in range(at+48,at+48+48*keys,48)),
                    'Support scale is no longer undefined')
        end=broken[0]
        motion=bytearray(motion[:end]+motion[header:])
        struct.pack_into('<III',motion,4,end-16,0,end)
        struct.pack_into('<I',motion,end+8,end)
        struct.pack_into('<II',motion,end+16,2,2)
    obj=bind_clip(base,motion,allow_incomplete=True,source_model=model)
    obj['nodes']=obj['nodes'][:6]
    obj['meshes']=[]
    return obj


def placements(src, duel=False):
    from iso_mission_visual import road_fighters, DUEL, ROAD_BATTLE
    from iso_road_fighters import extra_strikes
    selection = DUEL_CLIPS if duel else CLIPS
    def floats(values):
        return struct.unpack('<3f', struct.pack('<3I', *values))
    seen = {}
    extra = {}
    # Jack's two-handed page is equipped at runtime, independently of
    # the resident roster. Contact and release clocks live in weapon-styles.
    bank=src.component(1,3,2)
    commands=motion_combat_commands(unpack_asset(member(bank,151)))['commands']
    start,=(i for i,r in enumerate(commands) if r['opcode']==0x20 and r['operands'][:2]==[4266,19])
    stop=next(i for i in range(start+1,len(commands)) if commands[i]['opcode']==15)
    setup={r['opcode']:r['operands'] for r in commands[start+1:stop]}
    require(setup[0x30][:2]==[9962,0] and setup[0x32][:4]==[9962,0xa0000800,0,0x746f6f52]
            and setup[0x2d][:2]==[9962,0x131c9], 'Unknown two-handed placement')
    seen[4266]=(*floats(setup[0x30][2:]),*floats(setup[0x32][-3:]),*floats(setup[0x2d][2:5]),0,0,0,0)
    if not duel:
        for actor in AILMENT_CLIPS:
            seen[actor]=(0,0,0, 1,1,1, 0,0,0, 0,0,0,0)
        owner,_,_,child,received,*_=support_flight(src)
        seen[child]=(0,0,0,1,1,1,0,0,0,0,0,0,0)
        seen[owner<<16|received]=(0,0,0,1,1,1,0,0,0,0,owner,0,0)
        for key,position,_ in utility_layers(src):
            seen[key]=position
        from iso_recruit_flights import auxiliary_task
        task=auxiliary_task(src,4034)
        require(task[196]==(0x23,0,[7,0x1000000+selection[4034][0]]) and
                task[292]==(0x23,0,[7,0x1000000+selection[4034][1]]),'Changed mounted projectile motion')
        seen[4034]=(0,0,0,1,1,1,0,0,0,0,0,0,0)
        # An order dispatches one attached effect per recipient, while
        # a projectile impact uses the exact detonation position.
        song = _effect_commands(src,4043)
        require(song[0x30]==(0x2a,[0x2010001,9953,0,0,0]) and
                song[0x48]==(0x23,[7,0x3000000+selection[4043][0]]) and
                song[0x54]==(0xd1,[9953]),'Changed recovery order attachment')
        seen[4043]=(0,0,0,1,1,1,0,0,0,0,0,0,0)
        extra.setdefault(68,[]).append(13)
    if 4028 in selection:
        burst = _effect_commands(src,4028)
        require(burst[0xb0]==(0x20,[4050,17,65537,0x11401]) and burst[0xdc]==(0x30,[9962,0]) and
                burst[0xe8]==(0x2d,[9962,0x131c9,0,0,0,0x40490fdb,0]) and
                burst[0x134]==(0x23,[9962,0xe0007,0x3000000+selection[4050][0]]) and
                burst[0x108][0]==0x32 and burst[0x108][1][:4]==[9962,0xa0000800,0,0x746f6f52],
                'Changed projectile burst placement')
        seen[4050]=(0,0,0,*floats(burst[0x108][1][-3:]),0,0,0,0,0,0,0)
    for actor,clip in extra_strikes(src):
        extra.setdefault(actor,[]).append(clip)
    fighters = road_fighters(src,DUEL if duel else ROAD_BATTLE)
    for actor, slot in sorted({(key & 65535, slot) for key, _, slot in fighters if not duel or key >> 16}):
        bank = src.component(actor, 3, slot)
        for clip in (25, 26, *extra.get(actor,())):
            if 2*clip+1 not in members(bank):
                continue
            rows = motion_combat_commands(unpack_asset(member(bank, 2*clip+1)))['commands']
            for i, row in enumerate(rows):
                if row['opcode'] != 0x20:
                    continue
                a, kind, *_ = row['operands']
                if a == 4136:
                    require(any(r['opcode'] == 0x20 and r['operands'][0] == 4046 and
                                r['frame_marker'] == row['frame_marker'] for r in rows[i+1:]),
                            'Invisible projectile lacks companion visual')
                    continue
                if a not in selection:
                    require(kind != 19, 'Unmapped projectile')
                    continue
                block = {}
                for r in rows[i+1:]:
                    if r['frame_marker'] != row['frame_marker'] or r['opcode'] == 0x20:
                        break
                    block.setdefault(r['opcode'], r['operands'])
                scale = block[0x32]
                if clip==13:
                    # A support chant follows the caster through clip 13,
                    # then releases the very same handle in clip 14.
                    follow = block[0x2a]
                    first,last = selection[a]
                    release = motion_combat_commands(unpack_asset(member(bank,2*14+1)))['commands']
                    require(kind==17 and follow[:2]==[9962,0x12100001] and
                            block[0x23]==[9962,7,0x3000000+first,0xffffffff] and
                            block[0x2d]==[9962,0x121c9,0,0,0] and scale[:3]==[9962,2048,0] and
                            any(r['opcode']==0x23 and r['operands']==[9953,7,0x3000000+last]
                                for r in release), 'Unknown chant attachment or release')
                    seen[a] = (*floats(follow[2:5]), *floats(scale[-3:]), 0,0,0,0,0,0,0)
                    continue
                pos = block[0x30]
                owner = actor<<16|a
                keyed = not duel and owner in OWNER_CLIPS
                clips = OWNER_CLIPS[owner] if keyed else selection[a]
                require(scale[:4] == [9962,0xa0000800,0,0x746f6f52] and
                        (pos == [9962,0x10000,9953] or
                         (keyed and kind==17 and pos[:2]==[9962,0x10000] and len(pos)==5) or
                         (pos[:2] == [9962,0] and len(pos) in (2,5))), 'Unsupported summon anchor')
                if kind == 17:
                    require(block[0x23][2] == 0x3000000 + clips[0], 'Unexpected cast clip')
                require((a in FLIGHT or a==4021) == (kind == 19), 'Changed projectile type')
                detach = next((r['frame_marker'] for r in rows[i+1:] if
                               r['opcode'] == 0x2a and r['operands'] == [9962,0]), 0)
                off = floats(pos[2:]) if len(pos) == 5 else (0,0,0)
                anchored = keyed and kind==17 and pos[:2]==[9962,0x10000]
                if anchored:
                    # Twin ground bursts: native receives the actual launch
                    # point from each independently placed RoadVolume.
                    off = (0,0,0)
                rot = floats(block[0x2d][2:5])
                if (actor,clip,a) in VOLLEYS:
                    off = rot = (0,0,0)
                if duel:
                    rot = (*rot[:2], -rot[2])
                # Standalone layers are motion-triggered, not tied to the
                # lifetime of an invisible or short-range contact tracker.
                standalone = kind == 17 and not anchored and a not in (4078, 4097)
                if standalone and a in CAST_PARTICLES and selection[a][1]:
                    require(any(r['opcode']==0x23 and r['frame_marker']==detach and
                                r['operands']==[9953,1,0x3000000+selection[a][1]] for r in rows),
                            'Detached release animation')
                if standalone and clip>26 and 0x2a in block and not detach:
                    require(any(r['opcode']==0x35 and r['frame_marker'] is None and
                                r['operands']==[9962,8,0] for r in rows), 'Unresolved follow end')
                    data = unpack_asset(member(bank,2*clip))
                    head, = struct.unpack_from('<I',data,12)
                    duration, = struct.unpack_from('<f',data,head+28)
                    require(data[head:head+4]==b'HFAS' and duration.is_integer() and
                            row['frame_marker']<duration<=65535, 'Unresolved attachment clock')
                    detach = int(duration)
                trigger = (actor, clip, row['frame_marker']) if standalone else (0, 0, 0)
                if keyed and not standalone:
                    trigger = (actor,0,0)
                values = (*off, *floats(scale[-3:]), *rot, detach-row['frame_marker'] if detach else 0, *trigger)
                # Share the rendered body across different motion bindings.
                # In particular 4046/1 is not Baade's 4046/3 projectile FX.
                key = owner if (duel and standalone) or keyed else a
                require(seen.setdefault(key, values) == values, 'Ambiguous cast placement')
    roster = {key & 65535 for key in seen}
    require(roster == selection.keys(), f'Changed summon roster: {roster ^ selection.keys()}')
    if not duel:
        require(OWNER_CLIPS.keys()<=seen.keys(), 'Missing owner-specific cast binding')
    return seen


def compile_casts(src, duel=False):
    out = {}
    transforms = placements(src,duel)
    selection = DUEL_CLIPS if duel else CLIPS
    materials = DUEL_MATERIALS if duel else MATERIALS
    lines = [f'RADIATA_CAST_EFFECTS_V1 {len(transforms)}']
    if not duel:
        from iso_scenes import ROAD_SLOTS
        from iso_field_geometry import _flight
        pools = {}
        for source, action, child in sorted(VOLLEYS):
            side=unpack_asset(member(src.component(source,3,1),2*action+1))
            ages=[c['frame_marker'] for c in motion_combat_commands(side)['commands']
                  if c['opcode']==0x20 and c['operands'][:2]==[child,19]]
            fields=_flight(src,child,(0,0,0))
            require(ages and fields[0]==1 and fields[12]==0 and fields[11]>0,'Unbounded volley')
            lifetime=math.ceil(fields[14]/fields[11])+1
            overlap=max(sum(t<=age<t+lifetime for t in ages) for age in ages)
            pools[child]=pools.get(child,0)+ROAD_SLOTS[source]*overlap
        lines.append(f'RADIATA_CAST_POOLS_V1 {len(pools)}')
        lines.extend(f'{child} {slots}' for child,slots in pools.items())
    for actor, clips in sorted(selection.items()):
        model = unpack_asset(member(src.component(actor, 0, 1), 1))
        token = f'actor-{actor:05d}-model-01/member-0001/decoded-0000'
        base = src.extract_scene(model, token)
        base['emitters'], gaps = bind_world_particles(
            model, base, token, combat_particles=True, mesh_births=True, allow_radial_sprites=True,
            volume_radial=True,cast_points=actor in CAST_PARTICLES,utility_particles=actor in UTILITY_SPRITES,
            cast_births=True,allow_point_sway=actor==4077)
        # This separate spray has no emission in the bound motion.
        known_gaps = {(4084,0)}
        require(all((actor,g['source_offset']) in known_gaps for g in gaps), 'Unrecognized emitter')
        meshes=[] if actor==4099 else base['meshes']
        require(all(not e['texture'] or e['texture'] in materials for e in meshes+base['emitters']),
                f'Unbound cast material {actor}')
        # 4018 stores -1/65536 on its inactive emitters; these have rate tracks.
        for e in base['emitters']:
            if e['emission_rate'] == -1/65536:
                e['emission_rate'] = 0
        fields = []
        for clip in clips:
            duration = 0
            if clip:
                bank = _motions(src,actor)
                motion = unpack_asset(member(bank, 2*clip))
                obj = (particle_motion(model,base,motion,clip) if actor==4099 else
                       bind_clip(base, motion, allow_incomplete=True, source_model=model,linear_emission=actor in (4043,4050),
                                 repeated_rotations=True))
                cast_birth_controls(obj)
                duration = obj['motion_duration']
                require(0 < duration <= 600 and duration.is_integer(), 'Invalid cast clock')
                if not duel or path(actor, clip) not in recipes():
                    out[path(actor, clip)] = compile_scene(obj)
            fields.extend([f'"{path(actor, clip)}"', str(int(duration))])
        sounds = list(cues(src, actor, selection))
        bill = [node['name'] for node in base['nodes'] if node['name'].startswith('BillDummy')]
        billboard = '*' if len(bill)>1 else next(iter(bill),'')
        for key, placement in sorted(transforms.items()):
            if key & 65535 != actor:
                continue
            entries=sounds
            if not duel and key in SUPPORT_CLIPS:
                first,_=SUPPORT_CLIPS[key]
                data=unpack_asset(member(_motions(src,actor),first*2))
                obj=bind_clip(base,data,allow_incomplete=True,source_model=model,linear_emission=actor==4043)
                cast_birth_controls(obj)
                out[path(actor,first)]=compile_scene(obj)
                entry=[f'"{path(actor,first)}"',str(int(obj['motion_duration'])),'""','0']
                entries=list(cues(src,actor,{actor:SUPPORT_CLIPS[key]}))
            elif not duel and key in OWNER_CLIPS and OWNER_CLIPS[key]!=clips:
                first, last = OWNER_CLIPS[key]
                require(not last and first in DUEL_CLIPS[actor] and not sounds,
                        'Unbound owner-specific cast')
                data = unpack_asset(member(src.component(actor,5,1),first*2))
                duration = bind_clip(base,data,allow_incomplete=True,source_model=model)['motion_duration']
                require(0<duration<=600 and duration.is_integer(),'Invalid alternate cast clock')
                entry = [f'"{path(actor,first)}"',str(int(duration)),'""','0']
            else:
                entry = fields
            # A looped attachment can outlast a single visual cycle. Duels
            # use one-shot releases (4071 on actor 172, for instance).
            values = [format(min(v,int(entry[1])) if duel and i==9 else v, '.9g')
                      for i,v in enumerate(placement)]
            lines.append(' '.join([str(key), *entry, *values, '"'+billboard+'"', str(len(entries))]))
            lines.extend(' '.join(map(str, cue)) for cue in entries)
    if not duel:
        profile=' '.join(format(v,'.9g') if isinstance(v,float) else str(v) for v in support_flight(src))
        out[SUPPORT]=('RADIATA_SUPPORT_FLIGHTS_V1 1\n'+profile+'\n').encode()
        releases=[(key,n) for key,_,n in utility_layers(src) if n]
        lines.append(f'RADIATA_RELEASE_FOLLOW_V1 {len(releases)}')
        lines.extend(f'{key} {n}' for key,n in releases)
    out[DUEL_CATALOG if duel else CATALOG] = ('\n'.join(lines)+'\n').encode()
    return out
