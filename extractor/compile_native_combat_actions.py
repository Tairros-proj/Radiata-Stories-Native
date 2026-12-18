"""Extract authored action-transition/status policy into a strict native catalog."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

from radiata_archive import unpack_asset


def compile_policy(packed):
    data=unpack_asset(packed)
    base=struct.unpack_from('<I',data,8)[0]
    def span(address,length):
        start=address-base
        if start<0 or start+length>len(data):
            raise ValueError('Action policy source outside owned overlay')
        return data[start:start+length]
    # Matrix indexing requested*19 + previous, and separate status lookups.
    checks={0x3919c8:0x24631d20,0x3919d8:0x90420000,
            0x3b4f38:0x24422390,0x3b4f58:0x24422380,
            0x3d62f8:0x24060003,0x39aa98:0x24050006}
    for address,expected in checks.items():
        if struct.unpack('<I',span(address,4))[0]!=expected:
            raise ValueError(f'Unexpected action policy source at {address:x}')
    matrix=list(span(0x3f1d20,19*19))
    control=list(span(0x3f2390,16))
    attack=list(span(0x3f2380,16))
    if any(v not in (0,1) for v in matrix+control+attack):
        raise ValueError('Action policy contains nonboolean values')
    catalog='RADIATA_COMBAT_ACTION_POLICY_V1\ntransitions\n'
    catalog+='\n'.join(' '.join(map(str,matrix[n:n+19])) for n in range(0,len(matrix),19))
    catalog+='\ncontrol_status '+' '.join(map(str,control))
    catalog+='\nattack_status '+' '.join(map(str,attack))+'\nend\n'
    report=dict(format='radiata.native-combat-action-policy-proof.v1',
        overlay_sha256=hashlib.sha256(packed).hexdigest(),
        matrix_address='0x3f1d20',control_status_address='0x3f2390',attack_status_address='0x3f2380',
        transition_shape=[19,19],status_count=16,
        checked_words={f'0x{a:x}':f'0x{w:08x}' for a,w in checks.items()})
    return catalog,report
