"""Offline world-clock material bindings, shared by native map scenes.

Source 274660..2746ec registers WLD_ objects; 272604..272610 samples them
using the day clock, independently of the event clock. 2723a8..27241c and
27a5b0..27a5d0 use day ticks / 43563.0. AmbientColor is a map-level binding.
Unknown encodings remain in the geometry audit. Out-of-range policies not
yet characterized are represented by an explicit range guard, not guessed.
"""
import copy
import json
import math
import struct
from native_scene_assets import animation, require


def field_opacity(scene, owner, task_bank):
    """Compile map-init day tasks into clock curves, not permanent lights.

    A 04:03 task starts with the map. F0:09 selects a clock interval;
    4D:02/40000040 sets a named group's opacity with a transition duration.
    Unlike WLD material tracks these target EVA nodes by prefix.
    """
    from field_event_reader import commands
    from radiata_archive import member, members
    slots = members(task_bank)
    startup = list(commands(member(task_bank, 0)))
    for _, op, flags, _, words in startup:
        # 297 is a shared map service, not an entry in the local bank.
        if (op, flags) != (4, 3) or len(words) != 1 or not 256 <= words[0] < 297:
            continue
        require(words[0] in slots, 'Missing map environment task')
        task = list(commands(member(task_bank, words[0])))
        schedules = {}
        start = None
        for _, command, f, _, values in task:
            if (command, f) == (0xf0, 9):
                start = values[0] & 0x7ffff
            elif (command, f) == (0x4d, 2) and values[0] == 0x40000040:
                require(start is not None and len(values) == 7, 'Invalid map opacity task')
                name = struct.pack('<4I', *values[2:6]).split(b'\0')[0].decode('ascii')
                alpha, = struct.unpack('<f', struct.pack('<I', values[6]))
                require(name and 0 <= alpha <= 1 and start < 86400, 'Invalid map opacity channel')
                schedules.setdefault(name, []).append((start, values[1], alpha))
        for prefix, states in schedules.items():
            # One game second advances per simulation tick. Environment
            # measures phase in 1/43563 of a clock subframe.
            samples = []
            require(states[0][:2] == (0, 0), 'Incomplete map opacity schedule')
            for at, duration, alpha in states:
                if samples:
                    require(at >= samples[-1][0], 'Overlapping map opacity transitions')
                    if at > samples[-1][0]:
                        samples.append((at, samples[-1][1]))
                if duration:
                    samples.append((at + duration, alpha))
                elif not samples:
                    samples.append((at, alpha))
                else:
                    require(samples[-1][1] == alpha, 'Uncharacterized map opacity step')
            require(samples[-1][0] <= 86400 and samples[-1][1] == samples[0][1], 'Map opacity wrap')
            targets = [n for n in scene['nodes'] if n.get('source_name', n['name']).startswith(prefix)]
            require(targets, 'Map opacity target absent from scene')
            for node in targets:
                yield dict(owner=owner, node=owner+'/'+node['name'], property='opacity',
                           interpolation='linear', before='clamp', after='clamp',
                           keys=[dict(time=at*60/43563, value=[alpha], incoming=[0], outgoing=[0])
                                 for at,alpha in samples])


def static_ambient(scene,owner):
    """FSS scene block 4 supplies the map RGB when no AmbientColor track exists."""
    blocks=[b['words'] for b in scene.get('source_scene_blocks',[]) if b['tag']==4]
    if not blocks:return []
    require(len(blocks)==1 and len(blocks[0])>=3,'Ambiguous static map ambient')
    rgb=list(struct.unpack('<3f',struct.pack('<3I',*blocks[0][:3])))
    require(all(math.isfinite(c) and 0<=c<=4 for c in rgb),'Invalid static map ambient')
    return [dict(owner=owner,node='',property='ambient',interpolation='linear',before='clamp',after='clamp',
                 keys=[dict(time=0,value=rgb,incoming=[0.]*3,outgoing=[0.]*3)])]


def event_film_gate(scene,owner,event_camera,base_angle):
    """Adapt a shared event camera to one map, never the movement/battle rails.

    0x27a850 selects AnimCamNN, returning owner+0x100 if the map lacks it.
    0x27aaa8 calls 0x27af70 for that fallback camera: 0x27afa0..0x27afb4
    stores 0x3f32b8c2 (40 horizontal degrees) in +0x260. 0x1b4fe4 reads
    that angle to compute the focal length independently of scale and zoom.
    """
    cameras=[node['camera'] for node in scene['nodes'] if node.get('camera')
             and node.get('source_name',node['name'].split('@')[0])=='AnimCam01']
    require(len(cameras)<=1 and 0<base_angle<math.pi,'Ambiguous map event optics')
    angle=cameras[0]['fov_horizontal'] if cameras else math.radians(40.)
    require(0<angle<math.pi,'Invalid map event angle')
    if abs(base_angle-angle)<1e-6:return []
    gate=math.tan(angle/2)/math.tan(base_angle/2)
    return [dict(owner=owner,node=event_camera,property='film_gate',interpolation='linear',
                 before='clamp',after='clamp',keys=[dict(time=0,value=[gate],incoming=[0],outgoing=[0])])]


