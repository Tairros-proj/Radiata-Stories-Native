"""First caravan: contact, battle-result label, and linked arrival scripts."""
from collections import defaultdict
import math
import struct
from native_scene_assets import require
from radiata_archive import member, unpack_asset
from iso_earth_story import _terminal, _float, PENDING, CUE_BASE
from iso_mission_script import mission_commands

# Local latches only bridge consecutive map loads inside the same EVD chain.
COURT, HALL = PENDING+210, PENDING+211
CARAVAN = (6,7,8,9,22)
REPORT = (23,10,24)
EVENTS = CARAVAN + REPORT
# Departure dialogue is already owned by the calendar event. Share the
# visual/audio linker with later caravan events, but not their entry rules.
DEPARTURE = 16
STAGED = (DEPARTURE,*EVENTS)
CAST = {1:3,2:1,3:1,68:1,90:1,93:3,96:3,176:1,202:1,210:1,211:1,270:1,271:1}
KNOCK = 4013 | 9<<16
PROPS = {1017:1,2083:1,2055:1,3044:1,4100:1,4020:1,4020 | 1<<16:1,2072:1,KNOCK:1}


def owner(n):
    if n in PROPS:return n
    return 1 if n==9900 else n&65535


def bindings(n,rows):
    from native_motion_requests import direct_request
    banks={}
    for pc,op,f,w in rows:
        if not w:continue
        who=owner(w[0])
        if who not in CAST and who not in PROPS:continue
        model=CAST.get(who,PROPS.get(who))
        if (op,f)==(32,1) and w[1]==33:
            banks[who]=w[3]&65535
        elif op==0x23 and w[2]>>24==4:
            req=direct_request(dict(opcode=op,flags=f,operands=[who,*w[1:]]),locomotion=True)
            require(req['bank_slot']==3 and banks.get(who),'Unknown caravan gesture')
            yield pc,'clip',((who,model,banks[who],req['clip']),req)
        elif (op,f)==(0x28,3):
            yield pc,'route',(f'field/501/{n}/route/{pc}',f'Actor/{who}:0',f'cast/{who}/{model}',
                              f'Scenes/Escort/Movement/event-{n}/route-{pc}.waypoints')


def links(disc):
    direct=set()
    paths=[]
    for n in STAGED:
        for _,kind,parts in bindings(n,source(disc,n)[0]):
            if kind=='clip':direct.add(parts[0])
            else:paths.append(parts)
    return direct,paths


def departure_assets(disc):
    """Exact installer and review targets for the 501/16 choreography."""
    from iso_earth_story import STORY
    rows,_=source(disc,DEPARTURE)
    paths={STORY,'Config/escort-cast-motions.txt','Config/escort-waypoints.txt','Config/escort-audio.txt'}
    for _,kind,parts in bindings(DEPARTURE,rows):
        if kind=='route':
            paths.add(parts[3])
        else:
            (who,model,bank,clip),_=parts
            paths.add(f'Scenes/Escort/Motions/actor-{who:04d}/model-{model:02d}/event-{bank:04x}-{clip:03d}.rmotion')
    for action in audio(rows).values():
        if action[0]=='music' and action[2]:
            paths.add(f'Audio/Music/Escort/track-{action[2]:03d}.wav')
        elif action[0]=='sound':
            paths.add(f'Audio/Effects/Escort/bank-{action[1]:03d}/cue-{action[2]:03d}.wav')
    return paths


def source(disc,event):
    from iso_dialogue import events
    packet=unpack_asset(member(events(disc,disc.resource(5),501),event))
    rows=[(c['byte_offset'],c['opcode'],c['flags'],c['operands'])
          for c in mission_commands(member(packet,0),event,501)]
    return rows,member(packet,1)


def report_entry(disc):
    """The floor task intercepts the normal approach, not the door action."""
    from iso_mission_script import field_mesh
    from iso_earth_story import _rows
    header,*rows=field_mesh(disc.resource(169+206),169).decode('ascii').splitlines()
    tag,area,vertices,edges,count=header.split()
    triangles=rows[int(vertices)+int(edges):]
    require(tag=='RADIATA_FIELD_MESH_V1' and area=='169' and len(triangles)==int(count),
            'Invalid castle report floor')
    contacts={int(t.split()[1]) for t in triangles if t.startswith('1 ')}
    contact,=[v for v in contacts if v&255==100]
    script={p:(o,m,w)for p,o,m,_,w in _rows(disc,169,contact&255)}
    require(contact>>8==2 and script[0x50]==(5,1,[248,0]) and
            [script[p] for p in (0x3e4,0x3f4,0x3fc,0x404,0x40c,0x414)]==[
                (2,0,[0x81000009,248,1]),(6,0,[501]),(16,0,[248]),
                (3,0,[0x1000002]),(4,1,[REPORT[0]]),(0,0,[])],
            'Changed report activation or guard')
    for n,dest,next_script in zip(REPORT,(174,169,163),(10,24,None)):
        rows,_=source(disc,n)
        load,=[p for p,o,m,w in rows if (o,m,w)==(64,1,[dest])]
        # 0x40 preloads the NEXT room; the active map changes at 0x44.
        require(load<next(p for p,o,m,w in rows if o==137),'Late report map prefetch')
        if next_script is not None:
            require(rows[-2][1:]==(1,1,[next_script]),'Changed report continuation')
    return contact


