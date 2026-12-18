"""Project direct and alternate recruit attacks onto native contact handlers.

No attack is selected solely by a weapon icon or by actor number. The first
active selector, projectile task or persistent skill supplies its own timing,
origin and payload. Per-projectile launch events are exported separately.
"""
import struct
from iso_field_geometry import (_flight, _flight_shape, _floats, animation,
                                event_commands, decode_geometry)
from iso_recruits import profiles
from native_combat_motion_events import motion_combat_commands
from native_scene_assets import require
from radiata_archive import member, unpack_asset


def _duration(bank,clip):
    data = unpack_asset(member(bank,clip*2))
    at, = struct.unpack_from('<I',data,12)
    duration, = struct.unpack_from('<f',data,at+28)
    require(data[at:at+4]==b'HFAS' and duration.is_integer() and 0<duration<65536,'Missing attack duration')
    return int(duration)


def _task(src,actor):
    return list(event_commands(member(member(src.component(actor,7,1),2),1)))


def attachments(src,actor,rows):
    """Handle task 2 on a resident child instead of looking for a local spawn."""
    calls=[i for i,r in enumerate(rows) if r['opcode']==4 and r['operands']==[0x40002,9954]]
    if not calls:return []
    setup=member(member(src.component(actor,7,20),2),3)
    mounted={}
    script=list(event_commands(setup))
    for i,(_,op,flags,_,w) in enumerate(script):
        if (op,flags)!=(0x20,65):continue
        ident=w[0]&65535
        variable=script[i+1][-1]
        origin=script[i+4][-1]
        require(ident==4034 and variable[0]==0x120 and script[i+4][1:3]==(0x30,3)
                and origin[:2]==[9953,0],'Unknown auxiliary projectile mount')
        mounted[variable[1]]=ident,struct.pack('<4I',*origin[2:]).split(b'\0')[0].decode('ascii')
    result=[]
    for i in calls:
        key=rows[i-4]['operands']
        require(key[:2]==[0x210,1001] and rows[i-2]['opcode']==0xd0 and
                rows[i-2]['operands']==[9954,0x2000000,0xff000200], 'Unexpected mounted child launch')
        result.append((*mounted[key[2]],rows[i]['frame_marker']))
    require(len(result)==len(mounted)==4,'Missing mounted child')
    return result


def auxiliary_task(src,actor):
    return {pc:(op,flags,w) for pc,op,flags,_,w in event_commands(
        member(member(src.component(actor,7,1),2),2))}


def _commands(bank,clip):
    return motion_combat_commands(unpack_asset(member(bank,clip*2+1)))['commands']


def _gates(bank,clip):
    return [(r['frame_marker'],r['operands'][1]) for r in _commands(bank,clip)
            if r['opcode']==0x2f and r['frame_marker'] is not None and r['operands'][0]==0xc00000]


def _spawn(rows):
    for i,r in enumerate(rows):
        if r['opcode']!=0x20:
            continue
        ident,kind = r['operands'][:2]
        if kind==19 or (kind==17 and ident in (4092,4098)):
            yield i,ident,r['frame_marker']


def _shape(src,actor):
    geo = decode_geometry(unpack_asset(member(src.component(actor,0,1),2)))
    owner, = (o for o in geo['owners'] if o['flags']&4)
    shape, = geo['shapes']
    require(owner['first_shape']==0 and shape['kind'] in (0,1),'Unsupported recruit skill shape')
    return owner['name'],shape


