"""Compile a native story cast from explicit scene loads and equipment requests.

Physical archives, decoded PS2 data and export provenance stay in work/.
The scene packer consumes the same model/clip catalog as the precombat scene.
"""
from pathlib import Path
import argparse
from collections import Counter
import json
import shutil

from export_native_actor_resources import export
from extract_radiata_resources import character_resource_id, extract
from native_actor_assets import bind_clip, event_bank
from native_scene_assets import compile_scene, require
from native_motion_requests import transition_policies
from native_dynamics_assets import bind_dynamics, compile_dynamics
from native_face_assets import bind as bind_face, compile_faces
from native_aim import bind as bind_aim, compile_aim
from native_motion_graphs import source_tables, import_profile, compile_graph
from native_waypoints import model_collision_policy
from radiata_archive import member, unpack_asset


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'work/native-combat-20261102'


def dependencies(rows, equipment):
    loads = [row for row in rows if row['opcode'] == 0x20]
    require(loads and all(r['flags'] == 1 for r in loads), 'Missing or unsupported cast load')
    by_actor = {row['actor']: row for row in equipment['actors']}
    props = {}
    for row in rows:
        if row['kind'] != 'character_equipment_control' or row['flags'] != 0x81:
            continue
        owner, packed = row['operands']
        category = packed >> 24
        require(not packed & 0xffffff and owner in by_actor, 'Unsupported equipment request')
        matches = [v for v in by_actor[owner]['visuals'] if v['category'] == category]
        require(len(matches) == 1 and matches[0]['attachments'], 'Missing initial equipment')
        for prop in matches[0]['attachments']:
            actor, model = prop['actor'], prop['model']
            require(0 < model < 255 and props.setdefault(actor, model) == model, 'Conflicting prop models')
    for actor, model in sorted(props.items()):
        loads.append(dict(opcode=0x20, flags=1, operands=[actor, 1, 0x10000 | model]))
    return loads, props


def verify_cast(output, catalog):
    """Preflight cast clips, attachment resources and all model-specific catalogs."""
    metadata=json.loads((catalog / 'manifest.json').read_text())
    assets=output / 'cast-extracted'
    textures={e['asset_id'] for e in json.loads((assets / 'extracted/manifest.json').read_text())['textures']}
    tables=source_tables((ROOT / 'analysis/transition-loaded-memory.elf').read_bytes())
    policies={}
    faces=[];aim=[];chains=[];failures=[]
    for model in metadata['models']:
        actor, variant=model['actor'], model['model']
        path=Path(model['path'])
        scene=json.loads((catalog / path.with_suffix('.json')).read_text())
        require(compile_scene(scene)==(catalog / path).read_bytes(), 'Stale actor model')
        require(all(not name or name in textures for m in scene['meshes']
                    for name in [m['texture']] + [g['texture'] for g in m.get('submeshes',[])]),
                'Missing cast texture')
        raw=(assets / 'resolved' / path.with_suffix('.bin')).read_bytes()
        rcad=unpack_asset(member(raw, 0))
        policy=model_collision_policy(rcad)
        require(policies.setdefault(actor,policy)==policy, 'Variant-specific collision policy')
        identity=f'Actor/{actor}:0/Model/{variant}'
        if rcad[9] & 128:
            faces.append(bind_face(rcad,scene,identity))
        if any(n.get('source_name', n['name'])=='LOOK' for n in scene['nodes']):
            aim.append(bind_aim(rcad,scene,identity))
        try:
            chains.extend(bind_dynamics(unpack_asset(member(raw,1)),scene,identity))
        except ValueError as exc:
            failures.append((identity,str(exc)))
        clips={}
        for c in metadata['motions']:
            if (c['actor'],c['model']) != (actor, variant):
                continue
            require((catalog/c['path']).stat().st_size>8, 'Missing motion')
            if c['bank']=='base':
                clips[c['clip']]=f'cast/{actor}/{variant}/base/{c["clip"]}'
        if clips:
            compile_graph(import_profile(clips,tables))
    require(not failures, 'Dynamics preflight: ' + repr(failures))
    compile_faces(faces)
    compile_aim(aim)
    compile_dynamics(chains)
    print('Verified',len(policies),'actors,',len(faces),'faces,',len(aim),'aim profiles,',
          len(chains),'dynamics chains,',len(textures),'textures')


