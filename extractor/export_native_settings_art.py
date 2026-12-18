"""Extract the settings pages' paper and pointer from physical resources 5, 189 and 203.

The old intro feather remains available for confirmations and non-settings UI.
This is an additive overlay on the existing newgame texture catalog.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image
from export_native_combat_hud import decode_plane
from radiata_archive import member, unpack_asset
from radiata_paf import frames

ATLAS_SHA = 'e2e8fa4e82e9935fd43eefef3171d9ff1bd926663a1a0dbb1847f5cd3f0e789b'
LAYOUT_SHA = {
    430: '88d13377d705d4c36d68d6b525ddc80e21b4aad09cb5ab12d5b54ab500a8fa61',
    432: '54d86d85787d1805be2b32189780cac21234baeb134979a638dc48937ca518d0',
    434: '29a7452418d316a3cffe81164876a05dea38d59c1d53f531666c616825e08c98',
}
SETTINGS = {
    'newgame/settings-paper': ('Textures/UI/settings-paper.png', 256, 256),
    'newgame/settings-shadow': ('Textures/UI/settings-shadow.png', 512, 256),
}
PIXELS = {
    'newgame/settings-paper': '324b5c1239371407050fefdb48c938304b30e5f3427ca9e2bbbd059af838a372',
    'newgame/settings-shadow': '4391fb20211094aa18a49990d493fdb30b89c8dd52090145de9aab9fd55cb353',
}


def settings_catalog(base):
    rows = base.splitlines()
    if rows[:2] != ['RADIATA_TEXTURES_V2', '3'] or len(rows) != 5:
        raise ValueError('Unexpected base newgame catalog')
    rows[1] = str(3 + len(SETTINGS))
    rows += [f'{key} "{path}" straight' for key, (path, _, _) in SETTINGS.items()]
    return '\n'.join(rows) + '\n'


def layout_tracks(bank):
    # One static frame per PAF: the live menu selects the anchor, not a timer.
    tracks = {}
    for group, expected in LAYOUT_SHA.items():
        data = member(bank, group)
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f'Unknown settings PAF {group}')
        (tick, count, payload), = frames(data)
        rows = []
        for _ in range(count):
            mask, = struct.unpack_from('<I', payload, 4)
            shape = {0x1055555: '<5I2h2H2h2H2f4B4BfI', 0x55555: '<5I2h2H2h2H2f4B4Bf',
                     0x151555: '<5I2h2H2h2H2f4Bf16B', 0x45415: '<5I2h2H2f4BI'}[mask]
            values = struct.unpack_from(shape, payload)
            payload = payload[struct.calcsize(shape):]
            row = dict(order=values[4], xy=values[5:7])
            if mask == 0x45415:
                row.update(size=values[7:9], scale=values[9:11], tint=values[11:15])
            else:
                row.update(uv=values[7:9], pivot=values[9:11], size=values[11:13], scale=values[13:15])
                if mask == 0x151555:
                    row.update(selector=values[15:19], angle=values[19], corners=values[20:])
                else:
                    row.update(tint=values[15:19], selector=values[19:23], angle=values[23])
            rows.append(row)
        if tick or payload:
            raise ValueError('Unexpected settings track contents')
        tracks[group] = rows
    return tracks


def settings_art(atlas):
    if hashlib.sha256(atlas).hexdigest() != ATLAS_SHA:
        raise ValueError('Unknown settings UI atlas')
    # 203:5:432 slots 0 and 3 draw the same source UV at opposite quarter turns.
    # Pack both rotations for an axis-aligned canvas; tint is applied by the GPU.
    source = decode_plane(atlas, 0, 1).crop((256, 128, 512, 256))
    paper = Image.new('RGBA', (256, 256))
    paper.paste(source.transpose(Image.Transpose.ROTATE_90), (0, 0))
    paper.paste(source.transpose(Image.Transpose.ROTATE_270), (128, 0))
    return {'newgame/settings-paper': paper, 'newgame/settings-shadow': decode_plane(atlas, 4, 0)}


def export(index, ui, animations, output):
    descriptor = index.read_bytes()
    atlas = unpack_asset(member(ui.read_bytes(), 42, member(descriptor, 11)))
    bank = unpack_asset(member(animations.read_bytes(), 5, member(descriptor, 10)))
    tracks = layout_tracks(bank)
    images = settings_art(atlas)
    base = Path(__file__).resolve().parents[1] / 'assets/radiata-newgame/ui-v2/textures.txt'
    catalog = 'Config/newgame-textures.txt'
    report = dict(format='radiata.native-settings-art.v1', files=[catalog], textures=[],
                  source=dict(resource=189, descriptor=11, slot=42, sha256=ATLAS_SHA),
                  layout=dict(resource=203, descriptor=10, slot=5, tracks=tracks, sha256=LAYOUT_SHA))
    output.mkdir(parents=True, exist_ok=False)
    (output/catalog).parent.mkdir()
    (output/catalog).write_text(settings_catalog(base.read_text()), encoding='utf-8')
    for key, image in images.items():
        path, width, height = SETTINGS[key]
        (output/path).parent.mkdir(parents=True, exist_ok=True)
        image.save(output/path)
        report['textures'].append(dict(id=key, path=path, source='189:42/203:5:430,432', width=width, height=height))
        report['files'].append(path)
    (output/'manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    return report
