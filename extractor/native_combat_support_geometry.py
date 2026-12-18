"""RTA sphere support descriptors bound to native model skeleton names.

38b0e0 selects the nearest surface point across all shapes of mask-eligible
owners, traversed by 30f3e0. Unlike the broad target-radius descriptor, this
must retain every shape in each owner's terminated chain. Only source kind1
spheres are translated here; unsupported eligible shapes fail closed.
"""
import json
import math
from native_scene_assets import require


def support_spheres(geometry, native_nodes, model_root, covered_mask=0x24):
    require(type(covered_mask) is int and 0 < covered_mask <= 255, 'Invalid support owner mask')
    require(type(model_root) is str and model_root, 'Invalid native model root')
    owners, shapes = geometry['owners'], geometry['shapes']
    require(0 < len(owners) <= 4096 and len(shapes) <= 16384, 'Invalid support source tables')
    order, seen = [], set()
    def visit(i, depth):
        require(0 <= i < len(owners) and i not in seen and depth <= 32, 'Invalid support owner tree')
        seen.add(i); order.append(i)
        child = owners[i]['child']
        if child is not None:
            while True:
                visit(child, depth+1)
                if owners[child]['sibling_end']:
                    break
                child += 1
    visit(0, 0)
    require(len(order) == len(owners), 'Unreachable support owner')
    by_source = {}
    for node in native_nodes:
        if 'source_name' in node:
            by_source.setdefault(node['source_name'], []).append(node['name'])
    output = []
    for owner_index in order:
        owner = owners[owner_index]
        if not owner['flags'] & covered_mask or owner['first_shape'] == -1:
            continue
        matches = by_source.get(owner['name'], [])
        require(len(matches) == 1, 'Missing/ambiguous native support bone: '+owner['name'])
        shape_index = owner['first_shape']
        while True:
            require(0 <= shape_index < len(shapes), 'Unterminated support shape chain')
            shape = shapes[shape_index]
            require(shape['kind'] == 1, 'Eligible support shape is not a translated sphere')
            output.append(dict(kind=1, owner_flags=owner['flags'], source_owner=owner_index,
                source_shape=shape_index, source_name=owner['name'],
                node=model_root+'/'+matches[0], center=list(shape['center']), radius=shape['radius']))
            if shape['flags'] & 0x20:
                break
            shape_index += 1
    require(output, 'No eligible source support sphere')
    return output


def compile_support_geometry(rows):
    require(0 < len(rows) <= 1024, 'Invalid support actor count')
    lines = ['RADIATA_COMBAT_SUPPORT_GEOMETRY_V1', str(len(rows))]
    actors, total = set(), 0
    def integer(value, minimum, maximum):
        require(type(value) is int and minimum <= value <= maximum, 'Invalid support integer')
        return value
    def name(value):
        require(type(value) is str and 0 < len(value) <= 4096 and
                all(32 <= ord(ch) < 127 for ch in value) and '\\' not in value and '"' not in value,
                'Invalid native support node name')
        return json.dumps(value)
    def number(value, nonnegative=False):
        require(type(value) in (int, float) and math.isfinite(value) and abs(value) <= 1e8 and
                (not nonnegative or value >= 0), 'Invalid support sphere dimension')
        return format(value, '.9g')
    for row in rows:
        actor, model, mask = (integer(row[k], 1, maximum) for k, maximum in
                              (('actor', 0xffffff), ('model', 255), ('covered_mask', 255)))
        require(actor not in actors, 'Duplicate support actor')
        actors.add(actor)
        root = name(row['model_root'])
        count = integer(len(row['spheres']), 1, 16384)
        total += count
        require(total <= 65536, 'Support shape budget exceeded')
        lines.append(f'{actor} {model} {mask} {root} {count}')
        identities = set()
        for sphere in row['spheres']:
            integer(sphere['kind'], 1, 1)
            flags = integer(sphere['owner_flags'], 0, 255)
            owner = integer(sphere['source_owner'], 0, 4095)
            shape = integer(sphere['source_shape'], 0, 16383)
            require(flags & mask and (owner, shape) not in identities, 'Uncovered/duplicate support shape')
            identities.add((owner, shape))
            require(sphere['node'].startswith(row['model_root']+'/'), 'Support bone outside model root')
            require(len(sphere['center']) == 3, 'Invalid sphere center')
            center = ' '.join(number(v) for v in sphere['center'])
            lines.append(f'1 {flags} {owner} {shape} {name(sphere["node"])} {center} {number(sphere["radius"], True)}')
    result = ('\n'.join(lines)+'\n').encode('ascii')
    require(len(result) <= 4*1024*1024, 'Support catalog exceeds runtime budget')
    return result
