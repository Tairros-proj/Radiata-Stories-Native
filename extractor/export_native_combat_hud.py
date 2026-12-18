"""Offline export of SLUS-21262's packed HUD art for the native battle renderer.

Extract physical resources 5, 195 and 203 with extract_radiata_resources.py.
The source stores two independent 4-bit planes in each uploaded byte. This is
not an ordinary 8-bit image; decoding it as one would mix unrelated sprites.
The runtime gets standard straight-alpha PNGs only.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image

from extract_radiata_assets import palette_index
from radiata_archive import member, unpack_asset
from radiata_paf import apply_frame, frames, load_animation_bank


HUD_HASH = '67c4056574630dac14ac90e21a9a7d7db80153e8bbd0fd9bf77f68c788944c05'
LAYOUT_HASH = 'cf1ae5daf93f78c735042baa362c8eb69010ee9fc782c2b52d9c66d921224482'


def load_fis(resources):
    resources = Path(resources)
    descriptor = member((resources / 'file-0005.bin').read_bytes(), 17)
    raw = member((resources / 'file-0195.bin').read_bytes(), 1, descriptor)
    data = unpack_asset(raw)
    if hashlib.sha256(data).hexdigest() != HUD_HASH:
        raise ValueError('Unexpected battle HUD payload; expected original SLUS-21262')
    return data


def decode_plane(fis_data, shift, bank):
    """Decode an unswizzled packed-nibble atlas with a selected CSM1 CLUT."""
    if shift not in (0, 4) or len(fis_data) < 48 or fis_data[:4] != b'FIS\0':
        raise ValueError('Expected a packed FIS plane (shift 0 or 4)')
    flags, = struct.unpack_from('<H', fis_data, 16)
    pre, palette_size = struct.unpack_from('<II', fis_data, 28)
    header = pre + 16
    if flags & 0x2000 or header + 16 > len(fis_data) or header - palette_size < 48:
        raise ValueError('Unsupported or truncated packed FIS header')
    width, height, size, setup, psm = struct.unpack_from('<HHIIH', fis_data, header)
    offset = setup + 0x90
    if not (0 < width <= 2048 and 0 < height <= 2048 and size == width * height
            and psm == 0x13 and header + 16 <= offset <= len(fis_data) - size):
        raise ValueError('Invalid packed FIS pixel extent')
    lut = []
    for i in range(16):
        at = header - palette_size + 4 * palette_index(i, bank, palette_size)
        r, g, b, a = fis_data[at:at+4]
        lut.append(bytes((r, g, b, min(255, a * 2))))
    if not any(color[3] for color in lut):
        raise ValueError('Unused HUD palette')
    pixels = fis_data[offset:offset+size]
    rgba = b''.join(lut[(p >> shift) & 15] for p in pixels)
    return Image.frombytes('RGBA', (width, height), rgba)


def load_layout(bank):
    """Decode the player-meter sprites and locate their post-slide anchor."""
    data = member(bank, 80)
    if hashlib.sha256(data).hexdigest() != LAYOUT_HASH:
        raise ValueError('Expected retail player HUD layout')
    # The first sprite is a four-vertex backdrop, and 16-17 are conditional
    # status sprites. The two gauges occupy consecutive slots 2 through 15.
    names = ('hpPaper', 'vpPaper', 'hpPaperShadow', 'vpPaperShadow',
             'hpFill', 'vpFill', 'hpTrail', 'vpTrail',
             'hpDigits', 'hpDigitsShadow', 'vpDigits', 'vpDigitsShadow',
             'round', 'roundShadow')
    sprites = [{} for _ in range(17)]
    (initial,) = frames(data)
    if initial[:2] != (0, 17):
        raise ValueError('Unexpected meter sprite count')
    apply_frame(initial[2], initial[1], sprites, None)
    # 0x3e42f0 starts PAF1 group 82. Each of the nine ticks adds +24 in X.
    for _, count, payload in frames(member(bank, 82)):
        apply_frame(payload, count, sprites, None)
    left, top = sprites[1]['xy']
    if (left + 320, top + 240) != (22, 38):
        raise ValueError('Unexpected HUD origin')
    rows = []
    for slot, name in enumerate(names, start=1):
        sprite = sprites[slot]
        x, y = sprite['xy']
        u, v = sprite['uv']
        px, py = sprite['pivot']
        sx, sy = sprite['scale']
        r, g, b, a = sprite['left']
        tex, flags, material, _ = sprite['selector']
        if (tex, flags) != (24, 44) or material not in (0x21, 0x41):
            raise ValueError('Player meter bindings changed')
        # The VP digit shadow does not repeat its foreground's size.
        w, h = sprites[slot-1]['wh'] if name == 'vpDigitsShadow' else sprite['wh']
        if 'Digits' in name:
            # Authored spans reserve nine HP cells and three VP cells.
            count = 9 if name.startswith('hp') else 3
            if (w, h) != (count * 20, 32):
                raise ValueError('Unexpected player digit run')
            w //= count
        atlas = 'meters' if material == 0x41 else 'fills'
        values = (u, v, w, h, x-left, y-top, px, py, sx, sy,
                  r/128, g/128, b/128, a/128)
        rows.append(' '.join([name, atlas] + [f'{value:.9g}' for value in values]))
    return f'RADIATA_METER_LAYOUT_V1 {len(rows)}\n' + '\n'.join(rows) + '\n'


def color_frames(data, expected_target):
    """Sample PAF1 color once per tick. Missing keys hold the prior color."""
    sprites = [{} for _ in range(17)]
    targets = {2, 13} if expected_target == 2 else {expected_target}
    colors = []
    for tick, count, payload in frames(data):
        seen = apply_frame(payload, count, sprites, None)
        if seen != targets or (not colors and tick != 0):
            raise ValueError('Invalid meter color targets')
        rgba = sprites[expected_target]['left']
        if not all(0 <= c <= 128 for c in rgba):
            raise ValueError('Invalid meter color')
        if any(sprites[slot]['left'] != rgba for slot in targets):
            raise ValueError('Mismatched crest pulse')
        if colors:
            colors.extend([colors[-1]] * (tick - len(colors)))
        colors.append(rgba)
    if len(colors) != struct.unpack_from('<H', data, 8)[0]:
        raise ValueError('Truncated meter color sequence')
    return colors


def load_effects(bank):
    # Battle overlay 0x3e36d4 / 0x3e37a8 select HP <30% and VP <10.
    # 0x3e3fd0 / 0x3e3fa0 trigger a fading copy on a downward change.
    rows = []
    for name, group, slot in (('vpPulse', 226, 2), ('hpPulse', 242, 5), ('trail', 86, 7)):
        frames = color_frames(member(bank, group), slot)
        if name == 'trail' and frames != color_frames(member(bank, 88), 8):
            raise ValueError('HP and VP use different trail channels')
        for tick, color in enumerate(frames):
            rows.append(f'{tick} {name} ' + ' '.join(f'{c / 128:.9g}' for c in color))
    return f'RADIATA_METER_EFFECTS_V1 {len(rows)}\n' + '\n'.join(rows) + '\n'


def export(resources, output):
    data = load_fis(resources)
    bank = load_animation_bank(Path(resources))
    layout = load_layout(bank)
    effects = load_effects(bank)
    # Battle overlay 0x3e5ca0: the 20x32 meter glyphs use CLUT 4,
    # unlike the larger damage digits occupying the low nibble.
    meters = decode_plane(data, 4, 4)
    # 203/4/80 sprites 6-9 select the same upper plane but a separate
    # alpha-only palette. Their red and yellow fills are runtime vertex tints.
    fills = decode_plane(data, 4, 2)
    if meters.size != (512, 256):
        raise ValueError('Unexpected HUD atlas layout')
    texture = 'Textures/Combat/HUD/Meters.png'
    fill_texture = 'Textures/Combat/HUD/Fills.png'
    config = 'Config/combat-meters.txt'
    layout_file = 'Config/combat-meter-layout.txt'
    effects_file = 'Config/combat-meter-effects.txt'
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    (output / texture).parent.mkdir(parents=True)
    meters.save(output / texture)
    fills.save(output / fill_texture)
    (output / config).parent.mkdir(parents=True)
    (output / config).write_text(f'RADIATA_TEXTURES_V2\n2\nmeters "{texture}" straight\n'
                                 f'fills "{fill_texture}" straight\n',
                                 encoding='utf8')
    (output / layout_file).write_text(layout, encoding='utf8')
    (output / effects_file).write_text(effects, encoding='utf8')
    manifest = dict(format='radiata.combat-meters.v1',
                    files=[texture, fill_texture, config, layout_file, effects_file],
                    resource=195, descriptor=17, slot=1, plane_shift=4,
                    cluts=dict(meters=4, fills=2), source_sha256=HUD_HASH,
                    layout=dict(resource=203, descriptor=10, slot=4,
                                group=80, source_sha256=LAYOUT_HASH,
                                effects=[86, 88, 226, 242]))
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n',
                                          encoding='utf8')
    return manifest
