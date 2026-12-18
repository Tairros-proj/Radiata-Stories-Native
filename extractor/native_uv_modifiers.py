"""Bounded offline binding for immutable, all-vertex IDOM UV modifiers.

FSS class44 creates modifier category5 (23e460 -> 26be40). Its IDOM mode1
adds two normalized offsets to selected packed UVs before the material's
independent animated UV translation. Constant, whole-mesh bindings can be
baked into ordinary vertex UVs; no console modifier runs in the native game.
Reflection mode2, subsets, dynamic curves and unproven layouts fail closed.
"""
from __future__ import annotations
import copy
import hashlib
import math
import struct

import native_scene_assets as native
from native_actor_assets import bind_clip


def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def fixed12_uv(value, offset):
    """26b830 PEXTLH -> VU0 7c0 ITOF12/ADD/FTOI12 -> PINTEH.

    The modifier zero-extends each packed halfword, performs a binary32
    addition, truncates, and packs the low16 bits. The mesh UV unpack then
    interprets that packed result as signed fixed12. Keep this quantization
    BEFORE the separate material UV scroll, not one combined final rounding.
    """
    native.require(math.isfinite(value) and math.isfinite(offset), 'Nonfinite modifier UV')
    packed=float(value)*4096
    native.require(packed.is_integer() and -32768<=packed<=32767, 'UV is not source signed fixed12')
    unsigned=int(packed)&65535
    converted=f32(f32(unsigned/4096)+f32(offset))
    scaled=converted*4096
    native.require(-2147483648<=scaled<2147483648, 'Modifier UV conversion exceeds signed32')
    packed=math.trunc(scaled)&65535
    return (packed-65536 if packed&32768 else packed)/4096


