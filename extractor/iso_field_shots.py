"""Lower field-directed scenes. A wait for a window is NOT a camera cut.

The field event table controls choices/journal updates and transfers. This
module owns the camera, prop, audio and character tracks between those waits.
"""
import math
import struct

from iso_earth_story import _event, _float, CUE_BASE, STORY
from native_scene_assets import require
from native_motion_requests import direct_request
from native_story_assets import literal_camera_pose, camera_parameter_command, camera_tween_command
from radiata_archive import member, unpack_asset


def actor(raw):
    # 400/1 loads one instance of each character per scene. The exterior
    # Ridley double is not the active party member in this field state.
    require(raw in (1,9900,202,210,211,0x10003),'Unexpected actor in pub cut')
    return 1 if raw==9900 else raw & 65535


def cast_changes(rows, alias=lambda n: n):
    """EVD 39 maintains a list of permitted instances, not a spawn list.

    Resolve event aliases only after adding/removing raw handles. A release
    of one double need not remove the other from a shared field rig.
    """
    permitted = set()
    previous = ()
    for pc,op,flags,words in rows:
        if op != 0x39:
            continue
        require(len(words)==flags&31 and all(n&65535 and 0<n<0x1000000 for n in words),
                'Invalid field cast command')
        if flags&128:
            if words:
                permitted.difference_update(words)
            else:
                permitted.clear()
        else:
            permitted.update(words)
        current = tuple(sorted({alias(n) for n in permitted}))
        if current != previous:
            yield pc, ('cast-list',len(current),*current)
            previous = current


def _sequence(disc):
    rows,_=_event(disc,400,1)
    maps=[i for i,(_,op,f,w) in enumerate(rows) if (op,f)==(0x40,1)]
    require([rows[i][-1] for i in maps]==[[31],[20]], 'Pub transfer changed')
    return rows[maps[0]:]


def _path_key(pc):
    return f'field/400/1/route/{pc}'


def _bindings(rows):
    loads={}
    for pc,op,f,w in rows:
        if (op,f)==(0x20,1) and w[1]==0x21:
            loads[actor(w[0])]=(w[2]&255,w[3]&65535)
        elif op in (0x23,0x28):
            who=actor(w[0])
            model,bank=loads[who]
            if op==0x28:
                yield pc,'route',(_path_key(pc),f'Actor/{who}:0',f'cast/{who}/{model}',
                                  f'Scenes/Earth/Movement/event-1/route-{pc}.waypoints')
            elif w[2]>>24:
                req=direct_request(dict(opcode=op,flags=f,operands=[who,*w[1:]]),locomotion=True)
                require(req['bank_slot']==3, 'Unexpected cast bank selector')
                yield pc,'clip',((who,model,bank,req['clip']),req)
            else:
                require(w[2] in (1,3) and w[1]<8 and len(w)==3, 'Unknown scene locomotion')
                yield pc,'state',(who,f'cast/{who}/{model}',w[1],w[2])


def links(disc):
    direct=set()
    routes=[]
    for _,kind,parts in _bindings(_sequence(disc)):
        if kind=='route':routes.append(parts)
        elif kind=='clip':direct.add(parts[0])
    return direct,routes


def assets(disc):
    """Exact installer inputs added or refreshed by this shot binding."""
    clips,routes=links(disc)
    return {STORY,'Config/escort-cast-motions.txt','Config/escort-waypoints.txt',
            *(r[3] for r in routes),
            *(f'Scenes/Escort/Motions/actor-{a:04d}/model-{m:02d}/event-{bank:04x}-{clip:03d}.rmotion'
              for a,m,bank,clip in clips)}


def _audio(rows):
    """Resolve the event's bank slots before lowering the timed commands."""
    banks={0:0}
    prepared={}
    for pc,op,f,w in rows:
        if op==0x74:
            require(f==9 and len(w)==1 and w[0], 'Unexpected field sound bank')
            banks[f]=w[0]
        elif (op,f)==(0x75,0x41):
            # The fourth operand of a common actor-bound effect is the
            # sound emitter, NOT a stereo pan. Preserve both knock triggers
            # and let the native mixer follow the actor under the camera.
            require(len(w)==4 and w[0]==0x600000 and w[2]<=127 and
                    (1<=w[3]<=304 or w[3]==9900),'Unknown field sound actor')
            yield pc,('sound-actor',0,w[1],w[2],1 if w[3]==9900 else w[3])
        elif op==0x75:
            require(not f and len(w)==4 and w[0]&0xfff0ffff==0x200000 and
                    (w[0]>>16&15) in banks and max(w[2:])<=127,'Unknown field effect')
            yield pc,('sound',banks[w[0]>>16&15],*w[1:])
        elif op==0x70:
            require(f<3 and len(w)==2 and not w[1] and w[0]>>16<=32767,'Unknown field track')
            prepared[f]=(w[0]&65535,w[0]>>16)
        elif op==0x71:
            require(not w and (f in prepared or f==0),'Unprepared event music')
            # Field channel zero was prepared by the destination map itself.
            yield pc,('music',f,*prepared[f]) if f in prepared else ('field-music',)
        elif op==0x72:
            require(f<3 and len(w)==1 and w[0]<=65535,'Unexpected field music stop')
            yield pc,('music-stop',f,w[0])


