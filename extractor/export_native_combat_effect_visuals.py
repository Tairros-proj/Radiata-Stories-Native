"""Append extracted special-effect geometry and supported motion tracks.

The base world must reproduce the accepted runtime world byte-for-byte. Effect
actors remain dormant until a native event selects them. Unsupported particle
families and material controls are retained in the audit, never approximated.
"""
import argparse,hashlib,json,shlex
from pathlib import Path
from native_scene_assets import compile_scene,extract as model_scene,require
from native_story_assets import compose_actor
from native_asset_layout import rgba_to_png
from native_actor_assets import bind_clip,event_bank
from native_motion_requests import transition_policies
from extract_radiata_resources import character_resource_id
from radiata_archive import member


def disconnect_unadmitted_emitters(clip,emitter_nodes=()):
    """Keep a complete audit while enforcing the mesh-motion service boundary."""
    admitted={'position','scale','rotation','quaternion','visibility','opacity','color','uv_offset','control','morph_weight'}
    excluded=[]
    for track in clip['tracks']:
        for channel in track['channels']:
            require(channel['property'] in admitted or channel['property']=='emission_rate',
                    'Special mesh motion requires an unaudited service: '+channel['property'])
            if channel['property']=='emission_rate' and track['node'] not in emitter_nodes:
                excluded.append(dict(node=track['node'],channel=channel,
                    reason='LCTP emitter shape/distribution is not admitted; no particle service'))
        track['channels']=[c for c in track['channels'] if c['property']!='emission_rate' or track['node'] in emitter_nodes]
    clip['tracks']=[t for t in clip['tracks'] if t['channels']]
    return excluded


