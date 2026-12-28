"""Compile mine field triggers from map scripts and original event packets."""
import struct

from export_native_field_mesh import export
from field_event_reader import commands, raw_page
from native_scene_assets import require
from radiata_archive import member, unpack_asset
from map_surface_reader import _surfaces


def _notice_runs(packet, letters):
    """A notice uses speaker zero (no name strip) and one wait per window."""
    from iso_earth_story import _decode_packet
    windows = packet.count(b'\x0e\x20\0\0')
    require(packet[4:8] == bytes(4) and 0 < windows <= 8 and
            packet.count(b'\x0e\x4e\0\0\0\0') == windows, 'Unknown mine notice owner')
    # RMF expects an actor table; supply the neutral layout owner without a
    # portrait. Preserve line anchors, colours, dimensions and wait policies.
    packet = (packet[:4] + struct.pack('<II', 1, 0) + packet[8:])
    packet = packet.replace(b'\x0e\x20\0\0', b'\x0e\x20\x01\0')
    packet = packet.replace(b'\x0e\x4e\0\0\0\0', b'\x0e\x4e\x01\0\x01\0')
    tokens = _decode_packet(packet, letters)
    starts = [i for i, token in enumerate(tokens) if token['op'] == 'glyph_run']
    require(len(starts) == windows and starts[0] == 0 and tokens[-1]['op'] == 'end',
            'Unknown mine notice page sequence')
    for start, stop in zip(starts, [*starts[1:], len(tokens)-1]):
        run = tokens[start:stop]
        speeds = [i for i, token in enumerate(run) if token['op'] == 'text_speed']
        require(run[-1]['op'] == 'wait' and len(speeds) == 2 and run[speeds[1]]['value'] == 0 and
                not any(t['op'] == 'text' for t in run[:speeds[1]]), 'Unknown mine notice wait')
        del run[speeds[0]]  # overridden before the first glyph
        yield [*run, tokens[-1]]


def append_notices(disc, letters, names, bind, branch, interactions=None):
    """Use the regular field branch player for confirm-only KODS contacts."""
    for area in (20, 30, 441, 444):
        data = disc.resource(206+area)
        tasks = unpack_asset(member(data, 2))
        text = unpack_asset(member(data, 6))
        _, surfaces = _surfaces(export(data, area))
        for contact in sorted(surfaces):
            if not 256<=contact<32768:
                continue
            task = contact & 255
            rows = list(commands(member(tasks, task)))
            if area==30:
                # 30/99 only places the quest bottle when a later job
                # is active. Do not synthesize the item on the first trip.
                require(rows[0][-1]==[0xe000068,0x6408af,0] and rows[1][-1]==[1989,1] and
                        any(o==0x1b and w==[0x70018,0x103c7] for _,o,_,_,w in rows),
                        'Changed conditional bottle')
                rows=rows[2:]
            require(rows[0][1:3] == (5, 0x88) and rows[1][-1] == [0x20000, 4] and
                    rows[2][1:3] == (5, 0x89), 'Unknown mine notice activation')
            page, = [w[0] for _, op, mode, _, w in rows if (op, mode) == (0x89, 0x86)]
            packet=raw_page(text,page)
            if area==30:
                from iso_earth_story import _decode_packet
                tokens=_decode_packet(packet,letters)
                starts=[i for i,t in enumerate(tokens) if t['op']=='glyph_run']
                require(len(starts)==3 and [t['actor']['character'] for t in tokens if t['op']=='speaker']==[1]*3,
                        'Changed bottle inspection')
                cues=[bind(0xa100+i,names[1],tokens[j:k]+[tokens[-1]])
                      for i,(j,k) in enumerate(zip(starts,starts[1:]+[len(tokens)-1]))]
            else:
                slot = (0xa000 if area==20 else 0x8000+(area-440)*256)+(task-100)*8
                cues=[bind(slot+i,'-',run) for i,run in enumerate(_notice_runs(packet,letters))]
            branch(area,contact,0,{1989:0} if area==30 else {},cues)
            yaw,={w[3] for _,op,mode,_,w in rows if (op,mode)==(0x2d,1) and w[:3]==[9900,0x10098,0]}
            if interactions is not None:
                interactions.append(f'{area} {contact} {struct.unpack("<f",struct.pack("<I",yaw))[0]}')
    _discovery(disc, names, bind, branch)


