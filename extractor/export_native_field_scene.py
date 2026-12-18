"""Compose native field rooms and their story cast from extracted scene packs.

Each pack owns its geometry/identity. Reuse installed motions and textures
only after validating the exact binary or source identity. Source archives
are extraction inputs only and are never referenced in the output.
"""
import argparse
import json
import shlex
from pathlib import Path
from native_scene_assets import require, compile_scene, bind_world_particles, source_id as asset_identity
from native_story_assets import compose_actor, native_story_camera
from native_face_assets import bind as bind_face, compile_faces
from native_aim import bind as bind_aim, compile_aim
from native_dynamics_assets import bind_dynamics, compile_dynamics
from native_shadow_assets import compile_shadows
from native_environment_assets import bind_environment, compile_environment
from native_asset_layout import rgba_to_png, original_rgba
from native_motion_graphs import source_tables, import_profile, compile_graph
from native_actor_assets import event_bank, bind_clip, character_component
from native_motion_requests import transition_policies
from extract_radiata_resources import character_resource_id
from native_waypoints import model_collision_policy, collision_command, decode_path, compile_path
from radiata_archive import member, members, unpack_asset

ROOT=Path(__file__).resolve().parents[1]
TASK=ROOT/'work/native-field-20261213'
q=json.dumps

def root(name):
    return dict(name=name,parent=-1,kind='actor',mesh='',visible=True,
                position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1],
                geometry_position=[0,0,0],geometry_rotation=[0,0,0,1],
                geometry_scale=[1,1,1],color=[1,1,1,1],inherit_color=False)

def actor_name(actor):return f'Actor/{actor&65535}:{actor>>16}'

def read(p):return json.loads(p.read_text(encoding='utf-8'))

def catalog(magic,rows):
    return ('\n'.join([magic,str(len(rows)),*rows])+'\n').encode()

def fold_constant_emitter_color(base,pack,c,data):
    """Drop only redundant constant channels equal to the authored birth color."""
    actor=c['actor']&65535
    index=(ROOT/'work/native-newgame-20261101/system-resources/file-0005.bin').read_bytes()
    raw=(pack/f'resources/file-{character_resource_id(actor):04d}.bin').read_bytes()
    bank=event_bank(raw,index,actor,c['bank_code'])
    clip=bind_clip(base,unpack_asset(member(bank,2*c['clip'])),allow_incomplete=True)
    colors={e['node']:e['color']['mean'][:3] for e in base['emitters']}
    folded=[]
    for track in clip['tracks']:
        for channel in track['channels']:
            if channel['property']!='particle_color':continue
            value=colors[track['node']]
            keys=channel['keys']
            require(channel['before']==channel['after']=='clamp' and
                    all(k['value']==value for k in keys) and
                    all(not any(k['outgoing']) for k in keys[:-1]) and
                    all(not any(k['incoming']) for k in keys[1:]),
                    'Animated particle color needs motion-owned color support')
            folded.append((track,channel))
    if not folded:return data
    clip.update(meshes=[],emitters=[],motion_only=True)
    for node in clip['nodes']:node['mesh']=''
    transition_policies(clip)
    require(compile_scene(clip)==data,'Unexpected emitter motion conversion')
    for track,channel in folded:track['channels'].remove(channel)
    clip['tracks']=[t for t in clip['tracks'] if t['channels']]
    return compile_scene(clip)

def installed_assets(installed):
    textures={};motions={}
    for component in ('opening','precombat','postcombat'):
        for suffix,store,index in [('scene-textures',textures,1),('cast-motions',motions,2)]:
            path=installed/f'Config/{component}-{suffix}.txt'
            if not path.is_file():continue
            for row in path.read_text().splitlines()[2:]:
                words=shlex.split(row)
                if words and (installed/words[index]).is_file():
                    store[words[0]]=words[index]
    return textures,motions

