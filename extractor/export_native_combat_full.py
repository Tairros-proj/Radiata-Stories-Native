"""Export the original full-Volty flash and MAX badge on the shared HUD atlases."""
import argparse
import json
from pathlib import Path

from export_native_combat_damage import track_text
from radiata_archive import member
from radiata_paf import apply_frame, frames, load_animation_bank, PAF_HASH


def full_rows(bank):
    sprites = [{} for _ in range(17)]
    (layout,) = frames(member(bank, 80))
    apply_frame(layout[2], layout[1], sprites, None)
    left, top = sprites[1]['xy']
    # 0x3e37d0 and 0x3e3f10: VP == 100 replaces the digits with this loop.
    keys = {tick: (count, payload) for tick, count, payload in frames(member(bank, 228))}
    if min(keys) != 0 or max(keys) != 23:
        raise ValueError('Unexpected full-Volty animation duration')
    for tick in range(24):
        if tick in keys:
            count, payload = keys[tick]
            apply_frame(payload, count, sprites, None)
        for slot, name in ((2, 'vpPaper'), (13, 'round'), (15, 'brush'), (16, 'max')):
            sprite = sprites[slot]
            atlas = 'damage' if slot >= 15 else 'meters'
            selector = (24, 36, 17, 0) if slot >= 15 else (24, 44, 65, 0)
            if sprite['selector'] != selector:
                raise ValueError('Unexpected full-Volty texture')
            color = accent = sprite['left']
            if 'corners' in sprite:
                # The brush has a single faded bottom-left vertex.
                tl, tr, accent, br = sprite['corners']
                if not (name == 'brush' and tl == tr == br):
                    raise ValueError('Unexpected full-Volty gradient')
            x, y = sprite['xy']
            yield (tick, name, atlas, *sprite['uv'], *sprite['wh'], x-left, y-top,
                   *sprite['pivot'], *sprite['scale'], *(c/128 for c in color + accent))


def export(resources, output):
    bank = load_animation_bank(Path(resources))
    text = track_text('RADIATA_COMBAT_FULL_V1', full_rows(bank))
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    path = 'Config/combat-full.txt'
    (output / path).parent.mkdir()
    (output / path).write_text(text, encoding='utf8')
    manifest = dict(format='radiata.combat-full.v1', files=[path], resource=203,
                    descriptor=10, slot=4, layout=80, track=228, bank_sha256=PAF_HASH)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n',
                                          encoding='utf8')
    return manifest
