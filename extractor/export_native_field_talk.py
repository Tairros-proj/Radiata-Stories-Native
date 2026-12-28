"""Link field conversation and blocked-door cues to standalone UTF-8 pages."""
import json
import struct
from functools import lru_cache
from pathlib import Path
from field_event_reader import TASK,source,commands,pages
from native_scene_assets import require

def merchant_branch(program):
    """Property 17 gates a choice with a pair of native inventory calls."""
    calls=[w[1] for op,w in program.values() if op==0x1b and len(w)==3 and w[0]==0x70007 and w[1] in (34,37)]
    if not calls:return None
    require(calls==[34,37],'Unknown merchant transaction program')
    (pc,gate),=[(pc,w) for pc,(op,w) in program.items() if op==2 and len(w)==3 and
                w[0]>>24==0x87 and w[1]==0x110000]
    end=pc+16+4*(gate[0]&0xffffff)
    hello,choice,bye=[w[0] for at,(op,w) in program.items() if pc<at<end and op==0x89]
    return gate[2],hello,choice,bye

def rows(path):
    return {i:(op,w) for i,op,f,b,w in commands(source(path))}

def script_pages(path):
    return [w[0] for op,w in rows(path).values() if op==0x89]

def field_tokens(tokens):
    # 0x210e(1,0) follows the name window on sleeping residents.
    # Preserve the text and waits; the sleep overlay isn't drawn yet.
    return [t for t in tokens if not (t['op']=='unresolved' and
            t['source_word']==0x210e and t['source_operands']==[1,0])]

def read_lines(tokens):
    tokens=field_tokens(tokens)
    require(tokens and all(t['op']!='unresolved' for t in tokens),'Unknown field dialogue command')
    lines=[]
    for t in tokens:
        if t['op']=='text':lines.extend(t['text'].splitlines())
        if t['op']=='wait' and len(lines)%2:lines.append('')
    require(lines and any(lines),'No text for selected field interaction')
    return lines

def packet(bank,indices,name):
    texts=dict(pages(source(bank)))
    if type(name) is int:name=read_lines(texts[name])[0]
    return [name]+[line for i in indices for line in read_lines(texts[i])]


