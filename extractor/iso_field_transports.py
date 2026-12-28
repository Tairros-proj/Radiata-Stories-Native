"""Compile mobile map-task convoys and their distance warnings from the US disc."""
from pathlib import Path
import math
import struct

from iso_source import Disc
from native_scene_assets import require
from radiata_archive import unpack_asset, member
from native_actor_assets import character_component
from extract_radiata_resources import character_resource_id
from field_event_reader import commands

PATH = 'Config/field-transports.txt'
WARNING = 0x560000


def recipes():
    yield PATH


def _one(items, label):
    values=list(items)
    require(len(values)==1, 'Missing or ambiguous transport '+label)
    return values[0]


def _float(word):
    return struct.unpack('<f', struct.pack('<I',word))[0]


def bindings(disc):
    # The same actor may have multiple task-99 instances on a map. Do
    # not select by model alone: load and start must share a condition.
    from iso_scenes import WALKABLE_MAPS
    for area in sorted(WALKABLE_MAPS):
        tasks=unpack_asset(member(disc.resource(area+206),2))
        from radiata_archive import members
        if 99 not in members(tasks):
            continue
        rows=list(commands(member(tasks,99)))
        for i,(_,op,mode,_,w) in enumerate(rows):
            if (op,mode)!=(32,1) or w[0]&65535!=1017:
                continue
            actor,mask,model,script=w
            require(mask==3 and model==0x10101 and script>>16==1, 'Unexpected transport owner')
            j=_one((j for j,r in enumerate(rows) if r[1:3]==(21,1) and r[-1]==[actor]),'start')
            condition=rows[i-2][-1]
            require(rows[i-2][1:3]==(2,0) and condition[0]==0x1000009 and condition[2]==0 and
                    rows[j-3][1:3]==(2,0) and rows[j-3][-1]==[0x1000029,condition[1],0] and
                    rows[j+1][1:3]==(4,2) and rows[j+1][-1]==[0xff0001], 'Transport task guard mismatch')
            yield area,condition[1],actor,script&65535


def _packet(disc,actor,slot):
    return character_component(disc.resource(character_resource_id(actor)),disc.resource(5),actor,7,slot)


def warnings(disc):
    from native_dialogue_assets import alphabet,decode
    from native_dialogue_windows import roster_names
    letters=alphabet(disc.resource(26))
    names=roster_names(disc.resource(18),letters)
    for _,_,actor,slot in bindings(disc):
        packet=_packet(disc,actor&65535,slot)
        text=decode(member(packet,1),letters)
        line,=text['messages']
        require(not text['unresolved'] and line['id']==0, 'Unresolved escort warning')
        tokens=line['tokens']
        who=_one((t['actor']['character'] for t in tokens if t['op']=='speaker'),'warning speaker')
        for t in tokens:
            if 'actor' in t:
                require(t['actor']['character']==who, 'Unexpected warning portrait')
                t['actor']=dict(character=who,variant=0)
        yield WARNING+slot,names[who],tokens,None


def _routes(disc):
    for area,flag,identity,slot in bindings(disc):
        owner=identity&65535
        packet=_packet(disc,owner,slot)
        def task(n):
            return [(op,f,w) for _,op,f,_,w in commands(member(member(packet,2),n))]
        body,control=task(1),task(2)
        def get(op,f,where=lambda w:True):
            return _one((w for o,k,w in body if (o,k)==(op,f) and where(w)),'command')
        raw=get(40,2)
        require(len(raw)%3==0 and 6<=len(raw)<=768,'Invalid transport route')
        path=[]
        for x,y,z,mode,rate,options in struct.iter_unpack('<hhhHHH',struct.pack('<%dI'%len(raw),*raw)):
            require(mode==0 and rate==1000 and options==32, 'Changed transport route options')
            path.append((x,y,z))
        start,=get(42,0)
        variable=start>>16
        require(start&65535==1 and (20,0,[528,variable,0x3d000000]) in body, 'Unknown progress variable')
        hitch=get(42,65)
        wagon=hitch[0]
        require(hitch[1]==0x2800004 and (32,1,[wagon,33,65537,0x11401]) in body and
                (35,33,[wagon,1,0x4000001,0xffffffff]) in body,'Unknown wagon assembly')
        turn=_one({tuple(w) for op,f,w in body if (op,f)==(45,1) and w[:2]==[wagon,0xffff1097]},'turn rate')
        speed=get(36,1,lambda w:w[0]==wagon)
        rider,parent=get(38,3,lambda w:w[1]==wagon)
        seat=get(48,129,lambda w:w[0]==rider)
        require(seat[1]==0 and (35,1,[rider,7,1]) in body,'Unsupported passenger')
        # 0x2f alters RCAD+0x60 by mask. Both the draft animal and its
        # follower retain bit 0; the seated passenger explicitly loses it.
        require((47,0,[0x13c,0]) in body and (47,1,[wagon,0x13c,0]) in body and
                (47,3,[rider,0xfffff1ff,0]) in body,'Unknown transport collider selection')
        require([w[2] for op,f,w in control if (op,f)==(47,1) and w[:2]==[9900,1]]==[0,1],
                'Missing control handoff around forced return')
        distances=[w[2]>>16 for op,f,w in control if op==2 and w[0]>>24==6 and w[1]==0xac000000 and w[2]&65535==38]
        facing=_one((w[2] for op,f,w in control if op==2 and w[0]>>24==137 and w[1]==0xac000000),'facing')
        require(len(distances)==4 and distances[0]==distances[3]<distances[2]<distances[1] and
                facing&0xf01fffff==0x10000026 and (137,194,[0]) in control and
                (41,2,[]) in control and (41,0,[]) in control, 'Unsupported transport leash')
        yield (area,flag,variable,WARNING+slot,owner,wagon,rider&65535,
               *map(_float,hitch[3:]),*map(_float,seat[2:]),_float(turn[3]),_float(speed[2]),
               *distances[:3],(facing>>21&127)*2),path


