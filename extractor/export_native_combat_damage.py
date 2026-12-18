"""Extract editable battle numbers from the original packed HUD atlas.

Use the same offline physical resources (5, 195) as export_native_combat_hud
plus physical resource 203 for the total's authored PAF1 animation.
The low and high nibbles are *different* art. Keep the complete low plane so
damage digits, the total's brush stroke, Hits and Max share a UV coordinate
system. No capture pixels or console formats are used by the native renderer.
"""
import argparse
import json
from pathlib import Path

from export_native_combat_hud import HUD_HASH, decode_plane, load_fis
from radiata_archive import member
from radiata_paf import apply_frame, frames, load_animation_bank, PAF_HASH


# 0x3e5cf0 and 0x3efba0 of the battle overlay select 40x64 digits at
# origin (0,0), P4HL and CLUT 1. Both total layers use the same glyphs.
TEXTURE = 'Textures/Combat/HUD/Damage.png'
CATALOG = 'Config/combat-damage.txt'
TOTAL = 'Config/combat-total.txt'
IMPACT = 'Config/combat-impact.txt'


def total_rows(layout, animation):
    # Battle overlay 0x3f0140 accumulates a four-digit total, then 0x3f0234
    # selects PAF1 track 276. All digits use simultaneous identical transforms
    # except the fixed 39px advance. The brush's gradient is authored per vertex.
    sprites = [{} for _ in range(9)]
    (initial,) = list(frames(layout))
    if initial[:2] != (0, 9):
        raise ValueError('Unexpected total layout')
    selector = (24, 36, 17, 0)
    apply_frame(initial[2], initial[1], sprites, selector)
    previous = -1
    def emit(tick):
        for slot, name in ((8, 'brush'), (0, 'shadow'), (4, 'digits')):
            row = sprites[slot]
            x, y = row['xy']
            if slot < 8:
                for i in range(1, 4):
                    if sprites[slot+i] != dict(row, xy=(x - 39*i, y)):
                        raise ValueError('Non-uniform digit track')
            colors = row['left'] + row['right']
            if not all(0 <= c <= 128 for c in colors):
                raise ValueError('Invalid sprite color')
            yield (tick, name, 'damage', *row['uv'], *row['wh'], x+320, y+224,
                   *row['pivot'], *row['scale'], *(c/128 for c in colors))

    for tick, count, payload in frames(animation):
        if previous + 1 < tick:
            # Mark end of hold so interpolation cannot begin the fade early.
            yield from emit(tick - 1)
        apply_frame(payload, count, sprites, selector)
        yield from emit(tick)
        previous = tick
    if previous != 100 or any(row['left'][3] or row['right'][3] for row in sprites):
        raise ValueError('Incomplete total fade')


def impact_rows(animation):
    # 0x3e4d80 selects PAF track 10. Each pair has its own vertical motion
    # curve. Original table 0x3f2d70 maps thousands -> slots 6/7, units -> 0/1.
    # 0x3e5054..0x3e50b8 centers 1..4 digits relative to their projection at
    # runtime. Damage category color multiplication is also a runtime choice.
    sprites = [{} for _ in range(8)]
    previous = -1
    for tick, count, payload in frames(animation):
        if tick != previous+1 or (tick == 0 and count != 8):
            raise ValueError('Incomplete impact track')
        apply_frame(payload, count, sprites, (255, 44, 65, 0))
        for slot, row in enumerate(sprites):
            if row['uv'] != (0, 224) or row['wh'] != (20, 32):
                raise ValueError('Unexpected hit digit layout')
            key = ('shadow' if slot % 2 else 'digits') + str(slot//2)
            # Shadow starts at 40/128 and reaches zero before foreground.
            colors = tuple(max(0, c)/128 for c in row['left'] + row['right'])
            yield (tick, key, 'meters', *row['uv'], *row['wh'], *row['xy'],
                   *row['pivot'], *row['scale'], *colors)
        previous = tick
    if previous != 30 or any(row['left'][3] > 0 for row in sprites):
        raise ValueError('Incomplete impact fade')


def track_text(magic, rows):
    body = [' '.join(format(v, '.9g') if isinstance(v, float) else str(v) for v in row)
            for row in rows]
    return f'{magic}\n{len(body)}\n' + '\n'.join(body) + '\n'


def validate_plane(image):
    if image.mode != 'RGBA' or image.size != (512, 256):
        raise ValueError('Unexpected damage plane extent or format')
    alpha = image.getchannel('A')
    cells = [(40*i, 0, 40*i+40, 64) for i in range(10)] + [(0, 64, 128, 128)]
    for cell in cells:
        low, high = alpha.crop(cell).getextrema()
        if low or high < 192:
            raise ValueError(f'Missing or opaque damage art: {cell}')


def export(resources, output):
    output = Path(output)
    data = load_fis(resources)
    bank_data = load_animation_bank(Path(resources))
    total = track_text('RADIATA_COMBAT_TOTAL_V1',
                       total_rows(member(bank_data, 270), member(bank_data, 276)))
    impact = track_text('RADIATA_COMBAT_IMPACT_V1', impact_rows(member(bank_data, 10)))
    image = decode_plane(data, 0, 1)
    validate_plane(image)
    output.mkdir(parents=True, exist_ok=False)
    (output / TEXTURE).parent.mkdir(parents=True)
    image.save(output / TEXTURE)
    (output / CATALOG).parent.mkdir(parents=True)
    (output / CATALOG).write_text(f'RADIATA_TEXTURES_V2\n1\ndamage "{TEXTURE}" straight\n',
                                  encoding='utf8')
    (output / TOTAL).write_text(total, encoding='utf8')
    (output / IMPACT).write_text(impact, encoding='utf8')
    manifest = dict(format='radiata.combat-damage.v1', files=[TEXTURE, CATALOG, TOTAL, IMPACT],
                    resource=195, descriptor=17, slot=1, plane_shift=0,
                    cluts={'damage': 1},
                    animation=dict(resource=203, descriptor=10, slot=4,
                                   layout=270, track=276, impact=10, bank_sha256=PAF_HASH),
                    source_sha256=HUD_HASH)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n',
                                         encoding='utf8')
    return manifest
