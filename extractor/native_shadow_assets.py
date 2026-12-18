"""Semantic shadow metadata, extracted from extended FSS/TGIL records.

The native runtime consumes names and ordinary floats, not source structs.
See source loaders 23ab98,23b904 and renderer216390 for these fields.
"""
import json,struct
from native_scene_assets import require

def compile_shadows(scene,backgrounds,*,background_nodes=None,actor_only=False):
    casters=[];lights=[];receivers=[]
    for n in scene['nodes']:
        if not n.get('source_render_words',[0]*4)[3]&128:continue
        words=n['unresolved_header_words'];require(len(words)==12,'Invalid extended shadow node')
        data=struct.pack('<12I',*words)
        # Attached props can request their own local projection. Do not
        # project those as independent character feet onto the entire room.
        if data[:5]==bytes((1,1,3,2,1)):continue
        require(data[0]==1 and data[1]==1 and data[2]<=4 and data[3]==2 and data[4]==0,'Unresolved projected shadow mode')
        values=struct.unpack_from('<10f',data,8)
        actor='/'.join(n['name'].split('/')[:2]);offset,radius,height,opacity,fade=values[5:]
        casters.append(f'{json.dumps(n["name"])} {json.dumps(actor)} {offset} {height} {opacity*.01} {data[2]}')
    for identity,data in backgrounds.items():
        receivers.append(json.dumps(identity))
        if background_nodes is None:
            nodes=[n for n in scene['nodes'] if n['name'].startswith(identity+'/')]
        else:
            # Battle worlds can keep original unprefixed source node names.
            # The explicit composition map scopes TGIL target indices to the
            # actual background, never similarly numbered actor/effect bones.
            require(identity in background_nodes,'Missing source background node mapping')
            names=set(background_nodes[identity]);lookup={n['name']:n for n in scene['nodes']}
            require(identity in lookup and names<=lookup.keys(),'Unresolved shadow background nodes')
            root=next(i for i,n in enumerate(scene['nodes']) if n['name']==identity)
            selected=[]
            for i,n in enumerate(scene['nodes']):
                if n['name'] not in names:continue
                parent=i
                while parent>=0 and parent!=root:parent=scene['nodes'][parent]['parent']
                require(parent==root,'Shadow background node is not in the selected receiver tree');selected.append(n)
            nodes=selected
        targets={int(n['name'].rsplit('@',1)[1]):n['name'] for n in nodes if '@' in n['name']}
        for n in nodes:
            if n.get('source_flags',0)>>24!=2:continue
            start=n['source_resource_offset'];require(data[start:start+4]==b'TGIL','Missing light resource')
            payload=data[start+16:start+96];kind,enabled=payload[:2]
            if not enabled:continue
            target=struct.unpack_from('<I',payload,4)[0]
            # +18/+1c are cone angles, NOT distance limits (point lights use
            # -1/-1). Source 23ba34/23bae4 binds attenuation scale/range from
            # +20/+30; 1dd1a0 uses the precomputed squared-cosine ramp.
            scale=struct.unpack_from('<f',payload,32)[0];far=struct.unpack_from('<f',payload,48)[0]
            cosine,inverse=struct.unpack_from('<2f',payload,36)
            if kind!=2:cosine,inverse=0.0,0.0
            opacity=struct.unpack_from('<f',payload,60)[0]*.01
            mode,attenuate,bounded=payload[56],payload[2],payload[58]
            require(kind<=2 and target in targets and 0<=opacity<=1 and scale>0 and far>0 and mode<=2 and attenuate<=1 and bounded<=1,'Unresolved shadow light')
            lights.append(f'{json.dumps(n["name"])} {json.dumps(targets[target])} {kind} {scale} {far} {cosine} {inverse} {opacity} {mode} {attenuate} {bounded}')
    if actor_only:
        require(not backgrounds,'Actor pack cannot supply map lighting')
        return ('\n'.join(['RADIATA_SHADOW_CASTERS_V1',str(len(casters)),*casters])+'\n').encode()
    require(casters and lights,'No projected shadow bindings')
    return ('RADIATA_PROJECTED_SHADOWS_V2\n'+str(len(casters))+'\n'+'\n'.join(casters)+'\n'+str(len(lights))+'\n'+'\n'.join(lights)+'\n'+str(len(receivers))+'\n'+'\n'.join(receivers)+'\n').encode()