def rebind(output, index, destination):
    """Resolve duplicate FSS names using original cached cyclic lookup.

    Keep the old compiled motion whenever no duplicates are present. Reject
    new unresolved tracks; never trade valid existing bones for unknown ones.
    """
    source = output / 'native-cast'
    require(not destination.exists(), 'Use a fresh cast export directory')
    metadata = json.loads((source / 'manifest.json').read_text())
    index_data = index.read_bytes()
    def gaps(rows):
        return Counter(json.dumps(g, sort_keys=True) for g in rows)
    changed, resolved, rejected = 0, 0, []
    destination.mkdir(parents=True)
    for model in metadata['models']:
        identity = model['actor'], model['model']
        actor, variant = identity
        path = Path(model['path'])
        for name in (path, path.with_suffix('.json')):
            shutil.copyfile(source / name, destination / name)
        scene = json.loads((source / path.with_suffix('.json')).read_text())
        names = Counter(n.get('source_name', n['name']) for n in scene['nodes'])
        raw = (output / 'cast-extracted/resolved' / path.with_suffix('.bin')).read_bytes()
        model_data = unpack_asset(member(raw, 1))
        banks = {}
        for c in metadata['motions']:
            if (c['actor'], c['model']) != identity:
                continue
            relative = c['path']
            dest = destination / relative
            dest.parent.mkdir(parents=True, exist_ok=True)
            duplicates = [g for g in c['unresolved'] if 'track' in g and names[g['track']['node']] > 1]
            if duplicates:
                code = c['bank_code']
                if code not in banks:
                    if code is None:
                        banks[code] = unpack_asset(member(raw, 4))
                    else:
                        data = (output / 'resources' / f'file-{character_resource_id(actor):04d}.bin').read_bytes()
                        banks[code] = event_bank(data, index_data, actor, code)
                motion = unpack_asset(member(banks[code], 2 * c['clip']))
                try:
                    clip = bind_clip(scene, motion, allow_incomplete=True, source_model=model_data)
                    remaining = clip['unresolved']['actor_animation']
                    require(not (gaps(remaining) - gaps(c['unresolved'])), 'Cyclic binding introduces new gaps')
                    delta = len(c['unresolved']) - len(remaining)
                    require(delta > 0, 'No proven cyclic replacements')
                    clip.update(meshes=[], emitters=[], motion_only=True)
                    for node in clip['nodes']:
                        node['mesh'] = ''
                    transition_policies(clip)
                    binary = compile_scene(clip)
                except ValueError as error:
                    rejected.append(dict(path=relative, reason=str(error)))
                else:
                    dest.write_bytes(binary)
                    c.update(unresolved=remaining,
                             source_animation_bindings=clip['source_animation_bindings'],
                             source_animation_overwrites=clip['source_animation_overwrites'])
                    resolved += delta
                    changed += 1
                    continue
            shutil.copyfile(source / relative, dest)
    metadata['cyclic_lookup'] = dict(rebound_clips=changed, resolved_tracks=resolved, rejected=rejected)
    (destination / 'manifest.json').write_text(json.dumps(metadata, indent=2)+'\n')
    print('Rebound clips', changed, 'resolved tracks', resolved, 'rejected', len(rejected))


def build(event, equipment, image, index, decoder, output, rebind_to, verify):
    if verify is not None:
        return verify_cast(output, verify)
    if rebind_to is not None:
        return rebind(output, index, rebind_to)
    rows = json.loads(event.read_text())['instructions']
    loads, props = dependencies(rows, json.loads(equipment.read_text()))
    ids = {character_resource_id(r['operands'][0] & 65535) for r in loads}
    resources = output / 'resources'
    if not resources.exists():
        extract(image, resources, ids)
    require(all((resources / f'file-{i:04d}.bin').is_file() for i in ids), 'Incomplete actor resource set')
    catalog = output / 'native-cast'
    export(resources, index.read_bytes(), loads, decoder, output / 'cast-extracted', catalog)
    metadata = json.loads((catalog / 'manifest.json').read_text())
    (output / 'cast-dependencies.json').write_text(json.dumps(dict(
        loads=loads, equipment_props=props,
        source_sha256=json.loads(event.read_text())['source_sha256']), indent=2)+'\n')
    require(not metadata['failed_clips'], 'Actor clips rejected: see native-cast/manifest.json')
