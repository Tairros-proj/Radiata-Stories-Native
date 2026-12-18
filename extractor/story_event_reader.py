"""Bounded offline story-command inventory; never executes/ignores game commands.

Reports the source dependency surface before extending native scene handlers.
Unknown families remain explicitly unimplemented, not translated to no-ops.
"""
import argparse,ast,collections,hashlib,json,struct
from pathlib import Path
from radiata_archive import member,unpack_asset


NAMES={0:'stop',2:'branch',3:'wait',0x0a:'game_mode',0x10:'flags',0x11:'scene_environment',
       0x14:'event_value',0x20:'character_data',0x23:'character_animation',0x28:'character_movement_points',0x2d:'character_target',
       0x34:'character_expression',0x40:'background_load',0x42:'background_setup',0x44:'background_change',
       0x45:'background_animation',0x47:'background_visibility',0x50:'camera',0x67:'screen_effect',
       0x70:'music_prepare',0x71:'music_start',0x72:'music_stop',0x75:'sound_effect',0x7c:'movie'}


def reference_notes(path):
    # Read a literal metadata table only. Never import the editor/UI or execute
    # third-party Python while inspecting the source assets.
    for node in ast.parse(path.read_text(encoding='utf8')).body:
        if isinstance(node,ast.AnnAssign) and isinstance(node.target,ast.Name) and node.target.id=='OPCODE_NOTES':
            notes=ast.literal_eval(node.value)
            if not all(type(k) is int and isinstance(v.get('name'),str) and isinstance(v.get('evidence'),str) for k,v in notes.items()):raise ValueError('Unexpected opcode metadata')
            return notes
    raise ValueError('Pinned reference lacks opcode notes')


def inventory(evd,notes=None):
    if len(evd)<12 or evd[:4]!=b'EVD\x01' or len(evd)%4:raise ValueError('Invalid story script')
    rows=[];at=12
    while at<len(evd):
        word,=struct.unpack_from('<I',evd,at);count=word>>8&255;end=at+4*(count+1)
        if word&0x7f000000 or end>len(evd):raise ValueError('Unsupported/truncated story command')
        op=word&255
        kind=notes.get(op,{}).get('name',f'uncharacterized_{op:02x}') if notes is not None else NAMES.get(op,f'uncharacterized_{op:02x}')
        rows.append(dict(byte_offset=at,opcode=op,kind=kind,
            flags=word>>16&255,batch=bool(word>>31),operands=list(struct.unpack_from('<'+'I'*count,evd,at+4))))
        at=end
    return dict(format='radiata.story-inventory.v1',source_sha256=hashlib.sha256(evd).hexdigest(),
        header=list(struct.unpack_from('<II',evd,4)),commands=len(rows),
        families=dict(collections.Counter(r['kind'] for r in rows)),instructions=rows,
        scope='Offline dependency inventory only; not native execution or evidence of reachable branch order.')