def camera_vibration(op, mask, words):
    """Decode the two independent camera/target oscillators (US 2d5fb0).

    Word 1 is a tagged union: a float duration, an integer wrap count or
    unused. Do not reinterpret cycle counts as subnormal time intervals.
    """
    import math
    require(mask in (1,2,3),'Unsupported vibration channel mask')
    if op==0x58:
        require(not words,'Unexpected camera vibration clear arguments')
        return ('shake-clear',mask)
    require(op==0x57 and len(words)==8,'Unexpected camera vibration payload')
    attr,span,*values=words
    mode=attr>>8
    require(mode in (0,1,2) and attr&7 and (mode!=2 or not span),'Unsupported vibration flags')
    lifetime=_float(span) if not mode else span
    params=[_float(v) for v in values]
    freq,df,level,dl,noise,probability=params
    require(all(math.isfinite(v) for v in params) and noise==probability==0 and
            0<abs(freq)<=6.2831855 and abs(df)<=1 and max(abs(level),abs(dl))<=65535 and
            (df==dl==0 if mode==2 else 0<lifetime<=4096),'Unsupported vibration envelope')
    return ('shake',mask,attr,lifetime,*params)


def audio_events(disc):
    tracks=set()
    effects=set()
    for _,action in _audio(_sequence(disc)):
        if action[0]=='music' and action[2]:tracks.add(action[2])
        elif action[0] in ('sound','sound-actor'):effects.add(action[1:3])
    return tracks,effects


def pub_assets(disc):
    """The installed escort scene, tables and media affected by the prop/audio pass."""
    from iso_story_tables import field_effect_path, track_path
    tracks,effects=audio_events(disc)
    return {STORY,'Scenes/Escort/scene.rscene','Config/escort-models.txt',
            'Config/escort-scene-textures.txt','Config/escort-world.txt','Config/escort-audio.txt',
            'Textures/Mission/actor-02212-model-01/material-00000780.png',
            *(track_path('escort',n) for n in tracks),
            *(field_effect_path(owner,n) for owner,n in effects)}


def _dialogue_polls(rows):
    """Background timer 1100: poll busy flag 1101 until ack or deadline.

    The ordinary first interval is already a blocking delay in the stream.
    Remaining intervals count only while this window is still open.
    """
    for i,(pc,op,f,w) in enumerate(rows):
        if (op,f)!=(3,0x40):continue
        after=rows[i+1:i+7]
        require(len(after)==6 and len(w)==2 and w[0]==1 and
                after[0][1:3]==(3,0) and len(after[0][-1])==2 and after[0][-1][0]==1 and
                [r[1:] for r in after[1:]]==[(2,0,[0x2000006,1100,0]),(3,0x80,[4]),
                    (2,0,[0x82fffff6,1101,0]),(3,0xc0,[1,0x3f800000]),(15,0,[])],
                f'Unresolved dialogue timeout at {pc:x}')
        total,period=_float(w[1]),_float(after[0][-1][1])
        require(total.is_integer() and period.is_integer() and 0<period<total<=3600 and
                total%period==0,'Invalid field poll duration')
        yield after[1][0],(int(total-period),int(period))


def _camera(op, f, w, wall):
    command=dict(opcode=op,flags=f,operands=w)
    if op==0x52:
        pose=literal_camera_pose(command)
        return ('cut',*pose['position'],*pose['target'])
    if op==0x59:
        lens=camera_parameter_command(command,'StoryCamera')
        return ('lens',*lens['integers'],*lens['numbers'])
    if op==0x54:
        tween=camera_tween_command(command,'StoryCamera','StoryAim')
        require(tween['op']=='position_keys','Missing field camera duration')
        return ('pan' if f==0x40 else 'look',*tween['numbers'])
    require(op==0x47 and f in (0x42,0x43) and len(w)==4,'Unknown wall policy')
    name=struct.pack('<4I',*w).split(b'\0')[0].decode('ascii')
    return ('wall',wall[name],int(not f&1))


