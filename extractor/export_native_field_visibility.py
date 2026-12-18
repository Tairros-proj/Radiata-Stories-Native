"""Export the FSS direction and inheritance selectors retained on field nodes."""
import argparse
import json
from pathlib import Path
from field_event_reader import commands
from native_map_occlusion import camera_policy,decode_boxes,compile_occlusion
from radiata_archive import member,unpack_asset


def selectors(scene):
    rows=[]
    for n in scene['nodes']:
        if not n['name'].startswith('Map/') or not n.get('mesh'):
            continue
        flags=n.get('source_render_words',[0]*4)[3]
        if not flags&1:
            continue
        owner=scene['nodes'][n['parent']] if flags&0x8000 else n
        if owner['name'].split('/')[1]!=n['name'].split('/')[1]:
            raise ValueError('Cross-map facing selector')
        rows.append((n['name'],owner['name'],int(bool(flags&0x800))))
    if not rows or len({r[0] for r in rows})!=len(rows):
        raise ValueError('Missing or ambiguous field facing selectors')
    return rows


def compile_visibility(scene):
    rows=selectors(scene)
    lines=[f'RADIATA_FIELD_FACING_V1 {len(rows)}']
    for node,owner,fade in rows:
        lines.append(f'{json.dumps(node,ensure_ascii=False)} {json.dumps(owner,ensure_ascii=False)} {fade}')
    return ('\n'.join(lines)+'\n').encode()


def display_boxes(scene,roots,*,disc=None):
    # Fixed cameras use the field variant of RTA v2. Keep trigger-only
    # maps out of this path: an RTA is not itself a request for a cutaway.
    for root in scene['nodes']:
        if not root['name'].startswith('Map/') or root['name'].count('/')!=1:continue
        area=int(root['name'].split('/')[1])
        name=f'resources/file-{area+206:04d}.bin'
        raw,=[disc.resource(area+206)] if disc else [(r/name).read_bytes() for r in roots if (r/name).is_file()]
        script=member(unpack_asset(member(raw,2)),0)
        policies=[camera_policy(op,f,w) for _,op,f,_,w in commands(script) if op==0x4f and f in (0x20,0x22)]
        if not policies:continue
        policy,=policies
        raw_boxes=unpack_asset(member(raw,8))
        if raw_boxes[:4]==b'RTA\0' and raw_boxes[16:24]==bytes([2,0,1,0,0,0,0,0]):continue
        boxes=decode_boxes(raw_boxes,field=True)
        for b in boxes:
            b['node'],=[n['name'] for n in scene['nodes'] if n['name'].startswith(root['name']+'/'+b['source_name']+'@')]
        yield area,compile_occlusion(policy,boxes)
