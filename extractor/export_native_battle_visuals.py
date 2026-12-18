"""Compose authored battle geometry and resident motions for native rendering.

Reuse accepted native actor materials/rigs and existing profile-relative art.
The selected camera is a diagnostic authored camera, not a certified gameplay
camera controller. No actions, contacts, hit effects or outcome are invented.
"""
import argparse
import hashlib
import json
import shlex
from pathlib import Path
from native_scene_assets import compile_scene,require
from native_scene_composition import subtrees,compose
from native_story_assets import world_backface_culling_safe

def configure_world_depth(world):
    """Opaque 3D map surfaces need depth, unlike legacy ordered 2D scenes.

    Blended artwork retains its existing policy. Per-part blend overrides are
    respected by the renderer; this does not promote effects to opaque.
    """
    for mesh in world['meshes']:
        material=mesh.setdefault('material',{})
        if material.get('blend')=='opaque':
            material['depth_write']=True
            # Keep two-sided decals and mixed winding. Consistent opaque
            # shells should not block the camera from their reverse side.
            if mesh.get('indices') and not mesh.get('skin') and not mesh.get('morphs') and world_backface_culling_safe(mesh):
                material['cull_back']=True
    return world


def initial_motion_row(fighter,converted):
    motion=fighter['motion']
    matching=[m for m in converted if m['actor']==fighter['actor'] and m['path']==motion['path']]
    require(len(matching)==1,'Unresolved authored initial motion')
    require(all(matching[0][k]==motion[k] for k in ('group','slot','clip')),'Initial motion bank mismatch')
    require(motion.get('locomotion_node')==matching[0].get('locomotion_node') and bool(motion.get('locomotion_node')),
            'Initial motion locomotion binding mismatch')
    require(type(motion['root_translation']) is bool and type(motion['root_rotation']) is bool,'Invalid motion travel policy')
    key=f'combat/{fighter["actor"]}/{motion["group"]}/{motion["slot"]}/{motion["clip"]}'
    return (f'{fighter["actor"]} {json.dumps(key)} {motion["speed"]} {motion["blend"]} {motion["repeats"]} '
            f'{int(motion["root_translation"])} {int(motion["root_rotation"])}')


