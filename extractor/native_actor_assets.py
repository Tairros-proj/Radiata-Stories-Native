"""Offline skeletal actor/clip conversion. No source formats reach the player.

Partial imports are explicit development artifacts, not scene/event completion.
Unimplemented curves stay in the report with their original payload; the native
binary contains only validated, bound semantics, never unknown no-op commands.
"""
from __future__ import annotations
import argparse
import collections
import copy
import hashlib
import json
import struct
import math
from pathlib import Path
import native_scene_assets as native


def controller_tracks(data, tracks):
    """HFAS, not physical FAS order, owns the binding/evaluation order.

    Header-only synthetic/legacy input remains usable for unique bindings,
    but cannot justify resolving a duplicate target. The original loader
    walks this offset table at 22ad38 and appends its channels at 22b8d8.
    """
    recs=list(native.records(data));header=recs[1][0]+16
    size=recs[1][2]-header
    if size==32:return tracks
    count,channels=struct.unpack_from('<II',data,header)
    native.require(size>=32+4*count,'Truncated actor controller track table')
    offsets=[];at=16
    for track in tracks:
        offsets.append(at);at+=32
        for _ in track['channels']:at+=struct.unpack_from('<I',data,at+8)[0]
    order=list(struct.unpack_from('<'+'I'*count,data,header+32))
    native.require(count==len(tracks) and len(set(order))==count and set(order)==set(offsets),
                   'Invalid actor controller track order')
    native.require(channels==sum(len(t['channels']) for t in tracks),'Actor controller channel count mismatch')
    lookup=dict(zip(offsets,tracks));result=[]
    for index,offset in enumerate(order):
        track=lookup[offset]
        track.update(source_track_offset=offset,source_controller_index=index)
        result.append(track)
    return result


def resolve_constant_transform_overwrites(nodes, tracks):
    """Reduce proven ordered static assignments, retaining all source evidence.

    FSS kinds6/9 share factory0 (23bff8 -> 237f40 -> 1ceff0). Its position
    and quaternion setters are plain LQ/SQ copies (1ad890,1ad8f0), with no
    additive/blend operation. 220180..220234 evaluates channels in HFAS order;
    static bit32 skips both copies only AFTER their first nonnegative sample.
    Consequently the last constant write is the final value, even if different.
    Limit reduction to static type0+3 on type9 dummies (including hidden)
    and the type1 morph carrier used by the recruit rigs; do not infer
    precedence for dynamic, disabled, mixed or other transform bindings.
    """
    groups=collections.defaultdict(list)
    for ti,track in enumerate(tracks):
        for ci,channel in enumerate(track['channels']):
            if channel['property'] in ('position','quaternion'):
                groups[track['node'],channel['property']].append((ti,ci,channel))
    removed=set();evidence=[]
    for (node,prop),entries in groups.items():
        if len(entries)<2:continue
        valid=nodes[node].get('source_flags') in (0x09000000,0x09000001,0x01000008)
        for ti,ci,c in entries:
            track=tracks[ti];kind=0 if prop=='position' else 3
            valid=valid and 'source_controller_index' in track and not track.get('source_flags',0)&16
            # Some hidden dummy nodes have a static quaternion followed
            # by an unconditional 0x135/5 rotation. It replaces the first
            # assignment at tick zero and on every subsequent sample.
            if (kind==3 and nodes[node].get('source_flags')==0x09000001
                    and len(entries)==2 and c is entries[-1][2]
                    and c.get('source_type') in (0x135,5) and c.get('source_binding_flags')==0
                    and c.get('source_flags')==0x01000000 and c.get('axis')==0
                    and c.get('before')==c.get('after')=='clamp' and c['keys'][0]['time']==0):
                continue
            valid=valid and c.get('source_type')==kind and c.get('source_binding_flags')==1
            valid=valid and c.get('source_flags')==(0 if kind==0 else 0x01000000)
            valid=valid and c.get('axis')==0 and c.get('before')==c.get('after')=='clamp'
            valid=valid and len(c.get('keys',[]))==1 and c['keys'][0]['time']==0
        native.require(valid,'Unproven duplicate actor transform binding')
        evidence.append(dict(node=node,property=prop,resolution='ordered static transform overwrite',
            retained_controller_index=tracks[entries[-1][0]]['source_controller_index'],
            assignments=[dict(track={k:copy.deepcopy(v) for k,v in tracks[ti].items() if k!='channels'},
                              channel=copy.deepcopy(c)) for ti,ci,c in entries]))
        removed.update((ti,ci) for ti,ci,c in entries[:-1])
    result=[]
    for ti,track in enumerate(tracks):
        channels=[c for ci,c in enumerate(track['channels']) if (ti,ci) not in removed]
        if channels:result.append(dict(track,channels=channels))
    return result,evidence


