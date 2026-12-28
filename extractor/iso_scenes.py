"""Disc-backed scene, camera, locomotion support and field geometry recipes."""
import json
import struct
from pathlib import Path
from iso_source import Disc
from extract_radiata_resources import character_resource_id
from native_actor_assets import character_component, bind_clip
from native_scene_assets import extract_bytes, compile_scene, bind_world_particles
from native_story_assets import compose_actor, native_story_camera, world_backface_culling_safe
from native_environment_assets import bind_environment, compile_environment, event_film_gate, static_ambient
from native_dynamics_assets import bind_dynamics, compile_dynamics
from native_face_assets import bind as bind_face, compile_faces
from native_aim import bind as bind_aim, compile_aim
from native_shadow_assets import compile_shadows
from export_native_field_scene import root, actor_name, catalog
from export_native_field_mesh import export as compile_mesh
from story_event_reader import inventory
from radiata_archive import member, unpack_asset

# Instance identities exposed to the field scheduler. The compiler validates
# this projection against the actual entry tasks before emitting any models.
ROAD_ACTORS = {
    1009: (100,101,102,103,104,105), 1019: (100,101,102,103), 1020: (100,101), 1024: (100,),
    1030: (100,101,102), 1035: (100,102), 1036: (100,101), 1037: (100,101),
    1042: (100,101), 1046: (100,104,105), 1057: (101,103), 1120: (102,),
    1136: (100,101,102), 1156: (100,101),
}
ROAD_ACTORS.update({1020:(100,101,102,103),1022:(100,101,102),1072:(100,101,102),
                    1073:(100,101,102,103),1167:(100,101,102)})
ROAD_ACTORS.update({1120:(100,101,102),1057:(100,101,102,103),1031:(100,101),1156:(100,101,102)})
# Dova 13 exit 3 leads to 46, with its own task-99 instance numbers.
for actor, extra in {1031:(102,103), 1120:(104,105,106,107), 1030:(103,),
                     1047:(102,), 1009:(106,107), 1046:(101,)}.items():
    ROAD_ACTORS[actor] = (*ROAD_ACTORS.get(actor, ()), *extra)
# The Cuatour and Elf Region task-99 programs share some identities with
# earlier roads. Bind the union once, keeping holes in the instance numbers.
for actor, instances in {
    1003:(100,101),1005:(100,),1015:(100,101,102,103,107,109),1019:(104,),
    1023:(100,101,102,105,108,109),1036:range(102,108),1037:(102,),
    1053:range(100,103),1106:range(100,107),1107:range(100,103),
    1124:range(100,103),1125:(*range(100,113),116,120,124,128,132,136,140,142),
    1159:(100,101),
}.items():
    ROAD_ACTORS[actor] = (*ROAD_ACTORS.get(actor, ()), *instances)
ROAD_CAST = [(number | instance << 16, 1) for number, instances in ROAD_ACTORS.items()
             for instance in instances]
# Schedule owners are separate from the map-local RCP population. Validate
# this set against resource 185 (default itineraries) in the scene compiler.
ROAD_RESIDENTS = [(a,1) for a in (16,123,137,138,139,164,168,169,170,172,173,174,176,281,294,296,297)]
# The merchant uses the field conversation/collision handler, not a second
# permanently running population node. A worker's prop needs a separate
# scene instance even if two workers carry the same item at the same time.
ROAD_VENDORS = [(304,1)]
EARTH_CAST = [(a,1) for a in (*range(163,177),263) if (a,1) not in ROAD_RESIDENTS]
EARTH_SPEAKERS = [(202,1),(210,1),(211,1),(160,1)]
# Event-only rigs, never speakers, residents or wandering field contacts.
# Carried props are inactive between events. 501/4 loads model 2072:1
# once and transfers that same instance between two right-hand sockets.
EARTH_PROPS = [(1083,39),(1083 | 1 << 16,39),(1149,1),(2236,1),(2212,1),(2072,1)]
EARTH_MAPS = (*range(21,41), *range(440,468))
ROAD_TOOLS = [(3154,1), (3154 | 1 << 16,1), (3155,1), (3131,1), (3043 | 100 << 16,1),
              *((2014 | i << 16,1) for i in range(100,105)),
              *((p | 100 << 16,1) for p in (2001,2002,2017,2036,2096,2097)),
              *((2011 | i << 16,1) for i in range(100,104)),
              *((2012 | i << 16,1) for i in range(100,103))]
