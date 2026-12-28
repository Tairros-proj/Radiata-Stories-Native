"""Convert supported RMAC/FSS/FPS/FAS authoring formats to native scene assets.

This is an OFFLINE converter, not a VIF/VU runtime. The bounded UNPACK reader
only unpacks the asset's stored attribute arrays; it never executes microcode.
Unknown animation properties remain in JSON and are reported, not guessed.
No captured frames, runtime draw lists, guest addresses or ISO are used by the
native scene player. JSON is the editable source; --compile repacks edited JSON.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct


class FormatError(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise FormatError(message)


def unpack(data, offset, fmt):
    # Format diagnostic text only on failure, not on every animation key.
    fmt = '<' + fmt
    if not 0 <= offset <= len(data) - struct.calcsize(fmt):
        raise FormatError(f'Truncated field at {offset:#x}')
    return struct.unpack_from(fmt, data, offset)


def u32(data, offset):
    return unpack(data, offset, 'I')[0]


def records(data):
    p, previous = 0, 0
    while True:
        size, back, following = unpack(data, p + 4, 'III')
        end = p + 16 + size
        require(end <= len(data), f'Truncated record at {p:#x}')
        require(back == (p - previous if p else 0), 'Broken previous-record link')
        yield p, data[p:p+4], end
        if not following:
            require(end == len(data), 'Trailing record data')
            break
        require(following == size + 16, 'Noncontiguous record link')
        previous, p = p, p + following


def attribute_blocks(data, start, end):
    """Decode storage commands; reject anything except the observed asset subset."""
    p, row, mask = start, [0, 0, 0, 0], 0
    while p < end:
        word = u32(data, p)
        command, count, immediate = (word >> 24) & 127, (word >> 16) & 255, word & 65535
        p += 4
        if command >= 0x60:
            count = count or 256
            components = ((command >> 2) & 3) + 1
            bits = [32, 16, 8, 5][command & 3]
            require(bits != 5, 'Unsupported packed V4-5 attribute')
            size = count * components * (bits // 8)
            require(p + size <= end, 'Truncated mesh attribute')
            yield dict(command=command, count=count, components=components,
                       bits=bits, address=immediate & 1023, unsigned=bool(immediate & 0x4000),
                       row=list(row), mask=mask, data=data[p:p+size])
            p += (size + 3) & ~3
        elif command == 0x20:
            mask = u32(data, p)
            p += 4
        elif command in (0x30, 0x31):
            values = unpack(data, p, '4I')
            if command == 0x30:
                row = list(values)
            p += 16
        else:
            require(command in (0, 1, 2, 3, 4, 5, 6, 7, 0x10, 0x11, 0x13, 0x14, 0x15, 0x17),
                    f'Unsupported asset storage command {command:#x} at {p-4:#x}')
        require(p <= end, 'Mesh command crossed material boundary')


def decoded_blend(alpha,prim):
    if not prim&64:return 'opaque'
    require(alpha&~0xff==0 or alpha&~0xff==0x100000000,'Unsupported material alpha constant')
    mode={0x44:'alpha',0x48:'add',0x42:'subtract',0x46:'shadow',0x49:'brighten'}.get(alpha&255)
    require(mode is not None,'Unsupported authored blend formula')
    return mode


def material_blend(data, base, end, *, allow_mixed=False):
    """Decode immutable material templates OFFLINE, not FPS draw families.

    0x20eb0c..0x20eb6c resolves the FPS+0x48 template index table relative
    to FPS+0x10 and copies those records. The native asset retains a semantic
    blend mode, never the template's console registers or storage commands.
    """
    relative=u32(data,base+0x48)
    if not relative:
        return 'alpha',[] # Explicit unresolved untextured default, not a guess from family 3.
    table=base+16+relative
    require(base<=table<=end-4,'Material template table outside FPS record')
    count=u32(data,table);require(0<count<=256 and table+4+count*4<=end,'Invalid material template count')
    modes=[];evidence=[]
    for i in range(count):
        at=base+16+u32(data,table+4+i*4)*16
        require(base+16<=at<=end-0xf0,'Material template outside FPS record')
        require(u32(data,at+12)==0x6c0e8007 and u32(data,at+40)==0x42,'Unsupported material template layout')
        alpha=unpack(data,at+0x20,'Q')[0]
        tag=unpack(data,at+0x60,'Q')[0];require(tag&(1<<46),'Material primitive has no authored state')
        prim=(tag>>47)&2047
        # Only the observed native-expressible modes. Do not accept a new
        # formula by truncating its control bits or treating it as alpha.
        mode=decoded_blend(alpha,prim)
        modes.append(mode);evidence.append(dict(source_offset=at,alpha=alpha,primitive=prim))
    require(allow_mixed or len(set(modes))==1,'Different material blends within one mesh require native submeshes')
    return modes[0],evidence


def empty_mesh_record(data, base, end):
    """An authored zero-part FPS is a transform/attachment, not a GPU buffer."""
    return (end-base == 144 and data[base:base+4] == b'FPS\0' and
            unpack(data,base+16,'3I') == (0,0,0) and u32(data,base+68) == 0)


def scalar_colors(block):
    require(block['components']==1 and block['bits']==8,'Unsupported scalar color storage')
    mask=block['mask'];lanes=[(mask>>(2*i))&3 for i in range(4)]
    # Immutable stored UNPACK lane selection, not runtime VIF execution.
    # Accept data/row lanes only, identical for every destination row. Column
    # and retained-memory lanes need separate evidence and remain rejected.
    require(mask == (mask&255)*0x01010101 and all(lane in (0,1) for lane in lanes),
            'Unsupported scalar color expansion')
    require(all(0<=block['row'][i]<=255 for i in range(4) if lanes[i]==1),'Invalid stored color row')
    return [tuple(block['row'][i] if lanes[i] else value for i in range(4)) for value in block['data']]


def float_vectors(block):
    require(block['command'] in (0x68,0x6c), 'Unsupported float vector storage')
    values=list(struct.iter_unpack('<'+str(block['components'])+'f',block['data']))
    if block['components']==4:
        # Character bind meshes store an extra constant lane. Never truncate
        # arbitrary weights/indices. Skinning/morph modifiers remain separate
        # explicit IDOM gaps; this only imports the immutable base attributes.
        lanes={v[3] for v in values}
        require(len(lanes)==1 and lanes <= {0.,1.}, 'Nonconstant/unknown fourth vector lane')
    return [v[:3] for v in values]


def skin_binding(data, base, end, nodes, part_count):
    """IDOM skeletal palette -> ordinary native joints/inverse-bind matrices.

    Loader 0x209470 reads the count at payload+4, IDs at +16, then twelve
    floats per bind matrix without alignment padding (0x209528..0x209640).
    The runtime never receives IDOM records or console palette addresses.
    """
    p=base+16
    require(data[base:base+4]==b'IDOM' and p+16<=end,'Missing skeletal modifier')
    parts,count,tail,flags=unpack(data,p,'4I')
    require(parts==part_count and 0<count<=256,'Invalid skeletal palette counts')
    require(flags&255 in (0,1,2),'Unsupported skeletal modifier mode')
    require(p+16+count*52<=p+tail<=end,'Truncated skeletal bind palette')
    ids=unpack(data,p+16,f'{count}I')
    require(len(set(ids))==count and all(i<len(nodes) for i in ids),'Invalid skeletal joint reference')
    bones=[]
    for i,joint in enumerate(ids):
        raw=unpack(data,p+16+count*4+i*48,'12f')
        require(all(math.isfinite(v) for v in raw),'Nonfinite inverse bind matrix')
        matrix=[v for row in range(4) for v in (*raw[row*3:row*3+3],1. if row==3 else 0.)]
        bones.append(dict(node=nodes[joint]['name'],inverse_bind=matrix))
    result=dict(bones=bones,influences=[],source_modifier_offset=base,source_mode=flags&255)
    if flags&255==0:
        # The external-weight form shares the same bind palette, but its
        # per-part indices/weights live in IDOM, not position.w. The source
        # uploads this palette starting at vector 0x10 (2093cc), four vectors
        # per joint. Convert storage to ordinary native influences offline.
        part_weights=[];cursor=p+tail
        for _ in range(parts):
            require(cursor+16<=end,'Truncated external skin part')
            size,vertices,entries,layout,index_at,weight_at=unpack(data,cursor,'4H2I')
            require(size>=16 and size%16==0 and cursor+size<=end and vertices>0,'Invalid external skin part extent')
            # The low byte is the influence count. Map wind rigs retain
            # unrelated high bytes and uninitialized word-alignment padding.
            require(layout&255 in (0,1) and entries>=vertices,'Unsupported external skin influence layout')
            # Vertex counts and palette addresses are byte arrays. Some
            # exporters pack them together; others align the second array.
            require(index_at in (16+vertices,(16+vertices+3)&~3) and
                    index_at+entries<=weight_at and weight_at+entries*4<=size,'Invalid external skin arrays')
            extra=data[cursor+16:cursor+16+vertices]
            require(sum(extra)+vertices==entries and max(extra)<=3 and
                    (layout&255==0 or entries==vertices),'Unsupported external skin influence counts')
            rows=[]
            i=0
            for additional in extra:
                address=data[cursor+index_at+i]
                require(address>=0x10 and (address-0x10)%4==0 and (address-0x10)//4<count,'External skin joint outside palette')
                # First joint is already a VU matrix address. The remaining
                # bytes are plain zero-based palette indices, not addresses.
                joints=[(address-0x10)//4,*data[cursor+index_at+i+1:cursor+index_at+i+1+additional]]
                weights=unpack(data,cursor+weight_at+i*4,f'{1+additional}f')
                require(all(j<count for j in joints) and all(math.isfinite(w) and 0<=w<=1 for w in weights)
                        and abs(sum(weights)-1)<1e-5, 'Invalid external skin influences')
                rows.append(tuple(v for j,w in zip(joints,weights) for v in (0x290+4*j,w)))
                i+=1+additional
            part_weights.append(rows);cursor+=size
        require(not any(data[cursor:end]),'Unresolved external skin tail')
        result['part_influences']=part_weights
    return result


def mesh_textures(data,base,end,material):
    """Bounded FPS texture-descriptor chain; IDs are asset-local, not VRAM.

    Descriptors carry their following FPS-relative link at +0x10 and texture
    slot at +0x16. A nonzero signed +0x38 points to a shared FIS; otherwise
    the image immediately follows the 64-byte descriptor.
    """
    textures={};seen=set();p=base+material if material else 0
    while p:
        require(base<=p<=end-64 and p not in seen and len(seen)<256,'Invalid/cyclic FPS texture chain')
        seen.add(p);slot=unpack(data,p+0x16,'H')[0];relative=unpack(data,p+0x38,'i')[0]
        target=p+relative if relative else p+64
        require(0<=target<=len(data)-16 and data[target:target+4]==b'FIS\0','Invalid FPS texture-chain image')
        require(slot not in textures,'Duplicate FPS texture slot');textures[slot]=target
        following=u32(data,p+16);p=base+following if following else 0
    return textures


def mesh(data, base, end, asset_id, skin=None, *, field_sides=False):
    start_a, start_b, material = unpack(data, base + 16, '3I')
    # A small number of rigid map decals have no entry points but retain
    # the complete inline stream directly after the 0x70 byte header.
    if not start_a and not start_b and material>0x70 and base+material<end and u32(data,base+0x70)==0x6d078000:
        start_a=0x70
    require(start_a or start_b, 'Missing mesh stream')
    start = base + min(v for v in (start_a,start_b) if v)
    stop = base + material if material else end
    # FPS+0x48 points to a CPU-side material lookup table (relative to +0x10),
    # not another attribute command. Character records place it BEFORE the
    # FIS material area. Parsing through it produced spurious unknown opcodes.
    table=u32(data,base+0x48)
    if table:
        boundary=base+16+table
        require(start<boundary<=end-4, 'Mesh material table overlaps stream')
        stop=min(stop,boundary)
    require(all(not v or start<=base+v<stop for v in (start_a,start_b)),'Mesh stream entry outside storage')
    blend,templates=material_blend(data,base,end,allow_mixed=True)
    texture_slots=mesh_textures(data,base,end,material)
    multiple_textures=len(texture_slots)>1
    parts, current, inline_templates = [], None, []
    active_texture=next(iter(texture_slots)) if len(texture_slots)==1 else None
    active_palette=0
    active_blend=blend
    # A geometry part without a material upload reuses the preceding
    # template. Its +0xc0 can be vertex data, not a new culling command.
    active_sides=0
    part_controls=None
    for block in attribute_blocks(data, start, stop):
        if block['command']==0x6d and block['address']==0 and block['count']==7:
            part_controls=unpack(block['data'],0,'28H')
        elif block['command']==0x6c and block['address']==7:
            require(block['count']==14,'Unsupported multi-material template')
            if field_sides:
                # FPS geometry +0xc0 = inline template +0x70. Values 1
                # and 2 both allow the back face in the ordinary field pass.
                sidedness=unpack(block['data'],0x70,'H')[0]
                require(sidedness in (0,1,2),'Unsupported field sidedness')
                active_sides=2 if sidedness else 1
            tag=unpack(block['data'],0x50,'Q')[0];require(tag&(1<<46),'Material primitive has no authored state')
            alpha=unpack(block['data'],0x10,'Q')[0];primitive=(tag>>47)&2047
            active_blend=decoded_blend(alpha,primitive)
            inline_templates.append(dict(alpha=alpha,primitive=primitive))
            if texture_slots:
                active_texture=u32(block['data'],0x78)
                require(active_texture in texture_slots,'Material references missing texture slot')
            # 0x20d6ec reads texture/palette at template+0x88; 0x20d788
            # shifts the upper word into TEX0.CSA. Native assets bind a
            # predecoded RGBA variant, not console palette state.
                active_palette=u32(block['data'],0x7c)
                from extract_radiata_assets import fis
                fis(data[texture_slots[active_texture]:],metadata_only=True,palette_bank=active_palette)
        elif block['command'] == 0x62 and block['address'] == 0x15:
            if current:
                parts.append(current)
            require(not multiple_textures or active_texture is not None,'Missing initial material binding')
            current = dict(strips=list(block['data']), attributes=[],texture_slot=active_texture,palette_bank=active_palette,blend=active_blend,controls=part_controls,sides=active_sides)
        elif current and block['address'] >= 0x15 and (block['components'] < 4 or block['command'] in (0x6c,0x6d)):
            current['attributes'].append(block)
        elif current and block['bits'] == 8 and block['components'] == 4:
            current['attributes'].append(block)
    if current:
        parts.append(current)
    require(len(parts) == u32(data, base + 68), 'Mesh part count mismatch')
    # (0 - destination) * source alpha + destination. Implement this as
    # ordinary source-over with black vertex RGB; retain the texture alpha.
    for part in parts:
        if part['blend']=='shadow':
            part['shadow']=True
            part['blend']='alpha'
    # The lookup table is optional, not the material itself. Untextured FPS
    # meshes (e.g. an effect's darkening backdrop) carry the same authored
    # ALPHA/PRIM template inline at storage address7. Select from the actual
    # part bindings, including meshes with no lookup table, and preserve
    # changes between parts as native submesh state. This also avoids treating
    # unused lookup-table entries as material changes in the drawn geometry.
    if parts:blend=parts[0]['blend']
    mixed_blends=len({part['blend'] for part in parts})>1
    # The object flag only uploads the offset. Each part separately dispatches
    # its UV operation (lit VU 0x2840: table 0x49e + selector; selector 0x30
    # reaches 0x2670 -> 0x2460). Face skin has no such operation; eyes do.
    for part in parts:
        controls=part['controls'];part['uv_offset_enabled']=None
        if controls is not None:
            part['uv_offset_enabled']=False
            for pointer,selector in zip(controls[16:20],controls[20:24]):
                if selector!=0x30:continue
                parameters=[a for a in part['attributes'] if a['address']==pointer and a['command']==0x6c]
                require(len(parameters)==1 and u32(parameters[0]['data'],0) in (0,1),'Unsupported per-part UV constant bank')
                if u32(parameters[0]['data'],0):
                    part['uv_bank']=1
                part['uv_offset_enabled']=True
        # Omit redundant overrides, preserving older assets' compact format.
        if not unpack(data,base+0x64,'H')[0]&4 or part['uv_offset_enabled'] is True:
            part['uv_offset_enabled']=None
    mixed_sides=len({p['sides'] for p in parts})>1
    uses_groups=mixed_sides or mixed_blends or multiple_textures or any(p['palette_bank'] or p['uv_offset_enabled'] is not None or p.get('uv_bank') for p in parts)
    vertices, indices, submeshes, part_ranges = [], [], [], []
    for part_index,part in enumerate(parts):
        n = sum(part['strips'])
        attributes = part['attributes']
        first_attribute = 0x15 + len(part['strips'])
        by_address = {a['address']: a for a in attributes if a['count'] == n}
        require(all(a in by_address for a in (first_attribute,first_attribute+2,first_attribute+3)),
                'Missing or differently sized vertex attribute array')
        normal, position = by_address[first_attribute], by_address[first_attribute+3]
        influences=None
        if skin is not None and skin['source_mode']==0:
            require(position['command']==0x6c,'Unsupported externally weighted position storage')
            values=list(struct.iter_unpack('<fffI',position['data']))
            require(all(v[3]==0 for v in values),'Unexpected embedded external skin joint')
            positions=[v[:3] for v in values];influences=skin['part_influences'][part_index]
            require(len(influences)==n,'External skin/mesh vertex count mismatch')
        elif position['command']==0x6d:
            require(skin is not None,'Packed positions require a native skinning/quantization binding')
            require(not position['unsigned'],'Unsigned packed position')
            packed=list(struct.iter_unpack('<4h',position['data']))
            # Original lit/unlit conversion: ITOF4.xyz position and ITOF12.xyz
            # normal (VU source 0x3543c0:3f38/3f40, 0x36cc50:3e88/3e90).
            positions=[tuple(v/16 for v in row[:3]) for row in packed]
            weights=by_address.get(first_attribute+3+4*n)
            if skin['source_mode']==2:
                require(weights and weights['command']==0x6c and all(v[3]==0 for v in packed),
                        'Unsupported two-influence storage')
                influences=list(struct.iter_unpack('<IfIf',weights['data']))
            else:
                require(weights is None,'Unexpected rigid skin weights')
                influences=[(v[3],1.,0,0.) for v in packed]
        elif position['command']==0x69:
            require(skin is None and not position['unsigned'],'Invalid rigid-free packed positions')
            # These rigid assets retain sixteenth-unit authoring coordinates.
            # The drawing program's ITOF12 is paired with a scaled matrix; it
            # is not the physical unit of the offline model (FPS bounds).
            positions=[tuple(v/16 for v in row) for row in struct.iter_unpack('<3h',position['data'])]
            bounds=unpack(data,base+44,'6f')
            require(all(bounds[k]-1/16<=v[k]<=bounds[k+3]+1/16 for v in positions for k in range(3)),
                    'Rigid packed positions disagree with authored bounds')
        elif skin:
            # The unquantized rigid stream stores FLOAT xyz plus the same
            # integer palette address in w. It is not a float4 position or a
            # weight. In particular, converting w to float loses the binding.
            require(position['command']==0x6c,'Unsupported unquantized skeletal storage')
            values=list(struct.iter_unpack('<fffI',position['data']))
            positions=[v[:3] for v in values];weights=by_address.get(first_attribute+3+4*n)
            if skin['source_mode']==2:
                require(weights and weights['command']==0x6c and all(v[3]==0 for v in values),'Unsupported unquantized two-influence storage')
                influences=list(struct.iter_unpack('<IfIf',weights['data']))
            else:
                require(weights is None,'Unexpected rigid skin weights')
                influences=[(v[3],1.,0,0.) for v in values]
        else:
            require(position['command'] in (0x68,0x6c),f'Unsupported packed position layout {position["command"]:#x}')
            positions = float_vectors(position)
        if influences is not None:
            for row in influences:
                weights=list(row[1::2])
                require(1<=len(weights)<=4 and all(math.isfinite(w) and 0<=w<=1 for w in weights)
                        and abs(sum(weights)-1)<1e-5, 'Invalid skeletal weights')
                joints=[]
                for address,weight in zip(row[::2],weights):
                    require(not weight or (address>=0x290 and (address-0x290)%4==0 and
                                           (address-0x290)//4<len(skin['bones'])), 'Skin palette address outside binding')
                    joints.append((address-0x290)//4 if weight else 0)
                pad=4-len(weights)
                skin['influences'].append(dict(joints=joints+[0]*pad,weights=weights+[0.]*pad))
        if normal['command'] in (0x68,0x6c):
            normals = float_vectors(normal)
        elif normal['command']==0x69:
            require(not normal['unsigned'],'Unsigned skeletal normal')
            normals=[tuple(v/4096 for v in row) for row in struct.iter_unpack('<3h',normal['data'])]
        else:
            require(normal['command'] == 0x72 and normal['mask'] == 0x55555555, 'Unsupported normal storage')
            normals = [struct.unpack('<3f', struct.pack('<3I', *normal['row'][:3]))] * n
        uv = [a for a in attributes if a['command'] == 0x75 and a['count'] == n]
        require(len(uv) <= 1, 'Ambiguous UV array')
        # Source mesh UVs are normalized 12-bit fixed point, not GS texel UV.
        # This distinction matters for the 512x512 caption atlas: /16 crops it
        # to its top-left quarter, although that error is invisible on 256 maps.
        coords = [(x / 4096, y / 4096) for x, y in struct.iter_unpack('<hh', uv[0]['data'])] if uv else [(0, 0)] * n
        c = by_address[first_attribute+2]
        require(c['bits'] == 8, 'Unsupported color storage')
        if c['components'] == 4:
            colors = list(struct.iter_unpack('<4B', c['data']))
        else:
            colors = scalar_colors(c)
        first = len(vertices)
        part_ranges.append(dict(first_vertex=first,vertex_count=n))
        for pos, normal, tex, rgba in zip(positions, normals, coords, colors):
            require(all(map(math.isfinite,(*pos, *normal, *tex))), 'Nonfinite mesh attribute')
            if part.get('shadow'):rgba=(0,0,0,rgba[3])
            vertices.append([*pos, *normal, *tex, *[x / 128 for x in rgba]])
        cursor = first
        first_index=len(indices)
        for length in part['strips']:
            require(length >= 3, 'Invalid triangle strip')
            for i in range(2, length):
                indices.extend((cursor+i-2, cursor+i-1, cursor+i) if i % 2 == 0
                               else (cursor+i-1, cursor+i-2, cursor+i))
            cursor += length
        if uses_groups:
            texture_name=f'{asset_id}/embedded-fis-{texture_slots[part["texture_slot"]]:08x}' if texture_slots else ''
            if part['palette_bank']:texture_name+=f'/palette-{part["palette_bank"]:04d}'
            count=len(indices)-first_index
            extra=dict(blend=part['blend']) if mixed_blends else {}
            if mixed_sides:extra['authored_sides']=part['sides']
            if part['uv_offset_enabled'] is not None:extra['uv_offset_enabled']=part['uv_offset_enabled']
            if 'uv_bank' in part:extra['uv_bank']=part['uv_bank']
            if (submeshes and submeshes[-1]['texture']==texture_name and
                    all(submeshes[-1].get(key)==extra.get(key) for key in ('blend','uv_offset_enabled','uv_bank','authored_sides'))):
                submeshes[-1]['index_count']+=count
            else:submeshes.append(dict(first_index=first_index,index_count=count,texture=texture_name,**extra))
    texture = None
    if material:
        m = base + material
        relative = unpack(data, m + 0x38, 'i')[0]
        texture = m + relative if relative else m + 0x40
        require(data[texture:texture+4] == b'FIS\0', f'Invalid texture reference {texture:#x}')
    render_family, render_option, lighting, lighting_option = unpack(data, base+0x4c, '4B')
    render_flags = unpack(data, base+0x64, 'H')[0]
    require(lighting in (0,1), 'Unsupported source lighting selector')
    # FPS +0x64 bit 2 selects normalized UV translation. 0x20e7e0 copies
    # object +0x7d0/+0x7d4 to the material constants. The original VU program
    # converts stored UVs with ITOF12, adds those two floats, then FTOI12.
    # This is a native material property, not a runtime packet/microcode path.
    result=dict(id=f'mesh-{base:08x}', source_offset=base, vertices=vertices, indices=indices,
                texture=f'{asset_id}/embedded-fis-{texture:08x}' if texture is not None else '',
                material=dict(uv_offset_enabled=bool(render_flags & 4), uv_offset=[0, 0],
                              uv_fraction_bits=12 if render_flags & 4 else 0,
                              lighting='ambient' if lighting else 'unlit',blend=blend),
                source_render_controls=dict(family=render_family, option=render_option,
                                            lighting=lighting, lighting_option=lighting_option,
                                            flags=render_flags),
                material_source_words=list(unpack(data, base + material, '16I')) if material else [],
                source_material_templates=templates,
                source_inline_material_templates=inline_templates,
                material_semantics='normalized UV, unlit/ambient selection and authored opaque/alpha/add/subtract blending decoded; untextured default, directional lighting, sampler and ordering fidelity remain incomplete')
    if skin:result['skin']=skin
    if field_sides and parts and not mixed_sides:result['authored_sides']=parts[0]['sides']
    result['source_parts']=part_ranges
    if len(submeshes)==1:result['texture']=submeshes[0]['texture']
    if submeshes and any('uv_offset_enabled' in g or 'uv_bank' in g for g in submeshes):result['submeshes']=submeshes
    elif len(submeshes)>1:result['submeshes']=submeshes
    return result


PROPERTIES = {0: 'position', 2: 'position', 9: 'scale', 0x0d: 'rotation', 0x0c: 'rotation',
              0x16: 'visibility', 0x17: 'visibility', 0x18: 'visibility', 0x25: 'color', 0x27: 'color', 0x2a: 'opacity', 0x2c: 'opacity', 0x4f: 'ambient',
              0x5c: 'emission_rate', 0x9a: 'particle_color',
              0xf9: 'uv_offset', 0xfb: 'uv_offset', 0xfc: 'uv_offset', 0xfe: 'uv_offset',
              0x1c: 'control', 0x1d: 'control', 0x3e: 'morph_weight'}
VECTOR_TYPES = {0, 2, 9, 0x27, 0x4f, 0x9a}
STATIC_VECTOR_TYPES = {0x25} # 221360: constant RGB, preserving the separate alpha.
STATIC_SCALAR_TYPES = {0x2a} # 221730: constant alpha, preserving the separate RGB.
STEP_TYPES = {0x17, 0x1c, 0x0c, 0xf9, 0xfc, 0x3e}
SCALAR_TYPES = {0x0d, 0x16, 0x18, 0x2c, 0xfb, 0xfe, 0x5c, 0x1d}
QUATERNION_TYPES = {3, 5, 0x135}
NATIVE_PROPERTIES = frozenset(PROPERTIES.values())
CURVE_TYPES = VECTOR_TYPES | STATIC_VECTOR_TYPES | STATIC_SCALAR_TYPES | STEP_TYPES | SCALAR_TYPES | QUATERNION_TYPES
TIME_AT_12 = VECTOR_TYPES | STATIC_VECTOR_TYPES
SHORT_SCALARS = STEP_TYPES | STATIC_SCALAR_TYPES


def repeated_quaternion_period(payload,times):
    """Type 05 clamp: 21d038 reads left.out and right.in, never the
    first incoming or final outgoing. Do not collapse any other differences.
    """
    period=next((i for i in range(1,len(times)) if times[i]<=times[i-1]),0)
    if period<2 or len(times)%period or len(payload)!=len(times)*32:
        return 0
    def used(i):
        key=payload[i*32:(i+1)*32]
        return key[:4]+(key[4:8] if i%period else b'')+(key[8:12] if (i+1)%period else b'')+key[12:]
    if not all(used(i)==used(i%period) for i in range(period,len(times))):
        return 0
    return period


class _RotationSamples:
    """Immutable validated RNMOTN keys for direct export only.

    A binding conflict can still inspect keys before serialization. Ordinary
    scene editing and diagnostics continue to receive mutable dictionaries.
    """
    __slots__ = ('payload',)
    def __init__(self, payload):
        self.payload = bytes(payload)

    def __len__(self):
        return len(self.payload)//28

    def __getitem__(self, i):
        if not 0<=i<len(self):
            raise IndexError(i)
        t,x,y,z,w,a,b = struct.unpack_from('<7f', self.payload, 28*i)
        return dict(time=t,value=[x,y,z,w],incoming=a,outgoing=b)


def _motion_rotations(data, start, count, packed):
    """Fuse quaternion validation, unpack and write. Fall back for tangents
    needing the generic endpoint repair/diagnostic policies."""
    out = bytearray()
    put = struct.Struct('<7f').pack
    if packed is not None:
        # Time ordering and identical repeated periods were checked by the
        # source parser. The signed inputs and their unit norm are bounded.
        for i in range(count):
            x,y,z,t=packed[i]
            x,y,z=x/32768,y/32768,z/32768
            norm=x*x+y*y+z*z
            require(norm<=1.001,'Invalid compressed quaternion magnitude')
            out.extend(put(t,x,y,z,math.sqrt(abs(1-norm)),1.,1.))
    else:
        # The generic path also handles segmented / nonfinite values.
        for i in range(count):
            fields=struct.unpack_from('<8f',data,start+32*i)
            t,a,b,pad,x,y,z,w=fields
            if not all(map(math.isfinite,fields)):
                return None
            require(pad==0 and x*x+y*y+z*z+w*w>1e-10,'Invalid quaternion key')
            out.extend(put(t,x,y,z,w,a,b))
    return _RotationSamples(out)


def has_root_motion(data):
    """Use the same transform policies as clip export, decoding only the exact root."""
    return any(c['property'] in ('position','rotation','quaternion')
               for t in animation(data,retain_unsupported=True,only_node='MoveBox')
               for c in t['channels'])


def animation(data, *, retain_unsupported=False, secondary_uv=False, stepped_emission=False, linear_emission=False,
              repeated_rotations=False, only_node=None, _pack_rotations=False):
    require(not (stepped_emission and linear_emission), 'Conflicting emission policies')
    recs = list(records(data))
    require([r[1] for r in recs] == [b'FAS\0', b'HFAS'], 'Expected FAS/HFAS records')
    end, p, tracks = recs[0][2], 16, []
    while p < end:
        name = data[p:p+16].split(b'\0')[0].decode('shift_jis')
        flags, count, options, name_hash, extra = unpack(data, p+16, 'IHHII')
        p += 32
        channels = []
        if only_node is not None and name != only_node:
            # The catalog only needs one binding. Walk every record boundary
            # but leave the other channel payloads to the motion converter.
            for _ in range(count):
                require(p+16<=end,'Truncated curve header')
                size=struct.unpack_from('<I',data,p+8)[0]
                require(size>=16 and not size%16 and p+size<=end,'Invalid curve bounds')
                p+=size
            tracks.append(dict(node=name,channels=[]))
            continue
        for _ in range(count):
            channel_flags, kind, keys, size, reserved = unpack(data, p, 'IHHII')
            # Factory 370c70 slots 5b/5c select the same controller (48)
            # and scalar store (223524/22357c -> node+3ec). The 5b form
            # carries 8-byte samples instead of 16-byte Hermite samples.
            emission=(stepped_emission or linear_emission) and kind==0x5b
            if emission:
                require(channel_flags==0x1d000000 and not reserved,'Unknown emission binding')
            if secondary_uv and kind in (0x101,0x104):
                # The second UV layer has the same scalar representation
                # as the first, at the next pair of binding slots (70,71).
                require(channel_flags>>24==(0x70 if kind==0x101 else 0x71), 'Unexpected secondary UV slot')
                kind-=6
            if size<16 or size%16 or p+size>end or not keys:
                raise FormatError(f'Invalid curve bounds/header at {p:#x}: type={kind:#x} keys={keys} size={size} reserved={reserved}')
            if not emission and kind not in CURVE_TYPES:
                require(retain_unsupported, f'Unknown curve type {kind:#x}')
                channels.append(dict(property=f'unresolved-{kind:02x}',source_type=kind,source_flags=channel_flags,source_binding_flags=reserved,
                                     source_key_count=keys,source_payload=data[p+16:p+size].hex()))
                p+=size
                continue
            # +0x0c is a one-shot/static binding flag, not unused padding
            # (original 0x22b148). A single constant key has the same pose
            # throughout this native clip. Other binding modes stay rejected.
            morph=kind==0x3e
            extra_bytes=16 if morph else 0
            if morph:
                require(reserved in (0x200,0x201) and (reserved!=0x201 or keys==1),'Unsupported morph curve binding')
                require(size>=32 and unpack(data,p+20,'3I')==(0,0,0),'Invalid morph selector')
                selector=u32(data,p+16)
            else:require(reserved==0 or (reserved==1 and keys==1),'Unsupported curve binding flags')
            if kind in STATIC_VECTOR_TYPES:
                require(keys==1 and reserved==1,'Constant vector requires one static binding')
            if kind in STATIC_SCALAR_TYPES:
                # Factory3717b8 ->22b038/22c2e0 gives the8-byte scalar owner.
                # Loader1d5720 stores(time,value); one-key getter1d67cc reads+4.
                require(keys==1 and reserved==1,'Constant scalar requires one static binding')
                require(unpack(data,p+16,'f')[0]==0 and data[p+24:p+32]==bytes(8),
                        'Constant scalar has unexpected time/padding')
            stride = 8 if kind==0x135 or emission else 48 if kind in VECTOR_TYPES else 32 if kind in QUATERNION_TYPES else (8 if kind in SHORT_SCALARS else 16)
            require(size == (16 + extra_bytes + keys * stride + 15) & ~15, 'Curve byte count mismatch')
            require(p + size <= end and keys > 0, 'Invalid curve bounds/header')
            # Some retail map channels contain several time-reset segments in
            # one declared array. Never sort/drop them or pretend they are a
            # monotonic curve. Partial offline audits retain the whole payload;
            # strict extraction continues to reject until a segment owner is
            # characterized. Other valid channels remain independently usable.
            decode_keys=keys;identical_copies=1
            if kind!=0x135 and keys>1:
                time_offset=12 if kind in TIME_AT_12 else 0
                times=[struct.unpack_from('<f',data,p+16+extra_bytes+i*stride+time_offset)[0] for i in range(keys)]
                period=(repeated_quaternion_period(data[p+16:p+16+keys*stride],times)
                        if repeated_rotations and kind==5 and not reserved and channel_flags==0x1000000 else 0)
                if period:
                    decode_keys=period;identical_copies=keys//period
                elif any(a>=b for a,b in zip(times,times[1:])):
                    require(retain_unsupported,f'Non-increasing key times: {name} type={kind:#x}')
                    channels.append(dict(property=f'unresolved-segmented-{kind:02x}',source_type=kind,source_flags=channel_flags,
                        source_binding_flags=reserved,source_key_count=keys,source_payload=data[p+16:p+size].hex()))
                    p+=size;continue
            # Some map controllers contain a single undefined translation
            # (all components NaN). Keep the finite FSS bind transform;
            # never install a nonfinite value into the hierarchy.
            if (retain_unsupported and kind==0 and keys==1 and reserved==1 and
                    not channel_flags and stride==48 and all(math.isnan(x) for x in unpack(data,p+16,'3f'))):
                channels.append(dict(property='unresolved-empty-position',source_type=kind,
                    source_flags=channel_flags,source_binding_flags=reserved,source_key_count=keys,
                    source_payload=data[p+16:p+size].hex()))
                p+=size
                continue
            if kind==0x135:
                # The declared payload bounds were checked above. Read each
                # 8-byte key exactly once, including its signed time field.
                packed=list(struct.iter_unpack('<4h',memoryview(data)[p+16:p+16+keys*stride]))
                period=next((i for i in range(1,keys) if packed[i][3]<=packed[i-1][3]),0)
                if period:
                    # Retail data can concatenate byte-identical quaternion
                    # arrays. Source21e020 uses cached linear bracketing, not
                    # binary search: every copy yields the same surrounding
                    # samples; clamp endpoints are also identical. Canonicalize
                    # only this proven redundant representation, never sort,
                    # average or discard distinct time-reset segments.
                    payload=data[p+16:p+16+keys*stride]
                    require(channel_flags==0x01000000 and reserved==0 and period>=2 and
                            keys%period==0 and payload==payload[:period*stride]*(keys//period),
                            f'Non-increasing key times: {name} type={kind:#x}')
                    decode_keys=period;identical_copies=keys//period
            if kind in QUATERNION_TYPES and not ((kind==5 and channel_flags==0x01000202) or
                    (channel_flags&255 in (0,1,5) and (channel_flags>>8)&255 in (0,1,5))):
                raise FormatError(f'Unsupported quaternion outside-curve policy: {name} type={kind:#x} flags={channel_flags:#x}')
            samples = None
            if _pack_rotations and kind in QUATERNION_TYPES:
                samples=_motion_rotations(data,p+16,decode_keys,packed if kind==0x135 else None)
            if samples is None:
                samples=[]
            sample_layout=f'<{stride//4}f'
            for i in range(0 if samples else decode_keys):
                if kind==0x135:
                    # 0x21c200: signed XYZ / 32768 (ITOF15), positive W
                    # reconstructed by sqrt(abs(1-dot(XYZ,XYZ))), signed
                    # integer time at +6; 0x21c6e8 uses unwarped slerp.
                    x,y,z,time=packed[i]
                    x,y,z=x/32768,y/32768,z/32768
                    norm=x*x+y*y+z*z
                    require(norm<=1.001,'Invalid compressed quaternion magnitude')
                    sample=dict(time=float(time),value=[x,y,z,math.sqrt(abs(1-norm))],incoming=1.,outgoing=1.)
                    require(not samples or sample['time']>samples[-1]['time'],'Non-increasing key times')
                    samples.append(sample);continue
                raw = struct.unpack_from(sample_layout,data,p+16+extra_bytes+i*stride)
                if kind in STATIC_VECTOR_TYPES:
                    require(raw[3]==0,'Constant vector has unexpected padding')
                    sample=dict(time=0.,value=list(raw[:3]),incoming=[0.,0.,0.],outgoing=[0.,0.,0.])
                elif stride == 48:
                    sample = dict(time=raw[3], value=list(raw[:3]), incoming=list(raw[4:7]), outgoing=list(raw[8:11]))
                elif kind in QUATERNION_TYPES:
                    # 0x21d038..0x21d0b0: Hermite time easing, then shortest
                    # quaternion slerp (0x1e9ef0). This is not XYZ Euler data.
                    require(raw[3]==0 and sum(v*v for v in raw[4:])>1e-10,'Invalid quaternion key')
                    sample=dict(time=raw[0],value=list(raw[4:]),incoming=raw[1],outgoing=raw[2])
                else:
                    sample = dict(time=raw[0], value=[raw[1]], incoming=[raw[2] if stride == 16 else 0], outgoing=[raw[3] if stride == 16 else 0])
                if not math.isfinite(sample['time']) or not all(map(math.isfinite,sample['value'])):
                    raise FormatError(f'Nonfinite curve value: {name} type={kind:#x} key={i}')
                for field,unused in (('incoming',i==0),('outgoing',i==decode_keys-1)):
                    values=sample[field] if isinstance(sample[field],list) else [sample[field]]
                    if not all(map(math.isfinite,values)):
                        # Exporters leave NaNs in unused endpoint tangents.
                        # Clamp/repeat never evaluate them; interior tangents
                        # and all sampled values must still be finite.
                        require(unused and channel_flags&255 in (0,1,2,5) and (channel_flags>>8)&255 in (0,1,2,5),
                                f'Nonfinite active curve tangent: {name} type={kind:#x} key={i}')
                        sample[field]=[0.]*len(values) if isinstance(sample[field],list) else 0.
                        sample.setdefault('source_unused_nonfinite',[]).append(field)
                if samples and sample['time']<=samples[-1]['time']:
                    raise FormatError(f'Non-increasing key times: {name} type={kind:#x} key={i} at={p:#x} time={sample["time"]}')
                samples.append(sample)
            if emission and linear_emission:
                # 1d5720 -> 21f6f0, 21f73c..74c: mix two adjacent
                # scalar values. Equal normalized Hermite tangents give
                # this exact ramp without resampling the timeline.
                require(all(0<=k['value'][0]<=1000 for k in samples),'Invalid linear emission rate')
                for a,b in zip(samples,samples[1:]):
                    delta=b['value'][0]-a['value'][0]
                    a['outgoing']=[delta]
                    b['incoming']=[delta]
            elif emission:
                require(all(k['value']==samples[0]['value'] for k in samples),'Nonconstant 5b rate requires interpolation evidence')
            channels.append(dict(property='emission_rate' if emission else 'quaternion' if kind in QUATERNION_TYPES else PROPERTIES.get(kind, f'unresolved-{kind:02x}'),
                                 source_type=kind, source_flags=channel_flags,source_binding_flags=reserved,
                                 axis=(0 if kind in (0xf9, 0xfb) else 1) if kind in (0xf9, 0xfb, 0xfc, 0xfe) else (channel_flags >> 16) & 255,
                                 interpolation='slerp-hermite' if kind in QUATERNION_TYPES else 'step' if (emission and stepped_emission) or kind in STEP_TYPES else 'hermite',
                                 # Observed 0x0101 looping tracks; explicit editable native policy.
                                 before={1:'repeat',5:'relative-repeat'}.get(channel_flags&255,'clamp'),
                                 after={1:'repeat',5:'relative-repeat'}.get((channel_flags>>8)&255,'clamp'),keys=samples))
            if identical_copies>1:
                channels[-1].update(source_key_count=keys,source_identical_key_copies=identical_copies)
                if kind==5:channels[-1]['source_payload']=data[p+16:p+size].hex()
            if morph:channels[-1]['source_morph_id']=selector
            p += size
        tracks.append(dict(node=name, source_flags=flags, source_options=options, source_hash=name_hash,
                           source_extra=extra, channels=channels))
    require(p == end, 'FAS did not end at next record')
    require(len(tracks) == u32(data, recs[1][0] + 16), 'Track count mismatch')
    return tracks if only_node is None else [t for t in tracks if t['node']==only_node]


def particle(data, base, end, asset_id, shared_drawable=None):
    """LCTP -> named native parameters; original layouts never reach the player.

    Factory 0x234340, birth 0x1f9220, update 0x2639b0 and FISP binding
    0x2024a0 are the evidence. Other emitter modes stay explicitly unsupported.
    """
    p = base + 16
    require(p + 0x250 <= end and data[p+0x1ce] == 6, 'Unsupported LCTP version/bounds')
    def f(offset, count=1):
        v = list(unpack(data, p+offset, f'{count}f'))
        require(all(math.isfinite(x) for x in v), 'Nonfinite particle parameter')
        return v[0] if count == 1 else v
    def distribution(offset, spread, count, mode):
        return dict(mean=f(offset, count), spread=f(spread, count), mode=data[p+mode])
    if data[p+0x31]:
        require(shared_drawable is not None,'Shared particle drawable requires scene binding')
        drawable=shared_drawable
    else:drawable=particle_drawable(data,p,end,asset_id)
    modes = {name: data[p+offset] for name,offset in
             [('simulation',0x1e),('primitive',0x1d),('removal',0x68),('shape',0x75),
              ('sway_enabled',0x76),('world_velocity',0x78),('world_acceleration',0x79)]}
    result = dict(id=f'emitter-{base:08x}', source_offset=base, source_modes=modes,
                capacity=drawable.get('capacity',u32(data,p+0x18)), emission_rate=f(0xa4), emission_min_percent=f(0xa8),
                box_half_extents=f(0xac,3), velocity=distribution(0xec,0xf8,3,0xe9),
                acceleration=distribution(0x144,0x150,3,0x140),
                color=distribution(0x188,0x198,4,0x143), color_velocity=distribution(0x1d8,0x1e8,4,0x1cc),
                color_acceleration=f(0x1f8,4), cycle_limit=f(0x98),
                birth_offset_ticks=f(0x60) if data[p+0x1f] else 0,
                sway_phase=distribution(0xbc,0xc4,2,0x77), sway_amplitude=distribution(0xcc,0xd8,3,0xe8),
                sway_frequency=distribution(0x110,0x118,2,0xea), sway_growth=distribution(0x120,0x12c,3,0xeb),
                angle=distribution(0x1ac,0x1b0,1,0x1a8), spin=distribution(0x1b4,0x1b8,1,0x1a9),
                scale=distribution(0x1bc,0x1c0,1,0x1aa), scale_velocity=distribution(0x1c4,0x1c8,1,0x1ab),
                sprite_start=data[p+0x248], sprite_random_count=data[p+0x249]+1,
                sprite_stride=data[p+0x24a], sprite_loop=drawable['sprite_loop'], sprites=drawable['sprites'],
                texture=drawable['texture'],
                source_alpha=drawable.get('source_alpha',0x44),
                source_features=dict(trail_count=data[p+0x1c],birth_offset_mode=data[p+0x1f],
                    shape_bias=f(0xb8),extra_flags=[data[p+o] for o in (0x1cf,0x1d0,0x1d1,0x1d2,0x1d3)]),
                source_parameters_hex=data[p:p+0x250].hex())
    # LCTP uses different parameter unions for radial modes. The factory
    # 234eb0 / 234f20 -> 1fea90 / 1fea30 takes speed/spread/radius from
    # 104/108/10c, not the Cartesian ec/f8 fields shown by older audits.
    if result['velocity']['mode'] in (4,7):
        vertical=result['velocity']['mode']==7
        result['velocity']['mean']=[f(0x104),f(0xf0) if vertical else 0,f(0x10c)]
        result['velocity']['spread']=[f(0x108),f(0xfc) if vertical else 0,0]
    # Factory 234fe0 broadcasts the coefficient at15c; 144 is dormant
    # Cartesian authoring data when acceleration mode2 is selected.
    if result['acceleration']['mode']==2:
        result['acceleration']['mean']=[f(0x15c)]*3
        result['acceleration']['spread']=[0,0,0]
    if modes['primitive']==4:
        # Factory235458..23561c initializes each tail's color between these
        # endpoints. Mode3 replaces alpha with pre-update head alpha minus
        # per-segment loss (256310..256338); mode2 also copies the pre-update
        # head RGB (2561cc -> 256538 -> 2564cc..2564f8). Primitive4
        # uses width+20, not the dormant billboard angle/scale fields:
        # 234494 ->242300; history256348/364; VU program7 0xa38..0xaa8.
        count=data[p+0x1c]
        first,last=f(0x38,4),f(0x48,4)
        result['trail']=dict(points=count,color_mode=data[p+0x2d],history_mode=data[p+0x1d5],
            half_width=f(0x20),stretch=f(0x24),alpha_loss=f(0x34),
            sprite_colors=drawable['sprite_colors'],
            color=[a+(b-a)/count for a,b in zip(first,last)] if count else [0]*4)
    result['unsupported_features'] = particle_gaps(result)
    result['native_supported'] = not result['unsupported_features']
    return result


def particle_drawable(data,p,end,asset_id):
    """Standalone sprite material, also reused by linked emitters (23ec48)."""
    m = p + u32(data, p+0x14)
    require(p+0x250 <= m <= end-0x30, 'Invalid particle material')
    material_kind = unpack(data, m+4, 'h')[0]
    require(material_kind in (0, 4), 'External particle material is unsupported')
    texture = m + unpack(data, m+0x28, 'i')[0] - 16 if material_kind == 4 else m+0x30
    require(0 <= texture < len(data)-16 and data[texture:texture+4] == b'FIS\0', 'Invalid particle texture')
    # FIS and FISP are a nested linked chain (not top-level RMAC records).
    q = texture
    for _ in range(64):
        if data[q:q+4] == b'FISP': break
        following = u32(data, q+12)
        require(following >= 16 and q+following <= len(data)-16, 'Missing particle sprite metadata')
        q += following
    require(data[q:q+4] == b'FISP', 'Particle sprite chain too long')
    sprite_end = q + 16 + u32(data, q+4)
    group = unpack(data, p+0x32, 'h')[0]
    require(sprite_end <= len(data) and 0 <= group < u32(data, q+16)
            and q+24+4*group <= sprite_end, 'Invalid sprite group')
    header = q+16+u32(data, q+20+4*group)
    require(q+20 <= header <= sprite_end-0xc0, 'Invalid sprite group offset')
    count = data[header]
    require(count and header+0xc0+count*0x50 <= sprite_end, 'Truncated particle sprites')
    sprites = [];sprite_colors=[]
    for i in range(count):
        v = unpack(data, header+0xc0+i*0x50, '20f')
        require(all(math.isfinite(x) for x in v) and v[3] > 0, 'Invalid sprite values')
        sprites.append(dict(bounds=[v[0],v[1],v[4],v[5]], uv=[v[8],v[9],v[12],v[13]], duration_ticks=v[3]))
        sprite_colors.append(list(v[16:20]))
    # Loader202524..2025f4 copies THIS selected group's draw header. Group0
    # can have a different blend from the actual LCTP+32 selection.
    require(unpack(data,header+0x78,'Q')[0]==0x42,'Unexpected particle blend template')
    return dict(texture=f'{asset_id}/embedded-fis-{texture:08x}',sprites=sprites,sprite_loop=data[header+3],
                source_alpha=unpack(data,header+0x70,'Q')[0],sprite_colors=sprite_colors)


def bind_particle_space(emitter):
    """Opt in to the factory's independent launch and acceleration spaces.

    LCTP+78/+79 select a linked emitter and its multiplicity (234988..234aa4).
    235000..235048 instead sets emitter+49b bits 1/2 from +13c/+13f.
    Birth skips the emitter transform on set bits (1fc0b8 and 1fc460).
    Keep legacy imports byte-stable until their links are audited.
    """
    source = bytes.fromhex(emitter['source_parameters_hex'])
    require(len(source) == 0x250 and source[0x1ce] == 6, 'Unsupported LCTP space controls')
    require(not source[0x78] or emitter.get('birth_child_node'), 'Particle external force binding required')
    emitter['source_modes'].update(world_velocity=int(bool(source[0x13c])),
                                   world_acceleration=int(bool(source[0x13f])))


def particle_gaps(e):
    """Capabilities, not a whitelist of effect names or resource addresses."""
    m=e['source_modes']; gaps=[]
    trail=(m['simulation'],m['primitive'],m['sway_enabled'])==(2,4,0)
    radial=(e.get('allow_radial_sprites') and (m['simulation'],m['primitive'],m['sway_enabled'])==(3,3,0)
            and m['shape']==8 and e['velocity']['mode']==7)
    combat=e.get('combat_particles',False)
    star=combat and (m['simulation'],m['primitive'],m['sway_enabled'])==(2,3,1) and m['shape']==3 and e['velocity']['mode']==7
    # Order effects also use the ring sampler with angular sway. Both
    # samplers preserve the independent vertical-speed distribution.
    star=star or (combat and e.get('cast_points') and m['shape']==8 and m['removal']==2
                  and (m['simulation'],m['primitive'],m['sway_enabled'])==(2,3,1)
                  and e['velocity']['mode']==7 and not e.get('birth_offset_ticks'))
    actor_sprite=(e.get('actor_sprites') and (m['simulation'],m['primitive'],m['sway_enabled'])==(2,3,1)
                  and m['removal']==2 and not e.get('source_features',{}).get('birth_offset_mode',0))
    offset_shell=(e.get('offset_shell') and e.get('source_features',{}).get('birth_offset_mode')==1
                  and 0<e.get('birth_offset_ticks',0)<=600)
    shell_sprite=(e.get('shell_sprite') and (m['simulation'],m['primitive'],m['sway_enabled'])==(2,3,0)
                  and m['shape']==3 and m['removal']==2 and (offset_shell or
                  not e.get('birth_offset_ticks',0) and not e.get('source_features',{}).get('birth_offset_mode',0)))
    spherical=((actor_sprite and m['shape']==2) or shell_sprite) and e['velocity']['mode']==3
    multipart=actor_sprite and m['shape']==11 and e['velocity']['mode']==7 and bool(e.get('birth_parts'))
    volume=(e.get('volume_radial') and (m['simulation'],m['primitive'],m['sway_enabled'],m['removal'])==(2,3,0,2)
            and (m['shape'],e['velocity']['mode']) in ((7,1),(7,7),(2,4),(2,7))
            and min(e['box_half_extents'])>0 and not e.get('source_features',{}).get('birth_offset_mode',0))
    if e.get('volume_radial') and not volume:gaps.append('unsupported radial volume')
    point_sway=(e.get('allow_point_sway') and
                (m['simulation'],m['primitive'],m['sway_enabled'],m['shape']) == (3,3,1,0)
                and e['velocity']['mode'] == 2)
    point_sway = point_sway or (combat and e.get('cast_points',False) and m['shape']==0 and m['removal']==2
                   and (m['simulation'],m['primitive'],m['sway_enabled']) in ((2,3,1),(4,3,0))
                   and e['velocity']['mode']==2 and not e.get('birth_offset_ticks'))
    if not (radial or star or point_sway or spherical or multipart) and (m['simulation'],m['primitive'],m['sway_enabled']) not in ((3,6,1),(2,3,0),(2,4,0)):
        gaps.append('motion/primitive family')
    if e.get('birth_parts') and not multipart:gaps.append('multipart emitter binding')
    mesh_birth=multipart or (m['shape']==11 and e.get('mesh_birth')=='rigid_parent')
    spray=(combat and e.get('cast_birth') and (m['simulation'],m['primitive'],m['sway_enabled'])==(2,3,0))
    fragment=spray and (m['shape'],m['removal'],e['velocity']['mode'])==(1,2,4) and min(e['box_half_extents'])>0
    cone=(spray and (m['shape'],m['removal'],e['velocity']['mode'])==(5,2,4) and
          0<e['box_half_extents'][0]<math.pi and e['box_half_extents'][1]==0 and e['box_half_extents'][2]>0 and
          not e['birth_offset_ticks'] and not e['source_features']['birth_offset_mode'])
    timed=(spray and (m['shape'],m['removal'],e['velocity']['mode'])==(2,0,1) and e['cycle_limit']>0)
    if m['shape'] not in (0,1,2,3,8) and not (mesh_birth or volume or cone): gaps.append('emitter shape')
    if m['removal'] not in (2,3) and not timed: gaps.append('removal rule')
    if m['world_velocity'] not in (0,1) or m['world_acceleration'] not in (0,1): gaps.append('coordinate space')
    features=e.get('source_features',{})
    if features.get('trail_count',1)!=(2 if trail else 1): gaps.append('particle trails')
    moving=trail and combat and features.get('birth_offset_mode')==0 and e['trail']['history_mode']==2 and (
        e['trail']['color_mode']==3 or e.get('moving_rgba') and e['trail']['color_mode']==2 and
        not e.get('birth_offset_ticks') and m['shape']==8 and e['velocity']['mode']==4)
    spherical_trail=(trail and combat and e.get('cast_birth') and (m['shape'],m['removal'],e['velocity']['mode'])==(2,2,3)
        and features.get('birth_offset_mode')==1 and 0<e['birth_offset_ticks']<=600 and min(e['box_half_extents'])>0
        and (e['trail']['history_mode'],e['trail']['color_mode']) in ((0,2),(2,1)))
    if not (moving or spherical_trail) and features.get('birth_offset_mode',0) not in ((2,) if trail else (0,1)): gaps.append('birth offset mode')
    if trail:
        t=e.get('trail',{})
        # The drawer is separately allocated. LCTP+6b sets emitter499.bit1
        # (235c68), which copies local TRS (1fee88..1feedc) AND the authored
        # parent (23c318..23c350) into that drawer. Only this proved shared
        # birth/render basis is admitted; nonfollowing drawers need their own
        # native transform owner, not an assumed emitter-world translation.
        if e.get('source_parameters_hex','')[0x6b*2:0x6c*2]!='01':gaps.append('trail drawable transform ownership')
        if t.get('points')!=2 or not spherical_trail and (t.get('color_mode') not in (2,3) or not moving and t.get('history_mode')!=1):gaps.append('trail history/color policy')
        if t.get('sprite_colors')!=[[1,1,1,1] for _ in e['sprites']]:gaps.append('trail sprite color multiplier')
        if not spherical_trail and (m['shape'] not in (3,8) or min(e['box_half_extents'][0],e['box_half_extents'][2])<=0):gaps.append('trail birth shape')
        values=[t.get('stretch',float('nan')),t.get('half_width',float('nan')),t.get('alpha_loss',float('nan')),*t.get('color',[])]
        if len(values)!=7 or not all(math.isfinite(v) for v in values) or not 0<=values[0]<=100 or not 0<values[1]<=10000 or not all(0<=v<=255 for v in values[2:]):gaps.append('trail controls')
    if m['sway_enabled'] and e.get('birth_offset_ticks',0): gaps.append('sway birth offset')
    bias=features.get('shape_bias',0)
    if not math.isfinite(bias) or abs(bias)>=2 or bias!=0 and m['shape'] not in (3,8) and not (fragment and bias>0): gaps.append('emitter shape bias')
    if any(features.get('extra_flags',[])): gaps.append('extra source controls')
    for key in ('velocity','acceleration','color','color_velocity','sway_phase','sway_amplitude','sway_frequency','sway_growth','angle','spin','scale','scale_velocity'):
        modes=(0,1,2,4,7) if key=='velocity' else (0,1,2) if key in ('acceleration','color','color_velocity','scale','scale_velocity') else (0,1)
        if e[key]['mode'] not in modes and not (key=='velocity' and (spherical or spherical_trail)):
            gaps.append(key+' distribution')
    if not (mesh_birth or volume or cone or fragment) and e['velocity']['mode'] in (4,7) and (m['shape'] not in (3,8) or min(e['box_half_extents'][0],e['box_half_extents'][2])<=0):
        gaps.append('unbounded zero-radius radial velocity')
    # Mode1 is independent X/Y scale; the native birth buffer preserves both.
    if e['sprite_loop'] not in (0,1,2): gaps.append('sprite loop policy')
    return gaps


def bind_mesh_birth(effect,owner,source_nodes,scene):
    # 234d78..234dac -> 1feb50. The shape selects a source *vertex*, not
    # a random point on a triangle (1fa798..1fa818). Only admit a single
    # rigid part, unfiltered, with zero normal offset, and a parent binding.
    raw=bytes.fromhex(effect['source_parameters_hex'])
    base=u32(raw,16)
    require(base<len(source_nodes) and source_nodes[base]['kind']=='mesh' and owner['parent']>=0 and
            scene['nodes'][owner['parent']] is source_nodes[base],'Mesh birth requires direct parent')
    target=source_nodes[base]
    mesh=next((m for m in scene['meshes'] if m['id']==target['mesh']),None)
    require(mesh and not mesh.get('skin') and not mesh.get('morphs') and mesh['vertices'] and
            len(mesh.get('source_parts',[]))==1 and mesh['source_parts'][0]['vertex_count']==len(mesh['vertices']),
            'Unsupported mesh birth geometry')
    require(not raw[0x1d4] and unpack(raw,0xe4,'f')[0]==0 and not raw[0x78] and
            effect['source_features']['shape_bias']==0 and effect['source_modes']['primitive']==3,
            'Unsupported mesh birth filter, offset or bias')
    require(all(any(abs(v[i])>effect['box_half_extents'][i] for i in range(3)) for v in mesh['vertices']),
            'Unbounded mesh radial birth')
    bind_particle_space(effect)
    effect['mesh_birth']='rigid_parent'
    effect['unsupported_features']=particle_gaps(effect)
    effect['native_supported']=not effect['unsupported_features']


def bind_actor_sprite(data,effect,owner,source_nodes,scene):
    """Source billboards with angular sway: spherical launch or part/vertex birth."""
    m=effect['source_modes']
    if (m['simulation'],m['primitive'],m['sway_enabled'],m['removal'])!=(2,3,1,2):return
    if (m['shape'],effect['velocity']['mode']) not in ((2,3),(11,7)):return
    raw=bytes.fromhex(effect['source_parameters_hex'])
    bind_particle_space(effect)
    require(not raw[0x31] and effect['source_alpha']==0x44 and not raw[0x6b],
            'Unsupported sway sprite material or drawer space')
    if m['shape']==2:
        # 234e98 -> 1feab0 loads speed/spread, not the dormant Cartesian
        # values. 1fb838..1fba2c draws its own angles, not a radial launch.
        speed,spread=unpack(raw,0x104,'2f')
        require(math.isfinite(speed) and math.isfinite(spread),'Invalid spherical birth speed')
        effect['velocity'].update(mean=[speed,0,0],spread=[spread,0,0])
    else:
        # 1fa798..1fa818 selects an FPS part before choosing a vertex.
        # Preserve the original boundaries, not the renderer's merged draw
        # groups. Validate that no quantization, reordering or skin binding
        # changed the source positions used by this unfiltered sampler.
        index=u32(raw,0x10)
        require(index<len(source_nodes) and owner['parent']>=0 and
                scene['nodes'][owner['parent']] is source_nodes[index] and source_nodes[index]['kind']=='mesh',
                'Part birth requires direct mesh parent')
        require(not raw[0x1d4] and unpack(raw,0xe4,'f')[0]==0 and effect['source_features']['shape_bias']==0,
                'Unsupported part filter, offset or bias')
        parent=source_nodes[index]
        mesh=next((v for v in scene['meshes'] if v['id']==parent['mesh']),None)
        require(mesh and not mesh.get('skin') and mesh.get('vertices'),'Missing rigid birth source')
        base=parent['source_resource_offset']
        parts=mesh['source_parts']
        require(data[base:base+4]==b'FPS\0' and 1<len(parts)<=4096 and u32(data,base+0x44)==len(parts),
                'Invalid part sampler geometry')
        end=base+16+u32(data,base+4)
        p=base+0x70
        counts=[]
        cursor=0
        for part in parts:
            require(p+0x1c<=end,'Truncated birth part')
            step=unpack(data,p+4,'H')[0]
            count,offset=unpack(data,p+0x16,'2H')
            require(p+step<=end and 0<count<32768 and 0x1c<=offset and offset+16*count<=step
                    and part['first_vertex']==cursor and part['vertex_count']==count
                    and cursor+count<=len(mesh['vertices']),'Invalid birth part range')
            require(all(tuple(mesh['vertices'][cursor+i][:3])==unpack(data,p+offset+16*i,'3f')
                        for i in range(count)),'Birth part does not match native vertex order')
            counts.append(count)
            cursor+=count
            p+=step
        require(cursor==len(mesh['vertices']),'Incomplete birth parts')
        effect['birth_parts']=counts
    effect['actor_sprites']=True
    effect['unsupported_features']=particle_gaps(effect)
    effect['native_supported']=not effect['unsupported_features']


def bind_world_particles(data, scene, asset_id, *, mesh_births=False, allow_radial_sprites=False,
                         combat_particles=False, allow_point_sway=False, actor_sprites=False, volume_radial=False,
                         cast_points=False,utility_particles=False,cast_births=False):
    """Attach supported authored effects to a geometry import; report gaps."""
    emitters=[];gaps=[]
    recs=list(records(data));ends={at:end for at,kind,end in recs if kind==b'LCTP'}
    source_nodes=sorted((n for n in scene['nodes'] if 'source_node_offset' in n),key=lambda n:n['source_node_offset'])
    cache={};resolving=set()
    def resolve(at):
        if at in cache:return cache[at]
        require(at not in resolving,'Cyclic shared particle drawable');resolving.add(at)
        shared=None;owner=None
        if data and data[at+16+0x31]:
            index=u32(data,at+16+4)
            require(index<len(source_nodes),'Missing shared particle drawable node')
            owner=source_nodes[index]
            require(owner['kind']=='emitter' and owner['source_resource_offset'] in ends,'Shared drawable is not an emitter')
            shared=resolve(owner['source_resource_offset'])
        effect=particle(data,at,ends[at],asset_id,shared) if shared else particle(data,at,ends[at],asset_id)
        # A point emitter (shape 0) never samples the LCTP box. Some
        # authored points, e.g. brth_smoke, retain signed editor values
        # there. Canonicalize only this unused, otherwise invalid field;
        # keep signed values an error for actual volume samplers.
        if effect['source_modes']['shape']==0 and any(v<0 for v in effect['box_half_extents']):
            require(all(math.isfinite(v) for v in effect['box_half_extents']), 'Invalid point emitter box')
            effect['box_half_extents']=[0.,0.,0.]
        if owner:effect['pool_owner_node']=shared.get('pool_owner_node',owner['name'])
        resolving.remove(at);cache[at]=effect;return effect
    for at,kind,end in recs:
        if kind != b'LCTP':continue
        owners=[n['name'] for n in scene['nodes'] if n['kind']=='emitter' and n.get('source_resource_offset')==at]
        require(len(owners)==1,'World particle must have one scene owner')
        try:
            effect=resolve(at)
            if cast_births:
                raw=bytes.fromhex(effect['source_parameters_hex'])
                modes=effect['source_modes']
                if raw[0x78]:
                    # 23ebf4 resolves +8 against the original node order.
                    # 1fe140 calls the child's +90 birth method with the
                    # parent's spawn position, before velocity pre-offset.
                    index=u32(raw,8)
                    require(raw[0x78:0x81]==b'\x01\x01\x01'+bytes(6) and index<len(source_nodes)
                            and not effect['birth_offset_ticks'],'Unsupported linked particle request')
                    node=source_nodes[index]
                    require(node['kind']=='emitter' and node['source_resource_offset'] in ends
                            and node['source_resource_offset']!=at,'Missing/cyclic linked particle target')
                    child=resolve(node['source_resource_offset'])
                    require(child['source_modes']['shape']==0 and not child['emission_rate']
                            and not bytes.fromhex(child['source_parameters_hex'])[0x78],'Unsupported child emitter')
                    effect['birth_child_node']=node['name']
                    bind_particle_space(effect)
                    bind_particle_space(child)
                if (modes['shape'],modes['removal'],effect['velocity']['mode']) in ((1,2,4),(5,2,4),(2,0,1)):
                    bind_particle_space(effect)
                    effect['cast_birth']=True
                if effect['velocity']['mode']==3:
                    # Dispatch 371dc0[3] -> 234e98 -> 1feab0 stores the
                    # scalar pair at 230/240, not the Cartesian EC/F8 union.
                    speed,spread=unpack(raw,0x104,'2f')
                    require(math.isfinite(speed) and math.isfinite(spread),'Nonfinite spherical launch')
                    effect['velocity'].update(mean=[speed,0.,0.],spread=[spread,0.,0.])
                    if effect.get('trail'):
                        bind_particle_space(effect)
                        # 2553f0 -> 256e80 -> 25737c normalizes the local
                        # head and scales by +64. Only the zero-distance
                        # (drawer pivot) variant is admitted for this mode.
                        require(effect['trail']['history_mode']!=2 or unpack(raw,0x64,'f')[0]==0,
                                'Unresolved trail radial distance')
                        effect['cast_birth']=True
                        if effect['sprite_random_count']>len(effect['sprites']):
                            # 1fd470..1fd4cc draws 0..3 against a two-frame
                            # group. The next two durations fall in the next
                            # FISP header and are zero/subnormal; 2552d0 ->
                            # 255228 wraps either to frame 0 immediately.
                            # Preserve all four draws without indexing that
                            # adjacent header as sprite data at runtime.
                            require((len(effect['sprites']),effect['sprite_random_count'],effect['sprite_start'],
                                     effect['sprite_stride'],effect['sprite_loop'])==(2,4,0,1,0) and
                                    effect['trail']['color_mode']==1,'Unresolved trail sprite overflow')
                            effect['wrap_initial_sprite']=True
            if allow_point_sway and (effect['source_modes']['shape'],effect['source_modes']['sway_enabled'])==(0,1):
                # Point sprites can use the same angular sway trajectories
                # as the existing volume sampler. Use actual parent spaces
                # and never opt an external force into this family.
                bind_particle_space(effect)
                effect['allow_point_sway']=True
                effect['unsupported_features']=particle_gaps(effect)
                effect['native_supported']=not effect['unsupported_features']
            if cast_points:
                # Cone sprites and the healing column use the same source
                # factory velocity modes as existing supported samplers.
                bind_particle_space(effect)
                effect['cast_points']=True
                if (effect['source_modes']['shape'],effect['velocity']['mode'])==(7,1):
                    require(effect['source_alpha']==0x48 and not effect.get('birth_offset_ticks'),
                            'Unsupported cast column')
                    effect['volume_radial']=True
            if combat_particles:
                effect['combat_particles']=True
                if utility_particles and effect.get('trail'):
                    bind_particle_space(effect)
                    effect['moving_rgba']=True
                effect['unsupported_features']=particle_gaps(effect)
                effect['native_supported']=not effect['unsupported_features']
            if allow_radial_sprites:
                # The native disk sampler already carries radial speed and a
                # separate vertical component. Opt in for non-sway sprites;
                # other simulation/primitive combinations retain their audit.
                effect['allow_radial_sprites']=True
                effect['unsupported_features']=particle_gaps(effect)
                effect['native_supported']=not effect['unsupported_features']
            if actor_sprites:
                bind_actor_sprite(data,effect,next(n for n in source_nodes if n['name']==owners[0]),source_nodes,scene)
            if volume_radial and (effect['source_modes']['shape'],effect['velocity']['mode'])==(3,3):
                # 1fb838 uses independent spherical velocity, not the
                # direction of the birth point. Only mean/spread X supply
                # signed speed; the remaining editor lanes are inactive.
                raw=bytes.fromhex(effect['source_parameters_hex'])
                if utility_particles and not raw[0x6b] and effect['source_features']['birth_offset_mode']==1:
                    effect['offset_shell']=True
                require(not raw[0x31] and (raw[0x6b]==1 or effect.get('offset_shell')) and effect['source_alpha']==0x44,
                        'Unsupported shell sprite material or drawer space')
                bind_particle_space(effect)
                for field in ('mean','spread'):
                    effect['velocity'][field][1:] = [0.,0.]
                effect['shell_sprite']=True
                effect['unsupported_features']=particle_gaps(effect)
                effect['native_supported']=not effect['unsupported_features']
            if volume_radial and (effect['source_modes']['shape'],effect['velocity']['mode']) in ((7,7),(2,4),(2,7)):
                # Zero-bias filled volumes can birth at their pivot. The
                # native sampler handles that case without normalizing zero.
                raw=bytes.fromhex(effect['source_parameters_hex'])
                require(not raw[0x31] and not raw[0x6b] and effect['source_alpha']==0x44,
                        'Unsupported volume sprite material or drawer space')
                bind_particle_space(effect)
                effect['volume_radial']=True
                effect['unsupported_features']=particle_gaps(effect)
                effect['native_supported']=not effect['unsupported_features']
            if mesh_births and effect['source_modes']['shape']==11 and not effect.get('birth_parts'):
                bind_mesh_birth(effect,next(n for n in source_nodes if n['name']==owners[0]),source_nodes,scene)
            require(effect['native_supported'],', '.join(effect['unsupported_features']))
            if effect.get('trail'):
                owner=next(n for n in source_nodes if n['name']==owners[0])
                # Follow-TRS does not copy the separate geometry matrix. The
                # admitted trail's geometry basis is exactly identity; reject
                # different bases until a separate drawer transform is modeled.
                require(owner['geometry_position']==[0,0,0] and owner['geometry_scale']==[1,1,1]
                    and owner['geometry_rotation'] in ([0,0,0,1],[0,0,0,-1]),'trail drawable geometry basis')
        except ValueError as error:
            gaps.append(dict(node=owners[0],source_offset=at,reason=str(error)));continue
        effect['node']=owners[0];emitters.append(effect)
    return emitters,gaps


def source_id(path):
    parts=Path(path).resolve().parts
    if 'resources' in parts: return '/'.join(parts[parts.index('resources')+1:-1])
    return Path(path).stem


def scene_graph_layout(data, base, end):
    """Read FSS's tagged authoring blocks, not an intro-specific header size.

    Original loader 0x23a480 dispatches tags through 0x371f10. The transform
    array is tag 3, with its count declared by tag 2. Environment blocks are
    retained as source metadata here, not treated as native runtime commands.
    """
    require(data[base:base+4] == b'FSS\0' and base+16<=end<=len(data), 'Invalid FSS record')
    at=base+16;count=None;nodes=None;blocks=[]
    while at<end:
        tag=u32(data,at);start=at;at+=4
        if tag==1:
            require(end-at<16 and not any(data[at:end]), 'Unexpected FSS trailer')
            require(nodes is not None, 'FSS missing transform array')
            return nodes,blocks
        if tag==2:
            require(count is None and at+8<=end, 'Duplicate/truncated FSS identity')
            count=u32(data,at+4);require(0<count<=16384, 'Invalid FSS node count')
            size=8
        elif tag==3:
            require(count is not None and nodes is None, 'FSS transform array without unique identity')
            nodes=[]
            for _ in range(count):
                require(at+16<=end, 'Truncated FSS node')
                size,header=unpack(data,at,'HH')
                require(header in (144,192) and size>=header+16 and at+size<=end, 'Invalid FSS node')
                nodes.append(at);at+=size
            blocks.append(dict(tag=tag,source_offset=start,node_count=count))
            continue
        elif tag==5:
            require(at+4<=end, 'Truncated FSS auxiliary count')
            size=4+16*u32(data,at)
        else:
            sizes={0:0,4:32,6:256,7:4,8:20,9:20,10:4,11:4}
            require(tag in sizes, f'Unknown FSS block tag {tag:#x}')
            size=sizes[tag]
        require(at+size<=end, 'Truncated FSS block')
        blocks.append(dict(tag=tag,source_offset=start,words=list(unpack(data,at,f'{size//4}I'))))
        at+=size
    raise FormatError('FSS missing end marker')


def morph_binding(data, base, end, owner, node):
    """Sparse authoring deltas -> bounded native blend-shape arrays.

    Loader 1eed90 supplies bounds/weight and part mask; 1ec7a0 addresses
    vertices within each part. VU0 328180:340..3a8 adds position deltas and
    normalizes the weighted normal, without scaling the 0..100 weight.
    """
    p=base+16
    require(data[base:base+4]==b'IDOM' and p+32<=end,'Missing morph modifier')
    selector,part_count,changed,offset,flags,initial,low,high=unpack(data,p,'5I3f')
    parts=owner['source_parts'];mask_bytes=((part_count+31)//32)*4
    require(part_count==len(parts) and 0<changed<=part_count and flags==1,'Unsupported morph part layout')
    require(all(math.isfinite(v) for v in (initial,low,high)) and low<=initial<=high,'Invalid morph weight bounds')
    require(32+mask_bytes<=offset and p+offset<=end,'Invalid morph data offset')
    mask=int.from_bytes(data[p+32:p+32+mask_bytes],'little')
    require(mask>>part_count==0 and mask.bit_count()==changed,'Morph part mask/count mismatch')
    deltas=[[0.]*6 for _ in owner['vertices']];q=p+offset;seen=set()
    for part_id in range(part_count):
        if not mask>>part_id&1:continue
        count,index,size,pad=unpack(data,q,'4I');part=parts[part_id]
        require(index==part_id and 0<count<=part['vertex_count'] and size==16+32*count and pad==0 and q+size<=end,
                'Invalid morph part record')
        for i in range(count):
            values=unpack(data,q+16+32*i,'3fI3fI');vertex=values[7]
            require(values[3]==0 and vertex<part['vertex_count'] and (index,vertex) not in seen,'Invalid/duplicate morph vertex')
            seen.add((index,vertex));delta=[*values[:3],*values[4:7]]
            require(all(map(math.isfinite,delta)),'Nonfinite morph delta')
            deltas[part['first_vertex']+vertex]=delta
        q+=size
    require(q==end,'Trailing morph data')
    return dict(node=node,source_id=selector,initial=initial,minimum=low,maximum=high,deltas=deltas)


def initialize_structural_root(node):
    """Bind an FSS class-3 root, whose record does not supply local TRS.

    23a734 -> 23a8d8 registers an existing root or factory-0x30 identity
    transform; unlike ordinary nodes, it never calls the TRS copier 2328a0.
    External actor/map placement belongs to the containing native owner.
    Retain the unused record fields for inspection, not as transform inputs.
    """
    require(node['source_flags'] >> 16 == 3, 'Unknown structural root binding class')
    fields=('visible','position','rotation','scale','geometry_position',
            'geometry_rotation','geometry_scale','color')
    original=dict(node.get('source_root_fields',{}))
    for key in fields:
        if key not in original:
            original[key]=list(node[key]) if isinstance(node[key],list) else node[key]
    node['source_root_fields']=original
    node['source_root_transform_policy']='external-or-constructor-identity'
    node.update(kind='root',visible=True,position=[0,0,0],rotation=[0,0,0,1],
                scale=[1,1,1],geometry_position=[0,0,0],geometry_rotation=[0,0,0,1],
                geometry_scale=[1,1,1],color=[1,1,1,1])


def extract(rmac, fas=None, asset_id=None, *, geometry_only=False, field_sides=False):
    require(not geometry_only or fas is None, 'Geometry-only diagnostics cannot claim animation playback')
    asset_id = asset_id or source_id(rmac)
    data, curves = Path(rmac).read_bytes(), Path(fas).read_bytes() if fas else b''
    return extract_bytes(data,asset_id,curves=curves,geometry_only=geometry_only,field_sides=field_sides)


def extract_bytes(data, asset_id, *, curves=b'', geometry_only=False, field_sides=False, motion_rig=False):
    """Parse a decoded RMAC without a temporary filesystem round trip."""
    require(not geometry_only or not curves, 'Geometry-only diagnostics cannot claim animation playback')
    require(not motion_rig or geometry_only, 'Motion rigs are not complete scenes')
    recs = list(records(data))
    by_offset = {r[0]: r for r in recs}
    graphs = [r for r in recs if r[1] == b'FSS\0']
    require(len(graphs) == 1, 'Expected one FSS scene')
    base, _, end = graphs[0]
    node_offsets,scene_blocks=scene_graph_layout(data,base,end)
    nodes=[]
    for i,p in enumerate(node_offsets):
        size, header, parent, resource, flags = unpack(data, p, 'HHIII')
        require(header==144 or geometry_only, 'Extended FSS node requires diagnostic mode')
        name = data[p+header:p+header+16].split(b'\0')[0].decode('shift_jis')
        kind = flags >> 24
        resource_kind = by_offset.get(resource, (0, b'', 0))[1]
        camera_flags=unpack(data,p+140,'I')[0]
        # Model admission281ea4->311c40 installs the fixed overlay camera
        # only for FSS+8c bit0 drawables. Particle owners forward the policy
        # to their independent drawer unless LCTP+31 suppresses that drawer.
        overlay=bool(camera_flags&1) and (kind in (1,8) or
            kind==10 and resource_kind==b'LCTP' and unpack(data,resource+16+0x31,'B')[0]==0)
        node = dict(name=name, parent=parent if i else -1, source_flags=flags,
                    source_resource_offset=resource, source_node_offset=p,
                    source_render_words=list(unpack(data, p+16, '4I')),
                    source_camera_flags=camera_flags,
                    render_camera='source-overlay' if overlay else 'world',
                    kind={1: 'mesh', 3: 'camera', 6: 'target', 10: 'emitter'}.get(kind, 'other'),
                    visible=bool(unpack(data, p+32, 'f')[0]),
                    rotation=list(unpack(data, p+36, '4f')), position=list(unpack(data, p+52, '3f')),
                    scale=list(unpack(data, p+68, '3f')), geometry_rotation=list(unpack(data, p+84, '4f')),
                    geometry_position=list(unpack(data, p+100, '3f')), geometry_scale=list(unpack(data, p+116, '3f')),
                    color=[1, 1, 1, 1], inherit_color=False,
                    mesh=f'mesh-{resource:08x}' if kind == 1 and resource_kind == b'FPS\0' else '')
        require(node['parent'] < i, 'Unsupported forward/cyclic scene parent')
        if i == 0:
            require(kind == 0, 'Unknown structural root')
            initialize_structural_root(node)
        if kind == 3:
            require(resource_kind == b'RMAC', 'Camera missing RMAC resource')
            fov, target, near, far = unpack(data, resource+16, 'fIff')
            node['camera'] = dict(fov_horizontal=fov, target=target, near=near, far=far)
        if geometry_only:
            # Graph identity is the node index. Empty/duplicate source labels
            # occur in map controllers; preserve them separately for later
            # semantic binding, never collapse two objects onto one name.
            node['source_name']=name
            node['name']=f'{name or "unnamed"}@{i}'
        if header>144:
            # Extended mesh/shadow controls are not equivalent to transform
            # data. Retain them offline and report the missing handler.
            node['unresolved_header_words']=list(unpack(data,p+144,f'{(header-144)//4}I'))
        nodes.append(node)
    empty_meshes={p for p,kind,end in recs if kind==b'FPS\0' and empty_mesh_record(data,p,end)}
    for node in nodes:
        if node['mesh'] and node['source_resource_offset'] in empty_meshes:
            node['mesh']='';node['source_empty_mesh']=True
    skins={}
    for node in nodes:
        if node['source_flags']>>24!=0x40:continue
        owner=nodes[node['parent']]
        require(owner['mesh'] and owner['mesh'] not in skins,'Ambiguous skeletal mesh owner')
        start,kind,stop=by_offset.get(node['source_resource_offset'],(0,b'',0))
        require(kind==b'IDOM','Skeletal node missing modifier')
        skins[owner['mesh']]=skin_binding(data,start,stop,nodes,u32(data,owner['source_resource_offset']+68))
    # A clip serializes no drawable geometry. Retain the complete hierarchy,
    # all morph owners (including their bounds checks), and the full model
    # whenever particle binding may traverse the mesh or material streams.
    mesh_offsets={p for p,kind,_ in recs if kind==b'FPS\0' and p not in empty_meshes}
    if motion_rig and not any(kind==b'LCTP' for _,kind,_ in recs):
        mesh_offsets.intersection_update(nodes[n['parent']]['source_resource_offset']
                                        for n in nodes if n['source_flags']>>24==0x41)
    meshes = [mesh(data, p, end, asset_id,skins.get(f'mesh-{p:08x}'),field_sides=field_sides)
              for p, kind, end in recs if p in mesh_offsets]
    by_mesh={m['id']:m for m in meshes}
    for node in nodes:
        if node['source_flags']>>24!=0x41:continue
        owner=nodes[node['parent']];require(owner['mesh'] in by_mesh,'Morph has no mesh owner')
        start,kind,stop=by_offset.get(node['source_resource_offset'],(0,b'',0));require(kind==b'IDOM','Morph missing modifier')
        target=by_mesh[owner['mesh']];shape=morph_binding(data,start,stop,target,node['name'])
        require(not any(m['source_id']==shape['source_id'] for m in target.get('morphs',[])),'Duplicate morph selector')
        target.setdefault('morphs',[]).append(shape)
    emitters = [] if geometry_only else [particle(data, p, end, asset_id) for p, kind, end in recs if kind == b'LCTP']
    for e in emitters:
        owners = [n['name'] for n in nodes if n['kind']=='emitter' and n['source_resource_offset']==e['source_offset']]
        require(len(owners)==1, 'Particle must have one scene owner')
        e['node'] = owners[0]
    tracks = animation(curves) if curves else []
    unsupported = sorted({c['property'] for t in tracks for c in t['channels'] if c['property'].startswith('unresolved')})
    # Category 10 is queried by the original animation controller, not applied
    # to transforms/materials. 0x277d18/0x28d88c sample it; 0x278448..0x278588
    # select clip boundaries from its authored key times/values. Retain the
    # script binding gap even though native sampling/key lookup is supported.
    controls = [dict(node=t['node'], slot=c['axis']) for t in tracks for c in t['channels'] if c['property']=='control']
    return dict(format='radiata-native-scene-v1', source_sha256=dict(rmac=hashlib.sha256(data).hexdigest(), fas=hashlib.sha256(curves).hexdigest()),
                status='geometry-only development; no particles, map controllers, lighting or animation claim' if geometry_only else 'native-scene-development; not yet a faithful replacement for the shipping intro',
                ticks_per_second=60, nodes=nodes, meshes=meshes, tracks=tracks, emitters=emitters,
                source_empty_mesh_records=sorted(empty_meshes), source_scene_blocks=scene_blocks,
                unresolved=dict(animation_properties=unsupported, particle_records=[e['source_offset'] for e in emitters if not e['native_supported']],
                                control_bindings=controls,
                                camera_timeline=True, material_modes=True, transform_parity=True,
                                extended_nodes=[n['name'] for n in nodes if 'unresolved_header_words' in n],
                                record_families=sorted({kind.rstrip(b'\0').decode('ascii') for _,kind,_ in recs if kind not in (b'FPS\0',b'FSS\0',b'RMAC',b'LCTP')}),
                                geometry_only=geometry_only,
                                excluded_record_families=sorted({kind.rstrip(b'\0').decode('ascii') for _,kind,_ in recs if kind not in (b'FPS\0',b'FSS\0',b'RMAC')}) if geometry_only else []))


def overlay_rgb_scale(mesh):
    """Translate untextured source RGB bytes, not texture modulation factors.

    The decoder stores all four lanes in units of 128. For a PRIM with TME
    clear, RGB goes directly to the 8-bit framebuffer; only alpha keeps 128
    as unity. Textured draws still use 128 as neutral modulation.
    """
    templates = mesh.get('source_inline_material_templates', [])
    if not templates or mesh.get('texture') or mesh.get('submeshes'):
        return 1.0
    require(all(not (t['primitive'] & 0x10) for t in templates),
            'Untextured overlay has a textured primitive')
    return 128.0 / 255.0


def compile_scene(scene, *, _motion_nodes=None):
    """Small versioned native format. All source offsets/unknown fields stay offline."""
    require(scene['format'] == 'radiata-native-scene-v1', 'Unknown scene version')
    motion_only=scene.get('motion_only',False)
    require(type(motion_only) is bool and (not motion_only or not scene['meshes'] and not scene.get('emitters')),'Invalid motion-only asset')
    motion4=motion_only and 'motion_duration' in scene
    if motion4:require(type(scene['motion_duration']) in (int,float) and math.isfinite(scene['motion_duration']) and 0<=scene['motion_duration']<=1e9,'Invalid native motion duration')
    require(all(type(n.get('fit_skeletal_near_plane',False)) is bool for n in scene['nodes']),'Invalid skeletal near-plane policy')
    require(all(n.get('render_camera','world') in ('world','source-overlay') for n in scene['nodes']),'Invalid native render camera')
    require(all(type(m.get('material',{}).get('cull_back',False)) is bool for m in scene['meshes']),'Invalid face-culling policy')
    version21=not motion_only and (any('mesh_source' in n for n in scene['nodes']) or
                                   any('authored_sides' in m or any('authored_sides' in g for g in m.get('submeshes',[]))
                                       for m in scene['meshes']))
    version20=version21 or not motion_only and any(e.get('native_supported') and (e.get('birth_child_node') or e.get('cast_birth'))
                                    for e in scene.get('emitters',[]))
    version19=version20 or not motion_only and any(e.get('native_supported') and (e.get('actor_sprites') or e.get('volume_radial') or e.get('shell_sprite'))
                                      for e in scene.get('emitters',[]))
    version18=version19 or (not motion_only and any(n.get('render_camera','world')!='world' for n in scene['nodes']))
    version17=version18 or any(e.get('native_supported') and e.get('trail') for e in scene.get('emitters',[]))
    version16=version17 or any(e.get('native_supported') and e.get('source_features',{}).get('shape_bias',0)!=0 for e in scene.get('emitters',[]))
    version15=version16 or any(e.get('pool_owner_node') for e in scene.get('emitters',[]))
    version14=version15 or any(n.get('fit_skeletal_near_plane',False) for n in scene['nodes']) or any(m.get('material',{}).get('cull_back',False) for m in scene['meshes'])
    version13=version14 or any('uv_offset_enabled' in g for m in scene['meshes'] for g in m.get('submeshes',[]))
    version12=version13 or any(c.get(side)=='relative-repeat' for t in scene['tracks'] for c in t['channels'] for side in ('before','after'))
    require(not version12 or not motion_only or motion4,'Relative motion curves require an authored duration')
    version11=version12 or motion4 or any(m.get('morphs') for m in scene['meshes']) or any(c['property']=='morph_weight' for t in scene['tracks'] for c in t['channels'])
    version10=version11 or any('blend' in g for m in scene['meshes'] for g in m.get('submeshes',[]))
    version9=version10 or motion_only or any(c['property']=='quaternion' for t in scene['tracks'] for c in t['channels']) or any(m.get('submeshes') for m in scene['meshes'])
    version8=version9 or any(m.get('skin') or m.get('material',{}).get('depth_write',False) for m in scene['meshes'])
    motion_transitions=scene.get('motion_transitions',False)
    require(type(motion_transitions) is bool and (not motion_transitions or motion_only),'Transitions require a motion-only asset')
    require(not version14 or not motion_only,'Rendering policies cannot be stored in motion assets')
    out = bytearray(b'RNMOTN05' if motion_only and version12 else b'RNMOTN04' if motion4 else b'RNMOTN03' if motion_only and version11 else b'RNMOTN02' if motion_transitions else b'RNMOTN01' if motion_only else b'RNSCEN21' if version21 else b'RNSCEN20' if version20 else b'RNSCEN19' if version19 else b'RNSCEN18' if version18 else b'RNSCEN17' if version17 else b'RNSCEN16' if version16 else b'RNSCEN15' if version15 else b'RNSCEN14' if version14 else b'RNSCEN13' if version13 else b'RNSCEN12' if version12 else b'RNSCEN11' if version11 else b'RNSCEN10' if version10 else b'RNSCENE9' if version9 else b'RNSCENE8' if version8 else b'RNSCENE7')
    def put(fmt, *values):
        # Avoid allocating a generator per field in large animation streams.
        for v in values:
            if isinstance(v, float) and not math.isfinite(v):
                raise FormatError('Nonfinite native field')
        out.extend(struct.pack('<'+fmt, *values))
    def string(value):
        raw = value.encode('utf8')
        require(len(raw) <= 4096, 'String too long')
        out.extend(struct.pack('<I',len(raw))); out.extend(raw)
    meshes, nodes = scene['meshes'], scene['nodes']
    mesh_ids = {m['id']: i for i, m in enumerate(meshes)}
    require(len(mesh_ids) == len(meshes), 'Duplicate mesh ID')
    node_ids = {n['name']: i for i, n in enumerate(nodes)}
    require(len(node_ids) == len(nodes), 'Duplicate node name')
    require(all(not n['mesh'] or n['mesh'] in mesh_ids for n in nodes), 'Unknown native mesh reference')
    for t in scene['tracks']:
        rotation_axes = [c['axis'] for c in t['channels'] if c['property'] == 'rotation']
        require(not rotation_axes or sorted(rotation_axes) == [0, 1, 2], 'Rotation tracks require all three axes')
        for c in t['channels']:
            require(c['property'] in NATIVE_PROPERTIES or c['property'] in
                    ('quaternion','unresolved-1c', 'unresolved-1d', 'unresolved-5c', 'unresolved-9a', 'unresolved-fb'), 'Unknown animation property')
    channels = [(node_ids.get(t['node'], -1), c) for t in scene['tracks'] for c in t['channels'] if c['property'] in NATIVE_PROPERTIES]
    require(all(n >= 0 or c['property'] == 'ambient' for n, c in channels), 'Unbound animation target')
    controls = [(n,c['axis']) for n,c in channels if c['property']=='control']
    require(len(set(controls)) == len(controls), 'Ambiguous native control binding')
    quaternions=[(node_ids.get(t['node'],-1),c) for t in scene['tracks'] for c in t['channels'] if c['property']=='quaternion']
    qnodes=[n for n,c in quaternions]
    require(all(n>=0 for n in qnodes) and len(qnodes)==len(set(qnodes)),'Unbound/duplicate quaternion target')
    require(not set(qnodes)&{n for n,c in channels if c['property']=='rotation'},'Conflicting Euler and quaternion channels')
    put('IIIf', len(nodes), len(meshes), len(channels), scene['ticks_per_second'])
    if motion4:put('f',scene['motion_duration'])
    # An ISO actor batch shares one fixed bind pose. Cache only serialized
    # nodes, never a clip header, duration, channel or transition. Motion
    # formats 01..05 have the same node layout (version14+ is forbidden).
    cache_nodes=_motion_nodes is not None
    require(not cache_nodes or motion_only, 'Only fixed motion rigs can share node bytes')
    node_start=len(out)
    if cache_nodes and _motion_nodes:
        out.extend(_motion_nodes)
    default_camera = dict(fov_horizontal=0, target=0, near=1, far=100000)
    for n in (() if cache_nodes and _motion_nodes else nodes):
        string(n['name'])
        camera = n.get('camera', default_camera)
        pos,rot,scale=n['position'],n['rotation'],n['scale']
        geo_pos,geo_rot,geo_scale=n['geometry_position'],n['geometry_rotation'],n['geometry_scale']
        color=n['color']
        require(len(pos)==len(scale)==len(geo_pos)==len(geo_scale)==3 and
                len(rot)==len(geo_rot)==len(color)==4, 'Invalid native transform dimensions')
        inherit=n.get('inherit_color',True)
        require(type(inherit) is bool,'Invalid color inheritance policy')
        put('iiII27fI', n['parent'], mesh_ids.get(n['mesh'], -1), int(n['visible']), camera['target'],
            *pos,*rot,*scale,*geo_pos,*geo_rot,*geo_scale,*color,
            camera['fov_horizontal'], camera['near'], camera['far'], int(inherit))
        if version14:
            fit=n.get('fit_skeletal_near_plane',False);require(type(fit) is bool,'Invalid skeletal near-plane policy');put('I',int(fit))
        if version18:put('I',int(n.get('render_camera','world')=='source-overlay'))
        if version21:
            source = n.get('mesh_source')
            if source is not None:
                require(source in node_ids and n['mesh'] and
                        nodes[node_ids[source]]['mesh']==n['mesh'] and
                        'mesh_source' not in nodes[node_ids[source]], 'Invalid native mesh instance')
            put('i',node_ids[source] if source is not None else -1)
    if cache_nodes and not _motion_nodes:
        _motion_nodes.extend(out[node_start:])
    overlay_meshes={n['mesh'] for n in nodes if n.get('render_camera')=='source-overlay' and n.get('mesh')}
    world_meshes={n['mesh'] for n in nodes if n.get('render_camera')!='source-overlay' and n.get('mesh')}
    for m in meshes:
        string(m['id']); string(m['texture'])
        material = m.get('material', dict(uv_offset_enabled=False, uv_offset=[0, 0], uv_fraction_bits=0))
        require(type(material['uv_offset_enabled']) is bool, 'Invalid UV offset enable flag')
        require(material['uv_fraction_bits'] in (0, 12), 'Unsupported UV coordinate precision')
        require(len(material['uv_offset']) == 2, 'Invalid material UV offset')
        put('II2f', int(material['uv_offset_enabled']), material['uv_fraction_bits'], *material['uv_offset'])
        lighting=material.get('lighting','ambient')
        require(lighting in ('unlit','ambient'), 'Unsupported native lighting mode')
        put('I',('unlit','ambient').index(lighting))
        blend=material.get('blend','alpha')
        require(blend in ('opaque','alpha','add','subtract','brighten'),'Unsupported native blend mode')
        put('I',('opaque','alpha','add','subtract','brighten').index(blend))
        if version14:
            cull=material.get('cull_back',False);require(type(cull) is bool,'Invalid face-culling policy');put('I',int(cull))
        if version21:
            sides=m.get('authored_sides',0)
            require(type(sides) is int and 0<=sides<=2,'Invalid mesh sidedness')
            put('I',sides)
        put('II', len(m['vertices']), len(m['indices']))
        scale=overlay_rgb_scale(m) if m['id'] in overlay_meshes else 1.0
        require(scale==1.0 or m['id'] not in world_meshes,'Separate world and overlay color encodings require separate mesh records')
        if scale==1.0:
            for v in m['vertices']:
                require(all(map(math.isfinite,v)), 'Nonfinite native field')
                out.extend(struct.pack('<12f',*v))
        else:
            for v in m['vertices']:
                put('12f', *v[:8], *(value*scale for value in v[8:11]), v[11])
        # Already bounded by the decoded mesh. struct still checks every
        # index is an unsigned 32-bit integer, including hand-edited scenes.
        indices=m['indices']
        for start in range(0,len(indices),4096):
            chunk=indices[start:start+4096]
            out.extend(struct.pack(f'<{len(chunk)}I',*chunk))
        if version8:
            depth=material.get('depth_write',False)
            require(type(depth) is bool,'Invalid depth-write policy');put('I',int(depth))
            skin=m.get('skin',{});bones=skin.get('bones',[]);influences=skin.get('influences',[])
            require(len(bones)<=256 and bool(bones)==bool(influences),'Invalid native skin palette')
            put('I',len(bones))
            for bone in bones:
                require(bone['node'] in node_ids and len(bone['inverse_bind'])==16,'Invalid native bone binding')
                require([bone['inverse_bind'][i] for i in (3,7,11,15)]==[0,0,0,1],'Non-affine inverse bind')
                put('I',node_ids[bone['node']]);put('16f',*bone['inverse_bind'])
            if bones:
                require(len(influences)==len(m['vertices']),'Skin/vertex count mismatch')
                for v in influences:
                    require(len(v['joints'])==len(v['weights'])==4 and
                            all(type(j) is int and 0<=j<len(bones) for j in v['joints']), 'Invalid native skin joint')
                    require(all(math.isfinite(w) and 0<=w<=1 for w in v['weights']) and abs(sum(v['weights'])-1)<1e-5,
                            'Invalid native skin weight')
                    put('4I4f',*v['joints'],*v['weights'])
        if version9:
            groups=m.get('submeshes',[]);put('I',len(groups));cursor=0
            for group in groups:
                require(not group.get('uv_bank'),'Split secondary UV layers before compiling')
                require(group['first_index']==cursor and group['index_count']>0 and group['index_count']%3==0,'Invalid submesh range')
                cursor+=group['index_count'];require(cursor<=len(m['indices']),'Submesh extends beyond indices')
                put('II',group['first_index'],group['index_count']);string(group['texture'])
                if version10:
                    mode=group.get('blend');require(mode in (None,'opaque','alpha','add','subtract','brighten'),'Unsupported submesh blend')
                    put('I',('opaque','alpha','add','subtract',None,'brighten').index(mode))
                if version13:
                    enabled=group.get('uv_offset_enabled');require(enabled is None or type(enabled) is bool,'Invalid per-part UV policy')
                    put('I',2 if enabled is None else int(enabled))
                if version21:
                    sides=group.get('authored_sides',0)
                    require(type(sides) is int and 0<=sides<=2,'Invalid submesh sidedness')
                    put('I',sides)
            require(not groups or cursor==len(m['indices']),'Submeshes do not cover mesh')
        if version11:
            morphs=m.get('morphs',[]);require(len(morphs)<=64,'Morph budget exceeded');put('I',len(morphs));seen=set()
            for shape in morphs:
                require(shape['node'] in node_ids and shape['node'] not in seen,'Invalid/duplicate morph binding');seen.add(shape['node'])
                require(shape['minimum']<=shape['initial']<=shape['maximum'],'Invalid morph limits')
                require(len(shape['deltas'])==len(m['vertices']),'Morph/vertex count mismatch')
                put('I3f',node_ids[shape['node']],shape['initial'],shape['minimum'],shape['maximum'])
                for delta in shape['deltas']:
                    require(len(delta)==6,'Invalid morph delta')
                    require(all(map(math.isfinite,delta)), 'Nonfinite native field')
                    out.extend(struct.pack('<6f',*delta))
    properties = ['position', 'scale', 'rotation', 'visibility', 'color', 'opacity', 'ambient', 'emission_rate', 'particle_color', 'uv_offset', 'control', 'morph_weight']
    for node, c in channels:
        require(c['keys'] and len(c['keys'][0]['value']) in (1, 3), 'Invalid native curve dimensions')
        dimensions = len(c['keys'][0]['value'])
        expected = 3 if c['property'] in ('position', 'scale', 'color', 'ambient', 'particle_color') else 1
        require(dimensions == expected, 'Animation property dimension mismatch')
        require(0 <= c['axis'] <= (15 if c['property']=='control' else 1 if c['property']=='uv_offset' else 2), 'Invalid native curve axis')
        if c['property'] == 'uv_offset':
            require(motion_only or nodes[node]['mesh'], 'UV animation requires a mesh material')
        require(c['interpolation'] in ('step', 'hermite') and c['before'] in ('repeat', 'clamp','relative-repeat') and c['after'] in ('repeat', 'clamp','relative-repeat'), 'Unknown curve policy')
        put('iIIIIIII', node, properties.index(c['property']), c['axis'], int(c['interpolation'] == 'hermite'),
            ('clamp','repeat','relative-repeat').index(c['before']), ('clamp','repeat','relative-repeat').index(c['after']), len(c['keys'][0]['value']), len(c['keys']))
        for index, k in enumerate(c['keys']):
            require(not index or k['time'] > c['keys'][index-1]['time'], 'Non-increasing key times')
            value,inc,dec=k['value'],k['incoming'],k['outgoing']
            require(len(value)==len(inc)==len(dec)==dimensions, 'Inconsistent native curve dimensions')
            if dimensions==1:
                put('2f8xf8xf8x',k['time'],value[0],inc[0],dec[0])
            else:
                put('10f',k['time'],*value,*inc,*dec)
    emitters = [e for e in scene.get('emitters', []) if e['native_supported']]
    put('I', len(emitters))
    for e in emitters:
        require(e['node'] in node_ids and 0 < e['capacity'] <= 4096, 'Invalid native emitter owner/capacity')
        require(not particle_gaps(e), 'Unsupported native particle capabilities: '+', '.join(particle_gaps(e)))
        require(0 <= e['emission_min_percent'] <= 100 and 0 <= e['emission_rate'] <= 1000, 'Invalid emission rate')
        require(all(v >= 0 for v in e['box_half_extents']), 'Negative emitter box extent')
        string(e['id']); string(e['texture']); put('IIff',node_ids[e['node']],e['capacity'],e['emission_rate'],e['emission_min_percent'])
        put('3f',*e['box_half_extents'])
        for name,dimensions,maximum in [('velocity',3,7),('acceleration',3,2),('color',4,2),('color_velocity',4,2),
                ('sway_phase',2,1),('sway_amplitude',3,1),('sway_frequency',2,1),('sway_growth',3,1),
                ('angle',1,1),('spin',1,1),('scale',1,2),('scale_velocity',1,2)]:
            v=e[name];require(0 <= v['mode'] <= maximum, 'Unsupported particle distribution')
            put('I',v['mode'])
            for key in ('mean','spread'):
                values = [v[key]] if dimensions == 1 else v[key]
                require(len(values)==dimensions, 'Particle distribution dimension mismatch')
                put(f'{dimensions}f',*values)
        require(0 < len(e['sprites']) <= 256 and e['sprite_loop'] in (0,1,2), 'Unsupported sprite group policy')
        wrap=(e.get('wrap_initial_sprite') and e.get('cast_birth') and e['trail']['color_mode']==1 and
              (len(e['sprites']),e['sprite_random_count'],e['sprite_start'],e['sprite_stride'],e['sprite_loop'])==(2,4,0,1,0))
        require(wrap or (0 < e['sprite_random_count'] <= len(e['sprites']) and e['sprite_start'] >= 0 and e['sprite_stride'] >= 0
                and e['sprite_start']+(e['sprite_random_count']-1)*e['sprite_stride'] < len(e['sprites'])), 'Invalid random sprite range')
        put('IIIII',e['sprite_start'],e['sprite_random_count'],e['sprite_stride'],e['sprite_loop'],len(e['sprites']))
        for sprite in e['sprites']:
            require(sprite['duration_ticks']>0, 'Invalid sprite duration')
            put('9f',*sprite['bounds'],*sprite['uv'],sprite['duration_ticks'])
        m=e['source_modes']
        put('5I',m['shape'],m['removal'],m['sway_enabled'],m['world_velocity'],m['world_acceleration'])
        require(0 <= e['cycle_limit'] <= 10000 and 0 <= e['birth_offset_ticks'] <= 600, 'Invalid particle cycle/birth offset')
        put('6f',e['cycle_limit'],e['birth_offset_ticks'],*e['color_acceleration'])
        if version15:
            pool=e.get('pool_owner_node',e['node']);matches=[i for i,x in enumerate(emitters) if x['node']==pool]
            require(len(matches)==1,'Missing/ambiguous shared particle pool')
            target=emitters[matches[0]]
            require(target.get('pool_owner_node',pool)==pool and target['capacity']==e['capacity'],'Invalid shared particle pool capacity/chain')
            put('I',matches[0])
        if version16:put('f',e.get('source_features',{}).get('shape_bias',0))
        if version17:
            t=e.get('trail',{})
            # Native history policy: 1 = anchored + prior alpha, 2 = anchored
            # + prior RGBA. Both correspond to *source* history mode 1.
            # 3 = fixed RGBA (source color mode 1); no alpha subtraction.
            policy={3:1,2:2,1:3}[t['color_mode']] if t else 0
            put('III7f',t.get('points',0),e.get('source_features',{}).get('birth_offset_mode',0),policy,
                t.get('stretch',1),t.get('alpha_loss',0),t.get('half_width',0),*t.get('color',[0,0,0,0]))
        if version19:
            counts=e.get('birth_parts',[])
            if counts:
                parent=nodes[node_ids[e['node']]]['parent']
                require(0<=parent<len(nodes) and nodes[parent]['mesh'] in mesh_ids,'Invalid birth parent')
                mesh=meshes[mesh_ids[nodes[parent]['mesh']]]
                require(not mesh.get('skin') and 1<len(counts)<=4096 and
                        all(type(x) is int and 0<x<32768 for x in counts) and sum(counts)==len(mesh['vertices'])
                        and counts==[p['vertex_count'] for p in mesh['source_parts']],'Invalid birth part sizes')
            put('I',len(counts))
            if counts:put(f'{len(counts)}I',*counts)
        if version20:
            child=0
            if e.get('birth_child_node'):
                targets=[i for i,x in enumerate(emitters) if x['node']==e['birth_child_node']]
                require(len(targets)==1 and not emitters[targets[0]].get('birth_child_node')
                        and emitters[targets[0]]['source_modes']['shape']==0 and not e['birth_offset_ticks'],
                        'Missing, nested or cyclic child emitter')
                child=targets[0]+1
            put('I',child)
    if version9:
        put('I',len(quaternions))
        quaternion_key=struct.Struct('<7f')
        for node,c in quaternions:
            require(c['interpolation']=='slerp-hermite' and c['before'] in ('repeat','clamp','relative-repeat') and c['after'] in ('repeat','clamp','relative-repeat'),
                    'Unknown quaternion curve policy')
            require(0<len(c['keys'])<=65536,'Invalid quaternion key count')
            put('IIII',node,('clamp','repeat','relative-repeat').index(c['before']),('clamp','repeat','relative-repeat').index(c['after']),len(c['keys']))
            if motion_only and isinstance(c['keys'],_RotationSamples):
                out.extend(c['keys'].payload)
                continue
            for i,k in enumerate(c['keys']):
                value=k['value']
                require(len(value)==4 and sum(v*v for v in value)>1e-10,'Invalid quaternion key')
                require(not i or k['time']>c['keys'][i-1]['time'],'Non-increasing quaternion keys')
                fields=(k['time'],*value,k['incoming'],k['outgoing'])
                require(all(map(math.isfinite,fields)), 'Nonfinite native field')
                out.extend(quaternion_key.pack(*fields))
    if motion_transitions or motion_only and version11:
        # Keep source class distinctions offline. Packed quaternions use a
        # linear pre-roll; float quaternions keep their eased curve policy.
        transitions=[]
        for node,c in channels+quaternions:
            policy=c.get('transition',0)
            require(type(policy) in (int,bool) and policy in ((0,1,2) if c['property']=='quaternion' else (0,1)) and
                    (not policy or c['property']!='control' and c['interpolation']!='step'), 'Invalid motion transition policy')
            transitions.append(int(policy))
        out.extend(struct.pack(f'<{len(transitions)}I',*transitions))
    return bytes(out)
