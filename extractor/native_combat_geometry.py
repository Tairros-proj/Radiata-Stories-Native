"""Offline actor collision descriptors -> native targeting geometry.

Source 1b8020 relocates RTA offsets and binds names, 30f3e0 walks its tree,
and 2a2090 selects the first shape on an owner with flag0x20. 30f140 uses
the first box extent or the non-box radius. This is NOT a mesh bounding box
and does not yet implement hit-contact or world movement collision.
"""
import math
import struct
from native_scene_assets import require


def decode_geometry(data):
    require(len(data) >= 16, 'Truncated collision resource')
    at = 0
    seen = set()
    while data[at:at+4] != b'RTA\0':
        require(at not in seen and at+16 <= len(data), 'Invalid collision resource chain')
        seen.add(at)
        step = struct.unpack_from('<I', data, at+12)[0]
        require(step >= 16 and at+step+16 <= len(data), 'Missing collision descriptor')
        at += step
    size = struct.unpack_from('<I', data, at+4)[0]
    require(64 <= size <= len(data)-at, 'Invalid collision resource size')
    payload = data[at+16:at+size]
    version, flags, nodes, shapes, reserved, names_at, shapes_at = struct.unpack_from('<BBHHHII', payload)
    require(version == 2 and flags == 0 and reserved == 0 and 0 < nodes <= 4096 and shapes <= 16384,
            'Unsupported collision descriptor header')
    require(48+nodes*32 <= names_at and names_at+nodes*20 <= shapes_at and shapes_at+shapes*32 <= len(payload),
            'Collision descriptor tables overlap or escape resource')
    owners = []
    for i in range(nodes):
        p = 48+i*32
        child, runtime = struct.unpack_from('<II', payload, p)
        name, first_shape = struct.unpack_from('<hh', payload, p+12)
        require(runtime == 0 and 0 <= name < nodes and -1 <= first_shape < shapes, 'Invalid collision owner')
        require(child == 0 or (48 <= child < 48+nodes*32 and (child-48)%32 == 0), 'Invalid collision child offset')
        raw = payload[names_at+name*20+4:names_at+name*20+20]
        require(b'\0' in raw, 'Unterminated collision owner name')
        label = raw.split(b'\0')[0].decode('ascii')
        require(label, 'Empty collision owner name')
        owners.append(dict(name=label, flags=payload[p+8], sibling_end=bool(payload[p+10]&32),
                           child=(child-48)//32 if child else None, first_shape=first_shape))
    decoded = []
    for i in range(shapes):
        p = shapes_at+i*32
        extent = list(struct.unpack_from('<3f', payload, p))
        policy = struct.unpack_from('<I', payload, p+12)[0]
        center = list(struct.unpack_from('<3f', payload, p+16))
        radius = struct.unpack_from('<f', payload, p+28)[0]
        require(all(math.isfinite(v) and abs(v) <= 1e8 for v in extent+center+[radius]) and
                all(v >= 0 for v in extent) and radius >= 0, 'Invalid collision shape dimensions')
        decoded.append(dict(kind=policy&15, flags=policy, extent=extent, center=center, radius=radius))
    order = []
    visiting = set()
    def visit(i, depth):
        require(i not in visiting and depth <= 32, 'Cyclic/deep collision owner tree')
        visiting.add(i)
        order.append(i)
        child = owners[i]['child']
        if child is not None:
            while True:
                require(child < nodes, 'Unterminated collision sibling chain')
                visit(child, depth+1)
                if owners[child]['sibling_end']:
                    break
                child += 1
    visit(0, 0)
    require(len(order) == nodes, 'Unreachable collision owners')
    radius = 0.0
    selected = None
    for i in order:
        owner = owners[i]
        if not owner['flags']&32 or owner['first_shape'] == -1:
            continue
        shape = decoded[owner['first_shape']]
        radius = shape['extent'][0] if shape['kind'] == 0 else shape['radius']
        selected = dict(owner=i, shape=owner['first_shape'])
        break
    return dict(target_radius=radius, selected=selected, owners=owners, shapes=decoded)


def compile_geometry(rows):
    require(0 < len(rows) <= 1024, 'Invalid geometry roster size')
    keys = set()
    lines = ['RADIATA_COMBAT_GEOMETRY_V1', str(len(rows))]
    for row in rows:
        actor, model, radius, policy = (row[k] for k in ('actor', 'model', 'target_radius', 'movement_policy'))
        require(type(actor) is int and 0 < actor < 0x1000000 and type(model) is int and 0 < model < 256 and
                type(policy) is int and 0 <= policy <= 0xffffffff and type(radius) in (int, float) and
                math.isfinite(radius) and 0 <= radius <= 1e8, 'Invalid native combat geometry')
        require((actor, model) not in keys, 'Duplicate combat geometry identity')
        keys.add((actor, model))
        lines.append(f'{actor} {model} {radius:.9g} {policy}')
    return ('\n'.join(lines)+'\n').encode('ascii')