def _discovery(disc, names, bind, branch):
    """Map 467's ordinary discovery, not the boss or subsequent job.

    The captain's visit does not grant this event. In particular the flag
    writes in 802's chapter selector are not normal field initialization.
    """
    from iso_earth_story import _event, _rows
    task = {pc: (op, mode, w) for pc, op, mode, _, w in _rows(disc, 467, 0)}
    checks = {}
    # Branch-if-equal skips the event when true, branch-if-not-equal skips
    # it when false. Exclude the higher priority boss dispatch before testing
    # the independent one-shot. Bank 0 encodes (width - 1) above
    # the first flag; zero means every bit in that range is clear.
    for pc, operand, source, value in (
            (0x0c, 0x010000c0, 220, 1), (0x1c, 0x81000009, 821, 1),
            (0x54, 0x81000012, 0x20305, 0), (0x64, 0x0100000e, 826, 1),
            (0x74, 0x81000009, 820, 1)):
        require(task[pc] == (2, 0, [operand, source, value]), 'Changed mine discovery predicate')
        expected = value if pc != 0x1c and operand >> 31 else 1-value
        width = 1 + (source >> 16)
        require(width == 1 or expected == 0, 'Unsupported packed discovery predicate')
        for offset in range(width):
            checks[(source & 65535) + offset] = expected
    require(task[0x2c] == (6, 0, [413]) and task[0x44] == (4, 1, [2]) and
            task[0x84] == (6, 0, [413]) and task[0x8c] == (16, 0, [820]) and
            task[0x9c] == (4, 1, [1]) and task[0xc0] == (6, 0, [429]),
            'Changed mine dispatch precedence')
    rows, packets = _event(disc, 413, 1)
    # Ignore the alternate debug setups above the normal event entry.
    selected = [w[0] for pc, op, mode, w in rows if pc >= 0x2dc and (op, mode) == (0x89, 4)]
    writes = {w[0] & 65535: w[0] >> 16 for pc, op, mode, w in rows
              if 0x638 <= pc < 0x648 and (op, mode) == (16, 0)}
    require(selected == [0, 1, 2] and writes == {820: 0, 826: 1}, 'Changed mine discovery sequence')
    cues = []
    for page in selected:
        run = packets[page]
        actor, = [t['actor']['character'] for t in run if t['op'] == 'speaker']
        require(actor == 1, 'Unexpected mine discovery speaker')
        cues.append(bind(0x9000+page, names[actor], run))
    branch(467, 0, 0, checks, cues, writes)


def _script(disc, family, event):
    # Read just the executed RMF pages. The packet also contains alternate
    # setup and development text which is not part of this dispatch.
    from iso_dialogue import events
    packet = unpack_asset(member(events(disc, disc.resource(5), family), event))
    return list(commands(member(packet, 0))), member(packet, 1)


def _dispatch(disc, area, pc):
    """Task 0 checks a latch, loads an event bank, consumes it and calls a script."""
    from iso_earth_story import _rows
    task = {p:(o,f,w) for p,o,f,_,w in _rows(disc, area, 0)}
    guard = task[pc][2][1]
    require(task[0xc][2][1:] == [220,1] and task[pc]==(2,0,[0x81000009,guard,1])
            and task[pc+16][:2]==(6,0) and task[pc+24]==(16,0,[guard])
            and task[pc+32]==(3,0,[0x1000002]) and task[pc+40][:2]==(4,1)
            and task[pc+48]==(0,0,[]), 'Changed mine startup dispatch')
    return guard, task[pc+16][2][0], task[pc+40][2][0]


