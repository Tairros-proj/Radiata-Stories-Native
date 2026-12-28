"""Model-authored native look chains and semantic EVD head requests.

Evidence: 29d520/29c6e0 traverse LOOK parents; RCAD+64 supplies weights,
+80/+84/+88 limits, bit4 selects yaw axis. 2d1f28 decodes event requests.
"""
import json
import math
import struct
from native_scene_assets import require


def bind(data,scene,actor):
    require(len(data)>=0x8c and data[:4]==b'RCAD','Invalid look definition')
    nodes=scene['nodes'];look=[i for i,n in enumerate(nodes) if n.get('source_name',n['name'])=='LOOK']
    count=(data[10]>>1)&7
    require(len(look)==1,'Missing/ambiguous LOOK anchor')
    bones=[];node=look[0]
    for i in range(count):
        node=nodes[node]['parent'];require(node>=0,'Truncated LOOK parent chain')
        weight,=struct.unpack_from('<f',data,0x64+4*i)
        bones.append(dict(node=actor+'/'+nodes[node]['name'],weight=weight))
    minimum,maximum,yaw=struct.unpack_from('<3f',data,0x80)
    return dict(actor=actor,look=actor+'/'+nodes[look[0]]['name'],yaw_around_z=bool(data[10]&16),
                minimum_pitch=minimum,maximum_pitch=maximum,maximum_yaw=yaw,bones=bones)


def compile_aim(definitions):
    require(len(definitions)<=256 and len({d['actor'] for d in definitions})==len(definitions),'Duplicate/oversized aim catalog')
    lines=['RADIATA_AIM_V1',str(len(definitions))]
    for d in definitions:
        require(d['look'].startswith(d['actor']+'/') and type(d['yaw_around_z']) is bool and len(d['bones'])<=7,'Invalid aim binding')
        limits=[d['minimum_pitch'],d['maximum_pitch'],d['maximum_yaw']]
        require(all(math.isfinite(v) for v in limits) and -math.pi<=limits[0]<=limits[1]<=math.pi and 0<=limits[2]<=math.pi,'Invalid aim limits')
        lines.append(f'{json.dumps(d["actor"])} {json.dumps(d["look"])} {int(d["yaw_around_z"])} '+
                     ' '.join(format(v,'.9g') for v in limits)+f' {len(d["bones"])}')
        for b in d['bones']:
            require(b['node'].startswith(d['actor']+'/') and math.isfinite(b['weight']) and 0<=b['weight']<=1,'Invalid neck weight')
            lines.append(f'{json.dumps(b["node"])} {b["weight"]:.9g}')
    return ('\n'.join(lines)+'\n').encode()


def command(c,actors,looks):
    from native_scene_script import number
    words=c['operands'];require(c['opcode']==0x2d and c['flags'] in (1,3) and len(words)>=2,'Unsupported turn command')
    actor,policy=words[:2];require(actor in actors,'Unresolved turning actor')
    duration=policy>>16;kind=policy&15;smooth=(policy>>4)&3;axes=(policy>>6)&7
    require(duration!=0 and smooth<=1,'Unconnected turn cancellation/interpolation')
    if not policy&0x200:
        if policy==0x10088:
            require(c['flags']==1 and len(words)==4 and words[2]==0,'Unconnected immediate yaw operands')
            return dict(op='rotation',name=actors[actor],integers=[],numbers=[0,number(words[3]),0])
        if policy&65535==0x1091:
            require(c['flags']==3 and len(words)==6 and words[5] in actors,'Unresolved body target')
            yaw,rate,blend=[number(w) for w in words[2:5]]
            require(0<rate<=math.pi and 0<=blend<=65535,'Unsupported body target rate')
            return dict(op='turn_to',name=actors[actor]+'#'+actors[words[5]],integers=[],numbers=[yaw,rate,blend,-1 if duration==65535 else duration])
        if policy&0xffff==0x1098:
            require(c['flags']==1 and len(words)==6 and words[2]==0,'Unconnected body turn operands')
            rate,blend,target=[number(w) for w in words[3:]]
            require(0<rate<=math.pi and 0<=blend<=65535,'Unsupported body turn rate')
            # The source target-controller duration expires, but its fixed
            # quaternion remains the orientation goal (29ea98 / 29f270).
            return dict(op='turn',name=actors[actor],integers=[],numbers=[0,target,0,rate,blend])
        require(c['flags']==1 and policy==0x101c8 and len(words)==8 and words[2:5]==[0,0,0],'Unconnected body turn policy')
        # Source mode0 is immediate. Preserve all three axes, including the
        # lifted actor's nonzero pitch and roll; never reduce it to yaw only.
        angles=[number(w) for w in words[5:8]];angles[2]=-angles[2]
        return dict(op='rotation',name=actors[actor],integers=[],numbers=angles)
    require(policy&0xffff in (0x2c8,0x2d8,0x2df,0x2d1,0x248,0x258,0x298,0x211,0x21f,0x25f,0x2cf) and axes<=3,'Unsupported head policy')
    n=2;offsets=[0.,0.];target='';angles=[0.,0.]
    for axis in range(2):
        if axes&(1<<axis):require(n<len(words),'Truncated head offset');offsets[axis]=number(words[n]);n+=1
    if kind==8:
        require(c['flags']==1 and len(words)==n+axes.bit_count(),'Invalid head angle operands')
        angles=list(offsets)
        for axis in range(2):
            if axes&(1<<axis):angles[axis]+=number(words[n]);n+=1
        offsets=[0.,0.];native_kind=1
    elif kind==15:
        require(c['flags']==1 and len(words)==n,'Invalid head reset operands');native_kind=0
    else:
        require(kind==1 and c['flags']==3 and len(words)==n+1 and words[n] in looks,'Unresolved head target')
        target='#'+looks[words[n]];native_kind=2
    return dict(op='head_aim',name=actors[actor]+target,integers=[native_kind,smooth],numbers=angles+offsets+[-1 if duration==65535 else duration])