def scheduled_clip(pack,actor,model,base,raw,script,offset,bank,request):
    """Bind an NPC's scheduled idle to an independent native motion owner."""
    import struct
    index=(ROOT/'work/native-newgame-20261101/system-resources/file-0005.bin').read_bytes()
    blob=(pack/f'resources/file-{character_resource_id(actor&65535):04d}.bin').read_bytes()
    code=member(unpack_asset(member(character_component(blob,index,actor&65535,7,script),2)),1)
    op,policy,motion,repeat=struct.unpack_from('<4I',code,offset)
    require(op==0x80200323 and policy==6 and motion==request and repeat==0xffffffff,
            'Changed schedule animation binding')
    number=motion&0xffffff
    slot=(motion>>24)-1
    source=member(event_bank(blob,index,actor&65535,bank),2*number)
    clip=bind_clip(base,unpack_asset(source),allow_incomplete=True,source_model=unpack_asset(member(raw,1)))
    clip.update(meshes=[],emitters=[],motion_only=True)
    for node in clip['nodes']:node['mesh']=''
    transition_policies(clip)
    record=dict(actor=actor,model=model,bank=f'event-{bank:04x}',bank_code=bank,
                bank_slot=slot,clip=number,unresolved=clip['unresolved']['actor_animation'],
                duration=clip['motion_duration'],schedule=[script,offset])
    return record,compile_scene(clip)