@lru_cache(maxsize=1)
def scheduled_dialogue(disc):
    """First-visit field script interpreter: talk-4/interrupt-5 and role 17.

    The itinerary installs property 17 before moving *or* posing. Its value
    selects a branch of talk task 4; it is not the animation or itinerary ID.
    Keep all the actual shift intervals, but share the actor's persistent
    greeting, repeat and provocation state across shifts and map changes.
    """
    from iso_road_encounters import _jobs
    from iso_scenes import model
    from native_combat_geometry import decode_geometry
    from radiata_archive import member, unpack_asset
    from native_dialogue_windows import roster_names
    from native_dialogue_assets import alphabet
    names=roster_names(disc.resource(18),alphabet(disc.resource(26)))
    index=disc.resource(5)
    def radius(part):
        geo=decode_geometry(unpack_asset(member(part,2)))
        n,=(n for n in geo['owners'] if n['name']=='MoveAtr' and n['flags']&16 and n['first_shape']>=0)
        shape=geo['shapes'][n['first_shape']]
        require(shape['kind']==1 and shape['radius']>0,'Missing MoveAtr capsule')
        return shape['radius']
    player=radius(model(disc,index,1,3))
    bindings,lines,table,shifts={},{},{},[]

    @lru_cache(None)
    def actor_program(actor,variant):
        base=f'a/{actor}/1'
        talk=rows(base+'/4')
        merchant=merchant_branch(talk)
        mark=next(pc for pc,row in talk.items() if row==(0x14,[0xf27,0x1d000000,1]) and talk.get(pc+32,(None,))[0]==0x89 and
                  (not merchant or talk[pc+32][1][0]!=merchant[1]))
        require((2,[0x82000004,0x40000001,216000]) in talk.values(),
                'Unknown first-visit greeting or cooldown')
        greeting=talk[mark+32][1][0]
        # Branch-table targets are relative to the next instruction.
        repeats={}
        for pc,(op,w) in talk.items():
            if op!=2 or len(w)!=3 or w[0]>>24!=2 or w[1]!=72 or not 0<w[2]<32:
                continue
            target=pc+16+4*(w[0]&0xffffff)
            require(talk[target]==(2,[0x2000004,0x60000001,2]) and
                    talk[target+16][0]==talk[target+32][0]==0x89,'Changed NPC repeat branch')
            repeats[w[2]]=[talk[target+16][1][0],talk[target+32][1][0]]
        kicks=script_pages(base+'/5')
        require(len(kicks)==4,'Unknown provocation sequence')
        bank=dict(pages(source(base+'/1')))
        def bind(page):
            require(bank[page],f'Unsupported resident dialogue at {base}/1:{page}')
            if not any(t['op']=='text' and t['text'] for t in bank[page]):return 0
            cue=0x200000+actor*64+page
            require(0<=page<64,'Unexpected NPC page number')
            bindings[cue]=(base+'/1',[page])
            lines[cue]=[names[actor],*read_lines(bank[page])]
            return cue
        part=model(disc,index,actor,variant)
        profile=unpack_asset(member(part,0))
        reach,low,high,x,z=struct.unpack_from('<5h',profile,0x92)
        require(reach>0 and low<=high and x==z==0,'Unknown scheduled talk extent')
        bounds=(*struct.unpack_from('<3f',profile,0x18),reach,low,high,player+radius(part))
        if merchant:bind(merchant[3])
        # A resting assignment can bypass both the first introduction and
        # the short call by writing -1 to the role selector (scratch 72).
        # That talk must not consume the introduction on a later active shift.
        quiet=set()
        for pc,row in talk.items():
            if row!=(20,[0xf10,72,0xffffffff]):continue
            test,words=talk[pc-36]
            require(test==2 and words[:2]==[0x8700000b,0x110000] and
                    talk[pc+16][0]==2 and len(talk[pc+16][1])==1 and
                    talk[pc+24+4*talk[pc+16][1][0]]==(20,[0xf21,0xf000000,1]),
                    'Unknown silent duty branch')
            quiet.add(words[2])
        return bind(greeting),repeats,[bind(k) for k in kicks[:3]],bounds,bind,merchant,quiet

    for (area,actor,variant,start,stop,*_),cmds in _jobs(disc,index):
        role,={w[2] for _,op,_,_,w in cmds if op==0x14 and len(w)==3 and w[0]==0xf20 and w[1]>>24==17}
        cue=0x100000+actor*32+role
        greeting,repeats,kicks,bounds,bind,merchant,quiet=actor_program(actor,variant)
        on_duty=merchant and role==merchant[0]
        shifts.append((area,actor,variant,start,stop,cue,*bounds))
        if cue in table:continue
        # A role past the last comparison falls through to the first pair.
        if role not in repeats:
            require((actor==164 and role==5) or (actor==263 and role in (2,3,4)),'Unresolved routine branch')
            role=1
        regular=[v for page in repeats[role] if (v:=bind(page))]
        require(greeting and regular,'Missing routine NPC text')
        def seq(key,items,timer=0,resume=1):
            return [key,len(items),*(x for lower,msg in items for x in (lower,msg,0)),timer,resume if timer else 0]
        talk=seq(0x20000+actor,[(0,greeting),(1,regular[0]),(2,regular[-1])],3600)
        if role in quiet:
            talk=seq(0x40000+actor,[(0,regular[0]),(1,regular[-1])],3600,0)
        if on_duty:talk=seq(0,[(0,bind(merchant[1]))])
        # Keep reaction cue bindings. The task-5 challenge catalog owns
        # eligible dispatch, role restrictions and post-battle refusal.
        responses=[(bound,msg) for bound,msg in zip((0,2,3),kicks) if msg]
        if not kicks[0]:responses=[]
        kick=seq(0x30000+actor if len(responses)>1 else 0,responses)
        table[cue]=[cue,0,86400,*talk,*kick]
    from iso_earth_story import leisure
    for (area,actor,variant,start,stop,*_),_,slot,_ in leisure(disc,index):
        cue=0x100000+actor*32+1
        part=model(disc,index,actor,variant)
        profile=unpack_asset(member(part,0))
        reach,low,high,x,z=struct.unpack_from('<5h',profile,0x92)
        require(reach>0 and low<=high and x==z==0,'Unknown party talk extent')
        bounds=(*struct.unpack_from('<3f',profile,0x18),reach,low,high,player+radius(part))
        shifts.append((area,actor,variant,start,stop,cue,*bounds))
        # Normal dialogue selects its specific page in the field script;
        # only actors with a task 5 receive a kick binding.
        responses=[]
        if actor==68:
            path=f'a/{actor}/{slot}'
            bank=dict(pages(source(path+'/1')))
            for level,page in zip((0,2,3),script_pages(path+'/5')):
                msg=0x200000+actor*64+page
                bindings[msg]=(path+'/1',[page])
                lines[msg]=[names[actor],*read_lines(bank[page])]
                responses.append((level,msg))
        first=0x520000+1024+actor*256
        table[cue]=[cue,0,86400,*seq(0,[(0,first)]),*seq(0x30000+actor if responses else 0,responses)]
    return bindings,lines,table,shifts

