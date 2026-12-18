"""Compile source type1a named reference frames into native clip bindings.

The source controller dispatch at370cd8 ->220d90 samples a named-node key
and writes node+208. Geometry uses this reference frame while the node's
transform curves continue sampling normally. No world-preserving reparent
is performed. Native bindings use the clip clock and do not mutate history.
"""
import argparse,json,math,struct
from pathlib import Path

def require(ok,message):
    if not ok:raise ValueError(message)

def decode(channel):
    require(channel['source_type']==0x1a and channel['source_flags']==0x08000000 and
            channel['source_binding_flags']==0x100,'Unverified named reference frame binding')
    count=channel['source_key_count'];payload=bytes.fromhex(channel['source_payload'])
    require(0<count<=4096 and len(payload)==(count*20+15)&~15,'Invalid reference frame payload')
    result=[]
    for i in range(count):
        at=struct.unpack_from('<f',payload,i*20)[0];name=payload[i*20+4:i*20+20].split(b'\0')[0].decode('shift_jis')
        require(math.isfinite(at) and at>=0 and name,'Invalid reference frame key')
        if result and at==result[-1][0]:
            require(name==result[-1][1],'Conflicting reference frame keys');continue
        require(not result or at>result[-1][0],'Nonchronological reference frame keys')
        result.append((at,name))
    require(result[0][0]==0,'Missing initial reference frame')
    return result

def export(manifest,world,visuals,output):
    require(not output.exists(),'Use a fresh motion reference output')
    source=json.loads(manifest.read_text());scene=json.loads(world.read_text());bindings=[];evidence=[]
    available=visuals.read_text();nodes=scene['nodes']
    for motion in source['motions']:
        key='combat/{actor}/{group}/{slot}/{clip}'.format(**motion)
        if json.dumps(key) not in available:continue
        prefix='Actor/{actor}:0/Model/{model}/'.format(**motion)
        def resolve(name):
            found=[n['name'] for n in nodes if n['name'].startswith(prefix) and n.get('source_name')==name]
            require(len(found)==1,'Ambiguous reference frame node: '+name);return found[0]
        for entry in motion['unresolved']:
            channel=entry.get('channel',{})
            if channel.get('source_type')!=0x1a:continue
            keys=decode(channel);node=resolve(entry['node'])
            bindings.append((key,node,[(at,resolve(parent))for at,parent in keys]))
            evidence.append(dict(motion=key,node=node,keys=keys,source=channel))
    require(bindings,'No supported reference frame channels')
    logical='Combat/Visuals/map-0388/motion-parents.txt';catalog=output/logical;catalog.parent.mkdir(parents=True)
    lines=['RADIATA_MOTION_PARENTS_V1',str(len(bindings))]
    for key,node,keys in bindings:
        lines.extend([json.dumps(key)+' '+json.dumps(node),str(len(keys))])
        lines.extend(f'{at:.9g} '+json.dumps(parent)for at,parent in keys)
    catalog.write_text('\n'.join(lines)+'\n')
    require('motion_parents ' not in available,'Reference frames already installed')
    visual_logical='Combat/Visuals/map-0388/visuals.txt'
    (output/visual_logical).write_text(available.rstrip()+'\nmotion_parents '+json.dumps(logical)+'\n')
    (output/'manifest.json').write_text(json.dumps(dict(files=[logical,visual_logical],bindings=evidence),indent=2)+'\n')
    return len(bindings)