ROAD_ROSTER = [(1,3),(2,1),(3,1),(68,1)]
# Include optional contact reinforcements: Dova's mixed groups roll a
# third Bubu separately from the first two guaranteed fighters.
ROAD_SLOTS = {1008:4, 1009:3, 1019:4, 1020:4, 1037:4, 1042:3, 1046:1, 1057:2, 1136:3, 1156:4}
ROAD_SLOTS.update({1012:2,1020:5,1022:8,1072:4,1073:4,1167:4})
ROAD_SLOTS.update({1003:5,1015:2,1021:1,1023:10,1053:4,1054:1,1159:4})
ROAD_ENEMIES = [(a | (100+i)<<16, {1008:3,1012:7}.get(a,1))
                for a,count in ROAD_SLOTS.items() for i in range(count)]
# Event rosters have no field patrol. Keep task-99 coverage independent
# from the cinematic setups validated by iso_mine_events.battles().
EVENT_ENEMIES = [(1083 | (100+i)<<16,39) for i in range(2)] + [
    (actor | 100<<16,1) for actor in (160,1149,202,210,211)]

# A resident duel swaps the *whole* battle scene. Do not burden each field
# encounter with these rigs. iso_mission_visual checks these bindings against
# the selected resident tasks, arena selectors and bootstrap mount records.
DUEL_ACTORS = (16,68,123,137,138,139,*range(163,177),263,281,294,297,304,1063,1064)
DUEL_ENEMIES = [(a | (100+i)<<16,1) for a in DUEL_ACTORS
                for i in range({1063:2,1064:3}.get(a,1))]
DUEL_PROPS = [(a | (100+i)<<16,1) for a, count in
              ((3084,1),(3131,1),(3132,1),(3133,9),(3152,8),(3154,2),
               (3155,1),(3165,1),(3166,2),(3169,1)) for i in range(count)]
BATTLE_GROUPS = ('RoadBattle','Duel')

