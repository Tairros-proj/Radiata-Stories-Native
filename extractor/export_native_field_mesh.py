"""Export the source field floors, interaction footprints, points and map links.

World-space floats are written once offline. Source-local indices, pointers and
event words other than the selected contact IDs are not needed by the runtime.
"""
import argparse
import json
import math
import struct
from pathlib import Path

from native_combat_boundary import boundary
from native_combat_placement import spawn_point
from native_scene_assets import require
from radiata_archive import member, unpack_asset


def weld_landings(records):
    """Join T-junctions where adjacent RLF2 groups share a partial edge.

    Floors are authored in separate local spaces. A staircase can have a
    different number of vertices on its landing seam than the floor it
    meets. Only stitch opposite, coplanar boundary segments which already
    share an endpoint. Never bridge a doorway, gap, or vertically stacked
    floor on proximity alone.
    """
    if len({group for group,kind,_,_ in records if kind==0}) < 2:
        return records
    # Local-space transforms can leave millimetric discrepancies at
    # mountain seams. Only match complete edges on different groups, not
    # isolated points that happen to lie close to another level.
    # A complete edge can also have one exactly shared endpoint and a
    # small height residual at the other (Earth Valley RLF2 2ce4/4398,
    # 0.20056 units). Require reversed identical XZ endpoints, a shared
    # 3D anchor, and opposite interiors. A separate constant-offset case
    # below needs a chain of at least two full matching edges.
    seams = {}
    borders = {}
    pairs = {}
    steps = {}
    for group, kind, _, points in records:
        if kind:
            continue
        for j in range(3):
            u, v, w = (tuple(points[(j+k)%3]) for k in range(3))
            cross = (v[0]-u[0])*(w[2]-u[2]) - (v[2]-u[2])*(w[0]-u[0])
            for other, c, d, turn in borders.get((v[::2], u[::2]), ()):
                if (other != group and cross*turn > 0 and (u == d or v == c)
                        and max(abs(u[1]-d[1]), abs(v[1]-c[1])) <= .25):
                    seams[u] = seams.get(d, d)
                    seams[v] = seams.get(c, c)
                # On the Cuatour approach the neighboring local origins
                # leave a uniform one-unit step over a multi-edge border.
                # A single coincident edge is not proof of a shared path.
                dy = u[1]-d[1]
                if other != group and cross*turn > 0 and abs(dy)==1 and v[1]-c[1]==dy:
                    steps.setdefault((group,other,dy),[]).append((u,v,c,d))
            borders.setdefault((u[::2], v[::2]), []).append((group, u, v, cross))
            a, b = sorted((u, v))
            key = tuple(math.floor(x) for x in a)
            for dx in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    for other, (c, d) in pairs.get((key[0]+dx, key[2]+dz), ()):
                        if other != group and math.dist(a, c) < .003 and math.dist(b, d) < .003:
                            seams[a] = seams.get(c, c)
                            seams[b] = seams.get(d, d)
            pairs.setdefault((key[0], key[2]), []).append((group, (a,b)))
    for chain in steps.values():
        # Both sides must be unambiguous perimeter edges, not internal
        # joins or a projection through another storey. The same pair of
        # groups must share an adjacent edge and the same height offset.
        edges = [(u,v,c,d) for u,v,c,d in chain
                 if len(borders[u[::2],v[::2]])==len(borders[v[::2],u[::2]])==1]
        starts = {u for u,_,_,_ in edges}
        ends = {v for _,v,_,_ in edges}
        for u,v,c,d in edges:
            if u in ends or v in starts:
                seams[u] = seams.get(d,d)
                seams[v] = seams.get(c,c)
    canonical = {}
    def vertex(v):
        v = seams.get(tuple(v), tuple(v))
        return canonical.setdefault(tuple(round(x,3) for x in v),v)
    faces = [(group,kind,contact,tuple(map(vertex,xyz))) if not kind
             else (group,kind,contact,xyz) for group,kind,contact,xyz in records]
    for _ in range(256):
        edges = {}
        for i,(group,kind,contact,v) in enumerate(faces):
            if kind:
                continue
            for j,u in enumerate(v):
                edges[u,v[(j+1)%3]] = (i,v[(j+2)%3])
        joins = {}
        for (a,b),(i,c) in edges.items():
            if (b,a) in edges:
                continue
            joins.setdefault(a,[]).append((b,i,c,1))
            joins.setdefault(b,[]).append((a,i,c,-1))
        def next_split():
            for a,segments in joins.items():
                for b,i,c,sign in segments:
                    if abs(a[1]-b[1])>.01:
                        continue
                    dx,dz = b[0]-a[0], b[2]-a[2]
                    length2 = dx*dx+dz*dz
                    for v,j,d,other in segments:
                        if sign==other or faces[i][0]==faces[j][0] or abs(a[1]-v[1])>.01:
                            continue
                        x,z = v[0]-a[0],v[2]-a[2]
                        dot = dx*x+dz*z
                        if not 0<dot<length2 or (dx*z-dz*x)**2>4*length2:
                            continue
                        # Near parallel, with the two third vertices on
                        # opposite sides of the prospective common edge.
                        if dot*dot < .995*length2*(x*x+z*z):
                            continue
                        if ((x*(c[2]-a[2])-z*(c[0]-a[0])) *
                            (x*(d[2]-a[2])-z*(d[0]-a[0]))) >= 0:
                            continue
                        return i,a,b,c,v
        split = next_split()
        if not split:
            return faces
        i,a,b,c,v = split
        group,kind,contact,_ = faces[i]
        faces[i:i+1] = [(group,kind,contact,(a,v,c)),(group,kind,contact,(v,b,c))]
    raise ValueError('Excessive floor seam splits')