def export(package,world_source,models,extracted,resources,index,output):
    require(not output.exists(),'Require fresh special visual component')
    original=package/'data/Original';prefix='Combat/Visuals/map-0388'
    world=json.loads(world_source.read_text())
    require(compile_scene(world)==(original/prefix/'scene.rscene').read_bytes(),
            'Source world differs from accepted world; do not discard other geometry work')
    manifest=json.loads((models/'manifest.json').read_text());files=[];new_models=[];new_motions=[];gaps=[]
    output.mkdir(parents=True)
    def write(logical,data):
        require(logical not in files,'Duplicate special visual file')
        target=output/logical;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(data);files.append(logical)
    q=json.dumps
    # The carrier4135 contains debug arrows, not rendered special-effect art.
    # Badge4054 needs its separate screen-space material/control owner first.
    for actor in (4152,4188,4189):
        m=next(m for m in manifest['models'] if m['actor']==actor and m['model']==1)
        previous=json.loads((models/Path(m['path']).with_suffix('.json')).read_text())
        source_models=list((extracted/f'resources/actor-{actor:05d}-model-01/member-0001/decoded-0000').glob('source.*'))
        require(len(source_models)==1,'Ambiguous special geometry source')
        # Re-extract selected effects so the current reusable material decoder
        # is applied, not an old JSON snapshot predating inline FPS materials.
        # Accepted intro/story/fighter geometry remains entirely untouched.
        base=model_scene(source_models[0],geometry_only=True)
        require(base['source_sha256']==previous['source_sha256'] and
                [n['name'] for n in base['nodes']]==[n['name'] for n in previous['nodes']] and
                [m['id'] for m in base['meshes']]==[m['id'] for m in previous['meshes']],
                'Special source identity/topology changed')
        logical=f'Actor/{actor}:0';identity=logical+'/Model/1'
        require(not any(n['name']==logical for n in world['nodes']),'Effect actor already resident')
        parent=len(world['nodes']);world['nodes'].append(dict(name=logical,parent=-1,kind='actor',mesh='',visible=False,
            position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1],geometry_position=[0,0,0],geometry_rotation=[0,0,0,1],
            geometry_scale=[1,1,1],color=[1,1,1,1],inherit_color=False))
        model_index=len(world['nodes']);world=compose_actor(world,base,identity);world['nodes'][model_index]['parent']=parent
        new_models.append(f'{actor} 1 {q(logical)} {q(identity)}')
        motion=next(c for c in manifest['motions'] if c['actor']==actor and c['bank']=='event-1401' and c['clip']==1)
        logical_motion=f'Combat/Effects/actor-{actor:04d}/event-1401-001.rmotion'
        source=event_bank((resources/f'file-{character_resource_id(actor):04d}.bin').read_bytes(),index.read_bytes(),actor,motion['bank_code'])
        clip=bind_clip(base,member(source,motion['clip']*2),allow_incomplete=True)
        # The generic converter correctly retains emitter curves for callers
        # with a particle owner. This visual component has explicitly rejected
        # these unsupported LCTP shapes; do not bind their rate curves to a
        # nonexistent emitter or weaken the runtime motion capability gate.
        excluded=disconnect_unadmitted_emitters(clip)
        clip.update(meshes=[],emitters=[],motion_only=True)
        for n in clip['nodes']:n['mesh']=''
        transition_policies(clip);write(logical_motion,compile_scene(clip))
        new_motions.append(f'{q(f"combat-effect/{actor}/1")} {actor} 1 {q(logical_motion)} ""')
        gaps.append(dict(actor=actor,model=m['unresolved'],motion=motion['unresolved'],unconnected_services=excluded))
    write(f'{prefix}/scene.rscene',compile_scene(world))
    rows=(original/prefix/'visuals.txt').read_text().splitlines()
    require(rows[0]=='RADIATA_COMBAT_VISUALS_V2','Unexpected base visual format')
    model_count=int(rows[6]);motion_at=7+model_count;motion_count=int(rows[motion_at])
    updated=rows[:6]+[str(model_count+len(new_models))]+rows[7:motion_at]+new_models
    updated+=[str(motion_count+len(new_motions))]+rows[motion_at+1:motion_at+1+motion_count]+new_motions+rows[motion_at+1+motion_count:]
    write(f'{prefix}/visuals.txt',('\n'.join(updated)+'\n').encode())
    texture_rows=(original/prefix/'textures.txt').read_text().splitlines();require(texture_rows[0]=='RADIATA_TEXTURES_V2','Invalid texture catalog')
    textures={row[0]:tuple(row[1:]) for line in texture_rows[2:] if (row:=shlex.split(line))}
    extracted_textures={t['asset_id']:t for t in json.loads((extracted/'manifest.json').read_text())['textures']}
    needed={key for m in world['meshes'] for key in [m['texture']]+[s['texture'] for s in m.get('submeshes',[])] if key}
    needed.update(e['texture'] for e in world['emitters'])
    for key in sorted(needed-textures.keys()):
        require(key in extracted_textures,'Missing effect texture '+key);t=extracted_textures[key]
        # Content-derived names stay stable if extraction traversal changes.
        logical='Textures/Combat/Effects/'+hashlib.sha256(key.encode()).hexdigest()[:20]+'.png'
        target=output/logical;target.parent.mkdir(parents=True,exist_ok=True)
        rgba_to_png(extracted/t['rgba_file'],target,t['width'],t['height']);files.append(logical)
        textures[key]=(logical,'authored128')
    rows=[f'{key} {q(textures[key][0])} {textures[key][1]}' for key in sorted(needed)]
    write(f'{prefix}/textures.txt',('RADIATA_TEXTURES_V2\n'+str(len(rows))+'\n'+'\n'.join(rows)+'\n').encode())
    report=dict(format='radiata.native-special-effects.v1',files=files,nodes=len(world['nodes']),meshes=len(world['meshes']),
        supported=['source mesh geometry/materials','source supported animation channels','event-owned instance placement/attachments'],
        gaps=gaps,limitations=['Unsupported LCTP emitter shapes/distributions are not drawn',
            'Badge4054 screen-space material owner is not implemented','Carrier4135 debug arrows are deliberately excluded'])
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    (output/'scene.json').write_text(json.dumps(world,indent=2)+'\n')
    return report