def _walker(disc,index,actor,variant):
    """Field collision uses MoveAtr (0x10), not an attack target or mesh bounds."""
    from iso_scenes import model
    from native_combat_geometry import decode_geometry
    from native_waypoints import model_collision_policy
    from native_scene_assets import records,scene_graph_layout
    component=model(disc,index,actor,variant)
    require(model_collision_policy(unpack_asset(member(component,0)))&1,'Inactive transport body')
    layout=unpack_asset(member(component,1))
    base,_,end=_one((r for r in records(layout) if r[1]==b'FSS\0'),'body layout')
    offsets,_=scene_graph_layout(layout,base,end)
    def marker(p):
        name=p+struct.unpack_from('<H',layout,p+2)[0]
        return layout[name:name+8]==b'MoveAtr\0'
    node=_one((p for p in offsets if marker(p)),'movement marker')
    marker_y=struct.unpack_from('<f',layout,node+56)[0]
    geo=decode_geometry(unpack_asset(member(component,2)))
    owner=_one((n for n in geo['owners'] if n['name']=='MoveAtr' and n['flags']&16 and
                n['first_shape']>=0),'movement volume')
    shape=geo['shapes'][owner['first_shape']]
    require(shape['flags']&0x30==0x20 and math.isfinite(marker_y),'Unsupported movement chain')
    x,y,z=shape['center']
    if shape['kind']==1:
        require(int(x)==int(z)==0 and shape['radius']>0,'Unhandled player cylinder')
        return shape['radius'],marker_y-y+shape['radius']
    half_x,half_y,half_z=shape['extent']
    require(shape['kind']==0 and min(half_x,half_y,half_z)>0,'Expected oriented transport body')
    return int(x),int(z),half_x,half_z,2*half_y


def compile_routes(disc):
    from iso_scenes import GROUPS
    routes=list(_routes(disc))
    require(routes and len({r[:2] for r,_ in routes})==len(routes),'Ambiguous transport')
    index=disc.resource(5)
    models=dict(GROUPS['Escort'][1])
    player=_walker(disc,index,1,models[1])
    movers={a for row,_ in routes for a in row[4:6]}
    boxes={a:_walker(disc,index,a,models[a]) for a in sorted(movers)}
    require(len(player)==2 and all(len(b)==5 for b in boxes.values()),'Unsupported transport shapes')
    lines=[f'RADIATA_FIELD_TRANSPORTS_V2 {len(routes)}',' '.join(map(str,player))]
    for params,path in routes:
        lines.append(' '.join(map(str,(*params,len(path)))))
        lines.extend(' '.join(map(str,boxes[a])) for a in params[4:6])
        lines.extend(' '.join(map(str,p)) for p in path)
    return ('\n'.join(lines)+'\n').encode('ascii')


def generate(iso: Path,output: Path,scratch: Path,wanted: set[str]):
    require(wanted<=set(recipes()), 'Unknown transport output')
    if PATH in wanted:
        data=compile_routes(Disc(iso))
        dest=output/PATH
        dest.parent.mkdir(exist_ok=True,parents=True)
        with dest.open('xb') as stream:
            stream.write(data)
