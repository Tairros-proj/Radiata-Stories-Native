"""Extract the battle speech frame from the original common UI atlas and PAF.

--common: unpacked resource 2, or original file-0002.bin
--resources: physical resources 5 and 203
--output: fresh staging directory (do not write directly into Native)
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
from PIL import Image

from export_native_dialogue_art import COMMON_OFFSET, COMMON_SHA, common_art
from export_native_combat_hud import decode_plane
from native_scene_assets import require
from radiata_paf import frames


PAF_SHA = '7d9d38adee0dbf0f128e1e06ec601fb1f0047f1d0b69f1064a347964dece489e'
TEXTURE = 'Textures/Combat/HUD/PortraitFrame.png'
CONFIG = 'Config/combat-portrait-art.txt'
SPRITE = struct.Struct('<5I2h2H2h2H2f4B4Bf')


def compose(fis, layout):
    # 2ed000 binds atlas 1 via 311370 and chooses PAF 5 in bank 3.
    # Unlike the HUD meters, these sprites have a final rotation float.
    (time, count, payload), = frames(layout)
    require(time == 0 and 0 < count <= 16 and len(payload) == count * SPRITE.size,
            'Expected static, uniform-color frame sprites')
    layers, cells, pages = [], [], {}
    for i, row in enumerate(SPRITE.iter_unpack(payload)):
        slot, mask, _, _, depth, x, y, u, v, dx, dy, w, h, sx, sy = row[:15]
        tint = row[15:19]
        tex, mode, table, reserved, angle = row[19:]
        turn = round(angle / (math.pi / 2))
        require(slot == i and mask == 0x55555 and not (dx or dy) and sx == sy == 1 and
                abs(angle - turn * math.pi / 2) < 1e-5 and (tex, reserved) == (255, 0) and
                mode in (36, 44) and (table & 15) == 1, 'Unsupported frame transform or texture')
        key = (4 if mode == 44 else 0, table >> 4)
        if key not in pages:
            pages[key] = decode_plane(fis, *key)
        atlas = pages[key]
        require(0 < w <= atlas.width - u and 0 < h <= atlas.height - v, 'Frame UV out of bounds')
        tile = atlas.crop((u, v, u+w, v+h))
        tile = tile.point([min(255, (p * factor + 64) // 128) for factor in tint for p in range(256)])
        # Positive angle is counterclockwise. Rotate around the top-left
        # corner, preserving the authored pivot on the 640x480 canvas.
        rot = turn % 4
        if rot:
            tile = tile.transpose((Image.Transpose.ROTATE_90, Image.Transpose.ROTATE_180,
                                   Image.Transpose.ROTATE_270)[rot-1])
        left = x + 320 - (tile.width if rot in (2, 3) else 0)
        top = y + 240 - (tile.height if rot in (1, 2) else 0)
        layers.append((depth, left, top, tile))
        cells.append(dict(slot=slot, xy=[x,y], uvwh=[u,v,w,h], tint=tint,
                          plane_shift=key[0], clut=key[1], quarter_turns=turn))
    x0 = min(x for _,x,_,_ in layers)
    y0 = min(y for _,_,y,_ in layers)
    x1 = max(x + tile.width for _,x,_,tile in layers)
    y1 = max(y + tile.height for _,_,y,tile in layers)
    require(0 <= x0 < x1 <= 640 and 0 <= y0 < y1 <= 480, 'Frame outside canvas')
    result = Image.new('RGBA', (x1-x0,y1-y0))
    for _, left, top, tile in sorted(layers, key=lambda entry: entry[0]):
        result.alpha_composite(tile, (left-x0, top-y0))
    require(result.getbbox() and result.getpixel((result.width//2,result.height//2))[3] == 0,
            'Expected transparent frame interior')
    return result, [x0,y0,*result.size], cells


def export(common, resources, output):
    fis, layout = common_art(common.read_bytes(), (resources/'file-0005.bin').read_bytes(),
                             (resources/'file-0203.bin').read_bytes(), 5)
    require(hashlib.sha256(layout).hexdigest() == PAF_SHA, 'Expected retail portrait layout')
    image, bounds, cells = compose(fis, layout)
    output.mkdir(parents=True, exist_ok=False)
    (output/TEXTURE).parent.mkdir(parents=True)
    image.save(output/TEXTURE)
    (output/CONFIG).parent.mkdir()
    (output/CONFIG).write_text(f'RADIATA_TEXTURES_V2\n1\nportrait/frame "{TEXTURE}" straight\n',
                               encoding='utf8')
    report = dict(format='radiata.combat-portrait-art.v1', files=[TEXTURE,CONFIG],
                  textures=[dict(path=TEXTURE,id='portrait/frame',width=image.width,height=image.height)],
                  xywh=bounds, source=dict(resource=2,offset=COMMON_OFFSET,sha256=COMMON_SHA),
                  layout=dict(resource=203,descriptor=10,slot=2,group=5,sha256=PAF_SHA,cells=cells))
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    return report