# Map order, actor instances, initial inactive actors, camera template.
# The native compiler gives scene-local references their original stable order.
GROUPS = {
    'Opening': ([6,160,310,312,384,548,135],
                [(1,1,43),(3,3),(6,1,5),(7,1),(28,1),(103,1),(128,1),(143,1),
                 (145,1),(147,1),(157,1),(280,1),(300,1),(1064,1),(2074,1),
                 (3176,1),(3186,1),(68712,1)], set(), 384),
    'Precombat': ([135], [(1,1),(2,1),(3,3),(90,1),(92,1),(3001,1),(3042,1),(3164,1)],
                  {3164}, 135),
    'Postcombat': ([135,384], [(1,1),(2,3),(3,3),(6,1,5),(7,1),(28,1,3),(90,1),
                    (92,1),(103,1),(128,1,3),(143,1),(300,1),(1064,1),(3001,1),(3164,1)],
                   {3001,3164}, 135),
    'Trainee': ([163,165,203,219,164,166,172,205,206,170,171,385,180,387,384,
                 207,210,382,181,386,208,209,211,212,213,217,135],
                [(1,1,3),(96,1),(100,1),(6555726,1),(6554664,1),(299,1),(6685736,1)],
                {6555726,6554664,6685736,299}, 163),
    'Meeting': ([386,182], [(1,3),(2,3),(3,1),(6554664,1)], {2,3,6554664}, 182),
    'Training': ([388], [(1,3),(2,1),(6554739,1),(6620275,1),(3001,1),(3024,1),
                         (6557614,1),(6623150,1)],
                 {6554739,6620275,6557614,6623150}, 388),
    'Departure': ([160,501,169,500], [(1,3),(2,1),(3,1),(68,1),(89,5),(90,1),(93,1),(4001,1)],
                  {1,2,3,68,89,90,93,4001}, 160),
    'Escort': ([500,501,8,1,10,3,49,20,7], [(1,3),(2,1),(3,1),(68,1),(93,3),(96,3),(6621262,3),*ROAD_CAST,*ROAD_RESIDENTS,*ROAD_VENDORS,*ROAD_TOOLS],
               {1,2,3,68,93,96,6621262,*(actor for actor, _ in ROAD_CAST + ROAD_RESIDENTS + ROAD_VENDORS + ROAD_TOOLS)}, 500),
    'Arrival': ([49], [(1,3),(6553602,1),(6553603,1),(6553668,1)],
                {1,6553602,6553603,6553668}, 49),
    'Gate': ([49,20], [(1,3),(6553602,1),(6553603,1),(6553668,1),(6619312,1),(3,1)],
             {1,6553602,6553603,6553668,6619312,3}, 49),
    'Summons': ([163,386,182,819,60], [(1,3),(100,1),(2,3,1),(3,1)], {1,100,2,3}, 163),
    'Helencia': ([60,315,314,55], [(1,3),(2,1),(3,1),(1064,1),(66600,1),
                                 (93,3),(96,3),(2229,1)], {1,2,3,1064,66600,93,96,2229}, 60),
    'ElfBorder': ([248], [(1,3),(2,1),(3,1),(8,1),(2211,1)], {1,2,3,8,2211}, 248),
    'RoadBattle': ([9,494,57,15,16,18,12,58,69,255], [*ROAD_ROSTER,*ROAD_ENEMIES,*EVENT_ENEMIES,(3001,1),(3024,1),(3044,1)],
                   {a for a, _ in ROAD_ENEMIES+EVENT_ENEMIES}, 9),
    'Duel': ([19,388,9,494,16,18], [*ROAD_ROSTER,*DUEL_ENEMIES,*DUEL_PROPS,(3001,1),(3024,1),(3044,1)],
             {a for a, _ in DUEL_ENEMIES+DUEL_PROPS}, 388),
}
SUPPORT = ('models','shadows','faces','aim','dynamics','environment')
FIELD_MAPS = tuple(area for area in GROUPS['Escort'][0] if area != 501)
RETURN_FIELDS = (13,546,160,173)
REPORT_FIELDS = (144,146,140,142,149,156,162,184,169,174)
SIDE_FIELDS = (46,)
SUMMONS_FIELDS = (60,55,67,248,314,68,63)
ROAD_MAPS = FIELD_MAPS + tuple(range(440,468)) + (13,) + SIDE_FIELDS + SUMMONS_FIELDS
WALKABLE_MAPS = FIELD_MAPS + EARTH_MAPS + RETURN_FIELDS + SIDE_FIELDS + REPORT_FIELDS + SUMMONS_FIELDS
GROUPS['Escort'][0].extend(EARTH_MAPS)
GROUPS['Escort'][0].extend((*RETURN_FIELDS,41,*SIDE_FIELDS))
GROUPS['Escort'][0].extend(REPORT_FIELDS)
GROUPS['Escort'][0].extend(SUMMONS_FIELDS)
GROUPS['Escort'][1].extend(EARTH_CAST)
GROUPS['Escort'][2].update(actor for actor, _ in EARTH_CAST)
GROUPS['Escort'][1].extend(EARTH_SPEAKERS)
GROUPS['Escort'][2].update(actor for actor, _ in EARTH_SPEAKERS)
GROUPS['Escort'][1].extend(EARTH_PROPS)
GROUPS['Escort'][2].update(actor for actor, _ in EARTH_PROPS)
GROUPS['Escort'][1].append((2126 | 102 << 16,1))
GROUPS['Escort'][2].add(2126 | 102 << 16)
LANDMARKS = [(2215 | 100 << 16,1)]
RETURN_CAST = [(1017,1),(2083,1),(270,1),(271,1)]
AMBUSH_PROPS = [(2055,1),(3044,1),(4100,1),(4020,1),(4020 | 1<<16,1)]
RETURN_CAST.extend(AMBUSH_PROPS)
REPORT_SPEAKERS = [(90,1),(1064 | 102<<16,1)]
SUMMONS_SPEAKERS = [(8,1)]
RETURN_CAST.extend([*REPORT_SPEAKERS,(4013 | 9<<16,1),*SUMMONS_SPEAKERS])
GROUPS['Escort'][1].extend(LANDMARKS + RETURN_CAST)
GROUPS['Escort'][2].update(actor for actor,_ in LANDMARKS + RETURN_CAST)
MISSION = {'Departure': (500, (8, 10, 9)), 'Escort': (501, (1,)),
           'Arrival': (501, (2,)), 'Gate': (501, (3,)),
           'Summons': (502, (1,2)), 'Helencia': (502, (3,4)), 'ElfBorder': (502, (5,))}


FIELD = {'Config/field-kicks.txt', 'Config/field-163-occlusion.txt', 'Config/field-209-occlusion.txt'}