def battles(disc):
    """Event battles do not own a wandering field actor or a respawn slot."""
    from iso_earth_story import _rows
    from native_combat_assets import battle_character, battle_setup
    for area,pc in ((454,0x1c),(467,0x1c),(467,0xb0)):
        guard, family, event = _dispatch(disc, area, pc)
        rows, _ = _script(disc, family, event)
        arena, = [w[1] for _,o,f,_,w in _rows(disc, area, 0) if (o,f)==(0x4c,0) and w[0]==8]
        setup, = [battle_setup(dict(opcode=o,flags=f,operands=w)) for _,o,f,_,w in rows if o==0x16]
        cast = [battle_character(dict(opcode=o,flags=f,operands=w)) for _,o,f,_,w in rows if o==0x17]
        party = [1,9902,9903,9904] if family==413 else list(range(9901,9906))
        require(setup['map']==65535 and setup['event_file']==family and setup['event_script']
                and setup['finish_checks']==[{'slot':0,'preset':8 if family==413 else 12,'parameter':0}]
                and [(a['actor'],a['entry_half0']) for a in cast if not a['team']]==
                    [(who,150+i) for i,who in enumerate(party)], 'Changed event battle setup')
        enemies = [a for a in cast if a['team']==1]
        require([(a['actor'],a['opaque_high']) for a in enemies]==
                {412:[(1083,0)]*2,413:[(160,524288)],429:[(1149,256)]}[family],
                'Unsupported mine formation')
        yield area, guard, setup, arena, enemies
    from iso_mission_script import field_triggers
    from iso_earth_story import _rows
    area,contact,family,event,guard = next(field_triggers(disc,13))
    require((contact,family,event,guard)==(869,501,6,245), 'Changed escort interception')
    rows,_ = _script(disc,family,event)
    setup, = [battle_setup(dict(opcode=o,flags=f,operands=w)) for _,o,f,_,w in rows if o==0x16]
    cast = [battle_character(dict(opcode=o,flags=f,operands=w)) for _,o,f,_,w in rows if o==0x17]
    scene, = [w[0] for _,o,f,_,w in rows if (o,f)==(0x40,1)]
    arena, = [w[1] for _,o,f,_,w in _rows(disc,scene,0) if (o,f)==(0x4c,0) and w[0]==8]
    require((scene,arena,setup['event_file'],setup['event_script'],setup['map'])==(41,58,501,7,65535)
            and setup['finish_checks']==[dict(slot=0,preset=12,parameter=0)]
            and [a['actor'] for a in cast if not a['team']]==list(range(9901,9906))
            and [a['actor'] for a in cast if a['team']]==[202,210,211],
            'Changed caravan battle setup')
    yield area,guard,setup,arena,[a for a in cast if a['team']]


def battle_table(disc):
    rows = []
    for area, guard, setup, arena, enemies in battles(disc):
        values = [area,guard,setup['opaque_final'],setup['bgm'],arena,len(enemies)]
        for actor in enemies:
            values.extend(actor[k] for k in ('actor','entry_half0','entry_half2','entry_byte3','leader_bits'))
        rows.append(' '.join(map(str,values)))
    return [f'RADIATA_FIELD_BATTLES_V1 {len(rows)}', *rows]


# Map-local identities and event banks are supplied by the load requests,
# not by whichever enemy happened to be installed on the battle scene.
def _direct(rows):
    from native_motion_requests import direct_request
    loads={}
    for pc,op,mode,_,words in rows:
        if (op,mode)==(0x20,1) and words[1]==0x21:
            who,_,model,bank=words
            # ff means the player's equipped model. Resolve against the
            # mission's selected field rig as in the other field actions.
            loads[who]=(3 if who==1 and model&255==255 else model&255,bank&65535)
        if op!=0x23 or not words[2]>>24:
            continue
        actor=words[0]
        model,bank=loads[actor]
        params=direct_request(dict(opcode=op,flags=mode,operands=words),locomotion=True)
        require(params['bank_slot']==3,'Unknown mine motion selector')
        # A mounted prop without MoveBox takes all movement from its
        # parent. The clip animates its emitter, not the hand's position.
        if (actor,bank,params['clip'])==(2236,0x1401,5):
            params['root_translation']=params['root_rotation']=False
        yield pc,(actor,model,bank,params['clip']),params