def all_vertex_binding(data, start, end, mesh):
    """Decode the source part mask and byte-index lists without running VU."""
    p=start+16
    native.require(data[start:start+4]==b'IDOM' and p+32<=end, 'Missing UV modifier resource')
    parts,selected,relative,u,v,reflection_scale,mode,pad0,pad1=native.unpack(data,p,'HHIfffIII')
    native.require(mode==1, 'Only immutable UV translation mode1 can be baked')
    native.require(pad0==pad1==0 and all(math.isfinite(x) for x in (u,v,reflection_scale)), 'Unknown UV modifier header')
    ranges=mesh.get('source_parts',[])
    native.require(parts==selected==len(ranges)>0, 'UV modifier must select every source part')
    mask_size=((parts+31)//32)*4
    native.require(32+mask_size<=relative and p+relative<=end, 'Invalid UV modifier part offset')
    mask=int.from_bytes(data[p+32:p+32+mask_size],'little')
    native.require(mask==(1<<parts)-1 and not any(data[p+32+mask_size:p+relative]), 'UV modifier has an incomplete part mask')
    q=p+relative;vertices=0
    for index,part in enumerate(ranges):
        count,part_index,size,pad=native.unpack(data,q,'4I')
        native.require(part_index==index and count==part['vertex_count'] and 0<count<=256,
                       'UV modifier must select every vertex of its source part')
        native.require(part['first_vertex']==vertices and size==(16+count+15)&~15 and pad==0 and q+size<=end,
                       'Invalid UV modifier part extent')
        indices=data[q+16:q+16+count]
        native.require(len(set(indices))==count and sorted(indices)==list(range(count)), 'Incomplete/duplicate UV modifier vertex list')
        native.require(not any(data[q+16+count:q+size]), 'Unknown UV modifier part padding')
        vertices+=count;q+=size
    native.require(q==end and vertices==len(mesh['vertices']), 'UV modifier extent differs from its mesh')
    return dict(source_modifier_offset=start,source_mode=mode,offset=[u,v],parts=parts,vertices=vertices)


def _constant_channel(channel, initial):
    native.require(channel.get('property')=='unresolved-41' and channel.get('source_type')==0x41,
                   'Unexpected modifier channel representation')
    flags=channel['source_flags'];axis=(flags>>16)&15
    native.require(axis in (0,1) and flags==0x17000000+(axis<<16), 'Unsupported UV modifier channel flags')
    native.require(channel['source_binding_flags']==0x201 and channel['source_key_count']==1,
                   'Dynamic UV modifiers require a native runtime channel, not a constant bake')
    payload=bytes.fromhex(channel['source_payload'])
    native.require(len(payload)==16, 'Invalid constant UV modifier payload')
    time,value,incoming,outgoing=struct.unpack('<4f',payload)
    native.require(time==incoming==outgoing==0 and math.isfinite(value) and value==initial[axis],
                   'UV modifier animation differs from its immutable source value')
    return axis


def bake_constant_uv_modifiers(scene, source_model, clip_data):
    """Return (baked base scene, bound clips by caller key, source evidence).

    Callers must supply every clip they will use with this model. All such
    clips are certified together against the immutable initial offsets. New
    callers must repeat this certificate before adding another clip. Only
    proven0x41 gaps are consumed; all unrelated animation gaps stay explicit.
    This opt-in conversion does not change the general scene/intro importer.
    """
    native.require(isinstance(source_model,bytes) and clip_data and all(isinstance(x,bytes) for x in clip_data.values()),
                   'UV baking requires source model bytes and all used animation clips')
    digest=hashlib.sha256(source_model).hexdigest()
    native.require(scene['source_sha256']['rmac']==digest and not scene.get('source_baked_uv_modifiers'),
                   'UV modifier source mismatch or already baked scene')
    result=copy.deepcopy(scene)
    by_offset={p:(kind,end) for p,kind,end in native.records(source_model)}
    meshes={m['id']:m for m in result['meshes']};owners={};bindings=[]
    for node in result['nodes']:
        if node.get('source_flags',0)>>24!=0x44:continue
        native.require(0<=node['parent']<len(result['nodes']), 'UV modifier has no mesh parent')
        owner=result['nodes'][node['parent']];name=owner.get('source_name',owner['name'])
        native.require(owner['mesh'] in meshes and name not in owners, 'Missing/ambiguous UV modifier owner')
        start=node['source_resource_offset'];kind,end=by_offset.get(start,(b'',0))
        native.require(kind==b'IDOM','UV modifier is not an IDOM record')
        binding=all_vertex_binding(source_model,start,end,meshes[owner['mesh']])
        binding.update(mesh=owner['mesh'],node=owner['name'],source_name=name)
        owners[name]=binding;bindings.append(binding)
    native.require(bindings,'Model has no certifiable UV modifiers')
    # First validate every clip, without mutating anything. Duplicate/missing
    # assignments stay rejected; do not infer a duration or assume later
    # phases reset a dynamic modifier. Unmentioned axes retain initial data.
    clips={key:bind_clip(scene,data,allow_incomplete=True,source_model=source_model) for key,data in clip_data.items()}
    certificates=[]
    for key,clip in clips.items():
        remaining=[];seen=set();consumed=[]
        for gap in clip['unresolved']['actor_animation']:
            channel=gap.get('channel',{})
            if channel.get('source_type')!=0x41:
                remaining.append(gap);continue
            native.require(gap.get('reason')=='unsupported animation encoding' and gap.get('node') in owners,
                           'UV modifier curve has no certified mesh binding')
            binding=owners[gap['node']];axis=_constant_channel(channel,binding['offset'])
            identity=(binding['mesh'],axis)
            native.require(identity not in seen,'Duplicate UV modifier axis assignment')
            seen.add(identity);consumed.append(copy.deepcopy(gap))
        # An ambiguous/unbound track can contain a modifier curve without
        # appearing as an unsupported-encoding gap. Never overlook that case.
        native.require(not any(c.get('source_type')==0x41 for gap in remaining for c in gap.get('track',{}).get('channels',[])),
                       'Unbound UV modifier channel cannot be certified')
        clip['unresolved']['actor_animation']=remaining
        clip['unresolved']['animation_properties']=sorted({g['channel']['property'] for g in remaining if 'channel' in g})
        certificates.append(dict(clip=key,source_sha256=hashlib.sha256(clip_data[key]).hexdigest(),channels=len(consumed),consumed=consumed))
    for binding in bindings:
        mesh=meshes[binding['mesh']]
        native.require(not mesh.get('source_baked_uv_modifiers'),'Mesh UV modifier already baked')
        for vertex in mesh['vertices']:
            for axis in range(2):vertex[6+axis]=fixed12_uv(vertex[6+axis],binding['offset'][axis])
        mesh['source_baked_uv_modifiers']=[copy.deepcopy(binding)]
    result['source_baked_uv_modifiers']=copy.deepcopy(bindings)
    # Bindings/ordinary animation were sampled from the unmodified topology;
    # replace only their immutable meshes with the same certified UV base.
    for clip in clips.values():
        clip['meshes']=copy.deepcopy(result['meshes'])
        clip['source_baked_uv_modifiers']=copy.deepcopy(bindings)
    evidence=dict(format='radiata.constant-uv-modifiers.v1',source_sha256=digest,bindings=bindings,clips=certificates,
        source_loader=0x26bc80,source_part_selector=0x26b8f0,source_apply=0x26b800,
        source_vu_code=0x328198,source_vu_entry=0x7c0,source_animation_handler=0x222758,
        semantics='packed fixed12 UV + constant modifier, repacked before independent material UV animation',
        limitations=['Only mode1 all-part/all-vertex constant source-equal bindings are admitted',
                     'Every additional animation clip must be included in a new source certificate'])
    return result,clips,evidence