def recipes():
    yield from FIELD
    yield 'Scenes/Locations/map-0388/scene.rscene'
    for actor in (1,6,7):
        yield f'Scenes/Actors/actor-{actor:04d}.rscene'
    for effect in ('Knock','Contact','Find'):
        yield f'Scenes/Trainee/Effects/{effect}.rscene'
    for group in GROUPS:
        yield f'Scenes/{group}/scene.rscene'
        for suffix in SUPPORT:
            yield f'Config/{group.lower()}-{suffix}.txt'
    for bg in dict.fromkeys((*GROUPS['Trainee'][0], *WALKABLE_MAPS)):
        yield f'Config/field-{bg}-mesh.txt'


def model(disc,index,actor,variant):
    identity = actor & 65535
    raw = disc.resource(character_resource_id(identity))
    return character_component(raw,index,identity,0,variant)


def inherited_models(disc, file, event):
    """Party members on the road are map residents prior to these EVDs."""
    if file==502 and event in (1,3,5):
        # The first idle precedes the bank load for the current leader.
        # Followers and the two guard instances have explicit loads.
        from iso_mission_script import mission_commands
        from iso_dialogue import events
        from native_scene_assets import require
        packet=unpack_asset(member(events(disc,disc.resource(5),file),event))
        rows=mission_commands(member(packet,0),event,file)
        idle=next(r for r in rows if r['opcode']==0x23)
        load=next(r for r in rows if r['opcode']==0x20)
        require(idle['operands']==[9900,1,1] and idle['byte_offset']<load['byte_offset']
                and load['operands'][:2]==[9900,33], 'Unexpected incoming leader')
        return {1:load['operands'][2]&255}
    if (file,event)==(501,22):
        from iso_caravan import source,owner
        from native_scene_assets import require
        rows,_=source(disc,9)
        require(rows[-2][1:]==(1,1,[22]),'Missing gate party transfer')
        inherited={owner(w[0]):w[2]&255 for _,op,f,w in rows if (op,f)==(32,1)
                   and w[1]&1 and owner(w[0]) in (1,2,3,68)}
        require(inherited==dict(ROAD_ROSTER),'Changed arrival party')
        return inherited
    if file != 501 or event not in (2, 3):
        return {}
    from field_event_reader import commands
    from native_scene_assets import require
    task = member(unpack_asset(member(disc.resource(49 + 206), 2)), 99)
    selected = {w[0]: w[2] & 255 for pc, op, f, _, w in commands(task)
                if (op, f) == (0x20, 1) and 124 <= pc <= (156 if event == 2 else 172)}
    group = 'Arrival' if event == 2 else 'Gate'
    expected = {a: m for a, m in GROUPS[group][1] if a >> 16}
    require(selected == expected, 'Changed road party models')
    selected[1] = dict(GROUPS['Escort'][1])[1]
    return selected


def field_cast(disc):
    from iso_road_encounters import spawns
    return {(actor, model) for _, actor, model, *_ in spawns(disc)}


def geometry(temp,data,identity,*,field_sides=False):
    return extract_bytes(data,identity,geometry_only=True,field_sides=field_sides)


def bind_field_instances(scene):
    """Resolve FSS mesh references without changing the placement hierarchy.

    An instance's resource cursor can point at the next, unrelated FPS.
    The source node at +0x18 owns the mesh and skin, not its placement.
    """
    from native_scene_assets import require
    nodes = scene['nodes']
    for i, node in enumerate(nodes):
        if node['source_flags'] >> 24 != 1:
            continue
        seen = {i}
        owner = node
        while source := owner['source_render_words'][2]:
            require(0 < source < len(nodes) and source not in seen,
                    f'Invalid map mesh source {i} -> {source}')
            seen.add(source)
            owner = nodes[source]
            require(owner['source_flags'] >> 24 == 1, 'Map instance references a non-mesh')
        if owner is not node:
            require(owner['mesh'], 'Map instance source has no geometry')
            node.update(mesh=owner['mesh'], mesh_source=owner['name'])


def bind_field_detail(scene, data):
    """Bind the ordered near/far variants of static PRGL scenery groups.

    FSS type 8 has its own geometry offset and inherits the group pivot.
    World detail selection draws a single member per camera, not both.
    """
    from native_scene_assets import require
    nodes = scene['nodes']
    meshes = {m['source_offset']: m for m in scene['meshes']}
    groups = {}
    for i,n in enumerate(nodes):
        if n['source_flags'] >> 24 == 8:
            groups.setdefault(n['parent'], []).append(i)
    for parent,children in groups.items():
        require(0 <= parent < children[0], 'Invalid field detail hierarchy')
        owner = nodes[parent]
        p = owner['source_resource_offset']
        require(len(children)==2 and owner['source_flags'] >> 24 == 7 and data[p:p+4] == b'PRGL'
                and len(children) == struct.unpack_from('<I',data,p+16)[0]
                and len(children) == (owner['source_flags'] & 65535)
                and struct.unpack_from('<f',data,p+20)[0] == 0.5, 'Unknown field detail group')
        for level,index in enumerate(children,1):
            node = nodes[index]
            mesh = meshes.get(node['source_resource_offset'])
            require(node.get('source_name') == f'LOD{level:02d}' and mesh is not None
                    and not mesh.get('skin') and not mesh.get('morphs') and not node.get('mesh'),
                    'Unresolved field detail level')
            node.update(kind='mesh',mesh=mesh['id'])


