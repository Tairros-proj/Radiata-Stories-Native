"""Extract verified source0x56 scalar roll keys into the native lens handler.

2d63a0 ->2795c0 selects scalar curves for property4 (camera+214 roll).
279aa8..af0 reads float value at+0 and ushort time at+6; reserved+4 is zero.
Policy0 invokes2a7f10: zero endpoint tangents; interior tangent is
(left_delta^2+right_delta^2)/(left_delta+right_delta), zero if either delta
is zero. Tangents are normalized-segment displacements, not per-tick rates.
"""
import argparse
import json
import math
import struct
from pathlib import Path

def require(ok, message):
    if not ok: raise ValueError(message)

def decode(command):
    words = command['operands']
    require(command['opcode'] == 0x56 and command['flags'] == 0x40,
            'Unverified scalar camera property/policy')
    require(2 <= len(words) <= 254 and len(words) % 2 == 0, 'Invalid scalar key extent')
    keys = []
    for value, reserved, time in struct.iter_unpack('<fHH', struct.pack('<'+'I'*len(words), *words)):
        require(reserved == 0 and math.isfinite(value) and abs(value) <= 1e8,
                'Invalid scalar key value/reserved field')
        require(not keys or time > keys[-1][0], 'Nonchronological scalar keys')
        keys.append([time, value, 0.0, 0.0])
    require(keys[0][0] == 0, 'Delayed scalar keys require current owner value')
    for a, b, c in zip(keys, keys[1:], keys[2:]):
        left, right = b[1]-a[1], c[1]-b[1]
        if left and right:
            require(left+right != 0, 'Singular source scalar tangent')
            tangent = (left*left+right*right)/(left+right)
            require(math.isfinite(tangent) and abs(tangent) <= 1e8, 'Invalid scalar tangent')
            b[2] = b[3] = tangent
    return keys

def export(event, special, output):
    require(not output.exists(), 'Use a fresh scalar lens component')
    document = json.loads(event.read_text())
    commands = [c for c in document['instructions'] if c['opcode'] == 0x56 and c['flags'] == 0x40]
    require(len(commands) == 1 and commands[0]['batch'], 'Ambiguous scalar camera track')
    # This compiler is for body-synchronous special catalogs, not arbitrary
    # source event branches. Verify the selected body/camera batch boundary.
    indexed = {c['byte_offset']: c for c in document['instructions']}
    require(indexed[0x374]['operands'] == [9953, 0xe0007, 0x04000001] and
            commands[0]['byte_offset'] == 0x5b4, 'Uncertified special body origin')
    keys = decode(commands[0]); text = special.read_text()
    require(text.startswith('RADIATA_COMBAT_SPECIALS_V2\n1\n') and '\nlens_keys ' not in text,
            'Expected one special without lens keys')
    lines = ['lens_keys 1', '2 '+str(len(keys))]
    lines += [' '.join(format(v, '.9g') for v in key) for key in keys]
    (output/'Config').mkdir(parents=True)
    (output/'Config/combat-specials.txt').write_text(text.rstrip()+'\n'+'\n'.join(lines)+'\n')
    (output/'manifest.json').write_text(json.dumps(dict(files=['Config/combat-specials.txt'],
        source_sha256=document['source_sha256'], source_offset=0x5b4, keys=keys), indent=2)+'\n')