def material_curve(channel):
    kind=channel['source_type'];count=channel['source_key_count']
    require(kind in (0x46,0x49,0x4b),'Unconnected environment material encoding')
    binding=channel['source_binding_flags']
    require(binding==0x200 or (binding==0x201 and count==1),'Unconnected material binding')
    stride=48 if kind==0x46 else 8 if kind==0x49 else 16
    data=bytes.fromhex(channel['source_payload'])
    require(count>0 and len(data)==(count*stride+15)&~15,'Invalid material curve extent')
    keys=[]
    for i in range(count):
        raw=struct.unpack_from('<'+'f'*(stride//4),data,i*stride)
        if kind==0x46:key=dict(time=raw[3],value=list(raw[:3]),incoming=list(raw[4:7]),outgoing=list(raw[8:11]))
        else:key=dict(time=raw[0],value=[raw[1]],incoming=[raw[2] if stride==16 else 0.],outgoing=[raw[3] if stride==16 else 0.])
        require(math.isfinite(key['time']) and all(math.isfinite(v) for v in key['value']),'Nonfinite environment key')
        require(not keys or keys[-1]['time']<key['time'],'Non-increasing environment curve')
        for field,unused in (('incoming',i==0),('outgoing',i==count-1)):
            if not all(math.isfinite(v) for v in key[field]):
                require(unused,'Nonfinite active environment tangent');key[field]=[0.]*len(key['value'])
        keys.append(key)
    return dict(property='color' if kind==0x46 else 'opacity',source_flags=channel['source_flags'],
                interpolation='step' if kind==0x49 else 'hermite',keys=keys)


def bind_environment(scene,fas,owner,*,in_place=False):
    """Return scene with world color tracks removed, plus explicit bindings.

    Source object colors replace local tint; material colors multiply it.
    Restrict the former to white, non-inherited local tint until inherited
    object-color ownership has a native implementation. All current maps meet
    this condition. Never divide an evaluated color to undo an old curve.
    """
    if not in_place:
        scene=copy.deepcopy(scene)
    rows=[];removed=set();handled=[]
    names={}
    for i,n in enumerate(scene['nodes']):names.setdefault(n.get('source_name',n['name']),[]).append((i,n))
    source=animation(fas,retain_unsupported=True)
    repeated={}
    for track in source:
        ambient=track['node']=='AmbientColor'
        if not ambient and not track['node'].startswith('WLD_'):continue
        matches=names.get(track['node'],[])
        # Gate lights have repeated names on both sides of the street.
        # There is no ordering dependency when every instance is assigned
        # byte-equivalent curves. Never resolve a conflicting pair by order.
        if len(matches)>1:
            duplicates=[t for t in source if t['node']==track['node']]
            require(len(matches)==len(duplicates) and all(t==track for t in duplicates),
                    'Ambiguous environment node')
            count=repeated.get(track['node'],0)
            repeated[track['node']]=count+1
            matches=[matches[count]]
        for channel in track['channels']:
            kind=channel['source_type']
            if ambient:
                require(kind==0x4f,'Unconnected ambient channel');target='';curve=channel
            elif kind in (0x46,0x49,0x4b,0x27,0x2c):
                require(len(matches)==1,'Ambiguous environment node')
                index,node=matches[0];target=owner+'/'+node['name']
                if kind in (0x27,0x2c):
                    require(node['color']==[1,1,1,1] and not node.get('inherit_color',True) and
                        not any(n['parent']==index and n.get('inherit_color',True) for n in scene['nodes']),
                        'Inherited world object color requires a native owner')
                    removed.add((node['name'],kind));curve=channel
                else:curve=material_curve(channel)
            else:continue
            flags=curve['source_flags'];before=flags&255;after=(flags>>8)&255
            if before==after==5 and curve['keys'][0]['time']==0 and curve['keys'][-1]['time']>=119:
                # Spans the day and ends with a flat, matching midnight key.
                require(curve['keys'][0]['value']==curve['keys'][-1]['value'],'Unresolved sunlight wrap')
                before=after=0
            require(before in (0,1,2) and after in (0,1,2),'Unsupported world material extrapolation')
            rows.append(dict(owner=owner,node=target,property='ambient' if ambient else curve['property'],
                interpolation=curve['interpolation'],before={0:'clamp',1:'repeat',2:'bounded'}[before],
                after={0:'clamp',1:'repeat',2:'bounded'}[after],keys=curve['keys']))
            handled.append(dict(node=track['node'],source_type=kind))
    for track in scene['tracks']:
        track['channels']=[c for c in track['channels'] if (track['node'],c['source_type']) not in removed]
    scene['tracks']=[t for t in scene['tracks'] if t['channels']]
    if not any(r['property']=='ambient' for r in rows):
        rows.extend(static_ambient(scene,owner))
    scene['native_world_environment']=handled
    return scene,rows


def compile_environment(rows):
    optics=any(r['property']=='film_gate' for r in rows)
    lines=['RADIATA_SCENE_ENVIRONMENT_V2' if optics else 'RADIATA_SCENE_ENVIRONMENT_V1',str(len(rows))]
    properties={'color':0,'opacity':1,'ambient':2,'film_gate':3};policies={'clamp':0,'repeat':1,'bounded':2}
    for row in rows:
        keys=row['keys'];dimensions=1 if row['property'] in ('opacity','film_gate') else 3
        if row['property']=='film_gate':
            require(row['node'] and len(keys)==1 and row['before']==row['after']=='clamp'
                    and row['interpolation']=='linear' and len(keys[0]['value'])==1
                    and .25<=keys[0]['value'][0]<=4,'Invalid map film gate')
        require(bool(keys) and len(keys)<=100000,'Invalid world curve size')
        lines.append(f'{json.dumps(row["owner"])} {json.dumps(row["node"])} {properties[row["property"]]} '
                     f'{int(row["interpolation"]=="hermite")} {policies[row["before"]]} {policies[row["after"]]} {len(keys)}')
        for key in keys:
            values=[key['time']]
            for field in ('value','incoming','outgoing'):
                require(len(key[field])==dimensions,'Invalid world curve dimensions')
                values+=key[field]+[0.]*(3-dimensions)
            require(all(math.isfinite(v) for v in values),'Nonfinite world curve')
            lines.append(' '.join(format(v,'.9g') for v in values))
    return ('\n'.join(lines)+'\n').encode()
