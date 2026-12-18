"""Compile the audited carrier's target reaction onto reusable native owners.

2d3b10 decodes op23; negative blend is NOT a negative first frame.28c788..7c8
uses its magnitude for skeletal pre-keys but disables root-velocity blending.
Policy0x20 only suppresses the selected clip's EVD sidecar (28c470..4d4).
2d2fa0/2b2ea0 maps script control2 to heading-relative pending velocity;
The branch tests RCAD property3a (bits6..9), NOT target HP. Clip16's init A0/1
consumes pending velocity and supplies four authored physical/pose phases.
The flat-floor native owner reproduces gravity, drag, bounce and pose retiming.
"""
import argparse
import copy
import json
import math
import struct
from pathlib import Path
from native_combat_motion_events import motion_combat_commands
from native_motion_requests import direct_request
from export_native_special_faces import face_block


def require(ok, message):
    if not ok: raise ValueError(message)


def reaction_motion(command):
    """Bind the certified target alias, then reuse the ordinary motion decoder."""
    c = copy.deepcopy(command)
    words = c['operands']
    require(c['opcode'] == 0x23 and words[0] == 9954, 'Unbound reaction actor')
    c['flags'] = (c['header'] >> 16) & 255
    require(words[1] in (7, 0x21), 'Uncertified reaction motion policy')
    suppress_sidecar = bool(words[1] & 32)
    words[0] = 1  # Explicit compiler binding only; no runtime alias interpreter.
    words[1] &= ~32
    blend_translation = True
    if c['flags'] & 2:
        value = struct.unpack('<f', struct.pack('<I', words[3]))[0]
        require(math.isfinite(value), 'Nonfinite source reaction blend')
        blend_translation = value >= 0
        if value < 0: words[3] &= 0x7fffffff
    request = direct_request(c, locomotion=True)
    request.update(blend_translation=blend_translation, suppress_sidecar=suppress_sidecar)
    return request


def decode(source):
    commands = {c['source_offset']: c for c in source['commands']}
    expected = {
        0x18: (0x2a, 0x41, [9954, 0]),
        0x24: (0x14, 0, [0x210, 1, 0x3a0026e4]),
        0x34: (2, 0, [0x0200000d, 1, 0]),
        0x44: (0x23, 3, [9954, 7, 0x01000010, 0xc1200000]),
        0x58: (0x2a, 0x71, [9954, 2, 0, 0xc1200000, 0xc1200000]),
        0x70: (2, 0, [13]),
        0x78: (0x2a, 0x71, [9954, 2, 0, 0, 0xc1200000]),
        0x90: (0x23, 0x2b, [9954, 0x21, 0x01000018, 0xc1200000, 0x3f800000, 10]),
        0xac: (15, 0, []),
        0xb4: (0x34, 1, [9954, 0x2ff04, 0xffff]),
    }
    meaningful = {offset for offset, c in commands.items() if c['opcode'] not in (0, 0xf0)}
    require(meaningful == set(expected), 'Untranslated carrier command')
    for offset, (op, flags, words) in expected.items():
        c = commands[offset]
        require(c['opcode'] == op and (c['header'] >> 16) & 255 == flags and
                c['operands'] == words and c['frame_marker'] == 585 and c['phase'] == 'frame',
                'Uncertified target reaction control flow at '+hex(offset))
    nonzero, zero = (reaction_motion(commands[offset]) for offset in (0x44, 0x90))
    require(nonzero['clip'] == 16 and zero['clip'] == 24 and nonzero['bank_slot'] == zero['bank_slot'] == 0,
            'Reaction differs from selected equipped motion bank')
    for r,offset in ((nonzero,0x58),(zero,0x78)):
        r['pending_velocity'] = [struct.unpack('<f', struct.pack('<I', w))[0]
                                 for w in commands[offset]['operands'][2:]]
    return nonzero, zero


def decode_recoil_phases(source):
    commands={c['source_offset']:c for c in source['commands']}
    c=commands.get(0x14,{})
    require(c.get('opcode')==0xa0 and (c['header']>>16)&255==1 and c['frame_marker']==-999 and
            c['operands']==[0xc479c000,0x41200000,0x41a00000,0x41f00000,0x42200000],
            'Uncertified physical phase initialization')
    return [struct.unpack('<f',struct.pack('<I',w))[0] for w in c['operands'][1:]]


def export(carrier, special, output, launch_motion, target_faces=None, target_owner=None):
    require(not output.exists(), 'Use a fresh reaction component')
    source = motion_combat_commands(carrier.read_bytes())
    branches = decode(source)
    launch_source=motion_combat_commands(launch_motion.read_bytes())
    phases=decode_recoil_phases(launch_source)
    text = special.read_text()
    require(text.startswith('RADIATA_COMBAT_SPECIALS_V2\n1\n') and '\nreaction_motions ' not in text,
            'Expected one special without reaction motions')
    rows = ['reaction_motions 2']
    for zero_class, r in enumerate(branches):
        values = [zero_class, *(r[k] for k in ('first', 'last', 'speed', 'blend', 'repeats')),
                  int(r['root_translation']), int(r['root_rotation']), int(r['blend_translation']),
                  0]
        rows.append(' '.join(format(v, '.9g') for v in values))
    rows += ['reaction_selector 58', 'scripted_recoil 0 '+
             ' '.join(format(v,'.9g') for v in branches[0]['pending_velocity']+phases)]
    (output/'Config').mkdir(parents=True)
    files=['Config/combat-specials.txt']
    if target_faces is not None:
        require(target_owner, 'Missing explicit target facial binding')
        # The source command atb4 is outside both condition branches. Reuse the
        # selected model's existing presets and the native multiactor animator.
        (output/'Config/combat-special-target-faces.txt').write_text(face_block(target_faces,target_owner))
        rows+=['face_tracks 1', '"Config/combat-special-target-faces.txt" '+json.dumps(target_owner)+' 1',
               '585 4 255 2 0']
        files.append('Config/combat-special-target-faces.txt')
    (output/'Config/combat-specials.txt').write_text(text.rstrip()+'\n'+'\n'.join(rows)+'\n')
    (output/'manifest.json').write_text(json.dumps(dict(files=files,
        source_sha256=source['source_sha256'], source_offsets=[0x44,0x58,0x78,0x90],
        reaction_selector='RCAD+0a bits6..9; selector3a, NOT HP',
        launch_source_sha256=launch_source['source_sha256'],launch_phase_ends=phases,
        reactions=branches, limitations=[
            'Zero-class branch sets pending ground velocity but policy20 suppresses the consuming clip sidecar; do not force consumption.',
            'Physical owner implements source flat-floor branch only; map-floor queries remain a separate owner.',
            *([] if target_faces is not None else ['Post-hit target expression4/mouth2 requires target face binding.']),
        ]), indent=2)+'\n')