def export(package,arena,cast,motions,recipe,output,camera,cast_textures):
    require(not output.exists(),'Require fresh battle visual component')
    setup=json.loads(recipe.read_text());require(setup['format']=='radiata.authored-combat-visuals.v1','Invalid battle visual recipe')
    fighters=setup['fighters'];require(fighters and len({f['actor'] for f in fighters})==len(fighters),'Duplicate/missing visual fighters')
    identities={f['actor']:f['model'] for f in fighters};attachments=[]
    for fighter in fighters:
        for equipment in fighter['equipment']:
            for item in equipment['attachments']:
                require(item['actor'] not in identities,'Prop instances need explicit separate identities')
                identities[item['actor']]=item['model']
                attachments.append((fighter['actor'],equipment['category'],item['actor'],item['model'],item['mount']))
    world=compose([configure_world_depth(json.loads((arena/'scene.json').read_text())),
                   subtrees(json.loads((cast/'scene.json').read_text()),[f'Actor/{i&65535}:{i>>16}' for i in identities])])
    names={node['name'] for node in world['nodes']};require(camera in names,'Missing authored diagnostic camera')
    for identity,model in identities.items():require(f'Actor/{identity&65535}:{identity>>16}/Model/{model}' in names,'Unresolved native fighter model')
    output.mkdir(parents=True);files=[];prefix=f'Combat/Visuals/map-{setup["map"]:04d}'
    def write(name,data):
        require(name not in files,'Duplicate native battle component path')
        dest=output/name;dest.parent.mkdir(parents=True,exist_ok=True);dest.write_bytes(data);files.append(name)
    scene_path=f'{prefix}/scene.rscene';texture_path=f'{prefix}/textures.txt';catalog=f'{prefix}/visuals.txt'
    write(scene_path,compile_scene(world))
    textures={}
    for source in (package/f'data/Original/Config/map-{setup["map"]:04d}-textures.txt',package/'data/Original'/cast_textures):
        rows=source.read_text().splitlines();require(rows[0]=='RADIATA_TEXTURES_V2' and int(rows[1])==len(rows)-2,'Invalid source texture catalog')
        for line in rows[2:]:
            key,path,alpha=shlex.split(line);require(key not in textures or textures[key]==(path,alpha),'Conflicting resident texture identity')
            textures[key]=(path,alpha)
    needed={key for m in world['meshes'] for key in [m['texture']]+[s['texture'] for s in m.get('submeshes',[])] if key}
    needed.update(e['texture'] for e in world['emitters'])
    require(needed<=textures.keys(),'Missing accepted resident artwork')
    texture_rows=[]
    for key in sorted(needed):
        path,alpha=textures[key];require((package/'data/Original'/path).is_file(),'Resident artwork missing')
        texture_rows.append(f'{key} {json.dumps(path)} {alpha}')
    write(texture_path,('RADIATA_TEXTURES_V2\n'+str(len(texture_rows))+'\n'+'\n'.join(texture_rows)+'\n').encode())
    rows=['RADIATA_COMBAT_VISUALS_V1',json.dumps(scene_path),json.dumps(texture_path),json.dumps(camera),str(len(identities))]
    for actor,model in sorted(identities.items()):
        name=f'Actor/{actor&65535}:{actor>>16}';rows.append(f'{actor} {model} {json.dumps(name)} {json.dumps(name+"/Model/"+str(model))}')
    manifest=json.loads((motions/'manifest.json').read_text());require(not manifest['failed_clips'],'Incomplete combat motion conversion')
    converted=[m for m in manifest['motions'] if m['actor'] in identities and m['model']==identities[m['actor']]]
    require(converted and len(converted)==len(manifest['motions']),'Unexpected combat motion model set')
    rows.append(str(len(converted)))
    for motion in converted:
        logical=(f'Combat/Motions/actor-{motion["actor"]:04d}/model-{motion["model"]:02d}/'
                 f'group-{motion["group"]:02d}-slot-{motion["slot"]:04d}/clip-{motion["clip"]:03d}.rmotion')
        source=motions/motion['path']
        require(source.is_file() and '..' not in Path(motion['path']).parts,'Invalid motion source')
        write(logical,source.read_bytes())
        key=f'combat/{motion["actor"]}/{motion["group"]}/{motion["slot"]}/{motion["clip"]}'
        require(motion.get('locomotion_node'),'Missing source-bound combat locomotion node')
        rows.append(f'{json.dumps(key)} {motion["actor"]} {motion["model"]} {json.dumps(logical)} {json.dumps(motion["locomotion_node"])}')
    rows.append(str(len(fighters)))
    for fighter in fighters:
        spawn=fighter['spawn'];rows.append(f'{fighter["actor"]} {fighter["model"]} '+ ' '.join(str(n) for n in spawn['position']+spawn['rotation']))
    rows.append(str(len(attachments)))
    for actor,category,prop,model,mount in attachments:
        prefix_actor=f'Actor/{actor&65535}:{actor>>16}/Model/{identities[actor]}/'
        matches=[n['name'] for n in world['nodes'] if n['name'].startswith(prefix_actor) and n.get('source_name')==mount]
        require(len(matches)==1,'Ambiguous native weapon mount');rows.append(f'{actor} {category} {prop} {model} {json.dumps(matches[0])}')
    initial=[f for f in fighters if f.get('motion') is not None]
    rows.append(str(len(initial)))
    for fighter in initial:
        rows.append(initial_motion_row(fighter,converted))
    write(catalog,('\n'.join(rows)+'\n').encode())
    report=dict(format='radiata.native-battle-visuals.v1',files=files,catalog=catalog,
        nodes=len(world['nodes']),meshes=len(world['meshes']),textures=len(needed),motions=len(converted),
        recipe_sha256=hashlib.sha256(recipe.read_bytes()).hexdigest(),
        scope='Authored placement, resident rigs/weapons and selected motions; not a played fight or certified gameplay camera',
        limitations=setup['limitations'],unresolved=world['unresolved'])
    report['motion_unresolved']=[dict(actor=m['actor'],group=m['group'],slot=m['slot'],clip=m['clip'],channels=m['unresolved'])
                                 for m in converted if m['unresolved']]
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:report[k] for k in ('nodes','meshes','textures','motions','catalog')}))
