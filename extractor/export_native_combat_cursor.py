"""Export the animated target cursor from SLUS-21262 actor 4035, model 1.

Extract with extract_radiata_resources.py --character 4035 --file 5. The battle
cursor's vtable (0x15e430) binds target query 0x387200 and actor getter
0x3877e0. The native scene embeds the yellow cursor clip, including its
local color, opacity, scale and rotation tracks. No external rig is needed.
"""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from extract_radiata_assets import fis
from extract_radiata_resources import character_resource_id
from native_actor_assets import bind_clip, event_bank
from native_asset_layout import original_rgba, rgba_to_png
from native_scene_assets import compile_scene, extract as extract_scene
from radiata_archive import member, unpack_asset


ACTOR = 4035
MODEL = 1
MODEL_HASH = '9961fbcaddce875a8c75b7135ec13c929c0a599abc4e08cbe360735b4f155b3f'
BANK = 0x1401
CLIP = 1
CLIP_HASH = '0442a529fb501834a30822ce3dd40f5dd6f3241491bac67c53979eb19fb11623'
TEXTURE = 'Textures/Combat/HUD/Target.png'
CATALOG = 'Config/combat-cursor.txt'
SCENE = 'Combat/Interface/Target.rscene'


def animated_cursor(scene, model, archive, index):
    # 3875c4 selects bank 1401; 3874e8 initially plays clip 1. Slot 2
    # contains its FAS/HFAS (the second, red cursor is a separate clip).
    bank = event_bank(archive, index, ACTOR, BANK)
    clip = unpack_asset(member(bank, CLIP * 2))
    if hashlib.sha256(clip).hexdigest() != CLIP_HASH:
        raise ValueError('Unexpected yellow cursor motion')
    animated = bind_clip(scene, clip, source_model=model)
    if animated['motion_duration'] != 39 or len(animated['tracks']) != 9:
        raise ValueError('Incomplete cursor animation')
    for mesh in animated['meshes']:
        # All textured primitives share one atlas. The untextured, additive
        # LightRing01 has zero opacity throughout this specific clip.
        if mesh['texture']:
            mesh['texture'] = 'cursor'
        if mesh.get('submeshes') or mesh['material']['lighting'] != 'unlit':
            raise ValueError('Unexpected target material layout')
    return animated


def export(resources, decoder, output):
    resource = character_resource_id(ACTOR)
    archive = (Path(resources) / f'file-{resource:04d}.bin').read_bytes()
    model = unpack_asset(member(archive, MODEL))
    if hashlib.sha256(model).hexdigest() != MODEL_HASH:
        raise ValueError('Unexpected cursor model; expected original SLUS-21262')
    with tempfile.TemporaryDirectory(prefix='radiata-cursor-') as folder:
        folder = Path(folder)
        source = folder / 'source.fps'
        source.write_bytes(model)
        scene = extract_scene(source, asset_id='cursor', geometry_only=True)
        textures = {m['texture'] for m in scene['meshes'] if m['texture']}
        if len(textures) != 1:
            raise ValueError('Expected one shared cursor texture')
        offset = int(textures.pop().split('embedded-fis-')[1], 16)
        data = model[offset:offset + int.from_bytes(model[offset+4:offset+8], 'little') + 16]
        info, _ = fis(data, metadata_only=True)
        if (info['width'], info['height'], info['psm'], info['palette_banks']) != (128, 64, 19, [0]):
            raise ValueError('Unexpected cursor atlas layout')

        # Swizzled PSMT8 uses a full 256-entry CLUT, not the twin 4-bit
        # planes used for damage digits and the lower-left HUD.
        packed, rgba = folder / 'cursor.fis', folder / 'cursor.rgba'
        packed.write_bytes(data)
        subprocess.run([str(decoder), str(packed), str(rgba)], check=True, timeout=30)
        png = folder / 'target.png'
        rgba_to_png(rgba, png, info['width'], info['height'])
        if original_rgba(png) != rgba.read_bytes():
            raise ValueError('Cursor PNG did not preserve the decoded texture')
        image = png.read_bytes()

    meshes = {m['id']: m for m in scene['meshes']}
    geometry = []
    for node in scene['nodes']:
        if not node['mesh']:
            continue
        mesh = meshes[node['mesh']]
        geometry.append(dict(name=node['source_name'], position=node['position'],
                             rotation=node['rotation'], scale=node['scale'],
                             texture='cursor' if mesh['texture'] else None,
                             blend=mesh['material']['blend'], indices=mesh['indices'],
                             vertices_xyz_uv_rgba=[v[:3] + v[6:] for v in mesh['vertices']]))
    animated = animated_cursor(scene, model, archive, (Path(resources) / 'file-0005.bin').read_bytes())
    compiled = compile_scene(animated)
    manifest = dict(format='radiata.combat-cursor.v2', files=[TEXTURE, CATALOG, SCENE],
                    actor=ACTOR, resource=resource, slot=MODEL, source_sha256=MODEL_HASH,
                    motion=dict(bank=BANK, clip=CLIP, source_sha256=CLIP_HASH,
                                ticks=animated['motion_duration'], tracks=len(animated['tracks'])),
                    fis_offset=offset, texture=info, geometry=geometry)
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    (output / TEXTURE).parent.mkdir(parents=True)
    (output / TEXTURE).write_bytes(image)
    (output / CATALOG).parent.mkdir(parents=True)
    (output / CATALOG).write_text(f'RADIATA_TEXTURES_V2\n1\ncursor "{TEXTURE}" straight\n',
                                  encoding='utf8')
    (output / SCENE).parent.mkdir(parents=True)
    (output / SCENE).write_bytes(compiled)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf8')
    return manifest
