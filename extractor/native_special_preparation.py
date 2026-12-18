"""Certify the resident-resource special preparation's timed presentation gate.

The source starts its camera/caster motion before fading the scene to black.
Only after the RGB controls finish does it start the title and its80-tick hold.
Resource-readiness waits have no artificial delay when native assets are resident.
"""
import math
import struct


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def preparation_sequence(document, world):
    rows = {row['byte_offset']: row for row in document['instructions']}
    def exact(offset, opcode, flags, operands):
        row = rows[offset]
        require((row['opcode'], row['flags'], row['operands']) == (opcode, flags, operands),
                f'Uncertified preparation command at{offset:#x}')
    exact(0x1f0, 0x50, 0x0a, [0x10001])
    #2d7760 ->27a180/27a080 modes2 select BttlCam01 and its authored target.
    cameras = [node for node in world['nodes'] if node.get('source_name') == 'BttlCam01'
               and node.get('kind') == 'camera']
    require(len(cameras) == 1, 'Missing/ambiguous source preparation camera')
    camera = cameras[0]
    fov = camera['camera']['fov_horizontal']
    require(math.isfinite(fov) and 0 < fov < math.pi, 'Invalid source preparation FOV')
    exact(0x294, 0x4d, 0, [14, 30, 0, 0, 0])
    exact(0x2ac, 0x59, 0xe0, [0, 0x41f00000])
    exact(0x2b8, 3, 0, [0x4000a])
    exact(0x2c0, 0x47, 1, [])
    #Wait kind2 is a readiness bitmask, not a number of elapsed frames.
    for offset, selector in ((0x25c, 24), (0x28c, 216), (0x2c4, 24)):
        exact(offset, 3, 0, [(selector << 16) | 2])
    exact(0x350, 3, 0, [1, 0x42a00000])
    return dict(lead_ticks=rows[0x294]['operands'][1],
                hold_ticks=int(struct.unpack('<f', struct.pack('<I', rows[0x350]['operands'][1]))[0]),
                camera=camera['name'], fov=fov,
                evidence='2d4d10/26f5d0 category3 RGB control;2f3e28..48 wait category3;'
                         '2d7760/27a850 selects BttlCam01;2f32e0 readiness masks')


def sequence_line(sequence):
    import json
    return f"preparation_sequence {sequence['lead_ticks']} {sequence['fov']:.9g} {json.dumps(sequence['camera'])}"