def split_uv_layers(scene, clip):
    """Make a second animated draw for surfaces with independent texture scroll."""
    from native_scene_assets import animation, require
    tracks = None
    for mesh in list(scene['meshes']):
        groups = mesh.get('submeshes', [])
        if not any(g.get('uv_bank') for g in groups):
            continue
        require([g.get('uv_bank', 0) for g in groups] == [0, 1] and
                'skin' not in mesh and 'morphs' not in mesh, 'Unsupported layered UV surface')
        owner, = [n for n in scene['nodes'] if n['mesh'] == mesh['id']]
        if tracks is None:
            tracks = animation(clip, retain_unsupported=True, secondary_uv=True)
        source, = [t for t in tracks if t['node'] == owner['source_name']]
        channels = [c for c in source['channels'] if c['property']=='uv_offset' and
                    c['source_flags'] >> 24 in (0x70, 0x71)]
        require(channels and all(t['node'] != owner['name'] or all(c['property']=='uv_offset'
                for c in t['channels']) for t in scene['tracks']), 'Unresolved UV layer transform')
        secondary = dict(mesh, id=mesh['id']+'-uv1')
        indices = mesh['indices']
        for layer, group in zip((mesh, secondary), groups):
            first = group['first_index']
            layer['indices'] = indices[first:first+group['index_count']]
            layer['texture'] = group['texture']
            if 'authored_sides' in group:layer['authored_sides']=group['authored_sides']
            layer['material'] = dict(mesh['material'], blend=group.get('blend',mesh['material']['blend']))
            layer.pop('submeshes')
        node = dict(owner, name=owner['source_name']+'-uv1@'+str(len(scene['nodes'])),
                    mesh=secondary['id'])
        scene['meshes'].append(secondary)
        scene['nodes'].append(node)
        scene['tracks'].append(dict(node=node['name'], channels=channels))


def append_cast(scene, disc, index, temp, name, cast, inactive):
    """Bind actors identically for a whole level or an on-demand party pack."""
    nodes = scene['nodes']
    models, dynamics, faces, aims = [], [], [], []
    for actor,*variants in cast:
        key = actor_name(actor)
        parent = len(nodes)
        nodes.append(dict(root(key),visible=actor not in inactive))
        for variant in variants:
            raw = model(disc,index,actor,variant)
            header, data = (unpack_asset(member(raw,i)) for i in (0,1))
            identity = f'{key}/Model/{variant}'
            token = f'actor-{actor:05d}-model-{variant:02d}/member-0001/decoded-0000'
            base = geometry(temp,data,token)
            if name in ('Opening','Precombat'):
                base['nodes'][0]['geometry_scale']=[0,0,0]
            if name=='Trainee' and any(n['kind']=='emitter' for n in base['nodes']):
                base['emitters'], _ = bind_world_particles(data,base,token)
            if (name in ('Training',*BATTLE_GROUPS) or name in MISSION) and any(n['kind']=='emitter' for n in base['nodes']):
                base['emitters'], _ = bind_world_particles(data,base,token,allow_radial_sprites=True,
                    allow_point_sway=name=='Escort',actor_sprites=name in BATTLE_GROUPS or
                    (name=='Escort' and (actor,variant) in EARTH_PROPS+AMBUSH_PROPS))
            # Resolve all local names before the owned geometry moves into
            # the combined graph. Avoid copying vertex and morph arrays.
            dynamics += bind_dynamics(data,base,identity)
            if header[9]&128:
                faces.append(bind_face(header,base,identity))
            if any(n.get('source_name',n['name'])=='LOOK' for n in base['nodes']):
                aims.append(bind_aim(header,base,identity))
            pos = len(nodes)
            compose_actor(scene,base,identity,in_place=True,consume_actor=True)
            nodes[pos]['parent'] = parent
            models.append(f'"{key}" {variant} "{identity}"')
    return models, dynamics, faces, aims