def _body_yaw(words):
    # A fixed-target EVD turn adds the enabled axis offset to the requested
    # angle. A return turn may reuse the same target with a nonzero offset.
    require(words[1] in (0x10098,0x11098,0x110a8) and
            len(words)==(6 if words[1]&0x1000 else 4),'Unexpected field turn')
    offset,target=_float(words[2]),_float(words[-1])
    require(math.isfinite(offset) and math.isfinite(target),'Invalid field turn angle')
    return math.remainder(offset+target,math.tau) if offset else target


def _meeting_routes(rows):
    # Both walks frame the handoff. The second cut changes only after
    # the return path completes; the next speech is not its start marker.
    models={w[0]:w[2]&255 for _,o,f,w in rows if (o,f)==(0x20,1) and w[1]==0x21}
    for i,(pc,o,f,w) in enumerate(rows):
        if o!=0x28:continue
        who=w[0]
        require(f==3 and who==2 and rows[i+1][1:]==(0x2a,1,[who,0]),'Unknown meeting path')
        yield (f'field/501/4/route/{pc}',f'Actor/{who}:0',f'cast/{who}/{models[who]}',
               f'Scenes/Escort/Movement/event-4/route-{pc}.waypoints')


def meeting_routes(disc):
    return list(_meeting_routes(_event(disc,501,4)[0]))


def _meeting_motions(rows):
    """Resolve dialogue gestures, the held pickup and both handoff actors.

    The field stage supplies the initial idles. Subsequent 23 requests can
    replace the live motion or queue an idle behind a one-shot, even during
    a dialogue poll. Keep these separate from the director's wait fences.
    """
    loads={}
    speaking=False
    for pc,op,f,w in rows:
        if (op,f)==(0x20,1) and w[1]==0x21:
            loads[w[0]]=(w[2]&255,w[3]&65535)
        if op==0x89:speaking=True
        if speaking and op==0x21:break
        if not speaking or op!=0x23:continue
        owner,policy,motion=w[:3]
        require(owner in loads,'Meeting gesture without an active cast model')
        model,bank=loads[owner]
        if w[2]>>24:
            req=direct_request(dict(opcode=op,flags=f,operands=w),locomotion=True)
            require(req['bank_slot']==3,'Unexpected meeting bank selector')
            yield pc,(owner,model,bank,req['clip']),req
        else:
            require(motion==1 and policy<8 and (f,len(w)) in ((1,3),(3,4)),
                    'Unsupported meeting locomotion')
            blend=(_float(w[3]),) if f&2 else ()
            require(not blend or 0<blend[0]<=255,'Invalid meeting state blend')
            yield pc,None,('state-blend' if blend else 'state',owner,f'cast/{owner}/{model}',
                           motion,policy&1,(policy>>1)&1,(policy>>2)&1,*blend)


def meeting_links(disc):
    rows,_=_event(disc,501,4)
    clips={key for _,key,_ in _meeting_motions(rows) if key}
    return clips,list(_meeting_routes(rows))


def _meeting_audio(rows):
    # 74/1f is the dialogue bank. Do not feed it to the SFX mixer.
    return _audio(r for r in rows if r[1]==0x75 or (r[1]==0x74 and r[2]!=0x1f))


def meeting_effects(disc):
    rows,_=_event(disc,501,4)
    return {action[1:3] for _,action in _meeting_audio(rows)}


def _attach_prop(disc,models,who,flags,words):
    from iso_scripts import node_bindings
    from iso_scenes import model as character_model
    require(flags==7 and len(words)==6 and who in models,'Unknown field prop joint')
    model=models[who]
    name=struct.pack('<4I',*words[2:]).split(b'\0')[0].decode('ascii')
    data=character_model(disc,disc.resource(5),who,model)
    nodes=node_bindings(unpack_asset(member(data,1)),f'Actor/{who}:0/Model/{model}')
    require(name and name in nodes,'Missing field prop socket')
    return ('attach',words[0],nodes[name])


def _clip(key,req):
    who,model,bank,n=key
    return ('clip',who,f'cast/{who}/{model}/event-{bank:04x}/{n}',int(req['replace']),
            req['repeats'],int(req['root_translation']),int(req['root_rotation']),
            req['first'],req['last'],req['speed'],req['blend'])


