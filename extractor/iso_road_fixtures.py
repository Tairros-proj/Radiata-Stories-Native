"""Authored outdoor kick, knock and ambient animal bindings."""
from collections import defaultdict
import struct

from export_native_field_doors import facing, mesh_data, motion
from export_native_field_kick import item_text, kick_motion, kick_catalog, reactions, reward, reaction_curves
from export_native_field_knocks import contacts, phases
from export_native_field_mesh import export as field_mesh
from field_event_reader import commands
from story_event_reader import inventory
from iso_field_routes import lines, map_nodes
from native_actor_assets import event_bank
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


def prop_events(raw, area, bindings, name):
    bank = unpack_asset(member(raw, 2))
    faces = defaultdict(list)
    for line in field_mesh(raw, area).decode().splitlines():
        fields = line.split()
        if len(fields) == 11 and fields[0] == '1' and 200 <= int(fields[1]) < 298:
            faces[int(fields[1])].append(' '.join(fields[2:]))
    tasks = members(bank)
    for event, triangles in faces.items():
        # RLF contact indices are not themselves prop scripts. Field 55
        # has volumes 203/204 but neither has an RBAD task; 202 does.
        if event not in tasks:
            continue
        rows = inventory(member(bank, event))['instructions']
        if not any(r['opcode']==0x30 and r['flags']==0x33 and
                   struct.pack('<4I',*r['operands'][3:7]).rstrip(b'\0')==b'FootBox_R1'
                   for r in rows):
            continue
        moves = [r['operands'] for r in rows if r['opcode']==0x45]
        # A looping prop interrupts its entire rig, waits on the root
        # controller, then resumes the ambient loop. Marker times belong
        # to each child, not the parent (the crown has a longer period).
        if moves and moves[0][0]==0x1a:
            label=moves[0][1:5]
            shake=(0x45,11,[0x1a,*label,0x40400000,0x40800000])
            wait=(3,1,[0x8001000a,*label])
            idle=(0x45,11,[0xffff0012,*label,0x3f800000,0x40000000])
            program=[(o,f,w) for _,o,f,_,w in commands(member(bank,event))]
            require(program[-5:]==[shake,wait,idle,(15,0,[]),(0,0,[])] and len(moves)==2,
                    'Unknown looping kick reaction')
            target=bindings[struct.pack('<4I',*label).split(b'\0')[0].decode('ascii')]
            initial=any((o,f,w)==idle for _,o,f,_,w in commands(member(bank,0)))
            yield dict(map=area,event=event,faces=triangles,opening=[(target,3,4)],closing=[],
                       flag=0,item=0,quantity=0,title='',resume=(1,2,initial))
            continue
        # A chest has a second, persistent hinge in addition to the ordinary
        # shake. Preserve its open marker, and the close-on-full-bag pair.
        if moves and moves[0][-2:] == [0x41f00000]*2:
            rest, shake, opened, closed = moves
            require(rest[1:5]==opened[1:5]==closed[1:5] and all(w[0]==16 for w in moves)
                    and opened[-2:]==[0x41200000,0x41f00000] and closed[-2:]==[0x42200000,0x42480000]
                    and shake[-2:]==[0x3f800000,0x40000000], 'Unrecognized lid phase')
            def node(w):
                return bindings[struct.pack('<4I',*w[1:5]).split(b'\0')[0].decode('ascii')]
            opening = [(node(shake),1,2),(node(opened),10,30)]
            closing = [(node(closed),40,50)]
            # A treasury chest has an additional event tail that commits
            # the same bit. Don't merge that task into the award branch.
            guard=next((i for i,r in enumerate(rows) if r['opcode']==5 and r['flags']==0x81
                        and r['operands'][0]>>16==1 and r['operands'][1:]==[0]),len(rows))
            flag, item, quantity = reward([r for r in rows[:guard] if r['opcode']!=0x10 or r['operands'][0]>>16])
            require(flag and any(r['opcode']==0x10 and r['flags']==1 and r['operands']==[flag]
                                 for r in rows), 'Missing chest rollback')
        else:
            # 0x16: simultaneous sibling in a marked prop group. Do not
            # treat chained tree loops or door pressure plates as drawers.
            if any(w[0] not in (16,22) for w in moves):
                continue
            normalized = [dict(r,operands=[16,*r['operands'][1:]]) if r['opcode']==0x45 else r for r in rows]
            opening, closing = reactions(normalized,bindings)
            flag, item, quantity = reward(rows)
        yield dict(map=area,event=event,faces=triangles,opening=opening,closing=closing,
                   flag=flag,item=item,quantity=quantity,title=name(item) if flag else '')


