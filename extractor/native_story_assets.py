"""Export typed event camera poses for native scene validation, offline only.

This is not a story executor: a chosen command is a spatial diagnostic, not a
claim that every preceding instruction is reachable. Unknown camera controls,
actors, timing, lighting and dialogue are NOT skipped to make a playable event.
The resulting scene uses the existing native camera/mesh/GPU handlers.
"""
import argparse
import copy
import hashlib
import json
import math
from pathlib import Path
import struct

from native_scene_assets import require, compile_scene


def world_backface_culling_safe(mesh):
    """Opt in non-planar world meshes with consistently front-wound surfaces.

    Some world meshes have reverse/mixed winding (including interior roof and
    wall decals). Preserve their two-sided rendering; do not erase them by
    applying one global rasterizer rule or rewrite authored triangle order.
    This is a conservative native policy, not a decoded source culling flag.
    """
    vertices=mesh['vertices'];indices=mesh['indices'];positive=False;plane=None
    for i in range(0,len(indices),3):
        a,b,c=(vertices[indices[i+j]] for j in range(3))
        u=[b[j]-a[j] for j in range(3)];v=[c[j]-a[j] for j in range(3)]
        cross=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]]
        normal=[a[j+3]+b[j+3]+c[j+3] for j in range(3)]
        magnitude=math.sqrt(sum(x*x for x in cross)*sum(x*x for x in normal))
        if magnitude<=1e-10:continue
        if plane is None:
            length=math.sqrt(sum(x*x for x in cross));plane=(a[:3],[x/length for x in cross])
        alignment=sum(x*y for x,y in zip(cross,normal))/magnitude
        if alignment < -1e-5:return False
        positive |= alignment > 1e-5
    # Flat sheets (decals, signs, etc.) can intentionally be viewed from either
    # side even when their supplied normals have only one direction.
    if not positive or plane is None:return False
    origin,normal=plane
    return any(abs(sum((v[j]-origin[j])*normal[j] for j in range(3)))>1e-3 for v in vertices)


def actor_name(word):
    require(type(word) is int and 0<=word<0x1000000,'Invalid explicit actor identity')
    return f'Actor/{word&65535}:{word>>16}'


def literal_actor_position(command):
    # 0x2d1320 -> point resolver 0x2ce100, mode4 -> 0x2ce348 reads XYZ.
    # Zero duration -> 0x28adb0 immediate placement. The high word selects
    # placement/collision policy and is retained; it is not a coordinate.
    words=command['operands']
    require(command['opcode']==0x30 and command['flags']==0x81 and len(words)==5 and words[1] in (0,65536),
            'Only explicit immediate actor placement is decoded')
    values=list(struct.unpack('<3f',struct.pack('<3I',*words[2:])))
    require(all(math.isfinite(x) and abs(x)<=1e8 for x in values),'Invalid actor position')
    return dict(actor=actor_name(words[0]),position=values,source_placement_policy=words[1]>>16)


def literal_actor_orientation_target(command):
    """Previously verified setup subset: settled yaw, NOT transition playback.

    Source duration is retained so callers cannot mistake this spatial helper
    for an implementation of the full actor rotation/aim controller.
    """
    words=command['operands']
    require(command['opcode']==0x2d and command['flags']==1 and len(words)==8 and words[1]==0x101c8,
            'Only the verified one-tick setup yaw target is decoded')
    values=list(struct.unpack('<6f',struct.pack('<6I',*words[2:])))
    require(all(math.isfinite(v) and abs(v)<=1e8 for v in values) and
            all(values[i]==0 for i in (0,1,2,3,5)), 'Unsupported actor orientation payload')
    return dict(actor=actor_name(words[0]),rotation=[0,values[4],0],source_duration_ticks=1)


