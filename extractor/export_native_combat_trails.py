"""Convert the original SLUS-21262 normal swing events and animated slashes.

Use extract_radiata_resources.py --file 5 --character 1 --character 3
--character 4002. The game reads only native animation scenes and PNGs.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import tempfile

from extract_radiata_assets import fis
from extract_radiata_resources import character_resource_id
from native_actor_assets import bind_clip, character_component, event_bank
from native_asset_layout import original_rgba, rgba_to_png
from native_combat_motion_events import motion_combat_commands
from native_combat_strike import strike_schedule
from native_scene_assets import compile_scene, extract, require
from radiata_archive import member, unpack_asset


SELECTIONS = ((1, 3, 1, 25), (1, 3, 1, 26), (3, 3, 2, 25), (3, 3, 2, 26))
TRAIL = 4002
MODEL = '2a3f01cbd17aa33c8bafc00fd7005ee34bce1b448e348b37b8dad40b2071227e'
BANK = 'a23cc8df5ea8f4638a93ba5e32a356afdc528bbdb45e5f682003b7d08968713d'
ATLAS = 'combat/trail/slash'
TEXTURE = 'Textures/Combat/Effects/Slash.png'
CATALOG = 'Config/combat-trail-textures.txt'
SCHEDULE = 'Config/combat-swings.txt'


def floats(words):
    result = list(struct.unpack('<3f', struct.pack('<3I', *words)))
    require(all(math.isfinite(v) for v in result), 'Nonfinite slash transform')
    return result


def swing(source, selection):
    """Extract the local visual block, not the strike/cooldown or audio block."""
    actor, group, slot, clip = selection
    key = f'combat/{actor}/{group}/{slot}/{clip}'
    schedule = strike_schedule(source, key)
    commands = motion_combat_commands(source)['commands']
    records = [r for r in commands if r['opcode'] in (0x20, 0x23, 0x2a, 0x2d, 0x30, 0x32)]
    require([r['header'] for r in records] == [
        0x80410420, 0x80110530, 0x8001072d, 0x8041082a, 0x8001072d,
        0x80310523, 0x80030a32, 0x8041022a, 0x8001022d, 0x80010432],
        'Unsupported swing-sidecar control block')
    start, detach = (records[i]['frame_marker'] for i in (0, 7))
    require(all(r['frame_marker'] == start for r in records[:7]) and
            records[8]['frame_marker'] == detach and start < detach and
            records[9]['phase'] == 'end_marker', 'Invalid slash timing')
    require([e['frame'] for e in schedule['events'] if e['kind'] == 'set'] == [start],
            'Visual spawn is not coincident with the selected strike')
    # The conditional group after marker 0x20 is the visual-enable guard.
    guard = next(r for r in commands if r['source_offset'] == 36)
    require(guard['header'] == 0x80000302 and guard['operands'] == [0x01000054, 8001, 0],
            'Conditional swing requires independent script execution')
    spawn, position, aim, follow, track, motion, scale, stop, release, cleanup = (
        r['operands'] for r in records)
    require(spawn == [TRAIL, 17, 0x10001, 0x11401] and
            all(r['operands'][0] == 9962 for r in records[1:]), 'Unsupported effect binding')
    require(position[1] == 0 and follow[1] == 0x12100001 and follow[2:5] == position[2:]
            and follow[5:] == [0, 0, 0], 'Unsupported positional follow')
    # 31c9: relative target, three axis offsets followed by rate and blend.
    # Use active native roll, matching the event-to-scene angle convention.
    require(aim[1] == 0x131c9 and track[1] == 0xffff31c9 and aim[2:] == track[2:] and
            aim[5:] == [0x40490fdb, 0], 'Unsupported relative turn')
    rotation = floats(aim[2:5])
    rotation[2] = -rotation[2]
    require(motion[1] == 7 and motion[2] >> 24 == 3 and motion[3:] == [0x3f800000, 0],
            'Unexpected slash playback')
    require(scale[1:7] == [0xa0000800, 0, 0x746f6f52, 0, 0, 0] and
            stop[1:] == [0] and release[1:] == [31] and cleanup[1:] == [0xa0000140, 12, 0],
            'Unsupported slash scale or cleanup')
    return dict(motion=key, mount=f'Actor/{actor}:0', clip=motion[2] & 0xffffff,
                start=start, detach=detach, scale=floats(scale[7:]), position=floats(position[2:]),
                rotation=rotation, source_sha256=schedule['source_sha256'])


def selected_scene(base, model, clip, *, allow_aux=False):
    # Each slash clip drives one rigid mesh under Root. Never load the 15
    # dormant variants with every swing or invent a procedural ribbon.
    scene = bind_clip(base, clip, source_model=model, allow_incomplete=allow_aux)
    if allow_aux:
        require(all(g['reason']=='unresolved animation auxiliary data' for g in
                    scene['unresolved']['actor_animation']),'Unsupported slash animation')
    require(len(scene['tracks']) == 1 and not scene['emitters'], 'Unresolved slash animation')
    track = scene['tracks'][0]
    node, = [n for n in scene['nodes'] if n['name'] == track['node']]
    require(node['parent'] == 0 and scene['nodes'][0]['name'] == 'Root@0', 'Unknown slash rig')
    mesh, = [m for m in scene['meshes'] if m['id'] == node['mesh']]
    require(mesh['texture'] == 'swing/embedded-fis-00000500' and
            not mesh.get('submeshes') and mesh['material']['blend'] == 'add' and
            mesh['material']['lighting'] == 'unlit', 'Unknown slash material')
    mesh = dict(mesh, texture=ATLAS)
    scene.update(nodes=[scene['nodes'][0], node], meshes=[mesh])
    return compile_scene(scene), node['source_name'], scene['motion_duration']


def export(resources, decoder, output, selections=SELECTIONS):
    resources, output = Path(resources), Path(output)
    require(not output.exists(), 'Require a fresh slash component directory')
    def resource(actor):
        return (resources / f'file-{character_resource_id(actor):04d}.bin').read_bytes()
    index = (resources / 'file-0005.bin').read_bytes()
    archive = resource(TRAIL)
    model = unpack_asset(member(archive, 1))
    bank = event_bank(archive, index, TRAIL, 0x1401)
    require(hashlib.sha256(model).hexdigest() == MODEL and hashlib.sha256(bank).hexdigest() == BANK,
            'Unexpected slash model or FAS bank')
    content = {}
    with tempfile.TemporaryDirectory(prefix='radiata-slash-') as folder:
        folder = Path(folder)
        fps, packed, rgba, png = (folder / ('slash.'+ext) for ext in ('fps','fis','rgba','png'))
        fps.write_bytes(model)
        base = extract(fps, asset_id='swing', geometry_only=True)
        data = model[0x500:0x510+int.from_bytes(model[0x504:0x508], 'little')]
        info, _ = fis(data, metadata_only=True)
        require((info['width'],info['height'],info['psm'],info['palette_bank']) == (128,256,20,0),
                'Unsupported swing atlas')
        packed.write_bytes(data)
        subprocess.run([str(decoder), str(packed), str(rgba)], check=True, timeout=30)
        rgba_to_png(rgba, png, info['width'], info['height'])
        require(original_rgba(png) == rgba.read_bytes(), 'Swing palette roundtrip failed')
        content[TEXTURE] = png.read_bytes()
    content[CATALOG] = f'RADIATA_TEXTURES_V2\n1\n{ATLAS} "{TEXTURE}" authored128\n'.encode()
    require(selections and len(set(selections)) == len(selections), 'Empty/duplicate swing selection')
    rows = []
    lines = ['RADIATA_COMBAT_SWINGS_V1', str(len(selections))]
    casts = {}
    for actor, group, slot, clip in selections:
        if (actor, group, slot) not in casts:
            casts[actor, group, slot] = character_component(resource(actor), index, actor, group, slot)
        event = unpack_asset(member(casts[actor, group, slot], clip*2+1))
        row = swing(event, (actor,group,slot,clip))
        motion = unpack_asset(member(bank, 2*row['clip']))
        binary, part, duration = selected_scene(base, model, motion)
        path = f'Combat/Effects/Swings/{part}.rscene'
        require(content.setdefault(path, binary) == binary, 'Conflicting swing variants')
        row.update(scene=path,duration=duration,clip_sha256=hashlib.sha256(motion).hexdigest())
        values = [row['start'], row['detach'], duration, *row['scale'], *row['position'], *row['rotation']]
        lines.append(' '.join([json.dumps(row[k]) for k in ('motion','scene','mount')] +
                              [format(v,'.9g') for v in values]))
        rows.append(row)
    content[SCHEDULE] = ('\n'.join(lines)+'\n').encode()
    manifest = dict(format='radiata.combat-trails.v1',files=list(content), model_sha256=MODEL,
                    bank_sha256=BANK, actor=TRAIL, texture=info, swings=rows)
    output.mkdir(parents=True)
    for name, data in content.items():
        dest = output / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
    (output / 'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n', encoding='utf8')
    return manifest