def prop_curves(track, node):
    # Linear FAS quaternion (04): time, padding, xyzw. Unit tangents in
    # the scalar blend parameter produce linear progression through slerp.
    source = [c for c in track['channels'] if c.get('source_type')==4]
    if not source:
        return reaction_curves(track,node)
    channel, = source
    rows = list(struct.iter_unpack('<8f',bytes.fromhex(channel['source_payload'])))
    flags=channel['source_flags']
    require(flags in (0x01000000,0x01000101) and not channel['source_binding_flags'] and rows and
            all(not any(r[1:4]) and abs(1-sum(x*x for x in r[4:]))<.001 for r in rows)
            and all(u[0]<v[0] for u,v in zip(rows,rows[1:])), 'Invalid linear prop rotation')
    # The canopy's idle sway (field 55) is independent of the parent
    # kick marker. Keep its original periodic extrapolation on both sides.
    policy='repeat' if flags==0x01000101 else 'clamp'
    if policy=='repeat':
        require(len(rows)>1 and rows[0][4:]==rows[-1][4:], 'Open periodic prop rotation')
    return [dict(property='quaternion', axis=0, before=policy, after=policy,
                 interpolation='slerp-hermite',
                 keys=[dict(time=r[0],value=r[4:],incoming=1.,outgoing=1.) for r in rows])]


def road_kicks(disc):
    from iso_scenes import WALKABLE_MAPS as FIELD_MAPS
    index = disc.resource(5)
    name, obtained, full = item_text(None,index,disc=disc)
    moves = kick_motion(None,index,disc.resource(1207),disc=disc)
    events = []
    for area in sorted(FIELD_MAPS):
        raw = disc.resource(area+206)
        labels = map_nodes(unpack_asset(member(raw,3)),area,[])
        events.extend(prop_events(raw,area,labels,name))
    agents=list(kickable_agents(disc,index))
    loops=[f"{e['map']} {e['event']} {first} {last} {int(initial)}"
           for e in events if 'resume' in e for first,last,initial in [e['resume']]]
    return kick_catalog(events,moves,obtained,full) + lines([f'RADIATA_KICK_RESPONSES_V1 {len(agents)}',*agents,
                                                             f'RADIATA_PROP_LOOPS_V1 {len(loops)}',*loops])


def kickable_agents(disc,index):
    """Resolve only kick programs which dispatch a run and return (no battle)."""
    from iso_road_encounters import spawns
    from extract_radiata_resources import character_resource_id
    from native_actor_assets import character_component
    from export_native_field_doors import f32
    for area, actor, model, slot, _, params, _, _ in spawns(disc):
        if params.get(1001):
            continue
        base = actor & 65535
        bank=character_component(disc.resource(character_resource_id(base)),index,base,7,slot)
        if 5 not in members(bank):
            continue
        dispatch = [(op,f,w) for _,op,f,_,w in commands(member(bank,5))]
        if dispatch[1:3]!=[(4,2,[3]),(4,2,[10])]:
            continue
        script = list(commands(member(member(bank,2),10)))
        require(not any(op==0x16 for _,op,_,_,_ in script),'Cannot suppress a battle')
        gait=next(w for _,op,f,_,w in script if (op,f)==(0x23,16))
        require(gait[:2]==[6,4], 'Unresolved response gait')
        bounds=[(w[2]>>16)&0x3fff for _,op,_,_,w in script if op==2 and len(w)==3 and
                w[1]==0xf3000000 and w[2]&0xc000ffff==0x40000003]
        require(0<bounds[2]<bounds[0] and bounds[0]==bounds[1],'Invalid reaction radii')
        yield f'{area} {actor} {f32(gait[2])} {bounds[0]} {bounds[2]}'