def meeting_shots(disc):
    """501/4: keep the running camera between lines and across dialogue polls."""
    from iso_scripts import node_bindings
    rows,_=_event(disc,501,4)
    walls=node_bindings(unpack_asset(member(disc.resource(206+22),3)),'Map/22')
    masks=dict(cast_changes(rows,lambda n: 1 if n==9900 else n))
    polls=dict(_dialogue_polls(rows))
    routes=iter(_meeting_routes(rows))
    motions={pc:_clip(key,request) if key else request for pc,key,request in _meeting_motions(rows)}
    audio=dict(_meeting_audio(rows))
    models={w[0]:w[2]&255 for _,op,f,w in rows if (op,f)==(0x20,1) and w[1]==0x21}
    props={w[0]:w[2]&255 for _,op,f,w in rows if (op,f)==(0x20,1) and w[1]==1}
    require(props=={2072:1},'Unregistered meeting prop')
    actions=[[0,'timeline']]
    cue=lead=None
    elapsed=pages=0
    for pc,op,f,w in rows:
        def emit(*args):
            actions.append([elapsed,*args])
        if pc in masks:
            emit(*masks[pc])
        elif op==0x89:
            require(cue is None and f==4 and w==[pages],'Changed meeting dialogue order')
            cue=CUE_BASE+4*128+w[0]
            lead=elapsed
        elif (op,f)==(3,0):
            if w[0]&65535==4:
                require(cue is not None and w in ([4],[0x1e0004]),'Unexpected meeting text wait')
                yield cue,lead,elapsed-lead,0,actions
                pages+=1
                if pc==0x27f4:
                    require(pages==22 and next(routes,None) is None,'Missing meeting close')
                    return
                actions=[[0,'timeline']]
                cue=lead=None
                elapsed=0
            elif w[0]==1:
                duration=_float(w[1])
                require(duration.is_integer() and 0<duration<=3600,'Invalid meeting delay')
                elapsed+=int(duration)
            elif w[0]==0x20006:
                require(w[1:]==[2],'Unexpected meeting path owner')
                emit('wait-path',w[1])
                if cue is None:elapsed+=1
            elif w[0]==0x10006:
                require(w[1:] in ([163],[2]),'Unknown meeting gesture')
                emit('wait-motion',w[1])
                if cue is None:elapsed+=1
            else:
                require(not pages and w in ([0x400002],[0x180002],[0x200002]),
                        'Unresolved meeting wait')
        elif pc in polls:
            require(cue is not None,'Poll outside meeting dialogue')
            emit('wait-text',*polls[pc])
        elif pc in motions:
            emit(*motions[pc])
        elif pc in audio:
            emit(*audio[pc])
        elif op in (0x52,0x54,0x59,0x47):
            emit(*_camera(op,f,w,walls))
        elif op==0x28:
            emit('route',w[0],next(routes)[0])
        elif pages and op==0x29:
            require(f==5 and w==[2],'Unexpected meeting walk cancellation')
            emit('stop-route',w[0])
        elif op==0x22 and w[0] in props:
            require(f==0x41 and len(w)==1,'Unexpected meeting prop visibility')
            emit('show',w[0],props[w[0]])
        elif op==0x26:
            require(w[0] in props,'Unbound meeting prop')
            emit(*_attach_prop(disc,models,w[1],f,w))
        elif pages and (op,f)==(0x30,0x81):
            require(len(w)==5 and (w[0] in (2,163) and w[1]==0x10000 or
                                   w[0] in props and not w[1]),'Unexpected meeting reposition')
            emit('place',w[0],0,*map(_float,w[2:]))
        elif pages and (op,f)==(0x2d,1) and (w[0] in (2,163) or w[0] in props):
            if w[1]==0x101c8:
                require(len(w)==8 and not any(w[2:5]),'Unexpected meeting rotation')
                emit('rotate',w[0],*map(_float,w[5:]))
            elif w[1]==0x11098:
                emit('turn',w[0],*map(_float,w[3:5]),_body_yaw(w))
            else:raise ValueError(f'Unknown meeting rotation {pc:x}')
    raise ValueError('Missing meeting camera release')