def compose(out,component,mapdir,maps,packs,event,hidden,*,extra_sources=(),schedules=None,
            texture_order=()):
    out.mkdir(exist_ok=True,parents=True)
    installed=ROOT/'Native/data/Original'
    oldtex,oldmotions=installed_assets(installed)
    files=[];bindings={};backgrounds={};environment=[];gaps=[]
    def write(logical,data):
        require(logical not in files,'Duplicate field asset '+logical)
        path=out/logical;path.parent.mkdir(parents=True,exist_ok=True)
        path.write_bytes(data);files.append(logical)
    def config(name,data):write(f'Config/{component}-{name}.txt',data)
    folder='Scenes/'+component.capitalize()
    scene=dict(format='radiata-native-scene-v1',ticks_per_second=60,nodes=[],meshes=[],tracks=[],emitters=[])
    template=None;sources=[]
    for bg in maps:
        directory,=[d for d in (mapdir,mapdir/'adjacent',*extra_sources)
                    if (d/f'resources/file-{bg+206:04d}.bin').is_file()]
        extracted=directory/'background-extracted'
        if extracted not in sources:sources.append(extracted)
        raw=(directory/f'resources/file-{bg+206:04d}.bin').read_bytes()
        base=read(directory/f'native-backgrounds/map-{bg:04d}.json')
        backgrounds[f'Map/{bg}']=unpack_asset(member(raw,3))
        require(7 not in members(raw),'Uncompiled map task')
        base,curves=bind_environment(base,unpack_asset(member(raw,4)),f'Map/{bg}')
        environment+=curves
        # Source 165/0 hides the occluding corridor side and its fixture parent.
        if bg==165:
            from story_event_reader import inventory
            from struct import pack
            rows=inventory(member(unpack_asset(member(raw,2)),0))['instructions']
            for r in rows:
                if r['opcode']==0x47 and r['flags']==0x43:
                    prefix=pack('<4I',*r['operands']).split(b'\x00')[0].decode('ascii')
                    for n in base['nodes']:
                        if n.get('source_name',n['name']).startswith(prefix):n['visible']=False
        if not template:template=next(n['camera'] for n in base['nodes'] if n.get('source_name',n['name'])=='RailCam01')
        idx=len(scene['nodes']);scene=compose_actor(scene,base,f'Map/{bg}',in_place=True)
        scene['nodes'][idx]['visible']=False
        bindings[str(bg)]={n.get('source_name',n['name']):f'Map/{bg}/'+n['name'] for n in base['nodes']}
        gaps.append(dict(map=bg,unresolved=base['unresolved'],resolved_environment=base['native_world_environment']))
    faces=[];aim=[];dynamics=[];models=[];motions=[];graphs=[];policies={}
    metadata=dict(models=[],motions=[]);textures={}
    tables=source_tables((ROOT/'analysis/transition-loaded-memory.elf').read_bytes())
    for pack,cast in packs:
        sources.append(pack/'cast-extracted/extracted')
        manifest=read(cast/'manifest.json')
        require(not manifest['failed_clips'],'Missing field actor clips')
        for k in metadata:metadata[k]+=manifest[k]
        for actor in sorted({m['actor'] for m in manifest['models']}):
            logical=actor_name(actor);parent=len(scene['nodes'])
            scene['nodes'].append(dict(root(logical),visible=actor not in hidden))
            for m in [m for m in manifest['models'] if m['actor']==actor]:
                model=m['model'];identity=f'{logical}/Model/{model}'
                base=read(cast/Path(m['path']).with_suffix('.json'))
                if any(n['kind']=='emitter' for n in base['nodes']):
                    rawdir=pack/'cast-extracted/extracted/resources'/Path(m['path']).stem/'member-0001/decoded-0000'
                    src,=rawdir.glob('source.*')
                    emitters,unsupported=bind_world_particles(src.read_bytes(),base,asset_identity(src))
                    if unsupported:gaps.append(dict(actor=actor,model=model,particles=unsupported))
                    base['emitters']=emitters
                idx=len(scene['nodes']);scene=compose_actor(scene,base,identity,in_place=True)
                scene['nodes'][idx]['parent']=parent
                models.append(f'{q(logical)} {model} {q(identity)}')
                data=(pack/f'cast-extracted/resolved/actor-{actor:05d}-model-{model:02d}.bin').read_bytes()
                rcad=unpack_asset(member(data,0))
                policies[actor,model]=model_collision_policy(rcad)
                dynamics+=bind_dynamics(unpack_asset(member(data,1)),base,identity)
                if rcad[9]&128:faces.append(bind_face(rcad,base,identity))
                if any(n.get('source_name',n['name'])=='LOOK' for n in base['nodes']):aim.append(bind_aim(rcad,base,identity))
                bindings[f'{actor}:{model}']={n.get('source_name',n['name']):logical+'/'+n['name'] for n in base['nodes']}
                gaps.append(dict(actor=actor,model=model,unresolved=base['unresolved']))
                key=f'cast/{actor}/{model}';base_clips={}
                rootmotion=next((n['name'] for n in base['nodes'] if n.get('source_name',n['name'])=='MoveBox'),'')
                clips=[(c,(cast/c['path']).read_bytes()) for c in manifest['motions'] if c['actor']==actor and c['model']==model]
                schedule=(1,164,0x0801,0x02000034) if (actor,model)==(96,1) else (schedules or {}).get((actor,model))
                if schedule:
                    record,compiled=scheduled_clip(pack,actor,model,base,data,*schedule)
                    clips.append((record,compiled));metadata['motions'].append(record)
                for c,data in clips:
                    name=f'{key}/{c["bank"]}/{c["clip"]}'
                    if base.get('emitters') and c.get('bank_code') is not None:
                        data=fold_constant_emitter_color(base,pack,c,data)
                    shared=f'cast/{actor&65535}/{model}/{c["bank"]}/{c["clip"]}'
                    if shared in oldmotions and (installed/oldmotions[shared]).read_bytes()==data:
                        path=oldmotions[shared]
                    else:
                        path=f'{folder}/Motions/actor-{actor:04d}/model-{model:02d}/{c["bank"]}-{c["clip"]:03d}.rmotion'
                        write(path,data)
                    motions.append(f'{q(name)} {q(logical)} {q(path)} {q(rootmotion)} {q(identity)}')
                    if c['bank']=='base':base_clips[c['clip']]=name
                if base_clips:
                    graph=import_profile(base_clips,tables);path=f'{folder}/Movement/actor-{actor:04d}-model-{model:02d}.rgraph'
                    write(path,compile_graph(graph))
                    graphs.append(f'{q(key)} {q(logical)} {q(path)}')
    (out/'bindings.json').write_text(q(bindings,indent=2)+'\n')
    (out/'cast.json').write_text(q(metadata,indent=2)+'\n')
    routes=[];selected={};initial={}
    for (a,m),p in policies.items():initial.setdefault(a,p)
    collision=initial.copy()
    for c in read(event)['instructions']:
        op,w=c['opcode'],c['operands']
        if op not in (0x20,0x2f,0x28):continue
        actor=1 if w[0]==9900 else w[0]
        if op==0x20:
            selected[actor]=w[2]&255;collision[actor]=policies[actor,selected[actor]]
        elif op==0x2f:collision_command(dict(c,operands=[actor,*w[1:]]),collision)
        elif op==0x28:
            at=c['byte_offset'];path=f'{folder}/Movement/route-{at}.waypoints'
            # 406784: the 0x08 command modifier leaves the buffer layout intact.
            flags=c['flags']
            if flags==11:
                require(len(w)==4 and w[-1]>>24==0,'Unsupported extended path action')
                flags=3
            write(path,compile_path(decode_path(dict(c,flags=flags),grounded=bool(collision[actor]&2))))
            routes.append(f'"{component}/route/{at}" {q(actor_name(actor))} "cast/{actor}/{selected[actor]}" {q(path)}')
    world=[f'RADIATA_SCENE_WORLD_V1 {len(initial)} {len(maps)}']+[f'{a} {p}' for a,p in sorted(initial.items())]+[f'{bg} 298' for bg in maps]
    config('world', ('\n'.join(world)+'\n').encode())
    camera=len(scene['nodes'])
    scene['nodes'] += [dict(root('StoryCamera'),kind='camera',camera=dict(native_story_camera(template),target=camera+1)),dict(root('StoryAim'),kind='target')]
    scene['nodes'][camera]['fit_skeletal_near_plane']=True
    for mesh in scene['meshes']:
        if mesh['id'].startswith('Map/'):mesh['material']['cull_back']=False
        mesh['material']['depth_write']=mesh['material']['blend']=='opaque'
    write(f'{folder}/scene.rscene',compile_scene(scene))
    config('shadows',compile_shadows(scene,backgrounds))
    config('environment',compile_environment(environment))
    config('dynamics',compile_dynamics(dynamics))
    config('faces',compile_faces(faces));config('aim',compile_aim(aim))
    for logical,magic,rows in [('models','RADIATA_ACTOR_MODELS_V1',models),('cast-motions','RADIATA_MOTIONS_V3',motions),
        ('motion-graphs','RADIATA_MOTION_GRAPHS_V1',graphs),('waypoints','RADIATA_WAYPOINT_CATALOG_V1',routes)]:
        config(logical,catalog(magic,rows))
    for source in sources:
        for t in read(source/'manifest.json')['textures']:textures.setdefault(t['asset_id'],(source,t))
    needed={t for m in scene['meshes'] for t in [m['texture']]+[g['texture'] for g in m.get('submeshes',[])] if t}
    needed.update(e['texture'] for e in scene['emitters'])
    rows=[]
    # Keep core room override paths stable as optional maps are appended.
    def order(identity):
        if not identity.startswith('map-'):return (-1,identity)
        return (maps.index(int(identity[4:8])),identity)
    # Appending cast members must not renumber existing Custom texture overrides.
    require(set(texture_order)<=needed and len(texture_order)==len(set(texture_order)),
            'Invalid or stale base field texture catalog')
    for i,identity in enumerate([*texture_order,*sorted(needed-set(texture_order),key=order)]):
        source_id=identity
        if identity.startswith('actor-'):
            prefix,suffix=identity.split('-model-',1)
            source_id=f'actor-{int(prefix[6:])&65535:05d}-model-{suffix}'
        require(identity in textures,'Unresolved texture '+identity)
        source,t=textures[identity]
        if source_id in oldtex and original_rgba(installed/oldtex[source_id])==(source/t['rgba_file']).read_bytes():
            logical=oldtex[source_id]
        else:
            logical=f'Textures/{component.capitalize()}/material-{i:03d}.png'
            path=out/logical;path.parent.mkdir(parents=True,exist_ok=True)
            rgba_to_png(source/t['rgba_file'],path,t['width'],t['height']);files.append(logical)
        rows.append(f'{identity} {q(logical)} authored128')
    config('scene-textures',catalog('RADIATA_TEXTURES_V2',rows))
    (out/'scene.json').write_text(q(scene,indent=2)+'\n')
    (out/'manifest.json').write_text(q(dict(files=files,gaps=gaps),indent=2)+'\n')
    print(len(files),'files',len(scene['nodes']),'nodes',len(scene['meshes']),'meshes',len(motions),'motions',len(routes),'paths',len(needed),'textures')
