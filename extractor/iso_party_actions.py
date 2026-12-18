"""Companion action programs. Names and actor rarity never select techniques.

The low bytes of a technique index are not necessarily its motion index:
selectors 104 and 105 prepare with 13 then release through 14. Preserve the
variant for the actual effect. Selector 108 enumerates only categories 0/1;
continuations re-enter through mode-3 control events, not the opener list.
"""
import struct
import iso_party_decisions as decisions
import iso_recruit_flights as flights
import iso_recruits
from iso_battle_speech import Overlay
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, unpack_asset


def _segments(rows):
    indices = [i for i,r in enumerate(rows) if r['opcode']==0x20]
    for start,end in zip(indices,indices[1:]+[len(rows)]):
        yield rows[start]['operands'][0],rows[start]['operands'][1],rows[start]['frame_marker'],rows[start+1:end]


def _tier_rows(rows,tier):
    # Event 02: attacks inspect the owner's current charge tier (36h);
    # mutually exclusive branches may have the same frame marker.
    resume=0
    for row in rows:
        if row['source_offset']<resume:continue
        words=row['operands']
        if row['opcode']==2 and (len(words)==1 or words[1]==0x360000):
            require((words[0]>>24) in (0,7,135) and (words[0]&0xffffff)<65536,'Unknown magic branch')
            if len(words)==1 or ((words[2]==tier)!=bool(words[0]>>31)):
                resume=row['source_offset']+4*(1+len(words)+(words[0]&65535))
        yield row


def _mounted(bank,clip,mount,frame):
    # Some auxiliary sockets are in the attack clock but absent from the
    # skin. Evaluate their local curves at the precise detach marker.
    tracks=flights.animation(unpack_asset(member(bank,clip*2)),retain_unsupported=True)
    def sample(name):
        keys,=(c['keys'] for t in tracks if t['node']==name
               for c in t['channels'] if c['property']=='position')
        if frame<=keys[0]['time']:return keys[0]['value']
        if frame>=keys[-1]['time']:return keys[-1]['value']
        i=next(k for k,v in enumerate(keys) if v['time']>frame)
        a,b=keys[i-1:i+1]
        u=(frame-a['time'])/(b['time']-a['time'])
        h=u*u*(3-2*u)
        return [x*(1-h)+y*h+out*u*(1-u)**2+inc*(u-1)*u**2
                for x,y,out,inc in zip(a['value'],b['value'],a['outgoing'],b['incoming'])]
    return [a+b for a,b in zip(sample(mount),sample('float00'))]


def _shots(rows, projectile, delay):
    for ident,kind,time,segment in _segments(rows):
        if kind!=19 or ident!=projectile:
            continue
        yaw=pitch=0
        parameter=0
        mount='-'
        for row in segment:
            if row['frame_marker']!=time:
                break
            data=row['operands']
            if row['opcode']==0x2d and len(data)>=7 and data[0]==9962:
                pitch,yaw=flights._floats(data[2:4])
                break
        for row in segment:
            if row['frame_marker']!=time:
                break
            data=row['operands']
            if row['opcode']==0xd0 and data[0]==9962:
                parameter=data[-1]>>16&255
            if row['opcode']==0x30 and data[0]==9962 and len(data) in (6,7):
                mount=struct.pack('<4I',*data[-4:]).split(b'\0')[0].decode('ascii')
                require(mount and not any(c.isspace() for c in mount),'Invalid muzzle')
        yield (time+delay,parameter,yaw,pitch,mount)