def complete_map_euler(base):
    """Complete sparse map rotation tracks only when missing axes are known.

    Example: both EVA_OR_mmin04/05 in field 315 have an animated X axis
    and an identity FSS basis. Native Euler curves replace the whole basis.
    Nonidentity binds still need a validated decomposition before export.
    """
    nodes={n['name']:n for n in base['nodes']}
    for track in base['tracks']:
        axes=[c['axis'] for c in track['channels'] if c['property']=='rotation']
        if not axes or len(axes)>=3:
            continue
        if (nodes[track['node']]['rotation'] not in ([0,0,0,1],[0,0,0,-1]) or
                len(set(axes))!=len(axes) or not set(axes)<={0,1,2}):
            raise ValueError(f"Unresolved partial map rotation: {track['node']}")
        for axis in sorted({0,1,2}-set(axes)):
            track['channels'].append(dict(property='rotation',axis=axis,interpolation='step',
                before='clamp',after='clamp',keys=[dict(time=0,value=[0],incoming=[0],outgoing=[0])]))


def story(disc, index, temp, name):
    maps, cast, inactive, lens = GROUPS[name]
    if name == 'Escort':
        field_cast(disc)
    scene = dict(format='radiata-native-scene-v1',ticks_per_second=60,
                 nodes=[],meshes=[],tracks=[],emitters=[])
    nodes = scene['nodes']
    backgrounds, curves, models, dynamics, faces, aims = {}, [], [], [], [], []
    for bg in maps:
        raw = disc.resource(bg+206)
        key = f'Map/{bg}'
        prefix = 'file-0341' if bg==135 and name!='Trainee' else f'map-{bg:04d}'
        token = prefix+'/member-0003/decoded-0000'
        data = backgrounds[key] = unpack_asset(member(raw,3))
        clip = unpack_asset(member(raw,4))
        if name in BATTLE_GROUPS and bg in (12,16,18):
            # Mine arena camera records end with unreferenced identity
            # quaternions after the HFAS record, outside its byte count.
            from native_scene_assets import require,u32
            footer=u32(clip,12)
            end=footer+16+u32(clip,footer+4)
            require(clip[footer:footer+4]==b'HFAS' and
                    clip[end:]==bytes.fromhex('0000000000000080000000000000803f')*(2 if bg in (12,16) else 1),
                    'Unexpected mine animation trailer')
            clip=clip[:end]
        base = geometry(temp,data,token,field_sides=name in ('Trainee','Escort','Summons','Helencia','ElfBorder'))
        if name=='RoadBattle' and bg==12:
            # This stage's only animation is four independent world-clock
            # opacity curves. bind_environment owns all four, not bind_clip.
            from native_scene_assets import animation,require
            tracks=animation(clip,retain_unsupported=True)
            require(len(tracks)==4 and all(t['node'].startswith('WLD_') and
                    [c['source_type'] for c in t['channels']]==[0x4b] for t in tracks),
                    'Unexpected mine arena animation')
        else:
            base=bind_clip(base,clip,allow_incomplete=True,in_place=True)
        bind_field_instances(base)
        if name in ('Escort','Gate','Summons','Helencia','ElfBorder') and bg in WALKABLE_MAPS:
            bind_field_detail(base,data)
        # Map 466 has a detached construction helper with NaN in both
        # the FSS bind and the FAS static translation. Quarantine only
        # the malformed leaf; a non-finite parent must still fail export.
        if bg == 466:
            import math
            from native_scene_assets import require
            leaf = base['nodes'][1]
            require(leaf['name']=='Cylinder02@1' and all(math.isnan(v) for v in leaf['position'])
                    and not any(n['parent']==1 for n in base['nodes']), 'Changed unplaced mine leaf')
            leaf.update(position=[0.,0.,0.],visible=False)
        if name == 'Training' or (name == 'Duel' and bg == 388):
            # Arena ambient lives on the FSS, not a day-clock animation.
            channels = static_ambient(base,key)
        else:
            base, channels = bind_environment(base,clip,key,in_place=True)
        complete_map_euler(base)
        if name == 'Escort' and bg in WALKABLE_MAPS:
            from native_environment_assets import field_opacity
            channels.extend(field_opacity(base, key, unpack_asset(member(raw, 2))))
        curves += channels
        if name in MISSION or (name in BATTLE_GROUPS and bg!=388):
            split_uv_layers(base,clip)
            base['emitters'], _ = bind_world_particles(data,base,token,mesh_births=True,
                                                        allow_radial_sprites=True)
        if name not in ('Trainee', 'Training', *BATTLE_GROUPS):
            curves += event_film_gate(base,key,'StoryCamera',.5829135775566101)
            base['nodes'][0]['geometry_scale']=[0,0,0]
        if bg == 312:
            # Preserve the published map 312 world-layer track selection.
            base['tracks'] = [t for t in base['tracks'] if t['node']!='WLD_WL01@69']
        if bg in (6,388):
            base['emitters'], _ = bind_world_particles(data,base,token)
            if bg == 6 and (len(base['emitters']) != 3 or
                            any(e['source_alpha'] != 0x48 for e in base['emitters'])):
                raise ValueError('Changed fire sprite material')
        if bg == 165:
            tasks = member(unpack_asset(member(raw,2)),0)
            for cmd in inventory(tasks)['instructions']:
                if cmd['opcode']==0x47 and cmd['flags']==0x43:
                    hide = struct.pack('<4I',*cmd['operands']).split(b'\0')[0].decode('ascii')
                    for n in base['nodes']:
                        if n.get('source_name',n['name']).startswith(hide):
                            n['visible']=False
        if bg == lens:
            camera = 'BttlCam01' if name in ('Training', *BATTLE_GROUPS) else 'RailCam01'
            template = next(n['camera'].copy() for n in base['nodes'] if n.get('source_name',n['name'])==camera)
        pos = len(nodes)
        compose_actor(scene,base,key,in_place=True,consume_actor=True)
        nodes[pos]['visible'] = name == 'Training' or (name in BATTLE_GROUPS and bg==lens)

    models, dynamics, faces, aims = append_cast(scene,disc,index,temp,name,cast,inactive)
    if name == 'Training':
        from iso_training_visual import apply_effect_scales
        apply_effect_scales(disc,scene)
    nodes.extend([dict(root('StoryCamera'),kind='camera',fit_skeletal_near_plane=True,
                       camera=dict(native_story_camera(template),target=len(nodes)+1)),
                  dict(root('StoryAim'),kind='target')])
    for mesh in scene['meshes']:
        if mesh['id'].startswith('Map/') and name!='Precombat':
            mesh['material']['cull_back'] = mesh['id'].startswith(('Map/6/', 'Map/388/')) and world_backface_culling_safe(mesh)
        # Preserve the released alpha/depth policy for these translucent sheets.
        if mesh['id'] in ('Map/310/mesh-00126500','Map/310/mesh-00137300','Map/310/mesh-0023d950'):
            mesh['material']['blend']='alpha'
        mesh['material']['depth_write'] = mesh['material']['blend']=='opaque'
    if name!='Trainee':
        for bg in (384,135):
            prefix = f'Map/{bg}/'
            if prefix[:-1] not in backgrounds:
                continue
            part = dict(nodes=[n for n in nodes if n['name'].startswith(prefix)],
                        meshes=[m for m in scene['meshes'] if m['id'].startswith(prefix)])
            if bg==384:
                ceiling, = [n['mesh'] for n in part['nodes'] if n.get('source_name')=='yuka02f']
                next(m for m in part['meshes'] if m['id']==ceiling)['material']['cull_back']=True
            token = ('file-0341' if bg==135 else 'map-0384')+'/member-0003/decoded-0000'
            torches,gaps = bind_world_particles(backgrounds[prefix[:-1]],part,token,mesh_births=True)
            if gaps or len(torches)!=6 or any(e['source_alpha']!=0x48 for e in torches):
                raise ValueError('Changed story torch group')
            for i,e in enumerate(torches):
                e['id']=prefix+e['id']
                offset='000b5880' if i%3==(1 if bg==135 else 2) else '000c6300'
                e['texture']='map-0006/member-0003/decoded-0000/embedded-fis-'+offset
            scene['emitters']+=torches
    return scene, dict(models=catalog('RADIATA_ACTOR_MODELS_V1',models),
                       shadows=compile_shadows(scene,backgrounds),environment=compile_environment(curves),
                       faces=compile_faces(faces),aim=compile_aim(aims),dynamics=compile_dynamics(dynamics))