def export(data, map_id):
    floor = unpack_asset(member(data, 5))
    groups = boundary(floor)['groups']
    vertex_count, vertex_start, point_start = struct.unpack_from('<HII', floor, 6)
    require(16 <= point_start <= len(floor)-8, 'Missing RLF2 field points')
    count, = struct.unpack_from('<I', floor, point_start)
    require(1 <= count <= min(65535, (len(floor)-point_start-8)//12), 'Invalid RLF2 field point table')
    entries = []
    for index in range(1, count):
        if floor[point_start+8+12*index+7] & 0x80:
            continue
        pt = spawn_point(floor, index)
        entries.append([index, *pt['position'], pt['rotation'][1]])

    def world(index, origin):
        require(index < vertex_count, 'RLF2 field vertex index out of bounds')
        local = struct.unpack_from('<3f', floor, vertex_start+16*index)
        xyz = [v+o for v,o in zip(local, origin)]
        require(all(math.isfinite(x) and abs(x) <= 1e7 for x in xyz), 'Invalid field vertex')
        return xyz

    surfaces = []
    for group,g in enumerate(groups):
        kind = g['flags'] & 0x8007
        if kind not in (0, 1):
            continue
        start = g['source_offset']
        size, = struct.unpack_from('<H', floor, start+4)
        for j in range(size):
            a,b,c,normal,p,q = struct.unpack_from('<6H', floor, start+48+12*j)
            # Type 0's high-bit faces extend under the walls, outside the
            # collision perimeter. Type 1 uses the same words for events.
            if kind == 0 and p & 0x80:
                continue
            vertices = [world(k,g['origin']) for k in (a,b,c)]
            # A zero-area triangle has no navigable footprint. Some source
            # fans contain repeated vertices, e.g. the training facility.
            u,v,w = vertices
            if abs((v[0]-u[0])*(w[2]-u[2])-(v[2]-u[2])*(w[0]-u[0])) <= 1e-6:
                continue
            # On a floor, q's low byte is the local trigger number (RBAD
            # stores an octet), not the upper byte's terrain group. Keep
            # object/interaction contacts intact for the separate event layer.
            contact = q & 255 if kind == 0 else p or q
            surfaces.append((group,kind,contact,vertices))
    triangles = [[kind,contact,*(v for xyz in vertices for v in xyz)]
                 for group,kind,contact,vertices in weld_landings(surfaces)]

    table = unpack_asset(member(data, 1))
    require(table[:4] == b'RBAD' and len(table) >= 16, 'Expected map transition table')
    rows, start = struct.unpack_from('<II', table, 8)
    require(16 <= start <= len(table) and rows <= (len(table)-start)//40, 'Invalid map transition extent')
    links = []
    for j in range(rows):
        dest, trigger = struct.unpack_from('<HB', table, start+j*40+36)
        # Only unconditional links. Script/flag branches must be dealt with
        # by their event owner, not guessed from the event's number.
        if dest and not any(table[start+j*40:start+j*40+36]):
            require(trigger and dest & 1023 and dest >> 10, 'Invalid field destination')
            links.append([trigger, dest & 1023, dest >> 10])
    require(entries and triangles and len(set(row[0] for row in links)) == len(links),
            'No field mesh or ambiguous destination')
    lines = [f'RADIATA_FIELD_MESH_V1 {map_id} {len(entries)} {len(links)} {len(triangles)}']
    for row in entries + links + triangles:
        lines.append(' '.join(format(x, '.9g') if isinstance(x, float) else str(x) for x in row))
    return ('\n'.join(lines)+'\n').encode('ascii')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('resources', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('maps', type=int, nargs='+')
    args = cli.parse_args()
    files = []
    for map_id in args.maps:
        data = (args.resources/f'file-{206+map_id:04d}.bin').read_bytes()
        logical = f'Config/field-{map_id}-mesh.txt'
        out = args.output/logical
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(export(data, map_id))
        files.append(logical)
    (args.output/'manifest.json').write_text(json.dumps(dict(files=files))+'\n')
    print('Exported', files)
