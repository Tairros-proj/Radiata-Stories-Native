"""Export actor 4001's original contact bursts as standalone native scenes.

Extract the character and motion index first with extract_radiata_resources.py
--character 4001 --file 5. The normal request is the action's resource/slot
(39cf98); critical preset 5 resolves through 390c40's table at 3f1cb0.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from extract_radiata_assets import fis
from extract_radiata_resources import character_resource_id
from native_actor_assets import bind_clip, character_component, event_bank
from native_asset_layout import original_rgba, rgba_to_png
from native_scene_assets import bind_particle_space, bind_world_particles, compile_scene, extract, require
from radiata_archive import member, unpack_asset


ACTOR = 4001
MODEL_HASH = '668563f8b1b4f5c9b02cf03ef69e67bcd95108b893931c42e2fc6c20963d8bd7'
CLIPS = (
    (1, (0, ACTOR, 1), 'Impact', '9c3d20c915f8c4d35da440936d533b851c759ae85f2783c2f9231982bae02f7c'),
    (8, (5, 0, 0), 'Critical', '83fde7889a5656ec2d71f2b8e081254d364b1a34fd4509a8d843571762969a3f'),
)
TEXTURES = {0x580: 'Glow', 0x5500: 'Streak', 0x9e80: 'Embers'}
PREFIX = 'combat/hit'


def constant_parameter(channel, duration):
    """Admit only constant two-key curves, including their active tangents."""
    raw = bytes.fromhex(channel['source_payload'])
    require(channel['source_key_count'] == 2, 'Unexpected emitter parameter key count')
    if len(raw) == 96:
        v = struct.unpack('<24f', raw)
        require(v[3] == 0 and v[15] == duration and v[:3] == v[12:15]
                and not any(v[8:11] + v[16:19]), 'Animated particle vector')
        return list(v[:3])
    if len(raw) == 32:
        v = struct.unpack('<8f', raw)
        require(v[0] == 0 and v[4] == duration and v[1] == v[5]
                and not v[3] and not v[6], 'Animated particle scalar')
        return v[1]
    require(channel['source_type'] in (0x109, 0x10b) and
            struct.unpack('<4f', raw) == (0, 0, duration, 0), 'Unknown emitter control')
    return 0


def bake_parameters(clip, emitter):
    """Bind per-motion overrides without adding constant curves to the runtime."""
    name = emitter['node'].split('@')[0]
    controls = {a['channel']['source_type']: constant_parameter(a['channel'], clip['motion_duration'])
                for a in clip['unresolved']['actor_animation'] if a['node'] == name}
    require(emitter['velocity']['mode'] == 7, 'Expected radial velocity with vertical component')
    bind_particle_space(emitter)
    # 234f20 -> 1fea30: mode 7 uses vertical Y from Cartesian data and
    # radial speed/distribution from the separate scalar controls.
    emitter['velocity']['mean'][1] = controls.pop(0x70)[1]
    emitter['color_velocity']['mean'][3] = controls.pop(0xb4)
    if name == 'P_hitS':
        emitter['box_half_extents'] = controls.pop(0x60)
        emitter['velocity']['spread'][1] = controls.pop(0x72)[1]
        emitter['velocity']['mean'][0] = controls.pop(0x74)
        emitter['velocity']['spread'][0] = controls.pop(0x76)
        emitter['scale'].update(mean=controls.pop(0xaa), spread=controls.pop(0xac))
        emitter['scale_velocity'].update(mean=controls.pop(0xae), spread=controls.pop(0xb0))
        emitter['color_velocity']['mean'][:3] = controls.pop(0xb2)
        # 2278ac/22798c set the same fields as factory 2358ec..2358fc.
        emitter['sprite_start'] = controls.pop(0x109)
        emitter['sprite_random_count'] = controls.pop(0x10b) + 1
        require(not controls, 'Unexpected small-spark controls')
    elif name == 'P_hitL':
        emitter['color_velocity']['spread'][3] = controls.pop(0xb8)
        require(not controls, 'Unexpected trail controls')
    else:
        raise ValueError('Unexpected impact emitter')


def build_clip(base, motion, model, textures):
    clip = bind_clip(base, motion, allow_incomplete=True, source_model=model)
    by_name = {t['node']: t for t in clip['tracks']}
    require(clip['nodes'][1]['name'] == 'BillDummy01@1' and
            clip['nodes'][7]['name'] == 'Dummy_plane@7', 'Unexpected impact hierarchy')
    require(all(c.get('node') in ('P_hitS', 'P_hitL') and c.get('reason') == 'unsupported animation encoding'
                for c in clip['unresolved']['actor_animation']),
            'Unsupported non-particle animation')
    clip['emitters'] = [e for e in clip['emitters'] if e['node'] in by_name]
    active = {e['node'] for e in clip['emitters']}
    require('P_hitS@8' in active, 'Missing primary hit emitter')
    for e in clip['emitters']:
        bake_parameters(clip, e)
    # The source hides the draw surface of Dummy_plane but not its child
    # particle system. Keep the transform; native visibility gates all children.
    clip['nodes'][7].update(mesh='', visible=True)
    keep = active | {n['name'] for n in clip['nodes'][:8]}
    require(set(by_name) <= keep, 'Unbound impact track')
    # These clips retain the original node order up to P_hitS; P_hitL is
    # anchored directly at the root, not the camera-facing plane.
    require(all(n['parent'] < 8 for n in clip['nodes'] if n['name'] in keep),
            'Unsupported impact transform parent')
    clip['nodes'] = [n for n in clip['nodes'] if n['name'] in keep]
    require(all(n['parent'] < i for i, n in enumerate(clip['nodes'])), 'Dangling spark transform')
    used = {n['mesh'] for n in clip['nodes']}
    clip['meshes'] = [m for m in clip['meshes'] if m['id'] in used]
    for item in clip['meshes'] + clip['emitters']:
        item['texture'] = textures[item['texture']]
    require(len(clip['meshes']) == 5 and clip['ticks_per_second'] == 60,
            'Unexpected impact model or timebase')
    return clip


def export(resources, decoder, output):
    require(not output.exists(), 'Use a fresh impact component directory')
    archive = (resources / f'file-{character_resource_id(ACTOR):04d}.bin').read_bytes()
    index = (resources / 'file-0005.bin').read_bytes()
    model = unpack_asset(member(character_component(archive, index, ACTOR, 0, 1), 1))
    require(hashlib.sha256(model).hexdigest() == MODEL_HASH, 'Unexpected actor 4001 model')
    bank = event_bank(archive, index, ACTOR, 0x1401)
    files, textures, bindings, rows, clips = [], {}, [], [], []

    def write(logical, data):
        target = output / logical
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        files.append(logical)

    with tempfile.TemporaryDirectory(prefix='radiata-impact-') as tmp:
        folder = Path(tmp)
        source = folder / 'source.fps'
        source.write_bytes(model)
        base = extract(source, asset_id=PREFIX, geometry_only=True)
        base['emitters'], gaps = bind_world_particles(model, base, PREFIX)
        for offset, name in TEXTURES.items():
            packed, rgba, png = [folder / (name + ext) for ext in ('.fis', '.rgba', '.png')]
            data = model[offset:offset + int.from_bytes(model[offset+4:offset+8], 'little') + 16]
            info, _ = fis(data, metadata_only=True)
            packed.write_bytes(data)
            subprocess.run([str(decoder), str(packed), str(rgba)], check=True, timeout=30)
            rgba_to_png(rgba, png, info['width'], info['height'])
            require(original_rgba(png) == rgba.read_bytes(), 'Lossy impact texture conversion')
            key = f'{PREFIX}/{name.lower()}'
            textures[f'{PREFIX}/embedded-fis-{offset:08x}'] = key
            path = f'Textures/Combat/Effects/Hits/{name}.png'
            write(path, png.read_bytes())
            rows.append(f'{key} "{path}" authored128')

    for number, request, name, digest in CLIPS:
        motion = unpack_asset(member(bank, 2 * number))
        require(hashlib.sha256(motion).hexdigest() == digest, 'Unexpected impact motion')
        clip = build_clip(base, motion, model, textures)
        path = f'Combat/Effects/Hits/{name}.rscene'
        write(path, compile_scene(clip))
        duration = clip['motion_duration']
        key = ' '.join(map(str, request))
        bindings.append(f'{key} "{path}" {duration:g} "{clip["nodes"][1]["name"]}"')
        clips.append(dict(request=request, actor=ACTOR, bank=0x1401, slot=number, motion_sha256=digest,
                          duration=duration, emitters=[e['node'] for e in clip['emitters']],
                          unbound=[g for g in gaps if g['node'] in {t['node'] for t in clip['tracks']}]))

    for path, magic, entries in [('combat-spark-textures', 'RADIATA_TEXTURES_V2', rows),
                                 ('combat-impacts', 'RADIATA_COMBAT_IMPACTS_V1', bindings)]:
        write(f'Config/{path}.txt', ('\n'.join([magic, str(len(entries)), *entries]) + '\n').encode())
    report = dict(format='radiata.native-combat-impacts.v1', files=files, model_sha256=MODEL_HASH, clips=clips)
    (output / 'manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    return report