def camera_zoom(command,baseline):
    """Verified instantaneous focal multiplier, not an angle multiplier.

    Getter279738/setter279c40 address camera+254. Projection1b4fd4..1b5024
    divides by tan(baseFov/2); animated lens timing remains unsupported here.
    """
    words=command['operands']
    require(command['opcode']==0x59 and command['flags']==0x30 and len(words)==2,
            'Unsupported camera focal control')
    zoom,duration=struct.unpack('<2f',struct.pack('<2I',*words))
    require(math.isfinite(baseline) and 0<baseline<math.pi and math.isfinite(zoom) and zoom>0 and duration==0,
            'Only finite positive instantaneous focal controls are decoded')
    return 2*math.atan(math.tan(baseline/2)/zoom)


def camera_parameter_command(command,camera):
    """0x2d5bc0 -> 0x2794d0: independent, script-owned scalar lens curves.

    Only the source zero-tangent policy is accepted. Missing/negative start
    captures the current property. A negative duration cancels its controller.
    Aperture/focus are retained as physical values, not baked into a fake FOV.
    """
    flags=command['flags'];words=command['operands'];prop=flags>>4;policy=flags&15
    require(command['opcode']==0x59 and 2<=prop<=7 and policy in (0,8) and len(words)==(3 if policy==8 else 2),
            'Unsupported scalar camera policy')
    values=list(struct.unpack('<'+'f'*len(words),struct.pack('<'+'I'*len(words),*words)))
    require(all(math.isfinite(v) and abs(v)<=1e8 for v in values),'Invalid camera property value')
    first=values[0] if policy==8 else -1.;target,duration=values[-2:]
    require(abs(duration)<=65535 and (duration<0 or duration==round(duration)), 'Uncertified fractional camera duration')
    if duration>=0:
        if prop in (2,3):require(target>0 and (first<0 or first>0), 'Nonpositive focal multiplier')
        if prop==5:require(0<target<math.pi and (first<0 or 0<first<math.pi), 'Invalid camera base angle')
        if prop==7:require(target>=0, 'Negative camera focus')
    explicit=first>=0 and duration>0
    return native_instruction('camera_parameter',camera,[prop-2,int(explicit)],
                              [target,duration,first if explicit else 0],batch=command.get('batch',True))


def camera_reset_command(command,camera):
    # 2d7530..7578 cancels the two eye/aim controllers, not scalar lenses.
    require(command['opcode']==0x51 and command['flags']==0 and not command['operands'],
            'Unsupported camera movement mode')
    return native_instruction('camera_reset',camera,batch=command.get('batch',True))


def camera_tween_command(command,camera,target):
    """Source 54 literal endpoint -> the same captured vector-path owner as 56.

    2d6a28 reads XYZ; 2d6e2c..60 rounds and stores signed16 coordinates and
    unsigned16 time, then calls 2795c0 with one delayed key. Do not retain
    fractional coordinates that the original explicitly quantizes.
    """
    require(command['opcode']==0x54 and command['flags'] in (0x40,0x41) and len(command['operands'])==4,
            'Unsupported camera tween mode')
    values=struct.unpack('<4f',struct.pack('<4I',*command['operands']))
    require(all(math.isfinite(v) for v in values),'Invalid camera tween value')
    # Opening values are integral; unverified source FPU rounding modes must
    # not leak into offline conversion of other events.
    require(all(v==round(v) for v in values),'Uncertified fractional camera endpoint')
    ticks,*point=map(int,values)
    require(0<=ticks<=65535 and all(-32768<=v<=32767 for v in point),'Camera tween exceeds source range')
    name=target if command['flags']&1 else camera
    if not ticks:return native_instruction('position',name,numbers=point,batch=command.get('batch',True))
    return native_instruction('position_keys',name,[1,1],[ticks,*point],batch=command.get('batch',True))


def native_story_camera(template):
    """Retain authored camera bounds; adaptive native clipping is node-owned."""
    return copy.deepcopy(template)