def _volume(src,actor,launch,rows):
    # Event 4056 releases a separate 4042 which descends onto the selected
    # target. Project the fall as a target-relative motion, not an invisible
    # attack at the caster's feet.
    bank=src.component(actor,5,1)
    keys=[]
    targeted=False
    if actor==4056:
        child, = (w[0] for _,op,flags,_,w in _task(src,actor) if op==0x20 and flags==65)
        require(child==4042,'Unknown falling summon')
        task=_task(src,child)
        placement,=(w for _,op,flags,_,w in task if op==0x30 and flags==0x28)
        velocity,=(w for _,op,flags,_,w in task if op==0x2a and flags==0x50)
        height=_floats([placement[3]])[0]
        speed,limit=_floats(velocity[3:])
        require(height<0 and speed>0 and limit>=-height,'Unexpected falling motion')
        start=_duration(bank,1)
        stop=start+round(limit/speed)
        for tick,y in ((start,height),(stop,height+limit)):
            keys.extend([tick,0,y,0,0,speed,0,0,speed,0])
        targeted=True
        actor=child
    elif actor in (4060,4061):
        # The first activation is motion-owned. The attack controller then
        # waits, while clip 3 cleans up its active window.
        task=_task(src,actor)
        targeted=any(op==0x2a and flags==0x40 and w[1]==9953 for _,op,flags,_,w in task)
        wait,=(_floats(w[1:])[0] for _,op,flags,_,w in task if op==3 and flags==0x40 and w[0]==1)
        (start,mask),=_gates(bank,1)
        require(mask==0xc00000 and _gates(bank,3)[-1][1]==0,'Missing channel interval')
        stop=_duration(bank,1)+int(wait)+_gates(bank,3)[-1][0]
        keys=[0]*10
    else:
        require(actor in (4092,4098),'Unknown recruit volume')
        targeted=actor==4098
        gates=_gates(bank,1)
        start,mask=gates[0]
        require(mask==0xc00000,'Missing area strike')
        if targeted:
            stop,clear=gates[1]
            require(clear==0,'Unbounded targeted volume')
        else:
            release,=(r['frame_marker'] for r in rows if r['opcode']==0x23 and r['operands']==[9954,1,0x3000002])
            stop=release-launch+_gates(bank,2)[0][0]
        name,_=_shape(src,actor)
        channels=[c for t in animation(unpack_asset(member(bank,2)),retain_unsupported=True)
                  if t['node']==name for c in t['channels'] if c['property']=='position']
        channel,=channels
        for k in channel['keys']:
            keys.extend([k['time'],*k['value'],*k['incoming'],*k['outgoing']])
    _,shape=_shape(src,actor)
    return [actor,launch,start,stop,int(targeted),shape['kind'],*shape['center'],*shape['extent'],len(keys)//10,*keys]


def strike(src,bank,clip):
    duration=_duration(bank,clip)
    rows=_commands(bank,clip)
    spawns=list(_spawn(rows))
    if spawns:
        index,actor,launch=spawns[0]
        require(all(k==actor and 0<=t<duration for _,k,t in spawns),'Mixed recruit launch')
        if actor in (4056,4060,4061,4092,4098):
            return (duration,duration,0),[],_volume(src,actor,launch,rows)
        if actor==4105:
            launch+=_duration(src.component(actor,5,1),1)+_duration(src.component(actor,5,1),2)
            delay,=(_floats(w[1:])[0] for _,op,flags,_,w in _task(src,actor) if op==3 and flags==0 and w[0]==1)
            launch+=int(delay)
        repeats=sorted({t for _,_,t in spawns if t>launch})
        return (launch,launch+1,actor),repeats,[0]
    gates=[(r['frame_marker'],r['operands'][0]) for r in rows if r['opcode']==0xa0 and r['header']>>16&255==11]
    start=next(t for t,p in gates if p!=255)
    end=next((t for t,p in gates if p==255 and t is not None and t>start),duration)
    require(0<=start<end<=duration and gates[-1]==(None,255),'Unbounded recruit contact')
    return (start,end,0),[],[0]


def _rule(src,actor,origin):
    if actor==4034:
        task=auxiliary_task(src,actor)
        op,mode,word=task[80]
        require((op,mode)==(0x2a,0x50) and word[:3]==[5,0,0] and not any(word[4:6]+word[7:9])
                and task[208]==(0x2f,0,[0xc00000,0xc00000]) and task[272][2][:2]==[0x87fffff3,0x40080000],
                'Changed mounted projectile controller')
        speed,acceleration,cap=_floats([word[3],word[6],word[9]])
        name,shape=_shape(src,actor)
        clip=task[196][-1][-1]&65535
        motion=unpack_asset(member(src.component(actor,5,1),clip*2))
        channel,=(c for tr in animation(motion,retain_unsupported=True) if tr['node']==name
                  for c in tr['channels'] if c['property']=='position')
        result=[5,*origin,*shape['center'],*shape['extent'],shape['kind'],
                speed,acceleration,cap,task[272][2][2],0,0,0,0,len(channel['keys'])]
        for k in channel['keys']:
            result.extend([k['time'],*k['value'],*k['incoming'],*k['outgoing']])
        return result
    if actor in (4016,4017,4032,4256):
        motion=next(w for _,op,flags,_,w in _task(src,actor) if op==0x2a and flags==0x50)
        flags=motion[0]
        require(flags in (0,8,9) and not any(motion[1:3]) and
                (flags!=9 or motion[4:7]==[0,0,0]),'Unexpected alternate projectile velocity')
        speed,=_floats(motion[3:4])
        bank=src.component(actor,5,1)
        limit=_floats(motion[-1:])[0] if flags&8 else speed*_duration(bank,2)
        name,shape=_shape(src,actor)
        center=tuple(x+y for x,y in zip(origin,shape['center']))
        tracks=[c for tr in animation(unpack_asset(member(bank,4)),retain_unsupported=True)
                if tr['node']==name for c in tr['channels'] if c['property']=='position']
        kind=5 if tracks else 1
        result=[kind,*origin,*center,*shape['extent'],shape['kind'],speed,0,speed,limit,0,0,0,0]
        if tracks:
            track,=tracks
            result.append(len(track['keys']))
            for k in track['keys']:
                result.extend([k['time'],*k['value'],*k['incoming'],*k['outgoing']])
        return result
    if actor==4136:
        kind,x,y,z,radius,duration=_flight(src,actor,(0,0,0))
        return [kind,x+origin[0],y+origin[1],z+origin[2],radius,duration]
    if actor not in (4022,4033,4105,4134,4057):
        return _flight(src,actor,origin)
    task=_task(src,actor)
    if actor==4057:
        # The same child is started in each of three mutually exclusive
        # impact branches; don't turn that into three concurrent explosions.
        children=[w[0] for _,op,flags,_,w in task if op==0x20 and flags==65]
        require(children==[4015]*3,'Unexpected recruit detonation')
        motion,=(w for _,op,flags,_,w in task if op==0x2a and flags==0x30)
        speed,pitch,gravity,bounce=_floats(motion)
        center,extent,sphere=_flight_shape(src,actor,1)
        child=children[0]
        pos,child_extent,radial=_flight_shape(src,child,1)
        (start,mask),(stop,clear)=_gates(src.component(child,5,1),1)
        require(radial and mask and not clear and stop>start,'Unexpected explosion duration')
        return [2,*origin,*(x+y for x,y in zip(center,origin)),*extent,sphere,
                speed,0,0,0,pitch,gravity,bounce,child,*pos,child_extent[0],stop-start]
    if actor==4105:
        child,=(w[0] for _,op,flags,_,w in task if op==0x20 and flags==65)
        placement,=(w for _,op,flags,_,w in task if op==0x30 and flags==17)
        require(child==4106 and placement[:2]==[9962,0],'Unexpected relay projectile')
        origin=tuple(x+y for x,y in zip(origin,_floats(placement[2:])))
        actor=child
        task=_task(src,actor)
    motion=next(w for _,op,flags,_,w in task if op==0x2a and flags==0x50)
    if actor==4134:
        require(motion[:3]==[0,0,0],'Unexpected homing velocity')
        speed,=_floats(motion[3:])
        limit=speed*_duration(src.component(actor,5,1),2)
    else:
        require(motion[:3]==[8,0,0],'Unexpected projectile velocity')
        speed,limit=_floats(motion[3:])
    _,shape=_shape(src,actor)
    center=tuple(x+y for x,y in zip(origin,shape['center']))
    return [1,*origin,*center,*shape['extent'],shape['kind'],speed,0,speed,limit,0,0,0,0]


def flight_rows(src):
    from iso_recruits import move_set
    from iso_scenes import DUEL_ENEMIES
    shared={key&65535 for key,_ in DUEL_ENEMIES}
    result=[]
    for actor,model,slot,page,bank,clips in profiles(src):
        if actor in shared:
            continue
        for clip,category in move_set(page).items():
            if category not in (0,1,6):
                continue
            rows=_commands(bank,clip)
            launched=attachments(src,actor,rows)
            if launched:
                projectile,={a for a,_,_ in launched}
                fields=_rule(src,projectile,(0,0,0))
                result.append(' '.join(f'{x:.9g}' for x in (actor,clip,projectile,*fields)))
                continue
            spawn=next(_spawn(rows),None)
            if not spawn or spawn[1] in (4056,4060,4061,4092,4098):
                continue
            index,projectile,launch=spawn
            placement=next(r for r in rows[index+1:] if r['opcode']==0x30 and r['operands'][0]==9962)
            words=placement['operands']
            require(placement['frame_marker']==launch and words[:2]==[9962,0] and len(words) in (2,5,6,7),
                    'Unsupported recruit shot origin')
            # Moving mount poses are in the companion action program;
            # here retain the local displacement relative to each mount.
            if len(words)==7:
                label=struct.pack('<4I',*words[3:]).split(b'\0')[0]
                require(label in (b'MagicPoint',b'LconeDummy',b'RconeDummy'),'Unknown recruit muzzle')
            origin=_floats(words[2:]) if len(words)==5 else (0,0,0)
            fields=_rule(src,projectile,origin)
            result.append(' '.join(f'{x:.9g}' for x in (actor,clip,projectile,*fields)))
    return result
