"""Source map-display boxes and explicit camera policy -> native occlusion data.

This is not mesh-derived occlusion: 2712b0 selects RTA owner flag0x80,
1b6990/1b6de0 test the authored broad sphere/box, and 270040 recursively
fades mesh colour layer2. Scaled/non-box owners need separate source policies.
"""
import json
import math
import struct
from native_scene_assets import require


def _number(value):
    return type(value) in (int,float) and math.isfinite(value) and abs(value)<=1e8


def _vector(value):
    require(isinstance(value,(tuple,list)) and len(value)==3 and all(_number(v) for v in value),'Invalid map occlusion vector')


def camera_policy(opcode,flags,operands):
    require(opcode==0x4f and flags in (0x20,0x22) and len(operands)==(6 if flags&2 else 3),
            'Unsupported map object display command')
    require(all(type(v) is int and 0<=v<=0xffffffff for v in operands),'Invalid map display operands')
    require(operands[0]==0,'Unresolved map display modifier policy')
    floats=[struct.unpack('<f',struct.pack('<I',v))[0] for v in operands[1:]]
    require(all(_number(v) for v in floats) and floats[0]>=0 and floats[1]>=0,'Invalid map display dimensions')
    ticks=struct.unpack('<f',struct.pack('<f',floats[0]*60))[0]
    require(ticks<=65535,'Oversized map display duration')
    return dict(duration_ticks=ticks,radius=floats[1],camera_offset=floats[2:] if flags&2 else [0,0,0])