def _detached(src,rows):
    for ident,kind,t,segment in _segments(rows):
        if kind!=17 or ident not in (4046,4094,4116): continue
        motion,=(r['operands'][2]&0xffffff for r in segment if r['opcode']==0x23 and r['operands'][:2]==[9962,0xe0007])
        pos=next(r['operands'] for r in segment if r['opcode']==0x30)
        param=next(r['operands'][-1]>>16&255 for r in segment if r['opcode']==0xd0)
        key,shape=flights._shape(src,ident)
        bank=src.component(ident,5,1)
        (start,mask),(stop,clear)=flights._gates(bank,motion)
        require(mask==0xc00000 and clear==0,'Detached contact interval')
        origin=flights._floats(pos[2:]) if len(pos)==5 else (0,0,0)
        center=[a+b for a,b in zip(origin,shape['center'])]
        keys=[]
        for tr in flights.animation(unpack_asset(member(bank,motion*2)),retain_unsupported=True):
            if tr['node']!=key: continue
            for ch in tr['channels']:
                if ch['property']!='position': continue
                for k in ch['keys']:keys.extend([k['time'],*k['value'],*k['incoming'],*k['outgoing']])
        if not keys:keys=[0]*10
        yield [param,ident,t,start,stop,int(len(pos) in (3,7)),shape['kind'],*center,*shape['extent'],len(keys)//10,*keys]


def _rules(src,actor):
    graph=decisions.behavior(src.component(actor,8,1))
    rows,index,bands=decisions._profiles(graph)
    for lo,hi,k in bands:
        group=graph['groups'][k]
        start,stop=(index[t] for t in group['states'][0]['steps'][:2])
        hp=(0,0,0)
        cure=0
        for i in range(start,stop):
            if rows[i]==(0x2016,5,[12,decisions.SELF]):
                hp=decisions._free_support(rows,index,group)
            if rows[i]==(0x2016,5,[13,decisions.SELF]):
                cure=rows[i-7][2][-1] if rows[i-7][:2]==(0x1007,1) else 100
                require(0<cure<=100,'Cure gate')
        yield (lo,hi,*hp,cure)
    from iso_battle_speech import Overlay
    overlay=Overlay(src)
    for order in (2,3):
        k,=overlay.get(0x3f3a60+order,'b')
        rule=decisions._ordered_support(rows,index,graph['groups'][k-1],order)
        yield (0,order,*rule[3:],100)


def _move(src,actor,bank,node,kind,next_clip):
    ident=node['action']
    clip=14 if kind in (4,5) else ident
    rows=flights._commands(bank,clip)
    duration=flights._duration(bank,clip)
    release=branch=projectile=0
    volumes=[]
    windows=[]
    shots=[]
    if next_clip:
        branch,=(r['frame_marker'] for r in rows if r['opcode']==0xa0 and r['header']>>16&255==3)
    if kind in (4,5):
        release,=(r['frame_marker'] for r in rows if r['opcode']==0x23 and r['operands'][:2]==[9953,7])
    elif kind==2:
        release,=(t for ident_,_,t,_ in _segments(rows) if ident_ in (4043,4099))
    elif kind in (0,1,6):
        spawns=list(flights._spawn(rows))
        auxiliary=flights.attachments(src,actor,rows)
        tiered=any(r['opcode']==2 and len(r['operands'])==3 and r['operands'][1]==0x360000 for r in rows)
        variants=[(1<<(n-1),list(_tier_rows(rows,n))) for n in (1,2,3)] if tiered else [(7,rows)]
        if auxiliary:
            projectile,={a for a,_,_ in auxiliary}
            shots=[(t,0,0,0,mount,7,*_mounted(bank,clip,mount,t)) for _,mount,t in auxiliary]
        elif spawns:
            (begin,end,projectile),_,volume=flights.strike(src,bank,clip)
            if volume[0]:volumes.append([0,*volume])
            if projectile:
                for mask,program in variants:
                    shots.extend((*s,mask,0,0,0) for s in _shots(program,projectile,begin-spawns[0][2]))
                shots.sort(key=lambda x:x[0])
                require(shots and (tiered or len(shots)==len(spawns)),'Unresolved volley')
        else:
            volumes=list(_detached(src,rows))
        for mask,program in variants:
            active=None
            for row in program:
                if row['opcode']!=0xa0 or (row['header']>>16&255)!=11: continue
                frame=row['frame_marker']
                if active:
                    close=frame if frame is not None else duration
                    if close>active[0]:windows.append([active[0],close,active[1],mask])
                active=None if row['operands'][0]==255 else (frame,row['operands'][0])
            if active:windows.append([active[0],duration,active[1],mask])
    params=node['parameters']
    header=(ident,clip,kind,duration,release,branch,next_clip,projectile,int(node['metadata'][3]==1),
            len(params),len(windows),len(shots),len(volumes))
    yield header
    for param in params:
        yield [param['parameter_u8_0f'],param['parameter_float_14'],param['flags_02'],
               param['parameter_u16_1a'],param['angle_degrees_06'],param['parameter_float_10'],
               param['parameter_u16_18'],*(v for pair in param['effect_pairs'] for v in pair)]
    yield from windows
    yield from shots
    yield from volumes


def actions(src):
    catalog=unpack_asset(src.read(183))
    overlay=Overlay(src)
    charge=decisions._integral_float(overlay.imm(0x39a538)<<16)
    require(overlay.get(0x3d5d44,'I')[0]==0x92030009 and overlay.imm(0x392074)==13,'Changed action selectors')
    rows=[]
    for actor,model,slot in iso_recruits.fighters(src)[1:]:
        pages=techniques(unpack_asset(member(catalog,actor)))['sections']
        page,=(p for p in pages if all(x in (0,y) for x,y in zip(p['selectors'],(0,model if model&1 else model-1,0))))
        bank=src.component(actor,3,slot)
        kinds=iso_recruits.move_set(page)
        links=[25+c for c in page['default_actions'] if c!=255]
        next_clip=dict(zip(links,links[1:]))
        nodes={r['action']:r for r in page['actions']}
        support=list(_rules(src,actor)) if any(k in (2,5) for k in kinds.values()) else []
        rows.append((actor,len(kinds),len(support)))
        rows.extend(support)
        for ident,kind in sorted(kinds.items()):
            rows.extend(_move(src,actor,bank,nodes[ident],kind,next_clip.get(ident,0)))
    lines=[' '.join(f'{v:.9g}' if isinstance(v,float) else str(v) for v in row) for row in rows]
    tiers=overlay.get(0x3f3468,'3I4f')
    require(tiers[:3]==(0,71,161) and tiers[3:]==(0,0,60,120) and
            overlay.imm(0x39a758)==0x3468 and overlay.imm(0x39a5e8)==0x3474,'Changed magic charge curve')
    head=f'RADIATA_PARTY_ACTIONS_V2 {len(iso_recruits.fighters(src))-1} {charge} '+' '.join(map(str,map(int,tiers)))
    return ('\n'.join([head,*lines])+'\n').encode('ascii')