def compose_actor(scene, actor, identity, *, in_place=False, consume_actor=False):
    """Instance a native graph without merging same-named bones/materials.

    The wrapper receives event placement; authored root motion stays below it.
    All references (joints, parents, camera targets, tracks and emitters) are
    rebased once offline. The renderer still uses its existing immutable mesh
    buffers and per-actor clocks. Unresolved source features remain explicit.
    An importer that has finished all actor-local bindings can transfer its
    private actor into the staging scene. Its names and parents are rebased;
    callers retaining or reusing the original actor must use the default.
    """
    # Standalone packers own their staging scene and discard it on errors.
    # Avoid repeatedly copying every vertex of an already assembled world.
    require(not consume_actor or (in_place and scene is not actor),'Actor transfer needs a separate owned staging scene')
    result=scene if in_place else copy.deepcopy(scene)
    if not consume_actor:
        actor=copy.deepcopy(actor)
    require(identity and not any(n['name']==identity or n['name'].startswith(identity+'/') for n in result['nodes']),
            'Duplicate actor instance')
    names={n['name']:identity+'/'+n['name'] for n in actor['nodes']}
    require(len(names)==len(actor['nodes']),'Ambiguous actor node names')
    meshes={m['id']:identity+'/'+m['id'] for m in actor['meshes']}
    require(len(meshes)==len(actor['meshes']),'Ambiguous actor mesh IDs')
    root=len(result['nodes']);base=root+1
    result['nodes'].append(dict(name=identity,parent=-1,kind='actor',mesh='',visible=True,position=[0,0,0],rotation=[0,0,0,1],
        scale=[1,1,1],geometry_position=[0,0,0],geometry_rotation=[0,0,0,1],geometry_scale=[1,1,1],color=[1,1,1,1],inherit_color=False))
    for i,n in enumerate(actor['nodes']):
        require(-1<=n['parent']<i,'Invalid actor hierarchy')
        n['name']=names[n['name']];n['parent']=base+n['parent'] if n['parent']>=0 else root
        if n.get('mesh'):n['mesh']=meshes[n['mesh']]
        if 'mesh_source' in n:n['mesh_source']=names[n['mesh_source']]
        if n.get('camera'):
            require(0<=n['camera']['target']<len(actor['nodes']),'Actor camera target outside hierarchy')
            n['camera']['target']+=base
    for m in actor['meshes']:
        m['id']=meshes[m['id']]
        for bone in m.get('skin',{}).get('bones',[]):bone['node']=names[bone['node']]
        for shape in m.get('morphs',[]):shape['node']=names[shape['node']]
    for track in actor['tracks']:track['node']=names[track['node']]
    for emitter in actor.get('emitters',[]):
        emitter['node']=names[emitter['node']];emitter['id']=identity+'/'+emitter['id']
        if emitter.get('pool_owner_node'):emitter['pool_owner_node']=names[emitter['pool_owner_node']]
    for field in ('nodes','meshes','tracks','emitters'):result.setdefault(field,[]).extend(actor.get(field,[]))
    result.setdefault('unresolved',{}).setdefault('actor_instances',{})[identity]=actor.get('unresolved',{})
    return result


def native_instruction(op,name='',integers=(),numbers=(),batch=True):
    return dict(op=op,name=name,integers=list(integers),numbers=list(numbers),batch=batch,target=0)


def camera_commands(command,camera,target):
    pose=literal_camera_pose(command)
    return [native_instruction('position',camera,numbers=pose['position']),
            native_instruction('position',target,numbers=pose['target']),native_instruction('camera',camera,batch=command.get('batch',True))]