def invitation(disc):
    """Resolve the RBAD overlay, not the ordinary door underneath it.

    The event has two clocks: fixed waits from each motion *request*
    (including pre-roll) and an unbounded wait for the spoken reply.
    """
    from iso_earth_story import _dispatch, _event, _rows, _terminal
    from export_native_field_doors import f32
    from native_motion_requests import direct_request
    from map_surface_reader import _rbad
    area,trigger=20,5
    guard,family,event=_dispatch(disc,area,trigger)
    require((family,event)==(501,21),'Changed door invitation')
    rows,messages=_event(disc,family,event)
    at={pc:(op,mode,w) for pc,op,mode,w in rows}
    route=list(_rbad(unpack_asset(member(disc.resource(area+206),1)),area))
    overlay,=[r for r in route if r['trigger']==trigger and r['condition']]
    normal,=[r for r in route if r['trigger']==trigger and r['destination']]
    dest,point,_,flags,*_=_terminal(rows,family)
    require((dest,point)==(normal['destination'],normal['point']) and flags[guard]==0,
            'Invitation must resume the same door and retire its guard')
    points,_=mesh_data(field_mesh(disc.resource(area+206),area).decode('ascii').splitlines())
    turn,=[w for _,o,f,_,w in _rows(disc,area,overlay['task']) if (o,f)==(0x2d,1)]
    require(turn[:2]==[9900,0x1109b] and turn[-1]==1010,'Changed invitation facing')
    origin=points.get(trigger+250,points[trigger])
    yaw=float(origin[3])+f32(turn[2])
    require(at[0x1098][:2]==(0x20,1) and at[0x1098][2][:2]==[1,0x21],
            'Unknown door actor')
    actor,_,model,bank=at[0x1098][2]
    def request(pc,subject,policy):
        op,mode,w=at[pc]
        require(mode==3 and w[:2]==[subject,policy],'Changed door motion policy')
        req=direct_request(dict(opcode=op,flags=mode,operands=[actor,*w[1:]]),locomotion=True)
        require(req['bank_slot']==3 and req['blend'].is_integer(),'Changed door motion bank')
        return (actor,model&255,bank&65535,req['clip']),int(req['blend'])
    knock,blend=request(0x10b4,1,1)
    entry,opening=request(0x130c,9900,7)
    def wait(pc):
        op,f,(kind,ticks)=at[pc]
        require((op,f,kind)==(3,0,1) and f32(ticks).is_integer() and f32(ticks)>0,'Changed door timing')
        return int(f32(ticks))
    impacts=[]
    elapsed=0
    for pc in (0x10d0,0x1190):
        elapsed+=wait(pc)
        op,f,(source,key,gain,who)=at[pc+0xa0]
        require((op,f,source,who)==(0x75,0x41,0x600000,9900) and
                at[pc+0x1c]==(0x20,1,[0x90fad,0x21,0x10001,0x11401]) and
                at[pc+0x38][2][0:3]==[0x90fad,0,9900] and
                at[pc+0x7c]==(0x23,1,[0x90fad,7,0x4000003]),'Changed door contact effect')
        impacts.append((elapsed,0,key,gain))
    require(at[0x1250]==(3,0,[0x10006,9900]) and at[0x125c]==(0x89,4,[1]) and
            at[0x1264]==(3,0,[4]) and any(t['op']=='voice' for t in messages[1]),
            'Missing knock completion or reply wait')
    marker=at[0x12b8][2][-1]
    require(at[0x12b8]==(0x30,0x61,[9900,0x10002,marker]) and
            at[0x127c][2][-1]==at[0x12e4][2][-1]==marker and
            at[0x1298]==(0x23,0x11,[9900,1,3,0x3f800000]) and
            at[0x1300]==(3,0,[0x40006,9900]),'Changed invitation approach')
    op,f,(source,key,gain,*name)=at[0x1344]
    fade,=at[0x1364][2]
    require((op,f,source)==(0x75,0x82,0x800000) and at[0x132c]==(0x45,8,[14,*name])
            and struct.pack('<4I',*name).rstrip(b'\0').decode()==f'EVA_DOOR{trigger:02d}'
            and at[0x1364][:2]==(0x67,0) and fade>>16==19,'Changed invitation hinge')
    return dict(area=area,trigger=trigger,guard=guard,yaw=yaw,marker=marker,motions=(knock,entry),
                blend=blend,opening=opening,impacts=impacts,contact=wait(0x1320),
                sound=(0,key,gain),fade=fade&65535)