def resolve_identical_static_uv_assignments(nodes, tracks):
    """Coalesce identical static mesh UV writes, never choose conflicting data.

    Source dispatch22042c..220454 indexes370c70 by the original channel type.
    F9 ->227420 and FC ->2274d0 assign a scalar directly to node+7d0/+7d4
    (SWC1 at227474/227524). They do not add to the previous value. Observed
    retail clips repeat the exact static F9/FC records within one HFAS track.
    Keep the last equivalent write and all evidence; different controllers,
    dynamic keys, disabled tracks and conflicting values remain unsupported.
    """
    groups=collections.defaultdict(list)
    for ti,track in enumerate(tracks):
        for ci,channel in enumerate(track['channels']):
            if channel['property']=='uv_offset':
                groups[track['node'],channel.get('axis')].append((ti,ci,channel))
    removed=set();evidence=[]
    for (node,axis),entries in groups.items():
        if len(entries)<2:continue
        first_ti,_,first=entries[0];track=tracks[first_ti]
        valid=axis in (0,1) and nodes[node].get('kind')=='mesh' and nodes[node].get('source_flags',0)>>24==1
        valid=valid and type(track.get('source_controller_index')) is int and track['source_controller_index']>=0
        valid=valid and type(track.get('source_track_offset')) is int and track['source_track_offset']>=16
        valid=valid and not track.get('source_flags',0)&16
        for ti,ci,c in entries:
            keys=c.get('keys',[])
            valid=valid and ti==first_ti and c==first and c.get('source_type')==(0xf9 if axis==0 else 0xfc)
            valid=valid and c.get('source_flags')==(0x6e000000 if axis==0 else 0x6f000000) and c.get('source_binding_flags')==1
            valid=valid and c.get('interpolation')=='step' and c.get('before')==c.get('after')=='clamp'
            valid=valid and len(keys)==1 and keys[0]['time']==0 and len(keys[0]['value'])==1 and math.isfinite(keys[0]['value'][0])
        native.require(valid,'Unproven duplicate actor UV binding')
        evidence.append(dict(node=node,property='uv_offset',axis=axis,resolution='identical static UV assignments',
            source_setter=0x227474 if axis==0 else 0x227524,source_destination_offset=0x7d0+4*axis,
            retained_controller_index=track['source_controller_index'],retained_track_offset=track['source_track_offset'],
            retained_binding_channel_index=entries[-1][1],
            assignments=[dict(track={k:copy.deepcopy(v) for k,v in tracks[ti].items() if k!='channels'},
                              binding_channel_index=ci,channel=copy.deepcopy(c)) for ti,ci,c in entries]))
        removed.update((ti,ci) for ti,ci,c in entries[:-1])
    result=[]
    for ti,track in enumerate(tracks):
        channels=[c for ci,c in enumerate(track['channels']) if (ti,ci) not in removed]
        if channels:result.append(dict(track,channels=channels))
    return result,evidence


def _cyclic_slots(scene,model_data):
    """Validate one immutable source rig and index its physical FSS slots."""
    native.require(scene.get('source_sha256',{}).get('rmac')==hashlib.sha256(model_data).hexdigest(),
                   'Cyclic actor lookup source model identity mismatch')
    graphs=[(at,end) for at,kind,end in native.records(model_data) if kind==b'FSS\0']
    native.require(len(graphs)==1,'Cyclic actor lookup requires one source hierarchy')
    offsets,_=native.scene_graph_layout(model_data,*graphs[0])
    model_nodes=scene['nodes']
    native.require(len(offsets)==len(model_nodes),'Cyclic actor lookup model node count mismatch')
    slots=collections.defaultdict(list)
    for index,(offset,node) in enumerate(zip(offsets,model_nodes)):
        header=native.unpack(model_data,offset+2,'H')[0]
        name=model_data[offset+header:offset+header+16].split(b'\0')[0]
        native.require(node.get('source_node_offset')==offset and
            node.get('source_name',node['name'])==name.decode('shift_jis') and
            node.get('source_flags')==native.u32(model_data,offset+12),
            'Cyclic actor lookup model order/name mismatch')
        slots[name,native.u32(model_data,offset+0x84)].append(index)
    native.require(len({n['name'] for n in model_nodes})==len(model_nodes),
                   'Cyclic actor lookup requires unique native node names')
    return slots


