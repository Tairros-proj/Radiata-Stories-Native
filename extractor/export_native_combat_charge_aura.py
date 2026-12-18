"""Extract source full-gauge effect art and data-driven resident lifetimes.

399494 gates the action-owned effect;38df80 loads actor4054/model1, starts
event1401 clip1 and queues clip2 looping. This is not the transient4152 title.
"""
import argparse,copy,hashlib,json,math,shlex,struct
from pathlib import Path
from native_scene_assets import compile_scene,extract,require
from native_actor_assets import character_component,event_bank,bind_clip
from native_story_assets import compose_actor
from native_motion_requests import transition_policies
from native_asset_layout import rgba_to_png
from native_combat_geometry import decode_geometry
from export_native_combat_actor_properties import loadout_models
from extract_radiata_resources import character_resource_id
from radiata_archive import member,unpack_asset
from native_uv_modifiers import bake_constant_uv_modifiers


def auto_scale(world,actor,model,geometry):
    """38ef90 fallback using the actual loaded MoveAtr spherical geometry.

    2a2090 selects ownerflag10/MoveAtr, builds height from worldY difference,
    shape centerY, geometryPositionY and radius. 38ea30 multiplies sphere
    radius by1.2;38ef90 averages height/170 and this radius/30. Non-identity
    anchor chains and other shape kinds require their own verified importer.
    """
    prefix=f'Actor/{actor}:0/Model/{model}/'
    require(not any(n['name'].startswith(prefix+'AutoScaleAdjust') for n in world['nodes']),
            'AutoScaleAdjust helper requires its own scale binding')
    candidates=[n for n in world['nodes'] if n['name'].startswith(prefix+'MoveAtr@')]
    require(len(candidates)==1,'Missing/ambiguous auto-scale movement anchor')
    node=candidates[0];chain=node
    while chain['name'].startswith(prefix):
        require(chain['position']==[0,0,0] and chain['rotation']==[0,0,0,1] and chain['scale']==[1,1,1],
                'Non-identity movement anchor requires full source auto-scale transform')
        chain=world['nodes'][chain['parent']]
    owners=[x for x in geometry['owners'] if x['name']=='MoveAtr' and x['flags']&16 and x['first_shape']>=0]
    require(len(owners)==1,'Missing source auto-scale collision owner')
    shape=geometry['shapes'][owners[0]['first_shape']]
    require(shape['kind']==1 and shape['flags']&32 and node['geometry_rotation']==[0,0,0,1],
            'Unsupported auto-scale shape/geometry orientation')
    # Spherical source geometry+c records preserve these floats verbatim.
    height=-shape['center'][1]+node['geometry_position'][1]+shape['radius']
    radius=shape['radius']*1.2
    scale=(height/170+radius/30)*.5
    require(math.isfinite(scale) and scale>0,'Invalid source auto-scale')
    return dict(scale=scale,height=height,radius=radius,source_shape=copy.deepcopy(shape),
        source_getters=[0x38ef40,0x38ea30,0x38ef90],source_geometry_builder=0x2a2090)