def report_reward(disc):
    """10000 in local 1000 dispatches directly into the wake half of 800/5."""
    from iso_earth_story import _event
    tail={p:(o,m,w)for p,o,m,w in source(disc,24)[0]}
    sleep={p:(o,m,w)for p,o,m,w in _event(disc,800,5)[0]}
    require(tail[0x2cdc]==(20,0,[0xf10,1000,10000]) and tail[0x2cec]==(6,0,[800])
            and tail[0x2cf4]==(4,1,[0x40005]) and sleep[0x20]==(2,0,[0x20003e6,1000,10000])
            and sleep[0xfb8]==(20,0,[0xf10,1000,0]),'Changed forced wake call')
    return 0


def report_wake(disc):
    """Post-animation handoff, distinct from the inn's 29/stand."""
    from iso_earth_story import _event
    wake={p:(o,m,w)for p,o,m,w in _event(disc,800,5)[0]}
    require(wake[0x1228]==(2,0,[0xc0000c9,1,163]) and wake[0x1570][:2]==(48,129)
            and wake[0x16c4][:2]==(40,3) and wake[0x1704][:2]==(45,1)
            and wake[0x10dc]==(197,0,[0xffff0700]) and wake[0x10ec]==(197,2,[0x700]),
            'Changed castle wake map, clock or pose')
    _,x,z,_=wake[0x16c4][-1]
    return (x^32768)-32768,0,(z^32768)-32768,_float(wake[0x1704][-1][-1]),wake[0x10dc][-1][0]>>8&255


def _local_loop(rows, variable):
    """Resolve a bounded EVD loop whose only branch input is a local counter.

    Keep original PCs: motion, media and dialogue IDs refer to disc commands,
    including when a second iteration requests the same camera or gesture.
    Text timer branches stay intact for the live wait-text owner.
    """
    index={row[0]:i for i,row in enumerate(rows)}
    end=rows[-1][0]+4*(1+len(rows[-1][3]))
    index[end]=len(rows)
    require(len(index)==len(rows)+1,'Duplicate loop instruction')
    visits=set()
    result=[]
    value=None
    i=0
    while i<len(rows):
        pc,op,f,w=rows[i]
        require((pc,value) not in visits and len(visits)<len(rows)*16,
                'Unbounded local event loop')
        visits.add((pc,value))
        i+=1
        if op==0x14:
            require(f==0 and len(w)==3 and w[1]==variable,'Unexpected local assignment')
            if w[0]==0xf10:
                value=w[2]
            else:
                require(w[0]==0xf11 and value is not None,'Unknown local arithmetic')
                value=(value+w[2]) & 0xffffffff
        elif op==2 and not (len(w)==3 and w[1] in (1100,1101)):
            test=w[0]>>24
            require(f==0 and (not test and len(w)==1 or
                    test==2 and len(w)==3 and w[1]==variable and value is not None),
                    'Unresolved local event condition')
            if not test or value==w[2]:
                displacement=w[0]&0xffffff
                if displacement>=0x800000:displacement-=0x1000000
                target=pc+4*(1+len(w)+displacement)
                require(target in index,'Local branch left the event loop')
                i=index[target]
        else:
            result.append((pc,op,f,w))
    return result


def playback(event,rows):
    """Only the execution trace is reordered. Keep the RMF/voice catalog stable."""
    if event!=6:return rows
    # 501/6: the two word-game rounds share camera, motion and audio code.
    # Restrict folding to the block between the initializer and loop exit;
    # the earlier pub branch still depends on the player's saved flags.
    positions={row[0]:i for i,row in enumerate(rows)}
    require(0x51c8 in positions and 0x6398 in positions,'Missing caravan round loop')
    start,stop=positions[0x51c8],positions[0x6398]
    require(rows[start][1:]==(0x14,0,[0xf10,1000,0]) and
            rows[stop-1][1:]==(2,0,[0xfffb90]),'Changed caravan round boundary')
    body=rows[start:stop]
    trace=_local_loop(body,1000)
    require(sorted(r[0] for r in trace if r[1]==0x89)==sorted(r[0] for r in body if r[1]==0x89),
            'Unresolved caravan round dialogue')
    return rows[:start]+trace+rows[stop:]