def source_cyclic_bindings(scene, model_data, tracks, *, _slots=None):
    """Resolve HFAS names using the source hierarchy's cached circular search.

    23a6f8..23a728 creates slots in physical FSS order. 239820 compares the
    stored hash and at most16 name bytes, starting INCLUSIVELY at the previous
    matched slot. A miss does not advance the cache. We deliberately do not
    assume its initial value: only a unique match can anchor an unknown cache.
    Ambiguities before that anchor remain unresolved. 22ad5c bypasses lookup
    for special first-channel categories F0..FF, so they cannot move the cache.

    This opt-in path requires the original model bytes to validate physical
    order and stored hashes. Edited/composed native rigs and legacy/header-only
    motion fixtures must not infer source order from their display names.
    """
    model_nodes=scene['nodes']
    slots=_cyclic_slots(scene,model_data) if _slots is None else _slots
    native.require(all(type(t.get('source_controller_index')) is int and t['source_controller_index']==i and type(t.get('source_track_offset')) is int
        and t['source_track_offset']>=16 for i,t in enumerate(tracks)),
        'Cyclic actor lookup requires validated HFAS track order')
    cursor=None;targets=[];evidence=[]
    for track in tracks:
        channels=track['channels']
        native.require(channels and type(channels[0].get('source_flags')) is int and 0<=channels[0]['source_flags']<=0xffffffff,
                       'Cyclic actor lookup requires source channel category')
        if channels[0]['source_flags']>>24>=0xf0:
            targets.append(None);continue
        raw=track['node'].encode('shift_jis')
        native.require(len(raw)<=16 and b'\0' not in raw,'Invalid cyclic actor lookup name')
        hash_value=track.get('source_hash')
        native.require(type(hash_value) is int and 0<=hash_value<=0xffffffff,
                       'Cyclic actor lookup requires source name hash')
        if hash_value==0:hash_value=sum(b if b<128 else b-256 for b in raw)&0xffffffff
        matches=slots.get((raw,hash_value),())
        before=cursor
        if not matches or (cursor is None and len(matches)>1):
            targets.append(None)
        else:
            cursor=matches[0] if len(matches)==1 else min(matches,key=lambda i:(i-cursor)%len(model_nodes))
            targets.append(model_nodes[cursor]['name'])
        if len(matches)>1:
            evidence.append(dict(resolution='source cached cyclic name lookup' if targets[-1] else 'unresolved initial lookup cursor',
                source_controller_index=track['source_controller_index'],source_track_offset=track['source_track_offset'],
                source_name=track['node'],source_hash=hash_value,source_node_indices=list(matches),
                cursor_before=before,source_node_index=cursor if targets[-1] else None,
                node=targets[-1]))
    return targets,evidence