def road_knocks(disc):
    from iso_scenes import FIELD_MAPS, WALKABLE_MAPS, REPORT_FIELDS
    from iso_field_routes import report_rooms
    entries = []
    for area in sorted(WALKABLE_MAPS):
        raw = disc.resource(area+206)
        table, tasks = [unpack_asset(member(raw,i)) for i in (1,2)]
        slots=members(tasks)
        count, start = struct.unpack_from('<II',table,8)
        for i in range(count):
            at = start+40*i
            dest, trigger, slot = struct.unpack_from('<HBB',table,at+36)
            if not slot or slot not in slots or (dest and area not in FIELD_MAPS) or any(table[at:at+36]):
                continue
            by_pc = {pc:(op,f,w) for pc,op,f,_,w in commands(member(tasks,slot))}
            program = list(by_pc.values())
            knocks = [i for i,(op,f,w) in enumerate(program) if (op,f)==(0x23,2) and w[0]==1]
            if not knocks:
                continue
            if area in REPORT_FIELDS:
                # An unused branch in a castle hinge still contains clip 7.
                # Require its actual enable write before claiming the door.
                op,mode,w=program[knocks[-1]-6]
                if (op,mode)!=(16,0) or not w[0]>>16:
                    continue
            # Conditional indoor dispatches have a separate occupancy guard.
            # They cannot be treated as unconditional exterior knocks.
            if not dest:
                if area==13 and slot==1:
                    # Two branches call the same *event*, not a locked-door
                    # reply. Never bind it as a decorative knock.
                    require(by_pc[0x430]==by_pc[0x45c]==(4,131,[0xff0064]) and
                            (6,0,[810]) in [(o,f,w) for _,o,f,_,w in commands(member(tasks,100))],
                            'Changed side-road door callback')
                    continue
                # No destination does not mean a decorative door. A callback
                # clearing flag 99 skips the entire opening after Jack knocks.
                op, mode, args = by_pc.get(0x38c, (None,None,[]))
                # Castle tasks can use a different local latch from the RLF
                # trigger. Resolve its matching set/reset rather than assuming
                # the two numbers are the same (146:2 and 146:3).
                reset=by_pc.get(0x394+16+4*0x90)
                require((op,mode)==(4,131) and len(args)==1 and args[0]>>16==255
                        and by_pc.get(0x394)==(2,0,[0x1000090,99,0])
                        and reset and reset[:2]==(16,0) and len(reset[2])==1
                        and (reset[2]==[trigger] or (area in REPORT_FIELDS and
                             (16,0,[65536|reset[2][0]]) in program)),
                        'Unexpected no-transfer door')
                reply = [(o,f,w) for _,o,f,_,w in commands(member(tasks,args[0]&65535))]
                require(reply==[(16,0,[99]),(0,0,[])], 'Conditional door requires a real dispatch')
            elif program[knocks[-1]-6][:2] != (0x10,0):
                continue
            points, surfaces = mesh_data(field_mesh(raw,area).decode('ascii').splitlines())
            target = program[knocks[-1]-3][2][2]
            require(trigger in surfaces and target in points,'Invalid outdoor door')
            door = dict(slot=slot,trigger=trigger,stand=points[target])
            records = list(phases(None,{str(area):{}},doors={area:[door]},positions={area:points}))
            if records:
                (seq, (_,_,_,yaw)), = records
                entries.append((seq, area, trigger, yaw, *facing(program,trigger,points)))
    (clip,blend), = {r[0] for r in entries}
    beats = list(contacts(clip,event_bank(disc.resource(1207),disc.resource(5),1,0x803)))
    out = [f'RADIATA_EXTERIOR_KNOCKS_V1 {len(entries)} "{motion(clip)}" {blend:g} {len(beats)}']
    out += [f'{tick} 0 {key} {volume} "knock"' for tick,key,volume,_,_ in beats]
    out += [f'{area} {trigger} {yaw:.9g} {angle:.9g} {half:.9g}' for _,area,trigger,yaw,angle,half in entries]
    invite=invitation(disc)
    knock,entry=(f'cast/{a}/{m}/event-{b:04x}/{clip}' for a,m,b,clip in invite['motions'])
    out += ['RADIATA_DOOR_REPLIES_V1 1',
            f'{invite["area"]} {invite["trigger"]} {invite["guard"]} {invite["yaw"]:.9g} {invite["marker"]} '
            f'"{knock}" {invite["blend"]} {len(invite["impacts"])}']
    out += [f'{tick} {bank} {cue} {gain} "knock"' for tick,bank,cue,gain in invite['impacts']]
    out.append(f'"{entry}" {invite["opening"]} {invite["contact"]} {invite["fade"]} '+
               ' '.join(map(str,invite['sound'])))
    # Interior hinges share the ordinary Jack knock motion and impacts;
    # a higher-priority warning bypasses this lower-priority entry task.
    gestures, prompts = [], []
    for area,points,_,doors,contacts_only in report_rooms(disc):
        for key,(_,trigger,_,yaw) in phases(None,{str(area):{}},doors={area:doors},positions={area:points}):
            require(key==(clip,blend), 'Unresolved hall knock motion')
            gestures.append(f'{area} {trigger} {yaw:.9g}')
        prompts.extend(f'{area} {trigger} {cue} {yaw:.9g} {half:.9g}' for trigger,cue,yaw,half in contacts_only)
    out.extend([f'RADIATA_HALL_CONTACTS_V1 {len(gestures)} {len(prompts)}',*gestures,*prompts])
    return lines(out)