def compile_dialogue():
    notices={};gates=[];residents=[]
    def resident(cue,talk,kick=(),counter=0):
        # Sequence header = persistent source counter, number of transitions.
        # Each transition applies from its lower bound up to the next.
        row=[cue,0,86400,0,1,0,talk,0,counter,len(kick)]
        for low,text,dagol in kick:row.extend([low,text,dagol])
        residents.append(row)

    # At this milestone the ordinary daily schedules are explicitly overridden
    # by 500/5 and by global schedule task 0 (resource 184).
    begin=rows('e/500/5/0');schedule=rows('s/184/0')
    for actor,room,at,g in [(96,163,0x1280,0x2230),(299,170,0x128c,0x223c)]:
        require(begin[at]==schedule[g]==(0xc0,[actor,0x50002]),'Changed temporary assignment')
        day=rows(f's/185/{actor}/2')
        require(day[0x60]==(0xf0,[0]) and day[0x70]==(0xc1,[room]) and day[0x78]==(4,[0xff0001])
                and day[0x80]==(0xf0,[0x9517f]),'Changed all-day schedule')
    # Existing trainee page 9602 resolves the persistent assignment branch
    # until actor flag 4 is set. Task 5 is an empty action in this assignment.
    require(rows('a/96/2/4')[0x144]==(0x89,[31]) and not script_pages('a/96/2/5'),'Changed roommate response')
    resident(9602,9602)

    # Counter 63 lives across visits and save reloads. Branch targets and
    # money updates are checked against the source, not inferred from the text.
    guard=rows('a/1064/13/5')
    require(guard[0x24]==(2,[0x02000044,63,300]) and guard[0x34]==(2,[0x0200007d,0x4000003f,301])
            and guard[0x44]==guard[0x144]==(0x14,[3857,63,1])
            and guard[0xc0]==guard[0x1c0]==(0x14,[289,0x60026ac,1000])
            and guard[0x78]==(0x14,[3856,1000,1]) and guard[0x178]==(0x14,[3856,1000,100])
            and script_pages('a/1064/13/5')==[2,3,4,5],'Changed guard reward sequence')
    for cue,indices in [(10641,(2,3)),(10642,(4,)),(10643,(5,))]:
        notices[cue]=packet('a/1064/13/1',indices,0)
    resident(10640,10640,[(0,10641,1),(guard[0x24][1][2],10642,100),(guard[0x34][1][2],10643,0)],63)

    # Each guard uses the same model family, but its own resident program.
    for slot,name_page in [(8,0),(15,0),(17,0),(34,2)]:
        cue=106400+slot
        base=f'a/1064/{slot}'
        for task,id in [(4,cue),(5,cue+1000)]:
            indices=script_pages(f'{base}/{task}')
            require(len(indices)==1,'Nonlinear guard interaction')
            notices[id]=packet(base+'/1',indices,name_page)
        resident(cue,cue,[(0,cue+1000,0)])

    require(script_pages('a/299/2/4')[:3]==[16,17,18] and script_pages('a/299/2/5')==[3,4,5,6],
            'Changed supply-store script')
    for cue,page in [(29902,16),(29918,18),(29903,3),(29904,4),(29905,5),(29906,6)]:
        notices[cue]=packet('a/299/2/1',[page],0)
    resident(29902,29902,[(0,29903,0),(2,29904,0),(3,29905,0)],0x10000+299)

    import field_event_reader as field
    if field._disc:
        from native_dialogue_windows import roster_names
        from native_dialogue_assets import alphabet
        from iso_mission_script import road_gates
        names=roster_names(field._disc.resource(18),alphabet(field._disc.resource(26)))
        trader=rows('a/304/2/4')
        require([trader[i] for i in (0xf4,0x104,0x114,0x124,0x134,0x144,0x14c)]==[
            (0x14,[528,1,0x1d000000]),(0x14,[3862,1,1]),(2,[0x8200000c,1,0]),
            (0x14,[3879,0x1d000000,1]),(0x75,[0x3d0000,5,127]),(0x89,[8]),(2,[203])],
            'Changed first-contact branch before road shop')
        require([trader[i] for i in (0x18c,0x19c,0x294)]==[(0x89,[p]) for p in (22,23,24)]
                and script_pages('a/304/2/5')==[9,10,11,12],'Changed road shop branch')
        for cue,page in ROAD_VENDOR_PAGES:
            notices[cue]=packet('a/304/2/1',[page],names[304])
        resident(30402,30402,[(0,30409,0),(2,30410,0),(3,30411,0)],0x10000+304)
        notices.update(scheduled_dialogue(field._disc)[1])
        from iso_challenges import dialogue
        for cue,actor,slot,page in dialogue(field._disc):
            notices[cue]=packet(f'a/{actor}/{slot}/1',[page],0 if actor==299 else names[actor])
        for area,contact,_,_,first,second in road_gates(field._disc):
            for cue in {first,second}:
                path=f'e/{cue//100}/{cue%100}/1'
                tokens=dict(pages(source(path)))[0]
                speaker,=(t['actor']['character'] for t in tokens if t['op']=='speaker')
                window,=(t for t in tokens if t['op']=='name_window')
                # Generic guards carry their name in the event dictionary,
                # not the playable roster. Keep the original portrait owner.
                name=window['name_id'] if window['style']==2 else names[1 if speaker==9900 else speaker]
                notices[cue]=packet(path,[0],name)
                gates.append([area,contact,cue])

    # Map contacts are not script IDs. Blocked contacts issue a local event
    # instead of teleporting to an unloaded destination.
    for area,contact,task,group,slot in [(166,3,103,809,78),(203,3,101,809,12),(385,3,100,809,12),
            (387,3,100,809,12),(386,5,109,809,10),(210,4,7,810,7),(210,5,100,810,10),(210,6,101,810,10)]:
        program=list(rows(f'm/{area}/{task}').values())
        require((6,[group]) in program and (4,[slot]) in program,'Changed gate script')
        cue=group*100+slot
        notices[cue]=packet(f'e/{group}/{slot}/1',[0],1 if cue==80910 else 'Jack')
        gates.append([area,contact,cue])
    return residents,gates,notices

ROAD_VENDOR_PAGES=((30408,8),(30402,22),(30424,24),(30409,9),(30410,10),(30411,11))

def main():
    residents,gates,notices=compile_dialogue()
    out=TASK/'dialogue'
    (out/'Config').mkdir(parents=True,exist_ok=True)
    catalog=[f'RADIATA_FIELD_TALK_V1 {len(residents)} {len(gates)}']
    for row in residents+gates:catalog.append(' '.join(map(str,row)))
    lines=[f'RADIATA_NOTICES_V1 {len(notices)}']
    for key,body in sorted(notices.items()):
        lines.append(f'{key} 1 {len(body)} '+' '.join(json.dumps(t,ensure_ascii=False) for t in body))
    files={'Config/field-talk.txt':catalog,'Config/field-lines.txt':lines}
    for path,values in files.items():(out/path).write_text('\n'.join(values)+'\n',encoding='utf8')
    (out/'manifest.json').write_text(json.dumps(dict(files=list(files)),indent=2)+'\n')
    print(len(residents),'residents,',len(gates),'gates,',len(notices),'new notices')

if __name__=='__main__':main()
