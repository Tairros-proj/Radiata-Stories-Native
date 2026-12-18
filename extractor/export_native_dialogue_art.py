"""Extract native story glyph outlines and the interactive page wait marker.

Use physical resources 2 (packed, or its decompressed source.opaque), 5,
26 and 203. The shared UI FIS packs two independently indexed 4-bit planes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from PIL import Image
from export_native_combat_hud import decode_plane
from native_scene_assets import require
from radiata_archive import member, unpack_asset
from radiata_paf import frames


COMMON_OFFSET = 0x18bf00
COMMON_SHA = 'f36db3e432d5afe98286218e9817d8bfa52c94fb235235641bfd074d2b631d84'
CORNER_SHA = 'cd68546fcf2935143551ee9dd86cca3b723fe5dc8c2c3952924f1d907c7bd8aa'


def glyph_plane(font):
    pixels = unpack_asset(member(font, 2))
    require(len(pixels) == 304 * 512, 'Unexpected font page size')
    atlas = Image.new('RGBA', (512, 608), 'white')
    # The same 4-bit contour maps through two ramps. Level 8 is the solid
    # ink underneath the face (8..15), not an invisible edge. Keep the UV
    # grid identical to the existing menu font and its 304 metric records.
    for i in range(304):
        raw = pixels[i*512:(i+1)*512]
        alpha = bytes((min(8, (value >> shift) & 15)*255 + 4)//8
                      for value in raw for shift in (0, 4))
        glyph = Image.new('RGBA', (32, 32), 'white')
        glyph.putalpha(Image.frombytes('L', (32, 32), alpha))
        atlas.paste(glyph, (i % 16 * 32, i // 16 * 32))
    return atlas


def common_art(common, index, animations, group):
    if common[COMMON_OFFSET:COMMON_OFFSET+4] != b'FIS\0':
        common = unpack_asset(common)
    fis = common[COMMON_OFFSET:COMMON_OFFSET+0x20400]
    require(hashlib.sha256(fis).hexdigest() == COMMON_SHA, 'Expected retail common UI')
    packed = member(animations, 2, member(index, 10))
    return fis, member(unpack_asset(packed), group)


def page_corner(common, index, animations):
    # 2f25f0: type 2 on confirmable waits. 2ee2c4 selects group 2
    # from animation pool 3, 2ee570 places its pivot at (+300,+220).
    fis, layout = common_art(common, index, animations, 2)
    require(hashlib.sha256(layout).hexdigest() == CORNER_SHA,
            'Expected retail page marker animation')
    flags, duration, slots = struct.unpack_from('<IHH',layout,4)
    require((flags, duration, slots) == (0x8000,30,1), 'Unexpected page marker loop')
    movement = []
    for t, count, payload in frames(layout):
        require(count == 1, 'Expected single page marker')
        if t == 0:
            row = struct.unpack('<4I2h2H2h2H2f4B4Bf',payload)
            require(row[:2] == (0,0x55551) and row[8:] == (12,12,24,24,1,1,128,128,128,128,
                    255,44,1,0,0), 'Unexpected page glyph')
            px, py, x, y = row[4:8]
        else:
            slot, mask, px, py = struct.unpack('<II2h',payload)
            require(slot == 0 and mask == 16, 'Unexpected page marker animation')
        movement.append([t,px,py])
    require(movement == [[t,0,-2*i] for i,t in enumerate((0,5,10,15,20,25,29))],
            'Page movement no longer matches the native wait prompt')
    glyph = decode_plane(fis, 4, 0).crop((x,y,x+24,y+24))
    return glyph, dict(resource=203,descriptor=10,slot=2,group=2,sha256=CORNER_SHA,
                       center=[300,220],pivot=[12,12],txy=movement,period=duration*2,
                       uv=[x,y],clut=0,plane_shift=4,atlas_sha256=COMMON_SHA)


def export(font_file, output, *, common=None, index=None, animations=None):
    font = font_file.read_bytes()
    atlas = glyph_plane(font)
    common = common or font_file.parent/'file-0002.bin'
    index = index or font_file.parent/'file-0005.bin'
    animations = animations or font_file.parent/'file-0203.bin'
    glyph, marker_layout = page_corner(common.read_bytes(),index.read_bytes(),animations.read_bytes())
    logical = 'Textures/UI/Dialogue/glyph-outline.png'
    catalog = 'Config/dialogue-window-textures.txt'
    (output/logical).parent.mkdir(exist_ok=True, parents=True)
    (output/catalog).parent.mkdir(exist_ok=True, parents=True)
    atlas.save(output/logical)
    marker = 'Textures/UI/Dialogue/page-corner.png'
    glyph.save(output/marker)
    (output/catalog).write_text('RADIATA_TEXTURES_V2\n3\n'
        'dialogue/speaker-strip "Textures/UI/Dialogue/speaker-strip.png" authored128\n'
        f'dialogue/outline "{logical}" straight\n'
        f'dialogue/page-corner "{marker}" straight\n')
    report = dict(format='native-dialogue-art-v1', files=[logical, marker, catalog],
                  font_sha256=hashlib.sha256(font).hexdigest(),marker_layout=marker_layout,
                  textures=[dict(path=logical, id='dialogue/outline', source='26:2',
                                 width=atlas.width, height=atlas.height),
                            dict(path=marker,id='dialogue/page-corner',source='2:0x18bf00 / 203:2:2',
                                 width=glyph.width,height=glyph.height)])
    (output/'manifest.json').write_text(json.dumps(report, indent=2)+'\n')
    return report