def cast_motions(disc):
    for family,event in ((412,1),(412,3),(413,2),(429,2),(429,3)):
        rows,_=_script(disc,family,event)
        for _,identity,_ in _direct(rows):
            yield identity


def _windows(rows, layout, letters):
    from field_event_reader import symbols
    from iso_earth_story import _decode_packet
    local = {n:label for n,label,*_ in symbols(layout)}
    for pc, op, mode, _, words in rows:
        if (op,mode)!=(0x89,4):
            continue
        tokens = _decode_packet(raw_page(layout,words[0]),letters,local)
        for t in tokens:
            if t['op']=='text':
                t['text']=t['text'].replace('\ufffd',"'")
        starts=[i for i,t in enumerate(tokens) if t['op']=='glyph_run']
        require(starts[0]==0 and tokens[-1]['op']=='end', 'Unknown event dialogue window')
        for start,end in zip(starts,starts[1:]+[len(tokens)-1]):
            run=tokens[start:end]+[tokens[-1]]
            actor, = [t['actor']['character'] for t in run if t['op']=='speaker']
            yield pc, actor, run


def _mine_sounds(rows):
    from iso_field_shots import _audio
    return dict(_audio((p,o,m,w) for p,o,m,_,w in rows if o in (0x74,0x75)))


def shake_sounds(disc):
    for family,event in ((412,1),(429,2)):
        rows,_=_script(disc,family,event)
        for _,bank,cue,*_ in _mine_sounds(rows).values():
            yield bank,cue