def _windows_by_wait(rows):
    """Split at acknowledgement fences, not at speech requests.

    A window may own movement or music while the player is reading. An
    alternate request selected by a live flag shares the same choreography.
    """
    start=0
    pending=[]
    windows=[]
    for i,(pc,op,f,w) in enumerate(rows):
        if op==0x89:
            pending.append((i,w[0]))
        elif (op,f)==(3,0) and w[0]&65535==4 and pending:
            if len(pending)>1:
                require([r[1] for r in pending]==[9,8] and
                        rows[pending[0][0]+1:pending[1][0]]==[(0x29a4,2,0,[2])],
                        'Unresolved live dialogue alternatives')
            windows.append((start,pending,i))
            start=i+1
            pending=[]
    require(windows and not pending,'Missing caravan dialogue fence')
    for j,(start,requests,wait) in enumerate(windows):
        yield start,requests,wait,len(rows) if j==len(windows)-1 else wait+1


def messages(disc):
    from iso_mine_events import _windows
    from field_event_reader import raw_page
    from iso_earth_story import _decode_packet
    from native_dialogue_assets import alphabet
    letters=alphabet(disc.resource(26))
    for event in EVENTS:
        rows,layout=source(disc,event)
        messages={}
        for _,op,mode,words in rows:
            if op!=0x89:continue
            key,=words
            (_,actor,tokens),=_windows([(0,op,mode,None,words)],layout,letters)
            for t in tokens:
                if 'actor' in t and t['actor']['character']==9900:
                    t['actor']=dict(character=1,variant=0)
                if t['op']=='name_window' and t['style']==2:
                    messages[t['name_id']]=_decode_packet(raw_page(layout,t['name_id']),letters)
            require(key not in messages,'Duplicate caravan text')
            messages[key]=tokens
        yield 0,0,0,501,event,rows,messages


def cue(event,page):
    return CUE_BASE+event*128+page


def cue_tests(disc):
    """Paired EVD windows selected by a saved quest flag."""
    rows,_=source(disc,6)
    at={p:(o,f,w)for p,o,f,w in rows}
    require(at[0x298c]==(2,0,[0x1000004,353,0]) and at[0x29a4]==(2,0,[2])
            and at[0x299c]==(137,4,[9]) and at[0x29ac]==(137,4,[8]),'Changed pub recall branch')
    # EVD 0x01 branches on equality: a cleared pub flag jumps over
    # page 9 (Jack remembers them) to page 8 (he has only heard of them).
    entries=['RADIATA_FIELD_BRANCH_CUES_V1 2', f'{cue(6,9)} 353 1', f'{cue(6,8)} 353 0']
    entries.append('RADIATA_FIELD_HANDOFFS_V1 2')
    for n in (7,22):
        rows,_=source(disc,n)
        i=max(i for i,r in enumerate(rows) if r[1:3]==(48,129) and r[3][:2]==[9900,65536])
        rotation=rows[i+1][-1]
        require(rows[i+1][1:3]==(45,1) and rotation[:2]==[9900,0x101c8],'Missing return facing')
        page=next(w[0]for _,o,_,w in rows if o==137)
        entries.append(' '.join(map(str,[cue(n,page),*map(_float,rows[i][-1][2:]),_float(rotation[-2])])))
    clocks=[]
    for n in EVENTS:
        rows,_=source(disc,n)
        hour=_terminal(rows,501)[2]
        running=-1
        for _,op,mode,w in rows:
            if op==0x13:
                require(not w and mode in (0x40,0x80),'Unresolved caravan clock control')
                running=(mode>>6)-1
        if hour!=255 or running>=0:
            page=next(w[0]for _,o,_,w in rows if o==0x89)
            clocks.append(f'{cue(n,page)} {hour} {running}')
    entries.extend([f'RADIATA_FIELD_CLOCKS_V1 {len(clocks)}',*clocks])
    return entries


def audio(rows):
    from iso_field_shots import _audio
    # Slot 31 selects the voice group; windows already carry the keys.
    return dict(_audio(row for row in rows if row[1:3]!=(0x74,31)))


def audio_events(disc):
    tracks,effects=set(),set()
    for event in STAGED:
        for action in audio(source(disc,event)[0]).values():
            if action[0]=='music' and action[2]:tracks.add(action[2])
            if action[0] in ('sound','sound-actor'):effects.add(action[1:3])
    return tracks,effects