def bind_clip(scene, data, *, allow_incomplete=False, source_model=None, stepped_emission=False, linear_emission=False,
              repeated_rotations=False, _motion_only=False, in_place=False, _rig_slots=None, _pack_rotations=False):
    native.require(not _pack_rotations or _motion_only,'Packed keys are only for direct motion export')
    if _motion_only:
        # ISO motion serialization only replaces top-level node fields, hashes
        # and audit entries. Rig streams and nested node values are read-only.
        # General scene callers still own a fully independent editable copy.
        scene=dict(scene,nodes=[n.copy() for n in scene['nodes']],
                   source_sha256=scene['source_sha256'].copy(),unresolved=scene['unresolved'].copy())
    elif not in_place:
        scene=copy.deepcopy(scene)
    names=collections.defaultdict(list)
    if source_model is None:
        for node in scene['nodes']:names[node.get('source_name',node['name'])].append(node['name'])
    meshes={m['id']:m for m in scene.get('meshes',[])}
    nodes={n['name']:n for n in scene['nodes']}
    # Some event clips append unlinked auxiliary data after HFAS. Keep this
    # explicit in a partial audit; never relax the general record reader or
    # silently claim those additional controls are supported.
    prefix=data;gaps=[];at=0;previous=0
    for expected in (b'FAS\0',b'HFAS'):
        native.require(at+16<=len(data) and data[at:at+4]==expected,'Invalid actor animation record')
        size,back,following=struct.unpack_from('<III',data,at+4);end=at+16+size
        native.require(end<=len(data) and back==(at-previous if at else 0),'Invalid actor animation record extent')
        if expected==b'FAS\0':
            native.require(following==size+16,'Invalid actor animation link');previous,at=at,at+following
        else:
            native.require(following==0,'Unexpected actor animation record chain')
            native.require(size>=32 and struct.unpack_from('<I',data,at+24)[0]==9,'Unsupported animation controller header')
            duration=struct.unpack_from('<f',data,at+28)[0]
            native.require(math.isfinite(duration) and 0<=duration<=1e9,'Invalid authored animation duration')
            if end<len(data):
                gaps.append(dict(reason='unresolved animation auxiliary data',bytes=len(data)-end,
                                 sha256=hashlib.sha256(data[end:]).hexdigest(),source_payload=data[end:].hex()))
                prefix=data[:end]
    tracks=controller_tracks(prefix,native.animation(prefix,retain_unsupported=True,stepped_emission=stepped_emission,
                                                   linear_emission=linear_emission,repeated_rotations=repeated_rotations,
                                                   _pack_rotations=_pack_rotations))
    bound=[];binding_evidence=[]
    static_morphs={};morph_repeats=[]
    if source_model is not None:
        cyclic_targets,binding_evidence=source_cyclic_bindings(scene,source_model,tracks,_slots=_rig_slots)
    for ti,track in enumerate(tracks):
        targets=names.get(track['node'],[]) if source_model is None else ([cyclic_targets[ti]] if cyclic_targets[ti] else [])
        if len(targets)!=1:
            gaps.append(dict(reason='missing or ambiguous actor node',track=track));continue
        channels=[]
        for channel in track['channels']:
            if channel['property']=='morph_weight':
                mesh=meshes.get(nodes[targets[0]].get('mesh'),{})
                shapes=[m for m in mesh.get('morphs',[]) if m['source_id']==channel['source_morph_id']]
                if len(shapes)!=1:
                    gaps.append(dict(reason='missing or ambiguous morph binding',node=track['node'],channel=channel));continue
                # Parsed track metadata is scalar; never duplicate the key
                # arrays just to replace them with the selected channels.
                value=dict(track,source_name=track['node'],node=shapes[0]['node'],channels=[channel])
                # Multiple MorphObject controllers can alias one shape.
                # A repeated constant reset is one effective write, not
                # another additive morph. Do not discard animated curves.
                if (source_model is not None and not track.get('source_flags',0)&16 and
                        channel.get('source_type')==62 and channel.get('source_binding_flags')==513 and
                        channel.get('interpolation')=='step' and len(channel['keys'])==1 and
                        channel['keys'][0]['time']==0 and channel['keys'][0]['value']==[0.0]):
                    prior=static_morphs.get(value['node'])
                    if prior and prior['channels']==value['channels']:
                        morph_repeats.append(dict(node=value['node'],property='morph_weight',
                            resolution='identical static morph reset',assignments=[prior,value]))
                        continue
                    static_morphs[value['node']]=value
                bound.append(value)
            elif channel['property'].startswith('unresolved-'):
                gaps.append(dict(reason='unsupported animation encoding',node=track['node'],channel=channel))
            else:channels.append(channel)
        if channels:
            bound.append(dict(track,source_name=track['node'],node=targets[0],channels=channels))
    bound,uv_overwrites=resolve_identical_static_uv_assignments(nodes,bound)
    bound,overwrites=resolve_constant_transform_overwrites(nodes,bound)
    overwrites+=uv_overwrites+morph_repeats
    native.require(allow_incomplete or not gaps,'Actor clip has unsupported/unbound channels; development requires --allow-incomplete')
    native.require(bound,'No supported animation channels bind to this actor')
    scene['tracks']=bound
    scene['source_animation_overwrites']=overwrites
    if source_model is not None:scene['source_animation_bindings']=binding_evidence
    # HFAS duration is the playback contract (loader 22abb4 -> controller+64),
    # not max(key.time). Curves can retain editing/support keys beyond it.
    scene['motion_duration']=duration
    scene['source_sha256']['fas']=hashlib.sha256(data).hexdigest()
    scene['status']='partial native actor development; not a verified story/event replacement' if gaps else 'native actor clip; event binding and material fidelity not verified'
    scene['unresolved']['actor_animation']=gaps
    scene['unresolved']['animation_properties']=sorted({g['channel']['property'] for g in gaps if 'channel' in g})
    scene['unresolved']['control_bindings']=[dict(node=t['node'],slot=c['axis']) for t in bound for c in t['channels'] if c['property']=='control']
    scene['unresolved']['geometry_only']=False
    return scene


