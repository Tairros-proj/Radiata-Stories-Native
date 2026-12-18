"""Offline map camera boundaries; native playback consumes only XZ segments.

RLF2 loader2b4010 walks variable-size groups and relocates the vertex table.
Camera2c1438 selects group type2/id10;2b3430 uses its ordered edge pairs and
origin, not triangle surfaces, visibility flags, an inferred arena rectangle,
or the player movement boundary. Keep all source provenance outside runtime.
"""
import hashlib
import json
import math
import struct
from pathlib import PurePosixPath
from native_scene_assets import require


def camera_boundary(data,kind=2,identity=10):
    require(len(data)>=16 and data[:4]==b'RLF2','Expected decoded RLF2 camera boundary')
    require(type(kind) is int and 0<=kind<=3 and type(identity) is int and 0<=identity<=255,
            'Invalid camera boundary group selector')
    count,reserved,vertices=struct.unpack_from('<BBH',data,4)
    vertex_offset,point_offset=struct.unpack_from('<II',data,8)
    require(reserved==0 and 16<=vertex_offset<=len(data) and vertices<=(len(data)-vertex_offset)//16,
            'Invalid RLF2 camera vertex table')
    require(point_offset==0 or vertex_offset+16*vertices<=point_offset<=len(data),
            'Overlapping RLF2 camera vertex/point tables')
    groups=[];at=16
    for index in range(count):
        require(at+48<=vertex_offset,'Truncated RLF2 camera group')
        flags,group_id,unknown,triangles,edges=struct.unpack_from('<HBBHH',data,at)
        edge_offset=at+48+12*triangles;end=edge_offset+4*edges
        require(unknown==0 and end<=vertex_offset,'Invalid RLF2 camera group extent')
        origin=struct.unpack_from('<3f',data,at+8)
        require(all(math.isfinite(x) and abs(x)<=1e8 for x in origin),'Invalid RLF2 camera origin')
        require(struct.unpack_from('<I',data,at+20)[0]==0,'Camera boundary requires unrelocated source data')
        if flags&3==kind and group_id==identity:
            segments=[];indices=[]
            for edge in range(edges):
                pair=struct.unpack_from('<2H',data,edge_offset+4*edge)
                require(all(i<vertices for i in pair),'Out-of-range RLF2 camera edge')
                points=[]
                for i in pair:
                    point=struct.unpack_from('<3f',data,vertex_offset+16*i)
                    require(all(math.isfinite(x) and abs(x)<=1e8 for x in point),'Invalid RLF2 camera point')
                    points.append([point[j] for j in (0,2)])
                require(points[0]!=points[1],'Degenerate RLF2 camera segment')
                segments.append(points);indices.append(pair)
            groups.append(dict(source_group_index=index,source_offset=at,source_flags=flags,
                source_origin=list(origin),source_edge_indices=indices,segments=segments))
        at=end
    # Source returns the first matching group, even if later groups repeat its
    # type/id. Preserve duplicates in the audit instead of changing precedence.
    return dict(format='radiata.native-camera-boundary.v1',source_sha256=hashlib.sha256(data).hexdigest(),
                source_group_selector=[kind,identity],source_matching_groups=groups,
                origin=groups[0]['source_origin'] if groups else [0,0,0],
                segments=groups[0]['segments'] if groups else [])


def compile_boundary(boundary):
    require(boundary.get('format')=='radiata.native-camera-boundary.v1','Invalid native camera boundary')
    segments=boundary.get('segments',[])
    require(len(segments)<=65535,'Oversized native camera boundary')
    origin=boundary.get('origin')
    require(isinstance(origin,list) and len(origin)==3 and all(type(x) in (float,int) and math.isfinite(x) and abs(x)<=1e8 for x in origin),
            'Invalid native camera boundary origin')
    rows=['RADIATA_COMBAT_CAMERA_BOUNDARY_V1',' '.join(format(x,'.9g') for x in origin),str(len(segments))]
    for segment in segments:
        require(len(segment)==2 and all(len(p)==2 for p in segment),'Invalid camera segment shape')
        values=[x for p in segment for x in p]
        require(all(type(x) in (float,int) and math.isfinite(x) and abs(x)<=1e8 for x in values) and
                segment[0]!=segment[1],'Invalid native camera segment')
        rows.append(' '.join(format(x,'.9g') for x in values))
    return ('\n'.join(rows)+'\n').encode('utf8')


def compile_camera_config(recipe):
    """Source resolution stays offline; this is an explicit native policy DTO."""
    require(recipe.get('format')=='radiata.native-battle-camera-recipe.v1','Invalid native battle camera recipe')
    actor=recipe.get('captured_actor');root=recipe.get('map_root');boundary=recipe.get('boundary')
    require(type(actor) is int and 0<actor<=0xffffff and isinstance(root,str) and root and '\0' not in root,
            'Unresolved native combat camera target/root')
    require(isinstance(boundary,str) and boundary and not PurePosixPath(boundary).is_absolute() and
            '..' not in PurePosixPath(boundary).parts and ':' not in boundary and '\\' not in boundary,
            'Invalid logical native camera boundary path')
    capture=recipe['capture'];orbit=recipe['orbit']
    offset=capture['offset'];require(len(offset)==3,'Invalid native camera capture offset')
    values=[orbit['heading_offset'],*offset,capture['initial_retention'],capture['retention'],capture['transition_ticks'],
            capture['minimum_y'],capture['maximum_y'],orbit['boundary_height_response']]
    require(all(type(v) in (int,float) and math.isfinite(v) and abs(v)<=1e8 for v in values),
            'Invalid native camera scalar')
    require(0<=capture['initial_retention']<=1 and 0<=capture['retention']<=1 and
            0<=capture['transition_ticks']<=65535 and capture['minimum_y']<=capture['maximum_y'] and
            0<=orbit['boundary_height_response']<=1 and type(orbit['absolute_height_from_map_root']) is bool,
            'Unsupported native camera policy')
    def row(values):return ' '.join(format(x,'.9g') for x in values)
    rows=['RADIATA_COMBAT_CAMERA_V1',f'{actor} {json.dumps(root)}',row([orbit['heading_offset']]),row(offset),
          row([capture['initial_retention'],capture['retention'],capture['transition_ticks']]),
          row([capture['minimum_y'],capture['maximum_y']]),
          row([int(orbit['absolute_height_from_map_root']),orbit['boundary_height_response']]),json.dumps(boundary)]
    return ('\n'.join(rows)+'\n').encode('utf8')