def camera_curve(command,initial=None):
    """Decode verified vector camera keys into the shared native Hermite type.

    Original 0x2d63a0/0x2795c0: signed XYZ and unsigned time, eight bytes per
    point. Policy zero initializes zero tangents (0x1d2aa0), then 0x2a8100
    solves interior tangents by chord lengths. Endpoints remain stationary.
    A delayed first key requires the actual current position from its owner.
    """
    words=command['operands']
    require(command['opcode']==0x56 and command['flags'] in (0,4,8,12,16,20,24,28) and 2<=len(words)<=254 and len(words)%2==0,
            'Camera curve requires verified vector policy')
    points=list(struct.iter_unpack('<hhhH',struct.pack('<'+'I'*len(words),*words)))
    keys=[dict(time=float(p[3]),value=list(p[:3]),incoming=[0,0,0],outgoing=[0,0,0]) for p in points]
    require(all(a['time']<b['time'] for a,b in zip(keys,keys[1:])),'Non-increasing camera path times')
    if keys[0]['time']:
        require(initial is not None and len(initial)==3 and all(math.isfinite(x) and abs(x)<=1e8 for x in initial),
                'Delayed camera path needs its current position')
        keys.insert(0,dict(time=0.,value=list(initial),incoming=[0,0,0],outgoing=[0,0,0]))
    #2799c8..e0 passes policy bits2/3 to the endpoint solver. Its entry
    #2a813c..40 returns without changing tangents for fewer than3 keys, so
    #these policies are genuinely identical for the2-key source segments.
    #Do not silently erase endpoint policy on a longer (or captured) path.
    require(not command['flags']&12 or len(keys)<3,'Unconnected camera endpoint tangent policy')
    solve_path_tangents(keys)
    return dict(property='position',axis=0,interpolation='hermite',before='clamp',after='clamp',keys=keys,
                source_camera_property=command['flags']>>4,source_command_offset=command.get('byte_offset'))


def solve_path_tangents(keys):
    """Source 2a8250/8388/8570..8800: stationary ends, chord-weighted interior.

    Source uses geometric lengths, not timestamp differences. Zero-length
    neighbours force a zero tangent. Values are normalized-segment deltas.
    """
    for key in keys:key['incoming']=key['outgoing']=[0.,0.,0.]
    for a,b,c in zip(keys,keys[1:],keys[2:]):
        before=[v-u for u,v in zip(a['value'],b['value'])]
        after=[v-u for u,v in zip(b['value'],c['value'])]
        x=math.sqrt(sum(v*v for v in before));y=math.sqrt(sum(v*v for v in after))
        if x and y:b['incoming']=b['outgoing']=[(u*y+v*x)/(x+y) for u,v in zip(before,after)]


def camera_path_command(command,camera,target,initial=None):
    """Launch a source curve on the reusable native placement clock.

    A script-owned path starts when requested, not at global scene tick zero.
    It remains independent of the selected actor's skeletal animation clock.
    """
    # A delayed path captures its owner's current LOCAL position at request
    # time. Do not invent an offline start or bake the global scene clock.
    words=command['operands']
    if command['opcode']==0x56 and command['flags'] in (0,16) and 2<=len(words)<=254 and len(words)%2==0:
        points=list(struct.iter_unpack('<hhhH',struct.pack('<'+'I'*len(words),*words)))
        if len(points)>2 or (points[0][3]>0 and initial is None):
            require(all(a[3]<b[3] for a,b in zip(points,points[1:])),'Non-increasing camera path times')
            return native_instruction('position_keys',target if command['flags'] else camera,
                [int(points[0][3]>0),1],[v for p in points for v in (p[3],*p[:3])],batch=command.get('batch',True))
    curve=camera_curve(command,initial);keys=curve['keys']
    name=target if curve['source_camera_property'] else camera
    if len(keys)==1:return native_instruction('position',name,numbers=keys[0]['value'],batch=command.get('batch',True))
    if len(keys)>2:return native_instruction('position_keys',name,[0,1],
        [v for k in keys for v in (k['time'],*k['value'])],batch=command.get('batch',True))
    return native_instruction('position_curve',name,numbers=keys[0]['value']+keys[1]['value']+[keys[1]['time']],batch=command.get('batch',True))


