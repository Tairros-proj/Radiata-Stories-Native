"""Link a field task's short spoken call to its first dialogue window.

These calls are independent of full RMF lines, lip markers and text waits.
Resolve branches on disc; do not infer speech from a portrait or a name.
"""
from collections import defaultdict

from extract_radiata_resources import character_resource_id
from field_event_reader import commands
from native_actor_assets import character_component
from native_scene_assets import require
from radiata_archive import keyed_slot, member, unpack_asset


def _call(actor, mode, args):
    require(mode in (0x40, 0x41) and len(args)==3+(mode==0x41) and
            args[0]==0x3d0000 and args[2]==127, 'Unknown field speech selector')
    if mode==0x41:
        actor = 1 if args[3]==9900 else args[3]
    require(0<actor<1000 and 0<args[1]<100, 'Invalid short speech identity')
    return args[1]*10000+actor


def _talk(rows, actor, personal, role):
    """Follow task 4 to each message, consuming the call once.

    Carry the effective duty (register 72) through branches. Explore both
    outcomes of unknown predicates such as story, counter and choice tests.
    A selected page must agree on speech across *all* incoming paths.
    """
    code={pc:(op,mode,args) for pc,op,mode,_,args in rows}
    todo=[(min(code),None,None)]
    seen=set()
    pages=defaultdict(set)
    while todo:
        pc,call,selector=todo.pop()
        if (pc,call,selector) in seen:continue
        seen.add((pc,call,selector))
        op,mode,w=code[pc]
        if not op:continue
        after=pc+4*(1+len(w))
        if op==2:
            # The low 24 bits are a signed displacement in words.
            delta=((w[0]&0xffffff)^0x800000)-0x800000
            target=after+4*delta
            require(mode==0 and len(w) in (1,3) and target in code,'Unknown dialogue branch')
            if len(w)==1:
                todo.append((target,call,selector))
                continue
            kind=w[0]>>24
            value={0xd0000:personal,0x110000:role,72:selector}.get(w[1])
            if value is not None and kind in (2,7,0x82,0x87):
                if (value==w[2]) != bool(kind&128):
                    todo.append((target,call,selector))
                    continue
            else:
                todo.append((target,call,selector))
        elif op==20 and w[1]==72:
            require(w[0]==0xf10 or (w[0]==0x210 and w[2]==0x11000000),
                    'Unknown talk role source')
            selector=role if w[0]==0x210 else w[2]
        elif op==0x75:
            call=_call(actor,mode,w)
        elif op==0x89:
            page,=w
            pages[page].add(call)
            call=None
        todo.append((after,call,selector))
    return pages


def _warnings(disc):
    from iso_earth_story import _event, _dispatch, _rows, CUE_BASE
    from iso_mission_script import road_gates
    events={cue:divmod(cue,100) for *_,a,b in road_gates(disc) for cue in (a,b)}
    _,family,number=_dispatch(disc,21,1)
    require(family==809,'Unknown mission warning')
    events[CUE_BASE+128*number]=(family,number)
    # The report wing's blocked door uses the trainee "locked" event,
    # but that earlier scene's mixer is no longer mounted here.
    door={pc:(op,f,w) for pc,op,f,_,w in _rows(disc,144,100)}
    require(door[0x174]==(6,0,[810]) and door[0x17c]==(4,0x81,[7]),'Changed report door rejection')
    events[81007]=(810,7)
    for cue,(family,number) in sorted(events.items()):
        rows,messages=_event(disc,family,number)
        speaker,=[t['actor'] for t in messages[0] if t['op']=='speaker']
        who=speaker['character'] | (speaker['variant']<<16)
        i,=[i for i,(_,op,f,_) in enumerate(rows) if (op,f)==(0x75,0x41)]
        pc,_,mode,args=rows[i]
        owner=args[-1]
        actor=owner&65535
        require((who==owner or {who,owner}=={1,9900}) and
                rows[i-4][1:]==(20,0,[0x210,1009,0x1a000000+owner]) and
                rows[i-3][1:]==(20,0,[0xf16,1009,65535]) and
                rows[i-2][1:]==(2,0,[0x200000b,0x400003f1,1000]) and
                rows[i+1][1:]==(2,0,[0xd0]) and
                (pc+28+4*0xd0,0x89,4,[0]) in rows, 'Unknown exit warning selection')
        if actor<1000 or owner==9900:
            yield cue,_call(actor,mode,args)
            continue
        # The branch masks the instance bits before looking up a generic
        # guard's absolute call. Speaker 1064:102 is not roster member 1064.
        require([r[1:] for r in rows[i+2:i+4]]==[r[1:] for r in rows[i-4:i-2]],
                'Changed guard warning selector')
        j,=[j for j in range(i+4,len(rows)-1) if rows[j][1:]==(2,0,[0x82000005,1009,actor])]
        op,f,w=rows[j+1][1:]
        require((op,f)==(0x75,0) and len(w)==4 and w[0]==0x3d0000 and w[2:]==[127,64],
                'Unknown absolute guard voice')
        yield cue,w[1]


