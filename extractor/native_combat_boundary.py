"""Extract complete ordered RLF2 edge groups for native combat map contact.

Unlike camera group2/id10, battle query3cdaf0 considers every group whose
flags&0x8007 is zero. Preserve all flags/groups so native filtering is explicit.
"""
import argparse
import hashlib
import json
import math
import struct
from pathlib import Path
from native_scene_assets import require
from radiata_archive import member,unpack_asset


def boundary(data):
    require(len(data)>=16 and data[:4]==b'RLF2','Invalid combat RLF2 header')
    count,reserved,vertices=struct.unpack_from('<BBH',data,4)
    vertex_offset,point_offset=struct.unpack_from('<II',data,8)
    require(reserved==0 and 16<=vertex_offset<=len(data) and vertices<=(len(data)-vertex_offset)//16,
            'Invalid combat RLF2 vertex table')
    require(point_offset==0 or vertex_offset+16*vertices<=point_offset<=len(data),'Overlapping combat RLF2 tables')
    groups=[];at=16;total=0
    for index in range(count):
        require(at+48<=vertex_offset,'Truncated combat RLF2 group')
        flags,identity,unknown,triangles,edges=struct.unpack_from('<HBBHH',data,at)
        edge_offset=at+48+12*triangles;end=edge_offset+4*edges
        require(unknown==0 and end<=vertex_offset,'Invalid combat RLF2 group extent')
        origin=struct.unpack_from('<3f',data,at+8)
        require(all(math.isfinite(v) and abs(v)<=1e8 for v in origin),'Invalid combat RLF2 origin')
        require(struct.unpack_from('<I',data,at+20)[0]==0,'Combat RLF2 requires unrelocated data')
        segments=[];indices=[];total+=edges
        require(total<=262144,'Oversized combat RLF2 edge set')
        for e in range(edges):
            pair=struct.unpack_from('<HH',data,edge_offset+4*e)
            require(all(i<vertices for i in pair),'Invalid combat RLF2 edge index')
            points=[list(struct.unpack_from('<3f',data,vertex_offset+16*i)) for i in pair]
            require(all(math.isfinite(v) and abs(v)<=1e8 for p in points for v in p),'Invalid combat RLF2 point')
            require(points[0][0]!=points[1][0] or points[0][2]!=points[1][2],'Degenerate combat RLF2 planar edge')
            segments.append(points);indices.append(list(pair))
        groups.append(dict(source_index=index,source_offset=at,identity=identity,flags=flags,
            origin=list(origin),edges=segments,source_edge_indices=indices,eligible=(flags&0x8007)==0))
        at=end
    return dict(format='radiata.native-combat-map-boundary.v1',source_sha256=hashlib.sha256(data).hexdigest(),groups=groups)


def compile_boundary(recipe):
    require(recipe.get('format')=='radiata.native-combat-map-boundary.v1','Invalid combat boundary recipe')
    groups=recipe['groups'];require(len(groups)<=255,'Too many combat boundary groups')
    rows=['RADIATA_COMBAT_MAP_BOUNDARY_V1',str(len(groups))];total=0
    for group in groups:
        flags=group['flags'];origin=group['origin'];edges=group['edges'];total+=len(edges)
        require(type(flags) is int and 0<=flags<=65535 and len(origin)==3 and len(edges)<=65535 and total<=262144,
                'Invalid combat boundary group')
        require(all(type(v) in (int,float) and math.isfinite(v) and abs(v)<=1e8 for v in origin),'Invalid combat boundary origin')
        rows.append(' '.join([str(flags),*(format(v,'.9g') for v in origin),str(len(edges))]))
        for edge in edges:
            require(len(edge)==2 and all(len(p)==3 for p in edge),'Invalid combat boundary edge shape')
            require(all(type(v) in (int,float) and math.isfinite(v) and abs(v)<=1e8 for p in edge for v in p),'Invalid combat boundary edge point')
            require(edge[0][0]!=edge[1][0] or edge[0][2]!=edge[1][2],'Degenerate combat boundary edge')
            rows.append(' '.join(format(v,'.9g') for p in edge for v in p))
    return ('\n'.join(rows)+'\n').encode('utf-8')