def export(package,world_source,extracted,resources,fighter_resources,index,output):
    require(not output.exists(),'Require fresh charge aura component')
    original=package/'data/Original';prefix='Combat/Visuals/map-0388'
    world=json.loads(world_source.read_text());accepted=compile_scene(world)
    require(accepted==(original/prefix/'scene.rscene').read_bytes(),'Source world differs from accepted world')
    descriptor=index.read_bytes();source=resources/f'file-{character_resource_id(4054):04d}.bin'
    source_bytes=source.read_bytes();component=character_component(source_bytes,descriptor,4054,0,1)
    source_model=extracted/'resources/actor-04054-model-01/member-0001/decoded-0000/source.fps'
    require(source_model.read_bytes()==unpack_asset(member(component,1)),'Effect geometry identity mismatch')
    base=extract(source_model,geometry_only=True)
    require(len(base['nodes'])==16 and len(base['meshes'])==7 and not base.get('emitters'),'Unexpected aura topology')
    bank=event_bank(source_bytes,descriptor,4054,0x1401)
    base,all_clips,uv_evidence=bake_constant_uv_modifiers(base,source_model.read_bytes(),{i:member(bank,i*2) for i in (1,2,3)})
    clips={i:all_clips[i] for i in (1,2)}
    # Constant IDOM UVs are certified/baked; static2a opacity is decoded by
    # the shared animation importer. No unresolved aura channels are admitted.
    for clip in clips.values():
        gaps=clip['unresolved']['actor_animation']
        require(not gaps,'Unexpected aura animation gap')
    files=[];output.mkdir(parents=True)
    def write(logical,data):
        require(logical not in files,'Duplicate aura file');p=output/logical;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(data);files.append(logical)
    for i,clip in clips.items():
        clip.update(meshes=[],emitters=[],motion_only=True)
        for node in clip['nodes']:node['mesh']=''
        transition_policies(clip);write(f'Combat/Effects/charge-aura/clip-{i:03d}.rmotion',compile_scene(clip))
    models=loadout_models((original/'Config/combat-loadouts.txt').read_text());model_rows=[];motion_rows=[];owners=[];q=json.dumps
    for actor,model in models:
        fighter_component=character_component((fighter_resources/f'file-{character_resource_id(actor):04d}.bin').read_bytes(),descriptor,actor,0,model)
        geometry=decode_geometry(unpack_asset(member(fighter_component,2)))
        owner=dict(actor=actor,model=model,auto_scale=auto_scale(world,actor,model,geometry),fade_ticks=20,instances=[])
        # At integer60Hz updates, alternating on/off can activate every2ticks.
        # One active plus ten still-fading instances covers the full source
        # 20tick deferred lifetime without truncating a valid prior effect.
        for slot in range(11):
            identity=0x800000+actor*32+slot;logical=f'Effect/ChargeAura/{actor}/{slot}'
            require(not any(n['name']==logical for n in world['nodes']),'Aura instance already resident')
            root=len(world['nodes']);world['nodes'].append(dict(name=logical,parent=-1,kind='actor',mesh='',visible=False,
                position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1],geometry_position=[0,0,0],geometry_rotation=[0,0,0,1],geometry_scale=[1,1,1],color=[1,1,1,1],inherit_color=False))
            model_root=len(world['nodes']);model_name=logical+'/Model/1';world=compose_actor(world,base,model_name);world['nodes'][model_root]['parent']=root
            model_rows.append(f'{identity} 1 {q(logical)} {q(model_name)}')
            keys=[]
            for clip in (1,2):
                key=f'combat-charge-aura/{actor}/{slot}/{clip}';keys.append(key)
                motion_rows.append(f'{q(key)} {identity} 1 "Combat/Effects/charge-aura/clip-{clip:03d}.rmotion" ""')
            owner['instances'].append(dict(identity=identity,node=logical,model=1,enter=keys[0],loop=keys[1]))
        owners.append(owner)
    rows=(original/prefix/'visuals.txt').read_text().splitlines();require(rows[0]=='RADIATA_COMBAT_VISUALS_V2','Unknown visual catalog')
    models_n=int(rows[6]);motion_at=7+models_n;motion_n=int(rows[motion_at])
    updated=rows[:6]+[str(models_n+len(model_rows))]+rows[7:motion_at]+model_rows+[str(motion_n+len(motion_rows))]+rows[motion_at+1:motion_at+1+motion_n]+motion_rows+rows[motion_at+1+motion_n:]
    write(prefix+'/visuals.txt',('\n'.join(updated)+'\n').encode());write(prefix+'/scene.rscene',compile_scene(world))
    catalog=['RADIATA_COMBAT_CHARGE_AURAS_V1',str(len(owners))]
    for owner in owners:
        catalog.append(f"{owner['actor']} {owner['auto_scale']['scale']:.9g} 20 {len(owner['instances'])}")
        catalog.extend(f"{i['identity']} 1 {q(i['enter'])} {q(i['loop'])}" for i in owner['instances'])
    write('Config/combat-charge-auras.txt',('\n'.join(catalog)+'\n').encode())
    texture_rows=(original/prefix/'textures.txt').read_text().splitlines();require(texture_rows[0]=='RADIATA_TEXTURES_V2','Unknown texture catalog')
    textures={row[0]:tuple(row[1:]) for line in texture_rows[2:] if (row:=shlex.split(line))}
    extracted_textures={t['asset_id']:t for t in json.loads((extracted/'manifest.json').read_text())['textures']}
    needed={key for mesh in base['meshes'] for key in [mesh['texture']]+[g['texture'] for g in mesh.get('submeshes',[])] if key}
    for key in sorted(needed-textures.keys()):
        require(key in extracted_textures,'Missing aura texture '+key);t=extracted_textures[key]
        logical='Textures/Combat/Effects/'+hashlib.sha256(key.encode()).hexdigest()[:20]+'.png'
        target=output/logical;target.parent.mkdir(parents=True,exist_ok=True);rgba_to_png(extracted/t['rgba_file'],target,t['width'],t['height']);files.append(logical)
        textures[key]=(logical,'authored128')
    write(prefix+'/textures.txt',('RADIATA_TEXTURES_V2\n'+str(len(textures))+'\n'+''.join(f'{k} {q(v[0])} {v[1]}\n' for k,v in sorted(textures.items()))).encode())
    report=dict(format='radiata.native-combat-charge-aura.v1',files=files,owners=owners,source_actor=4054,source_model=1,
        source_sha256=hashlib.sha256(source_bytes).hexdigest(),accepted_scene_sha256=hashlib.sha256(accepted).hexdigest(),
        clips=[dict(clip=i,duration=c['motion_duration'],gaps=c['unresolved']['actor_animation']) for i,c in clips.items()],uv_modifiers=uv_evidence,
        limitations=['BillDummy kind9 is a plain transform; no name-derived billboard policy is applied',
            'Pool bounded to one activation per two integer simulation ticks'])
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n');(output/'scene.json').write_text(json.dumps(world,indent=2)+'\n')
    return report