def visible_instances(rows):
    """Collapse alternate takes onto one field rig only when on camera.

    Keep a hidden double's prepared pose until its alpha is switched on.
    Applying those commands to the live copy moves it mid-sentence.
    """
    instances=defaultdict(set)
    for _,op,mode,w in rows:
        if (op,mode)==(32,1) and owner(w[0]) in CAST:
            instances[owner(w[0])].add(w[0])
    doubles={raw for names in instances.values() if len(names)>1 for raw in names}
    pending={raw:{} for raw in doubles}
    hidden=set()
    for row in rows:
        pc,op,mode,w=row
        if not w or w[0] not in doubles:
            yield row
            continue
        raw=w[0]
        state=pending[raw]
        if (op,mode)==(0x32,1) and w[1] in (328,0x6000014a):
            require(w[2]==0 and _float(w[-1]) in (0,1),'Unknown duplicate actor dissolve')
            if not w[-1]:
                hidden.add(raw)
            elif raw in hidden:
                hidden.remove(raw)
                require('place' in state and 'rotate' in state,'Missing alternate shot placement')
                for name in ('place','rotate','head'):
                    if name in state:yield state[name]
            continue
        if (op,mode)==(0x30,0x81):state['place']=row
        elif (op,mode)==(0x2d,1) and w[1]==0x101c8:state['rotate']=row
        elif op==0x2d and w[1]&0x200:state['head']=row
        if raw in hidden:
            require(op not in (0x28,0x26) and (op!=0x23 or w[2]==1),
                    'Hidden double requires an independent motion clock')
            continue
        yield row


def _prop_travel(disc,who,bank,clip):
    """An attached effect may inherit travel bits without a MoveBox track."""
    from extract_radiata_resources import character_resource_id
    from native_actor_assets import event_bank
    from native_scene_assets import has_root_motion
    import struct
    actor=who&65535
    motion=event_bank(disc.resource(character_resource_id(actor)),disc.resource(5),actor,bank)
    data=unpack_asset(member(motion,clip*2))
    start,=struct.unpack_from('<I',data,12)
    require(data[start:start+4]==b'HFAS','Unresolved prop animation controller')
    end=start+16+struct.unpack_from('<I',data,start+4)[0]
    return has_root_motion(data[:end])


def _tether(words):
    """Decode SC2A character connections with unconstrained angular freedom.

    The offset length sets the radius. Type 2 only pulls when the line
    tightens; type 4 approaches a fixed distance even when there is slack.
    Only the former also requests continuous target rotation here.
    """
    actor,control,leader,*params=words
    require(owner(actor) in PROPS and owner(leader) in PROPS and actor!=leader
            and control in (0x22010002,0x02810004),'Unknown caravan connection')
    gain=_float(params.pop(0)) if control>>16&0x80 else 1.
    radius=math.hypot(*map(_float,params))
    require(len(params)==3 and 0<gain<=1 and 0<radius<1e6,'Invalid caravan tether')
    return ('tether',owner(actor),owner(leader),control&255,radius,gain)


def _point_move(words):
    # 0x28.0d: one free 3D point, no facing change or gait. Its final
    # approach is linear at the same speed, not a timed ease or a snap.
    require(len(words)==4 and words[2]>>16==words[3]>>24==0,'Unknown direct movement')
    x,y,z=struct.unpack('<3h',struct.pack('<IH',words[1],words[2]))
    speed=(words[3]&65535)/1000
    require(1<=speed<=words[3]>>16,'Invalid direct movement speed or arrival')
    return ('move-point',owner(words[0]),speed,x,y,z)


def _arrival_surface(disc,rows):
    """Keep the entrance aprons discarded from the playable perimeter."""
    from iso_mission_script import placement_floors,field_mesh
    area=next(w[0] for _,o,m,w in rows if (o,m)==(0x40,1))
    mesh=disc.resource(206+area)
    lines=field_mesh(mesh,area).decode('ascii').splitlines()
    _,_,markers,links,_=lines[0].split()
    points=[tuple(map(float,line.split()[2:])) for line in lines[1+int(markers)+int(links):]
            if line.startswith('0 ')]
    # Keep the side(s) of the map bounding box crossed by scripted marks,
    # without letting an off-map cinematic enlarge the field's navigation.
    edges=[]
    for axis in (0,2):
        values=[p[j] for p in points for j in range(axis,9,3)]
        for sign in (-1,1):
            bound=max(sign*x for x in values)
            if any(sign*_float(w[2+axis])>bound+0.01 for _,o,m,w in rows
                   if (o,m)==(0x30,0x81) and w[1] in (0,65536)):
                edges.append((axis,sign,bound))
    faces=[face for group in placement_floors(unpack_asset(member(mesh,5))) for face in group
           if any(sign*v[axis]>bound+0.01 for v in face for axis,sign,bound in edges)]
    require(0<len(faces)<=4096,'Invalid cinematic entrance support')
    return [0,'apron',area,len(faces),*(x for face in faces for v in face for x in v)]