def decode_boxes(data,*,field=False,battle=False):
    require(len(data)>=64 and data[:4]==b'RTA\0','Missing map collision descriptor')
    size=struct.unpack_from('<I',data,4)[0]
    require(64<=size<=len(data),'Truncated map collision descriptor')
    payload=data[16:size]
    version,flags,count,shape_count,reserved,names_at,shapes_at=struct.unpack_from('<BBHHHII',payload)
    require(version==2 and flags==(0 if field else 1) and reserved==0 and 0<count<=4096 and 0<shape_count<=16384,
            'Unsupported map collision header')
    require(48+count*32<=names_at and names_at+count*20<=shapes_at and shapes_at+shape_count*32<=len(payload),
            'Map collision tables overlap or escape descriptor')
    owners=[]
    for i in range(count):
        at=48+i*32;child,runtime=struct.unpack_from('<II',payload,at);name,shape=struct.unpack_from('<hh',payload,at+12)
        require(runtime==0 and 0<=name<count and -1<=shape<shape_count,'Invalid map collision owner')
        require(child==0 or (48<=child<48+count*32 and (child-48)%32==0),'Invalid map collision child')
        raw=payload[names_at+20*name+4:names_at+20*name+20]
        require(b'\0' in raw,'Unterminated map collision name')
        # Some non-display collision nodes (e.g. arena 12) use half-width
        # kana. They participate in hierarchy validation but never bind.
        try:label=raw.split(b'\0')[0].decode('cp932' if battle and not payload[at+8]&128 else 'ascii')
        except UnicodeDecodeError as error:raise ValueError('Invalid map collision name') from error
        require(label and label.isprintable(),'Invalid map collision name')
        broad=list(struct.unpack_from('<4f',payload,at+16))
        require(all(_number(v) for v in broad) and broad[3]>=0,'Invalid map collision broad sphere')
        owners.append(dict(source_owner=i,source_name=label,flags=payload[at+8],aggregate_flags=payload[at+9],
            sibling_end=bool(payload[at+10]&32),child=(child-48)//32 if child else None,shape=shape,
            broad_center=broad[:3],broad_radius=broad[3]))
    visited=set()
    def visit(i,depth):
        require(0<=i<count and i not in visited and depth<=32,'Cyclic/deep map collision hierarchy')
        visited.add(i);child=owners[i]['child']
        if child is not None:
            while True:
                require(child<count,'Unterminated map collision sibling chain');visit(child,depth+1)
                if owners[child]['sibling_end']:break
                child+=1
    visit(0,0);require(len(visited)==count,'Unreachable map collision owners')
    result=[];identities=set();used_shapes=set()
    for owner in owners:
        if not owner['flags']&128:continue
        require(owner['flags']==128 and (owner['aggregate_flags']==128 or battle and owner['aggregate_flags']==131)
                and (owner['child'] is None or battle) and owner['shape']>=0,
                'Unsupported recursive/mixed map visibility shape')
        require(owner['source_name'] not in identities and owner['shape'] not in used_shapes,'Duplicate map display binding')
        identities.add(owner['source_name']);used_shapes.add(owner['shape'])
        if battle:
            # Each primitive in a chain is relative to the same owner.
            shape=owner['shape']
            while True:
                require(shape<shape_count and (shape==owner['shape'] or shape not in used_shapes),
                        'Invalid chained map visibility primitive')
                used_shapes.add(shape)
                extent,policy,center=struct.unpack_from('<3f',payload,shapes_at+32*shape),struct.unpack_from(
                    '<I',payload,shapes_at+32*shape+12)[0],struct.unpack_from('<3f',payload,shapes_at+32*shape+16)
                require(policy&0xffff in (0,32) and policy&0x80000000,'Unsupported battle visibility shape')
                _vector(center);_vector(extent);require(min(extent)>=0,'Negative map display half extent')
                result.append(dict(source_owner=owner['source_owner'],source_name=owner['source_name'],
                    source_shape=shape,source_shape_policy=policy,center=center,half_extent=extent,
                    broad_center=owner['broad_center'],broad_radius=owner['broad_radius']))
                if policy&32:break
                shape+=1
            continue
        at=shapes_at+32*owner['shape'];extent=list(struct.unpack_from('<3f',payload,at))
        policy=struct.unpack_from('<I',payload,at+12)[0];center=list(struct.unpack_from('<3f',payload,at+16))
        # Bit5 terminates a chain, low nibble0 is a box. No disabled/type/
        # multiple-shape policy is silently converted into a simple box.
        require(policy&0xffff==0x20 and policy&0x80000000,'Unsupported map display shape policy')
        _vector(center);_vector(extent);require(all(v>=0 for v in extent),'Negative map display half extent')
        result.append(dict(source_owner=owner['source_owner'],source_name=owner['source_name'],
            source_shape=owner['shape'],source_shape_policy=policy,center=center,half_extent=extent,
            broad_center=owner['broad_center'],broad_radius=owner['broad_radius']))
    require(result,'No source map display boxes');return result


def compile_occlusion(settings,boxes,*,battle=False):
    duration=settings['duration_ticks'];radius=settings['radius'];offset=settings['camera_offset']
    require(_number(duration) and 0<=duration<=65535 and _number(radius) and radius>=0,'Invalid map occlusion settings');_vector(offset)
    require(0<len(boxes)<=4096,'Invalid map occlusion owner count')
    lines=['RADIATA_MAP_OCCLUSION_V2' if battle else 'RADIATA_MAP_OCCLUSION_V1',
           ' '.join(f'{v:.9g}' for v in [duration,radius,*offset]),str(len(boxes))];names=set()
    for row in boxes:
        name=row['node'];require(isinstance(name,str) and 0<len(name)<=1024 and all(32<=ord(c)<127 for c in name) and (battle or name not in names),
                                'Invalid/duplicate map occlusion owner name');names.add(name)
        for field in ('center','half_extent','broad_center'):_vector(row[field])
        require(all(v>=0 for v in row['half_extent']) and _number(row['broad_radius']) and row['broad_radius']>=0,'Invalid map occlusion box')
        values=[*row['center'],*row['half_extent'],*row['broad_center'],row['broad_radius']]
        lines.append(json.dumps(name)+' '+' '.join(f'{v:.9g}' for v in values))
    return ('\n'.join(lines)+'\n').encode('ascii')