def character_descriptor(character):
    """Source 2a9bf8..2a9ca8: descriptor family and one-based local ID."""
    if type(character) is int:
        for family,(first,last) in enumerate(((1,304),(1001,1176),(2001,2250),(3001,3186),(4001,4299))):
            if first<=character<=last:return family+2,character-first+1
    raise native.FormatError('Unsupported event character class')


def character_component(resource,index,character,group,slot):
    from radiata_archive import member,unpack_asset,motion_bank
    family,local=character_descriptor(character)
    native.require(type(group) is int and 0<=group<9 and type(slot) is int and 0<=slot<=65535,'Invalid character component selector')
    descriptors=unpack_asset(member(index,family))
    payload=member(resource,group,member(descriptors,local*10))
    data=unpack_asset(member(payload,slot,member(descriptors,local*10+group+1)))
    return motion_bank(data) if group==3 else data


def event_bank(resource,index,character,bank_code):
    """Resolve source character bank selectors without scanning for FAS magic.

    0x2abcc0/0x2abcc4 split bank_code into group and member; 0x2a9d28
    selects character*10, and +group+1 selects its external member descriptor.
    Each character class has its own descriptor family and local ID range.
    """
    character_descriptor(character)
    native.require(type(bank_code) is int and 0<=bank_code<=65535 and bank_code>>10<9,'Invalid character bank code')
    group,slot=bank_code>>10,bank_code&1023
    return character_component(resource,index,character,group,slot)


def convert(model, clip=None, *, allow_incomplete=False):
    scene=native.extract(model,geometry_only=True)
    if clip:scene=bind_clip(scene,Path(clip).read_bytes(),allow_incomplete=allow_incomplete)
    return scene


def audit_bank(model, directory):
    """Validate an entire extracted bank without choosing motions for an event.

    A successful partial conversion is NOT a fully supported clip. The report
    preserves the excluded channel counts, names and source encodings, as well
    as outright failures. This is an offline capability gate, not a fallback
    which would let the runtime play incomplete source data unnoticed.
    """
    directory=Path(directory).resolve();paths=sorted(directory.rglob('*.fas'))
    native.require(0<len(paths)<=4096,'Empty or oversized actor animation bank')
    base=native.extract(model,geometry_only=True);rows=[]
    for path in paths:
        source=path.read_bytes()
        row=dict(source=path.relative_to(directory).as_posix(),source_sha256=hashlib.sha256(source).hexdigest())
        try:
            scene=bind_clip(base,source,allow_incomplete=True)
            binary=native.compile_scene(scene)
            channels=[c for t in scene['tracks'] for c in t['channels']]
            gaps=scene['unresolved']['actor_animation']
            row.update(status='partial' if gaps else 'converted',
                bound_channels=dict(collections.Counter(c['property'] for c in channels)),
                source_encodings=dict(collections.Counter(f"{c['source_type']:x}" for c in channels)),
                keys=sum(len(c['keys']) for c in channels),
                duration_ticks=max((k['time'] for c in channels for k in c['keys']),default=0),
                excluded_entries=len(gaps),gap_reasons=dict(collections.Counter(g['reason'] for g in gaps)),
                excluded_nodes=sorted({g.get('node',g.get('track',{}).get('node','')) for g in gaps}),
                excluded_encodings=dict(collections.Counter(f"{g['channel']['source_type']:x}" for g in gaps if 'channel' in g)),
                native_bytes=len(binary),native_sha256=hashlib.sha256(binary).hexdigest())
        except (ValueError,KeyError) as error:
            row.update(status='rejected',error=str(error))
        rows.append(row)
    return dict(format='radiata-native-actor-bank-audit-v1',
        scope='Offline conversion coverage only; no event selection, playback parity or completion claim',
        model_sha256=hashlib.sha256(Path(model).read_bytes()).hexdigest(),
        clips=len(rows),statuses=dict(collections.Counter(r['status'] for r in rows)),
        bound_keys=sum(r.get('keys',0) for r in rows),results=rows)