def sequence(disc, events=STAGED):
    """Walk normal-entry events, preserving the latest camera, actor pose and bank.

    A pose is a staging anchor only: the shot actions own the actual movement.
    Dialogue waits delimit the native timeline, not each camera command.
    """
    from iso_field_shots import _camera,_dialogue_polls,cast_changes,_attach_prop
    from iso_scripts import node_bindings
    from native_story_assets import camera_path_command
    from native_event_script import facial_control
    from native_combat_locomotion_graphs import rcad_turn_rate
    from iso_scenes import model as scene_model
    rates={}
    scene,=[w[0]for p,o,f,w in source(disc,6)[0]if (o,f)==(64,1)]
    walls=node_bindings(unpack_asset(member(disc.resource(scene+206),3)),f'Map/{scene}')
    for n in events:
        rows,_=source(disc,n)
        linked={pc:(kind,parts) for pc,kind,parts in bindings(n,rows)}
        sounds=audio(rows)
        masks=dict(cast_changes(rows,lambda n: owner(n) if owner(n) in CAST or owner(n) in PROPS else n))
        polls=dict(_dialogue_polls(rows))
        rows=playback(n,rows)
        if n==23:
            # Still in the hallway while 174 is being prepared.
            hall=node_bindings(unpack_asset(member(disc.resource(169+206),3)),'Map/169')
        staged=n in REPORT or n in (6,7)
        if n==DEPARTURE:rows=list(visible_instances(rows))
        loaded=set()
        attached=set()
        connected={owner(w[0]) for _,o,m,w in rows if (o,m)==(0x2a,0x41)}
        prepared={}
        grounded=set()
        muted=set()
        riders=set()
        walking=set()
        fadeEnd=0
        poses,hidden={},set()
        if n==7:
            # The victory cut opens on Gob alone. Keep the player off-camera
            # at the following shot's authored placement until that cut.
            first=next(w for _,o,f,w in rows if (o,f)==(48,129) and w[0]==9900)
            poses[1]=(*map(_float,first[2:]),0)
        for last,requests,wait,stop in _windows_by_wait(rows):
            j=requests[0][0]
            pc=rows[j][0]
            actions=[]
            if n in (6,7) and not last:
                actions.append([0,'backdrop',scene])
            if n==9 and not last:
                actions.append(_arrival_surface(disc,rows))
            delay=lead=release=tail=0
            closing=returned=False
            for i in range(last,stop):
                at,o,mode,v=rows[i]
                if i==j:
                    lead=delay
                if o==0x89:continue
                if i==wait:
                    release=delay-lead
                    if stop==len(rows):
                        closing=True
                        delay=0
                    continue
                if closing and (o,mode)==(64,1):
                    returned=True
                if (o,mode,v)==(3,0,[3]):
                    # A prefetch (SC40) may sit between the fade and its
                    # fence. Keep the outgoing set active all the way to
                    # black and suppress the default second map-exit fade.
                    delay=max(delay,fadeEnd)
                    if closing and n in (8,9):
                        actions.append([-delay-1,'screen',0,1])
                if closing and ((o,mode,v)==(3,0,[3]) or returned):
                    returned=True
                    if n in (DEPARTURE,7,22) and (o,mode)==(0x67,0):
                        require(v[0]>>16==0x10,'Missing handoff fade-in')
                        actions.append([-delay-1,'screen',v[0]&65535,0])
                    if at not in sounds:continue
                who=owner(v[0]) if v else 0
                def emit(*args):
                    actions.append([-delay-1 if closing else delay,*args])
                if at in masks:
                    emit(*masks[at])
                elif at in sounds:
                    emit(*sounds[at])
                elif at in polls:
                    require(j<i<wait,'Caravan poll outside its text window')
                    emit('wait-text',*polls[at])
                elif (o,mode,v)==(3,0,[0x10005]):
                    # Text confirmation and movement waits may overlap a
                    # camera path; wait only for its remaining live duration.
                    emit('wait-camera')
                    if i<j:delay+=1
                elif (o,mode)==(3,0) and v[0] in (0x10006,0x20006,0x40006):
                    emit({0x10006:'wait-motion',0x20006:'wait-path',0x40006:'wait-turn'}[v[0]],owner(v[1]))
                    if v[0]==0x20006:walking.discard(owner(v[1]))
                    delay+=1
                elif o==0x56 and mode in (0,16):
                    path=camera_path_command(dict(opcode=o,flags=mode,operands=v),'eye','target')
                    if path['op']=='position_keys' and path['integers']==[1,1] and len(path['numbers'])==4:
                        # One delayed key: capture the live eye/aim at launch.
                        emit('pan' if mode==0 else 'look',*path['numbers'])
                    else:
                        require(path['op']=='position_curve','Unexpected caravan camera track')
                        emit('eye' if mode==0 else 'aim',*path['numbers'])
                elif n!=DEPARTURE and (o,mode)==(0x51,0):
                    emit('camera-stop')
                elif (o,mode)==(0x67,0):
                    frames=v[0]&65535
                    require(v[0]>>16 in (0x10,0x13),'Unresolved scene fade')
                    emit('screen',frames,(v[0]>>16)&1)
                    fadeEnd=delay+frames
                elif (o,mode)==(0x47,0x43) or n==23 and (o,mode)==(0x47,0x42):
                    emit(*_camera(o,mode,v,hall if n==23 else walls))
                elif (o,mode)==(0x52,5):
                    emit(*_camera(o,mode,v,{}))
                elif o==0x59 and mode in (0x20,0x30,0x40,0x60,0x70,0xe0,0x38):
                    emit(*_camera(o,mode,v,{}))
                elif o==0x54 and mode in (0x40,0x41,0x42,0x43):
                    move,*args=_camera(o,mode&~2,v,{})
                    emit(move+'-linear' if mode&2 else move,*args)
                elif (o,mode)==(3,0) and v[0]==1:
                    frames=_float(v[1])
                    require(0<=frames<=3600 and frames.is_integer(),'Unexpected camera hold')
                    delay+=int(frames)
                elif who not in CAST and who not in PROPS:
                    continue
                elif (o,mode)==(0x28,0x0d):
                    require(who not in prepared,'Overwritten direct movement')
                    prepared[who]=_point_move(v)
                elif (o,mode)==(0x2a,1):
                    # SC28 only writes a point buffer. Calls and waits can
                    # intervene before SC2A actually starts it (501/22).
                    require(v[1:]==[0] and who in prepared,'Unresolved caravan path launch')
                    start=prepared.pop(who)
                    emit(*start)
                    if start[0]=='route':walking.add(who)
                elif (o,mode)==(0x2a,0x41):
                    emit(*_tether(v))
                elif o==0x2f and mode in (1,3) and v[1]&2 and n not in (6,7) and v[0] in (who,9900):
                    # Only follow the floor of an active set. A borrowed
                    # backdrop must never use the player's unrelated mesh;
                    # releasing a hidden double mustn't reset the live rig.
                    if v[2]&2 and v[2]!=0xfffff1ff and who not in grounded:
                        grounded.add(who)
                        emit('floor',who,1)
                    elif not v[2]&2 and who in grounded:
                        grounded.remove(who)
                        emit('floor',who,0)
                elif n!=DEPARTURE and o==0x22 and mode in (1,0x41,0x81) and v[0] in (who,9900):
                    # Without bit 6 SC22 still changes the root's render
                    # bit. Do not apply the hidden stand-in to its live rig.
                    if mode!=1 or who in muted:
                        if mode==0x81:muted.add(who)
                        else:muted.discard(who)
                        if who in PROPS and mode!=0x81:emit('show',who,PROPS[who])
                        else:emit('visible',who,int(mode!=0x81))
                elif n!=DEPARTURE and (o,mode)==(0x29,5) and who in walking:
                    emit('stop-route',who)
                    walking.discard(who)
                elif o==0x26 and mode in (7,0x27) and who in PROPS:
                    # Exchange the live grip, retaining the local placement
                    # preceding each request. 0x27 is the receiving hand.
                    emit(*_attach_prop(disc,CAST,v[1],mode&~0x20,v))
                elif (o,mode)==(0x27,0x11) and who in PROPS:
                    emit('detach',who)
                elif n==23 and (o,mode)==(0x30,0x33) and who==KNOCK:
                    # Both impacts request the same transient model at
                    # Ganz's right hand. Keep a separate motion owner.
                    require(len(v)==10 and not v[1] and v[2]==2,'Changed knock socket')
                    emit('show',who,PROPS[who])
                    emit(*_attach_prop(disc,CAST,v[2],7,[who,*v[2:7]]))
                    emit('place',who,0,*map(_float,v[7:]))
                elif (o,mode)==(0x32,1) and who in PROPS and v[1] in (0x20000,0x30000):
                    require(len(v)==3+int(v[1]>>16).bit_count() and v[2]>0,'Unexpected prop opacity')
                    first,final=(map(_float,v[3:]) if len(v)==5 else (1,_float(v[3])))
                    emit('fade',who,v[2],first,final)
                elif (o,mode)==(0x26,3) and who in CAST:
                    require(v[1] in PROPS,'Unknown caravan mount')
                    riders.add(who)
                    emit('attach',who,f'Actor/{v[1]}:0')
                elif (o,mode)==(0x27,1) and who in riders:
                    riders.remove(who)
                    emit('detach',who)
                elif (o,mode)==(0x30,0x31) and who in PROPS:
                    parent=owner(v[2])
                    require(v[1]==65536 and parent in PROPS and len(v)==6,'Unknown caravan hitch')
                    emit('show',who,PROPS[who])
                    if who in connected:
                        # A relative mark is not a parent link. These marks
                        # immediately follow the lead's absolute placement.
                        # Keep the cart in world space to pivot independently.
                        require(parent in poses and not any(v[3:5]) and _float(v[5])<0,
                                'Unexpected offset for connected actor')
                        x,y,z,yaw=poses[parent]
                        dz=_float(v[5])
                        emit('place',who,0,x+math.sin(yaw)*dz,y,z+math.cos(yaw)*dz)
                        emit('rotate',who,0,yaw,0)
                    else:
                        emit('attach',who,f'Actor/{parent}:0')
                        attached.add(who)
                        emit('place',who,0,*map(_float,v[3:]))
                        emit('rotate',who,0,0,0)
                elif (o,mode)==(0x30,0x81) and v[1] in (0,65536):
                    xyz=tuple(map(_float,v[2:]))
                    poses[who]=(*xyz,poses.get(who,(0,0,0,0))[3])
                    if who in PROPS:
                        emit('show',who,PROPS[who])
                        if who in attached:
                            emit('detach',who)
                            attached.remove(who)
                    emit('place',who,0,*xyz)
                elif (o,mode)==(0x2d,1) and v[1]==0x101c8 and who in poses:
                    angles=tuple(map(_float,v[5:]))
                    poses[who]=(*poses[who][:3],angles[1])
                    emit('rotate',who,*angles)
                elif (o,mode)==(0x32,1) and v[1] in (328,0x6000014a):
                    (hidden.discard if _float(v[-1]) else hidden.add)(who)
                elif n==DEPARTURE and (o,mode)==(0x32,1) and v[1]==0x40:
                    require(not v[2] and _float(v[-1]) in (0,1),'Unexpected stage visibility')
                    emit('visible',who,int(_float(v[-1])))
                elif o in (0x33,0x34):
                    service,values=facial_control(o,mode,v)
                    if who in CAST:
                        # 'face' already means face another actor (head aim).
                        emit('expression' if service=='face' else service,who,*values)
                    else:
                        # Generic initialization includes the cart and its
                        # mount. Neither has a character facial controller.
                        require(who in (1017,2083) and (service,values) in (
                            ('face',[0,7,22,0]),('eye_target',[0,0,0]),('eye_resume',[])),
                            'Unbound prop face control')
                elif o==45 and who in CAST:
                    if n in REPORT and v[1]&0x20f==0x20f:
                        require(mode==1 and not any(v[2:]),'Changed neutral head request')
                        emit('gaze',who,0,0,0,v[1]>>16,(v[1]>>4)&1)
                    elif (staged or n==DEPARTURE) and v[1]&0x200 and v[1]!=0x102c8:
                        # Pitch/yaw are optional. Never turn a pitch-only
                        # request into a yaw, or a timed look into a hold.
                        axes=v[1]>>6&3
                        span=v[1]>>16
                        smooth=v[1]>>4&3
                        require(smooth<=1 and not any(v[2:2+axes.bit_count()]),'Unresolved look offset')
                        if mode==1 and v[1]&15==8:
                            values=iter(map(_float,v[2+axes.bit_count():]))
                            pitch,yaw=(next(values) if axes&bit else 0 for bit in (1,2))
                            emit('gaze',who,0,pitch,yaw,span,smooth)
                        else:
                            require(mode==3 and v[1]&15==1 and owner(v[-1]) in CAST,'Unknown aim owner')
                            emit('gaze',who,owner(v[-1]),0,0,span,smooth)
                    elif staged and v[1]==0x10088:
                        require(mode==1 and not v[2],'Unexpected immediate yaw')
                        emit('rotate',who,0,_float(v[3]),0)
                    elif v[1] in (0x11098,0x10098) or (staged or n==DEPARTURE) and v[1]&65535 in (0x1091,0x91,0x99):
                        if who not in rates:
                            body=scene_model(disc,disc.resource(5),who,CAST[who])
                            rates[who]=rcad_turn_rate(unpack_asset(member(body,0)))
                        speed,blend=map(_float,v[3:5]) if len(v)==6 else (rates[who],0)
                        if mode==3:
                            require(owner(v[-1]) in CAST and not v[2],'Unknown body target')
                            emit('turn-to',who,owner(v[-1]),speed,blend,v[1]>>16)
                        else:emit('turn',who,speed,blend,_float(v[-1]))
                    elif mode==3 and v[1]&0x200 and owner(v[-1]) in CAST:
                        emit('face',who,owner(v[-1]))
                    elif mode==1 and v[1] in (0x10298,0x102d8,0x102c8):
                        emit('head',who,_float(v[-2]),_float(v[-1]))
                elif at in linked:
                    kind,parts=linked[at]
                    if kind=='route':
                        require(who not in prepared,'Overwritten caravan path')
                        prepared[who]=('route',who,parts[0])
                    else:
                        (who,model,bank,clip),req=parts
                        if who in PROPS and (req['root_translation'] or req['root_rotation']) and not _prop_travel(disc,who,bank,clip):
                            req=dict(req,root_translation=False,root_rotation=False)
                        emit('clip',who,f'cast/{who}/{model}/event-{bank:04x}/{clip}',int(req['replace']),
                             req['repeats'],int(req['root_translation']),int(req['root_rotation']),
                             req['first'],req['last'],req['speed'],req['blend'])
                elif n in REPORT and o==0x23 and v[2]>>24==1:
                    from native_motion_requests import direct_request
                    req=direct_request(dict(opcode=o,flags=mode,operands=[who,*v[1:]]),locomotion=True)
                    emit('clip',who,f'cast/{who}/{CAST[who]}/base/{req["clip"]}',int(req['replace']),
                         req['repeats'],int(req['root_translation']),int(req['root_rotation']),
                         req['first'],req['last'],req['speed'],req['blend'])
                elif o==0x23 and v[2] in (1,3):
                    # Confirm can beat a route to its end. An idle request
                    # must not remove root translation while the same route
                    # still owns a subsequent wait-path fence.
                    if v[2]==1 and who in walking:
                        edge=next((x for p,k,b,x in rows if p>at and
                                   ((k==3 and b==0 and x[0]==0x20006 and owner(x[1])==who)
                                    or (k in (0x28,0x29,0x30) and x and owner(x[0])==who))),None)
                        if edge and edge[0]==0x20006:continue
                    blend=(_float(v[3]),) if n in (6,7) and mode==3 else ()
                    emit('state-blend' if blend else 'state',who,f'cast/{who}/{CAST.get(who,PROPS.get(who))}',v[2],v[1]&1,(v[1]>>1)&1,(v[1]>>2)&1,*blend)
            visible={a:p for a,p in poses.items() if a in CAST and (a not in hidden or a==1)}
            require(1 in visible,f'Missing caravan leader in {n}/{pc:x}')
            active=set(visible)|loaded
            result=[[0,'timeline']]
            for action in actions:
                if action[1] in ('expression','eye_target','eye_resume','eye_track'):
                    require(action[2] in visible,'Face control on missing staged character')
                if action[1]=='show':
                    active.add(action[2])
                    loaded.add(action[2])
                if action[1] in ('visible','stop-route','place','rotate','clip','state','state-blend','route','head','turn','face','wait-motion','wait-turn','wait-path') and action[2] not in active:continue
                if action[1] in ('gaze','turn-to','face') and (action[2] not in active or action[3] and action[3] not in active):continue
                result.append(action)
            if closing:tail=max(1,delay)
            for _,key in requests:
                yield cue(n,key),visible,lead,release,tail,result
        require(not prepared,'Caravan path was never launched')