def field_metadata(disc, index, scene, save):
    from export_native_field_kick import item_text, kick_motion, kick_catalog, map_events
    from export_native_field_visibility import display_boxes
    for area, payload in display_boxes(scene, [], disc=disc):
        save(f'Config/field-{area}-occlusion.txt', payload)
    name, obtained, full = item_text(None, index, disc=disc)
    moves = kick_motion(None, index, disc.resource(1207), disc=disc)
    events = []
    for area in sorted(GROUPS['Trainee'][0]):
        bindings = {n['source_name']: n['name'] for n in scene['nodes']
                    if n['name'].startswith(f'Map/{area}/') and 'source_name' in n}
        events.extend(map_events(disc.resource(area+206), area, bindings, name))
    save('Config/field-kicks.txt', kick_catalog(events, moves, obtained, full))


def generate(iso,output,scratch,wanted):
    import iso_mission_visual
    from iso_bindings import payload
    disc = Disc(iso)
    index = disc.resource(5)
    temp = scratch/'source.rmac'
    def save(key,data):
        if key in wanted:
            p = output/key
            p.parent.mkdir(exist_ok=True,parents=True)
            p.write_bytes(data)
    for actor in (1,6,7):
        key = f'Scenes/Actors/actor-{actor:04d}.rscene'
        if key not in wanted:continue
        data=unpack_asset(member(model(disc,index,actor,1),1))
        base=geometry(temp,data,'actor')
        base['nodes'][0]['geometry_scale']=[0,0,0]
        # Legacy actor-only exports use RNScene9, before morph and
        # per-part blend support. Full story bundles retain both.
        for mesh in base['meshes']:
            mesh.pop('morphs',None)
            for group in mesh.get('submeshes',[]):
                group.pop('blend',None)
                group.pop('uv_offset_enabled',None)
        groups=[g for m in base['meshes'] for g in [m,*m.get('submeshes',[])] if g['texture']]
        texture_ids=sorted({g['texture'] for g in groups})
        for g in groups:
            g['texture']=f'actor/{actor}/texture-{texture_ids.index(g["texture"]):02d}'
        save(key,compile_scene(base))
    key='Scenes/Locations/map-0388/scene.rscene'
    if key in wanted:
        raw=disc.resource(594)
        data=unpack_asset(member(raw,3))
        token='map-0388/member-0003/decoded-0000'
        base=bind_clip(geometry(temp,data,token),unpack_asset(member(raw,4)),allow_incomplete=True)
        base['emitters'],_=bind_world_particles(data,base,token)
        base['nodes'][0]['geometry_scale']=[0,0,0]
        save(key,compile_scene(base))
    if any(s.startswith('Scenes/Trainee/Effects/') for s in wanted):
        import export_native_field_effects as fx
        from native_actor_assets import event_bank
        data=unpack_asset(member(model(disc,index,fx.ACTOR,1),1))
        bank=event_bank(disc.resource(character_resource_id(fx.ACTOR)),index,fx.ACTOR,0x1401)
        base=geometry(temp,data,fx.PREFIX)
        base['emitters'],_=bind_world_particles(data,base,fx.PREFIX)
        names={fx.PREFIX+'/embedded-fis-00000300':fx.PREFIX+'/flash',
               fx.PREFIX+'/embedded-fis-00003780':fx.PREFIX+'/stars'}
        for number,label in ((1,'Contact'),(3,'Knock'),(4,'Find')):
            save(f'Scenes/Trainee/Effects/{label}.rscene',compile_scene(fx.native_clip(base,data,bank,number,names)))
    for bg in dict.fromkeys((*GROUPS['Trainee'][0], *WALKABLE_MAPS)):
        key = f'Config/field-{bg}-mesh.txt'
        if key in wanted:
            save(key,compile_mesh(disc.resource(bg+206),bg))
    for group in GROUPS:
        key = f'Scenes/{group}/scene.rscene'
        prefix = 'Config/'+group.lower()+'-'
        needs_field = group == 'Trainee' and wanted & FIELD
        surfaces = prefix + 'scene-textures.txt'
        needs_surfaces = group in iso_mission_visual.GROUPS and surfaces in wanted
        if not needs_surfaces and not needs_field and key not in wanted and not any(prefix+s+'.txt' in wanted for s in SUPPORT):
            continue
        print('  Compiling',group,flush=True)
        scene,configs = story(disc,index,temp,group)
        if needs_surfaces:
            _, (kind, refs) = iso_mission_visual.scene_surfaces(scene, group)
            save(surfaces, payload(dict(type=kind,refs=refs,crlf=False), {}))
        if needs_field:
            field_metadata(disc, index, scene, save)
        if key in wanted:
            save(key,compile_scene(scene))
        for label,content in configs.items():
            save(prefix+label+'.txt',content)
        del scene