def dialogue_command(command,bank):
    # 0x2d9930 attaches event-local RMF (mode2), 0x2d9998 uses low16 message.
    words=command['operands']
    require(command['opcode']==0x89 and command['flags']==4 and len(words)==1 and 0<=words[0]<=65535,
            'Unsupported dialogue start context')
    require(any(m['id']==words[0] for m in bank['messages']),'Missing event dialogue page')
    return native_instruction('service','dialogue_start',[words[0]],batch=command.get('batch',True))


def literal_camera_pose(command):
    require(command['opcode']==0x52 and command['flags']==5 and len(command['operands'])==6,
            'Only explicit camera-and-target position commands are supported')
    # Original Command_52 (0x2d6f10): mode 1 calls SetPos on the selected
    # camera (+0x10); flag 4 calls SetPos on its selected target (+0x14).
    # The six source words are FLOATS, not compressed coordinates or angles.
    values=list(struct.unpack('<6f',struct.pack('<6I',*command['operands'])))
    require(all(math.isfinite(x) and abs(x)<=1e8 for x in values),'Invalid event camera position')
    require(sum((a-b)**2 for a,b in zip(values[:3],values[3:]))>1e-8,'Coincident event camera and target')
    return {'position':values[:3],'target':values[3:]}


def camera_snapshot(scene, command, template):
    require(scene.get('format')=='radiata-native-scene-v1','Unsupported native scene')
    matches=[n for n in scene['nodes'] if n['name']==template and n.get('camera')]
    require(len(matches)==1,'A unique extracted lens template is required')
    pose=literal_camera_pose(command);result=copy.deepcopy(scene)
    name=f"EventCamera@{command['byte_offset']}"
    require(not any(n['name'] in (name,name+'Target') for n in result['nodes']),'Camera snapshot already exists')
    target_index=len(result['nodes'])+1
    common=dict(parent=-1,visible=True,rotation=[0,0,0,1],scale=[1,1,1],geometry_rotation=[0,0,0,1],
                geometry_position=[0,0,0],geometry_scale=[1,1,1],color=[1,1,1,1],inherit_color=False,mesh='')
    camera=dict(matches[0]['camera'],target=target_index)
    result['nodes'].append(dict(common,name=name,kind='camera',position=pose['position'],camera=camera))
    result['nodes'].append(dict(common,name=name+'Target',kind='target',position=pose['target']))
    result['status']='development geometry with source event camera placement; NOT story playback'
    result['unresolved']['event_execution']=True
    result['unresolved']['event_lens_controls']=True
    result['event_camera_diagnostic']={
        'source_command_offset':command['byte_offset'],'camera':name,'lens_template':template,
        'scope':'Literal source placement only. Lens remains the extracted RMAC template; event lens/timing/actors are not applied.',
        **pose}
    return result


def export(scene_path, inventory_path, offset, template, output):
    require(not output.exists(),'Use a fresh diagnostic output directory')
    inventory=json.loads(inventory_path.read_text())
    require(inventory.get('format')=='radiata.story-inventory.v1','Unsupported event inventory')
    commands=[c for c in inventory['instructions'] if c['byte_offset']==offset]
    require(len(commands)==1,'Camera command offset absent or ambiguous')
    result=camera_snapshot(json.loads(scene_path.read_text()),commands[0],template)
    result['event_camera_diagnostic']['event_sha256']=inventory['source_sha256']
    packed=compile_scene(result)
    output.mkdir(parents=True)
    (output/'scene.json').write_text(json.dumps(result,indent=2)+'\n')
    (output/'scene.rscene').write_bytes(packed)
    report={'camera':result['event_camera_diagnostic'],'scene_sha256':hashlib.sha256(packed).hexdigest(),
            'meshes':len(result['meshes']),'nodes':len(result['nodes']),'runtime_uses_evd':False}
    (output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    return report