def _shots(disc):
    """Lower cut-local EVD commands against the same RMF boundaries as append_jobs.

    A dialogue command can contain several interactive windows. A camera cut,
    queued gesture or attachment fires only at the *first* window of the run.
    Tick offsets before and after wait-for-dialogue are separate clocks.
    """
    from iso_earth_story import _float
    from iso_field_shots import camera_vibration
    import iso_scenes as sc
    from iso_scripts import node_bindings
    from native_dialogue_assets import alphabet
    from native_story_assets import literal_camera_pose, camera_path_command, camera_tween_command
    letters=alphabet(disc.resource(26))
    table={(412,1):0xa340,(412,2):0xa380,(412,3):0xa3c0,(412,4):0xa400,
           (413,1):0x9000,(413,2):0xa500,(413,3):0xa540,(429,2):0xa600,(429,3):0xa640}
    rigs=dict(sc.EARTH_PROPS)
    for (family,event),base in table.items():
        rows,layout=_script(disc,family,event)
        sounds=_mine_sounds(rows) if (family,event) in ((412,1),(429,2)) else {}
        direct={pc:(key,params) for pc,key,params in _direct(rows)}
        pages=[pc for pc,_,_ in _windows(rows,layout,letters)]
        data={pc:(op,mode,w) for pc,op,mode,_,w in rows}

        def delay(head):
            o,f,w=data[head]
            require((o,f)==(3,0) and w[0]==1 and 0<_float(w[1])<=900 and
                    _float(w[1]).is_integer(),'Unexpected mine shot wait')
            return int(_float(w[1]))

        last=0
        for i,pc in enumerate(pages):
            cue=0x520000+base+i
            if pc==last:
                continue
            actions=[]
            lead=release=tail=0
            begin=last
            end=pc
            if (family,event)==(412,1):
                # Start at the gallery cut. The quiet hold, impact and three
                # looks precede the second tremor and Jack's gesture queue.
                begin=0x973
                lead=sum(delay(n) for n in (0x990,0x9dc,0x9ec,0xa14,0xa3c,0xa64,0xae8))
                require(data[pc+8]==(3,0,[4]),'Missing ambush dialogue wait')
                end=0xcc4
                tail=delay(0xc40)+delay(0xcac)
            elif (family,event,pc)==(413,2,0x624):
                lead=sum(delay(n) for n in (0x5dc,0x5fc,0x618))
                end=0x64c
            elif (family,event,pc)==(429,2,0xa7c):
                # Bind the second route's endpoint, not the first route
                # or the development warp. Show the new framing on reveal.
                begin=0x880
                lead=delay(0x9b4)
                require(data[pc+8]==(3,0,[4]) and data[pc+16]==(0x58,3,[]),'Changed cell vibration release')
                end=pc+20
            elif (family,event,pc)==(429,3,0x55c):
                # Reveal and mount the ore *during* the first window.
                end=0x614
                release=delay(0x564)
            elif (family,event)==(429,3):
                begin=max(last,0x614)
            elif (family,event,pc)==(412,3,0x1144):
                lead=delay(0x1104)

            # Place a camera once for a cut, not once per glyph. Previous
            # camera, transforms, attachments and animation clocks persist.
            scale=zoom=1
            camera=None
            elapsed=0
            for at,o,f,_,w in rows:
                if at>=end:
                    break
                command=dict(opcode=o,flags=f,operands=w)
                if (o,f) in ((0x59,0x20),(0x59,0x30)):
                    require(w[1]==0,'Unconnected mine zoom interpolation')
                    if f==0x20:scale=_float(w[0])
                    else:zoom=_float(w[0])
                if at<=begin:
                    if (o,f)==(0x52,5):
                        camera=(at,command,scale,zoom)
                    continue
                if (o,f)==(0x52,5):
                    camera=(at,command,scale,zoom)
                    # The letterboxed close-up cuts to the emerging cell
                    # after the lead; retain the preceding view until then.
                    if (family,event,at)==(429,2,0x8e4):
                        pose=literal_camera_pose(command)
                        actions.append([0,'camera',*pose['position'],*pose['target'],scale,zoom])
                    continue
                if (o,f)==(0x55,1):
                    actions.append([0,'rail'])
                    camera=None
                    continue
                if (o,f)==(3,0) and w[0]==1:
                    if (family,event) in ((412,1),(429,3)) or (family,event,pc)==(413,2,0x624):
                        elapsed+=delay(at)
                    elif (family,event,pc,at) in ((429,2,0xa7c,0x9b4),(412,3,0x1144,0x1104)):
                        elapsed+=delay(at)
                    continue
                if (o,f)==(3,0) and w[0]==4 and at>pc:
                    elapsed=0
                    continue
                def emit(kind,*args):
                    actions.append([elapsed if at<=pc or not tail else -elapsed-1,kind,*args])
                if o in (0x57,0x58):
                    # A clear immediately after WaitText is a close command
                    # even when the battle begins on the same tick.
                    actions.append([elapsed if at<=pc else -elapsed-1,*camera_vibration(o,f,w)])
                    continue
                if at in sounds:
                    emit(*sounds[at])
                    continue
                if o==0x2d and w[:2]==[1,0x102d8]:
                    require(f==1 and len(w)==6 and w[2:4]==[0,0],'Unrecognized scripted head turn')
                    emit('head',w[0],*map(_float,w[4:]))
                    continue
                if (o,f)==(3,0) and w[0]==0x10006:
                    actions.append([max(elapsed,lead),'wait',w[1]])
                if (o,f)==(0x56,0x10):
                    path=camera_path_command(command,'eye','target')
                    require(path['op']=='position_curve','Changed mine target arc')
                    emit('aim',*path['numbers'])
                if o==0x54:
                    camera_tween_command(command,'eye','target')
                    emit('pan' if f==0x40 else 'look',*map(_float,w))
                if at in direct:
                    (actor,model,code,n),req=direct[at]
                    path=f'cast/{actor}/{model}/event-{code:04x}/{n}'
                    emit('clip',actor,path,int(req['replace']),req['repeats'],int(req['root_translation']),
                         int(req['root_rotation']),req['first'],req['last'],req['speed'],req['blend'])
                if o==0x23 and w[2]==1 and (w[0] in rigs or
                        (family,event)==(412,3) and at>=0xd24):
                    who=w[0]
                    model=3 if who==1 else rigs[who]
                    emit('idle',who,f'cast/{who}/{model}',w[1]&1)
                if not w or w[0] not in rigs:
                    continue
                who=w[0]
                if (o,f)==(0x20,1):
                    require(w[2]&255==rigs[who],'Unexpected mine prop variant')
                if (o,f)==(0x22,0x41):
                    emit('show',who,rigs[who])
                if (o,f)==(0x30,0x81):
                    require(w[1] in (0,0x40028),'Unknown prop trajectory')
                    emit('place',who,w[1]&65535,*map(_float,w[2:]))
                if (o,f)==(0x2d,1):
                    if w[1]==0x102c8:  # Reset LOOK while still hidden
                        continue
                    require(w[1] in (0x101c8,0x100d8),'Unknown prop rotation')
                    rotation=list(map(_float,w[5:] if len(w)==8 else w[4:]))
                    emit('rotate',who,*rotation,*([0] if len(rotation)==2 else []))
                if (o,f)==(0x32,1):
                    if w[1:]==[0x6000014a,0,*[0x3f800000]*4]:
                        continue  # Reset white tint while still hidden.
                    require((w[1],len(w)) in ((0x60,5),(0x63,11)),'Unknown prop transition')
                    if w[1]==0x63:
                        emit('grow',who,w[2],*map(_float,w[3:9]))
                    emit('fade',who,w[2],*map(_float,w[-2:]))
                if (o,f)==(0x26,7):
                    owner=w[1]
                    require(owner==1 and len(w)==6,'Unknown equipment mount')
                    bone=struct.pack('<4I',*w[2:]).partition(b'\0')[0].decode('ascii')
                    model=sc.model(disc,disc.resource(5),owner,3)
                    named=node_bindings(unpack_asset(member(model,1)),sc.actor_name(owner)+'/Model/3')
                    emit('attach',who,named[bone])
            if camera and (camera[0]>last or not last):
                at,command,scale,zoom=camera
                pose=literal_camera_pose(command)
                actions.insert(0,[lead if (family,event,at)==(429,2,0x9c0) else 0,'camera',
                                  *pose['position'],*pose['target'],scale,zoom])
            if actions:
                actions.sort(key=lambda a:(a[0]<0,abs(a[0])))
                yield cue,lead,release,tail,actions
            last=pc


