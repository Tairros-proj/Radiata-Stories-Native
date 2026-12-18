"""Compile the retail hit-counter's show, hide and digit-pulse tracks.

The existing Damage.png contains all three images in the original P4HL
plane. This component only owns animation; combat state owns the hit count.
"""
import argparse
import json
from pathlib import Path

from export_native_combat_damage import track_text
from native_scene_assets import require
from radiata_archive import member
from radiata_paf import PAF_HASH, apply_frame, frames, load_animation_bank


CONFIG = 'Config/combat-hits.txt'
NAMES = ('Shadow0','Shadow1','Digit0','Digit1','Label','Brush')


def emit(sprites, prefix, tick):
    for slot, sprite in enumerate(sprites):
        x, y = sprite['xy']
        geometry = ('damage', *sprite['uv'], *sprite['wh'], x+320, y+240,
                    *sprite['pivot'], *sprite['scale'])
        colors = sprite.get('corners', (sprite['left'],sprite['right'])*2)
        require(all(0 <= v <= 128 for corner in colors for v in corner),
                'Unexpected hit counter color')
        def emit_pair(name, left, right):
            return tick, prefix+name, *geometry, *(v/128 for v in left+right)
        if slot == 4:
            require(colors[0]==colors[1] and colors[2]==colors[3], 'Unexpected Hits label gradient')
            yield emit_pair(NAMES[slot],colors[0],colors[2])  # top then bottom
        else:
            yield emit_pair(NAMES[slot],colors[0],colors[1])
            if slot == 5:
                yield emit_pair('BrushBottom',colors[2],colors[3])


def hit_rows(bank):
    # 3ee070: control layout 232, then 234 on first presentation.
    # 3ee050: 236 when count reaches zero. 3edff0: 238 on increase.
    sprites = [{} for _ in NAMES]
    (layout,) = frames(member(bank,232))
    require(layout[:2] == (0,6), 'Unexpected counter layout')
    apply_frame(layout[2],6,sprites,None)
    require(all(s['selector']==(24,36,17,0) for s in sprites), 'Unexpected counter plane')
    require([s['uv']+s['wh'] for s in sprites] == [
        (0,0,40,64),(0,0,40,64),(1,0,39,64),(0,0,40,64),
        (128,75,83,53),(0,64,128,64)], 'Unexpected hit counter UVs')
    for track, prefix, start, last in ((234,'in',0,8),(236,'out',1,8),(238,'punch',0,4)):
        if prefix == 'out':
            yield from emit(sprites,prefix,0)  # hide starts from the fully displayed layout
        if prefix == 'punch':
            sprites=sprites[:4]  # same layout; leave brush & label alone
        expected=start
        for t, count, payload in frames(member(bank,track)):
            require(t==expected, 'Missing hit counter key')
            expected+=1
            apply_frame(payload,count,sprites,None)
            yield from emit(sprites,prefix,t)
        require(expected==last+1,'Incomplete hit counter track')
        if prefix == 'out':
            require(all(s['left'][3]==0 for s in sprites), 'Incomplete counter fade')


def export(resources,output):
    bank=load_animation_bank(resources)
    body=track_text('RADIATA_COMBAT_HITS_V1', hit_rows(bank))
    report=dict(format='radiata.combat-hits.v1',files=[CONFIG],resource=203,descriptor=10,
                slot=4,layout=232,show=234,hide=236,punch=238,source_sha256=PAF_HASH,
                atlas='damage',digit_stride=40,canvas=[640,480])
    output.mkdir(parents=True,exist_ok=False)
    (output/CONFIG).parent.mkdir()
    (output/CONFIG).write_text(body,encoding='utf8')
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    return report