def _residents(disc):
    from export_native_field_talk import scheduled_dialogue, merchant_branch, ROAD_VENDOR_PAGES
    from iso_earth_story import leisure, _quest
    from iso_road_encounters import elder_assignment
    import field_event_reader as source
    index=disc.resource(5)
    roster=unpack_asset(disc.resource(18))
    tasks={}

    def read(actor,slot):
        if (actor,slot) not in tasks:
            bank=character_component(disc.resource(character_resource_id(actor)),index,actor,7,slot)
            tasks[actor,slot]=list(commands(member(bank,4)))
        return tasks[actor,slot]

    def pages(actor,slot,role=None):
        # US property reader 0x289248: personal record +16 bit 4. Use
        # the current chapter's initial value, not the talk count or duty.
        personal=(roster[572*actor+16]>>4)&1
        return _talk(read(actor,slot),actor,personal,role)

    def link(cue,selection,page):
        values=selection.get(page)
        require(values and len(values)==1,f'Unresolved speech for {cue}: {values}')
        return cue,next(iter(values))

    previous=source._disc
    try:
        source.set_disc(disc)
        bindings,_,table,shifts=scheduled_dialogue(disc)
    finally:
        source.set_disc(previous)
    party={job[1]:slot for job,_,slot,_ in leisure(disc,index)}
    for actor,context in sorted({(a,c) for _,a,_,_,_,c,*_ in shifts if a not in party}):
        role=context-0x100000-actor*32
        selection=pages(actor,1,role)
        row=table[context]
        for cue in row[6:6+3*row[4]:3]:
            path,(page,)=bindings[cue]
            require(path==f'a/{actor}/1/1','Unexpected field speech owner')
            yield link(cue,selection,page)
        shop=merchant_branch({p:(o,w) for p,o,_,_,w in read(actor,1)})
        if shop and role==shop[0]:
            yield link(0x200000+actor*64+shop[3],selection,shop[3])
    shop=merchant_branch({p:(o,w) for p,o,_,_,w in read(304,2)})
    for cue,page in ROAD_VENDOR_PAGES:
        if page in (8,shop[1],shop[3]):
            yield link(cue,pages(304,2,shop[0]),page)

    job,_,slot,_=elder_assignment(disc,index)
    elders={job[1]:pages(job[1],slot),168:pages(168,1)}
    leave={a:pages(a,s) for a,s in party.items()}
    owner=pages(167,1)
    for cue,*_ in _quest(disc)[0]:
        offset=cue-0x520000
        if 0<=offset<120:
            # The old quest table includes an isolated completion block
            # at 0x77c. No incoming edge in task 4 proves that call.
            if offset==30 and offset not in owner:continue
            yield link(cue,owner,offset)
        elif offset>=65536:
            actor,page=divmod(offset-65536,256)
            yield link(cue,elders[actor],page)
        elif 1024<=offset<0x8000:
            actor,window=divmod(offset-1024,256)
            page,part=divmod(window,16)
            if not part:
                yield link(cue,leave[actor],page)


def _interactions(disc):
    """Use the map's actual call immediately preceding the interactive page."""
    from iso_earth_story import _rows
    for area,task,mode,owner,start,count in ((30,102,0x86,1,0x52a100,1),
                                             (31,202,0xc6,167,0x52a200,2)):
        rows=list(_rows(disc,area,task))
        windows=[i for i,(_,op,f,_,_) in enumerate(rows) if (op,f)==(0x89,mode)]
        require(len(windows)==count,'Changed spoken interaction count')
        for j,i in enumerate(windows):
            pc,op,f,_,args=rows[i-1]
            require(i and op==0x75 and pc+4*(len(args)+1)==rows[i][0] and
                    rows[i][-1]==[1+j],'Changed map reaction')
            if args[0]==0x3d0000:
                yield start+j,176,_call(owner,f,args)
            else:
                require(f==0x41 and len(args)==4 and args[0]==0x3e0000 and
                        args[2:]==[127,owner] and 0<args[1]<100,'Unknown prop voice')
                yield start+j,177,args[1]*10000+owner


def bindings(disc):
    table=member(disc.resource(5),29)
    result={}
    for cue,key in (*_residents(disc),*_warnings(disc)):
        require(result.setdefault(cue,key)==key,'Conflicting role-dependent speech')
    for key in set(result.values())-{None}:
        keyed_slot(table,key)
    paths={cue:f'Audio/Voice/Field/cue-{key:06d}.wav'
           for cue,key in sorted(result.items()) if key is not None}
    for cue,bank,key in _interactions(disc):
        require(cue not in result and cue not in paths,'Duplicate interaction voice')
        keyed_slot(member(disc.resource(5),29 if bank==176 else 28),key)
        # A combat-bank reaction and a greeting can have identical numeric
        # keys. The bank belongs to the original selector, not the speaker.
        paths[cue]=(f'Audio/Voice/Field/cue-{key:06d}.wav' if bank==176 else
                    f'Audio/Voice/Combat/actor-{key%10000:04d}/cue-{key//10000:03d}.wav')
    return paths