def shot_table(disc, extra=()):
    from iso_field_shots import shots,meeting_shots
    scenes=[*_shots(disc),*shots(disc),*meeting_shots(disc),*extra]
    yield f'RADIATA_FIELD_SHOTS_V1 {len(scenes)}'
    for cue,lead,release,tail,actions in scenes:
        yield f'{cue} {lead} {release} {tail} {len(actions)}'
        for offset,*action in actions:
            phase,tick=('close',-offset-1) if offset<0 else ('start',offset)
            yield ' '.join(map(str,[phase,tick,*action]))


def _writes(rows, start, stop):
    """Flag and packed job-state writes, only from the selected event block."""
    result={}
    for pc, op, mode, _, words in rows:
        if start<=pc<stop and op==16:
            value,flag=divmod(words[0],65536)
            require(mode<=1 and value<1<<(mode+1),'Unsupported event flag')
            for bit in range(mode+1):
                result[flag+bit]=(value>>bit)&1
    return result


def _stage(rows, pc, cast):
    """Resolve absolute placements, route endpoints and look-at directives."""
    import math
    from iso_earth_story import _float
    poses={}
    for i,(at,o,f,_,w) in enumerate(rows):
        if at>=pc:
            break
        if not w or w[0] not in cast:
            continue
        who=w[0]
        if (o,f)==(0x30,0x81) and w[1]==0x10000:
            _,op,mode,_,yaw=rows[i+1]
            require((op,mode)==(0x2d,1) and yaw[:2]==[who,0x101c8], 'Missing event rotation')
            poses[who]=(*map(_float,w[2:]),_float(yaw[-2]))
        elif (o,f)==(0x28,3) and who in poses:
            def point(pair):
                return struct.unpack('<3h',struct.pack('<IH',pair[0],pair[1]&65535))
            require(len(w)>=7 and len(w)%3==1,'Unresolved field path')
            x,y,z=point(w[-3:])
            sx,_,sz=point(w[-6:])
            poses[who]=(x,y,z,math.atan2(x-sx,z-sz))
        elif o==0x2d and who in poses:
            if f==1 and w[1]==0x10210:
                tx,_,tz=map(_float,w[2:])
            elif f==3 and w[-1] in poses and w[1] in (0x10211,0x10091,0x211):
                tx,_,tz,_=poses[w[-1]]
            else:
                continue
            x,y,z,_=poses[who]
            poses[who]=(x,y,z,math.atan2(tx-x,tz-z))
    require(poses.keys()==cast,'Missing mine event pose')
    return poses