def shots(disc):
    from iso_scripts import node_bindings
    from iso_scenes import model as character_model
    from native_combat_locomotion_graphs import rcad_turn_rate
    rows=_sequence(disc)
    wall=node_bindings(unpack_asset(member(disc.resource(237),3)),'Map/31')
    bindings={pc:(kind,parts) for pc,kind,parts in _bindings(rows)}
    audio=dict(_audio(rows))
    masks=dict(cast_changes(rows,lambda n: 1 if n==9900 else n))
    polls=dict(_dialogue_polls(rows))
    models={actor(w[0]):w[2]&255 for _,op,f,w in rows if (op,f)==(0x20,1) and w[1]==0x21}
    props={w[0]:w[2]&255 for _,op,f,w in rows if (op,f)==(0x20,1) and w[1]==1}
    require(props=={2212:1},'Unregistered field prop')
    rates={}
    actions=[[0,'timeline']]
    lead=cue=release=None
    elapsed=0
    for pc,op,f,w in rows:
        def emit(kind,*args):
            actions.append([elapsed if release is None else -elapsed-1,kind,*args])
        if (op,f)==(0x40,1) and release is not None:
            yield cue,lead,release,elapsed,actions
            actions=[[0,'timeline']]
            lead=cue=release=None
            elapsed=0
        elif pc in masks:
            emit(*masks[pc])
        elif op==0x89:
            require(cue is None,'Multiple text starts in one field shot')
            cue=0x520100+w[0]
            lead=elapsed
        elif (op,f)==(3,0):
            if w[0]==4:
                require(cue is not None,'Missing scene dialogue')
                if pc==0x2210: # indoor departure continues before the map change
                    release=elapsed-lead
                else:
                    if pc==0x29dc:
                        # Last turn's completion follows the final acknowledgement.
                        emit('wait-turn',1)
                    yield cue,lead,elapsed-lead,0,actions
                    if pc==0x29dc:return
                    actions=[[0,'timeline']]
                    lead=cue=None
                elapsed=0
            elif w[0]==1:
                delay=_float(w[1])
                require(delay.is_integer() and 0<=delay<=3600,'Unexpected field shot delay')
                elapsed+=int(delay)
            elif w[0] in (0x10006,0x20006,0x40006):
                emit({0x10006:'wait-motion',0x20006:'wait-path',0x40006:'wait-turn'}[w[0]],actor(w[1]))
                # Distinguish a wait before speech from one on its first tick.
                if lead is None:elapsed+=1
        elif pc in polls:
            require(lead is not None and release is None,'Poll outside an active window')
            emit('wait-text',*polls[pc])
        elif pc in audio:
            emit(*audio[pc])
        elif pc in bindings:
            kind,parts=bindings[pc]
            if kind=='route':
                emit('route',actor(w[0]),parts[0])
            elif kind=='state':
                who,path,policy,state=parts
                emit('state',who,path,state,policy&1,(policy>>1)&1,(policy>>2)&1)
            else:
                emit(*_clip(*parts))
        elif op in (0x52,0x59,0x47):
            emit(*_camera(op,f,w,wall))
        elif op==0x22 and w[0] in props:
            require(f==0x41 and len(w)==1,'Unexpected field prop visibility')
            emit('show',w[0],props[w[0]])
        elif op==0x26 and w[0] in props:
            emit(*_attach_prop(disc,models,actor(w[1]),f,w))
        elif op==0x27 and w[0] in props:
            require(f==0x11 and len(w)==1,'Unknown field prop release')
            emit('detach',w[0])
        elif op in (0x30,0x2d):
            prop=w[0] in props
            who=w[0] if prop else actor(w[0])
            if op==0x30:
                require(f==0x81 and len(w)==5 and (w[1]==0x10000 or
                        prop and (not w[1] or w[1]>>16==1)), 'Unexpected field placement')
                emit('place',who,w[1]&65535,*map(_float,w[2:]))
            elif w[1]==0x101c8:
                emit('rotate',who,*map(_float,w[5:]))
            elif prop and w[1]==0x111d8:
                require(f==1 and len(w)==10 and not any(w[2:5]+[w[7],w[9]]),
                        'Unknown prop turn axes')
                emit('turn',who,_float(w[5]),_float(w[6]),_float(w[8]))
            elif w[1] in (0x10098,0x11098,0x110a8):
                # The first nonzero blend starts at the selected model's
                # actual rate, not at pi (a full spin before the blend).
                require(f==1,'Unexpected turn')
                yaw=_body_yaw(w)
                if who not in rates:
                    data=character_model(disc,disc.resource(5),who,models[who])
                    rates[who]=rcad_turn_rate(unpack_asset(member(data,0)))
                    if w[1]&0x1000 and w[4]:
                        emit('turn-rate',who,rates[who])
                rate,blend=map(_float,w[3:5]) if w[1]&0x1000 else (rates[who],0)
                emit('turn',who,rate,blend,yaw)
            elif w[1]==0x102d1:
                emit('face',who,actor(w[-1]))
            elif w[1] in (0x102c8,0x10298,0x102d8):
                emit('head',who,_float(w[-2]),_float(w[-1]))
            else:raise ValueError(f'Unknown field actor rotation {pc:x}')
    raise ValueError('Truncated field scene')