def append(disc,branch):
    from iso_mine_events import battles
    from iso_mission_script import field_triggers
    from iso_earth_story import _dispatch
    area,contact,family,event,guard,=next(field_triggers(disc,13))
    _,_,setup,_,_=next(r for r in battles(disc) if r[2]['event_file']==family)
    arrival=_dispatch(disc,546,0)
    require(arrival==(246,501,8),'Changed capital gate event')
    for n in CARAVAN:
        rows,_=source(disc,n)
        dest,point,hour,flags,shifts,party,pose=_terminal(rows,family)
        cues=[cue(n,w[0]) for _,op,_,w in playback(n,rows) if op==0x89]
        require(party is None and all(bank==(0,5) for bank in shifts.values()),
                'Changed caravan roster')
        if n==event:
            require(dest==41 and guard==245 and rows[-2][1:]==(10,2,[]),'Missing caravan battle')
            branch(area,contact,0,{guard:1},cues,{guard:0})
        elif n==setup['event_script']:
            require((dest,point)==(area,1) and flags[arrival[0]]==1,'Changed caravan victory')
            branch(0,setup['opaque_final'],0,{},cues,flags)
        elif n==arrival[-1]:
            require(rows[-2][1:]==(1,1,[9]) and dest==160,'Changed courtyard transfer')
            branch(546,0,0,{arrival[0]:1,220:0},cues,{**flags,arrival[0]:0,COURT:1},transfer=(dest,1))
        elif n==9:
            require(rows[-2][1:]==(1,1,[22]) and dest==173,'Changed castle transfer')
            branch(160,0,0,{COURT:1},cues,{**flags,COURT:0,HALL:1},transfer=(dest,point))
        else:
            require(dest==173 and flags[248] and not flags[246],'Changed report milestone')
            branch(dest,0,0,{HALL:1},cues,{**flags,HALL:0})