def append_jobs(disc, letters, names, bind, branch, stages):
    def dialogue(family, event, slot, cast):
        rows, layout = _script(disc, family, event)
        cues=[]
        for pc, actor, tokens in _windows(rows, layout, letters):
            require(len(cues)<64 and actor in cast,'Unexpected mine job dialogue')
            cue=bind(slot+len(cues),names[actor],tokens)
            cues.append(cue)
            stages.append((cue,_stage(rows,pc,cast)))
        return rows, cues

    # Chapter setup writes before each actual entry are not a path to these
    # jobs. In particular the initial escort cannot start the guild briefing.
    elder, bank, first = _dispatch(disc,22,0x1c)
    require((elder,bank,first)==(243,501,4),'Changed elder priority')
    prior={220:0,elder:0}
    for pc,start,stop in ((0x54,0x1198,0x11a8),(0x8c,0xa60,0xa68)):
        guard, family, event=_dispatch(disc,22,pc)
        rows,cues=dialogue(family,event,0xa300+64*event,{1,163})
        dest, = [w[0] for p,o,f,_,w in rows if (o,f)==(0x40,1) and p>0x600]
        point, = [w[0]>>16 for p,o,f,_,w in rows if (o,f)==(0x1c,2) and p>0x600]
        branch(22,0,0,{**prior,guard:1},cues,{guard:0,**_writes(rows,start,stop)},transfer=(dest,point))
        prior[guard]=0

    # The discovery is a walk to the centre. Its dialogue is already bound
    # above by append_notices, so only attach the visible positions here.
    rows,_=_script(disc,413,1)
    for p,o,f,_,w in rows:
        if (o,f)==(0x89,4):
            stages.append((0x529000+w[0],_stage(rows,p,{1})))

    for area, guard, setup, _, _ in battles(disc):
        family=setup['event_file']
        if family==501:
            continue  # The caravan uses a field contact and a voiced continuation.
        _, source, event=_dispatch(disc,area,0xb0 if family==429 else 0x1c)
        require((family,event,setup['event_script']) in ((412,1,2),(413,2,3),(429,2,3))
                and source==family, 'Unknown mine job continuation')
        slot, start, stop = {412:(0xa340,0x654,0x664),413:(0xa500,0x41c,0x424),
                             429:(0xa600,0x66c,0x674)}[family]
        rows,cues=dialogue(family,event,slot,{1,160} if family==413 else {1})
        checks={220:0,guard:1}
        if family==429:
            checks[821]=0  # Also below the earlier, more specific discovery rule.
        writes={guard:0}
        if family==412:
            writes.update(_writes(rows,0xcb8,0xcc4))
        branch(area,0,0,checks,cues,writes)
        rows,cues=dialogue(family,setup['event_script'],slot+64,{1})
        options={}
        if family==429:
            grant, = [w[1] for _,o,f,_,w in rows if (o,f)==(0x1b,1) and w[0]==0x70018]
            require(grant>>16==1,'Unexpected ore quantity')
            options['award']=grant&65535
        branch(0,setup['opaque_final'],0,{},cues,_writes(rows,start,stop),**options)
