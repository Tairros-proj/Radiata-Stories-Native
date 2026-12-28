"""Rebuild native motion clips, state graphs and movement paths from US disc data.

Runtime paths are also recipes: actor, costume, bank, clip, or event
and command offset. Nothing is loaded from a previously extracted game.
"""
from collections import defaultdict
from pathlib import Path
import re

from extract_radiata_resources import character_resource_id
from iso_source import Disc
from native_actor_assets import bind_clip, character_component, event_bank, _cyclic_slots
from native_combat_locomotion_graphs import import_battle_locomotion, source_battle_tables
from native_motion_graphs import compile_graph, import_profile, source_tables
from native_motion_requests import transition_policies
from native_scene_assets import bind_world_particles, compile_scene, extract_bytes, require
from native_uv_modifiers import bake_constant_uv_modifiers
from radiata_archive import member, members, unpack_asset


def geometry(data, scratch, identity):
    """Keep the named rig in memory; callers share the extractor interface."""
    return extract_bytes(data,identity,geometry_only=True)


def actor_scene(component, actor, variant, scratch, digits=5):
    data = unpack_asset(member(component, 1))
    identity = f'actor-{actor:0{digits}d}-model-{variant:02d}/member-0001/decoded-0000'
    return geometry(data, scratch, identity)


def parse_clip(logical):
    """Return actor, model, bank code (None for base), clip, legacy format."""
    match = re.fullmatch(r'Scenes/[A-Za-z0-9_-]+/Motions/actor-(\d+)/model-(\d+)/(base|event(?:-[0-9a-f]{4})?)-(\d+)\.rmotion', logical)
    if match:
        a, m, bank, i = match.groups()
        actor = int(a)
        # Original arena cast (event 500/1, 20:01 load, bank slot 3).
        legacy = bank == 'event'
        if legacy:
            bank_id = {1:0x140a, 3:0x1404, 6:0x1401, 7:0x1401, 28:0x1407,
                       103:0x1401, 128:0x1401}[actor]
        else:
            bank_id = None if bank == 'base' else int(bank[6:], 16)
        return actor, int(m), bank_id, int(i), legacy
    match = re.fullmatch(r'Scenes/Motions/actor-(\d+)/event-([0-9a-f]{4})/clip-(\d+)\.rmotion', logical)
    if match:
        a, bank, i = match.groups()
        return int(a), 1, int(bank, 16), int(i), True
    match = re.fullmatch(r'Combat/Motions/actor-(\d+)/model-(\d+)/group-(\d+)-slot-(\d+)/clip-(\d+)\.rmotion', logical)
    if match:
        a, m, group, slot, i = map(int, match.groups())
        require(group in (2, 3, 4) and slot < 1024, 'Unknown combat bank')
        return a, m, group * 1024 + slot, i, False
    match = re.fullmatch(r'Combat/Effects/actor-(\d+)/event-([0-9a-f]{4})-(\d+)\.rmotion', logical)
    if match:
        a, bank, i = match.groups()
        return int(a), 1, int(bank, 16), int(i), False
    match = re.fullmatch(r'Combat/Effects/charge-aura/clip-([0-9]+)\.rmotion', logical)
    if match:
        return 4054, 1, 0x1401, int(match[1]), False
    raise ValueError(f'No motion recipe for {logical}')


def parse_graph(logical):
    match = re.fullmatch(r'Scenes/[A-Za-z0-9_-]+/Movement/actor-(\d+)-model-(\d+)\.rgraph', logical)
    if match:
        return int(match[1]), int(match[2]), None
    match = re.fullmatch(r'Combat/Visuals/map-0388/locomotion-(0001|0003)\.rgraph', logical)
    if match:
        actor = int(match[1])
        return actor, actor, 3*1024 + {1:1, 3:2}[actor]
    raise ValueError(f'No motion graph recipe for {logical}')


def _emit(output, logical, payload):
    path = output / logical
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('xb') as target:
        target.write(payload)


def _graph(bank, actor, model, code, tables, road=False, field_rcad=None):
    indices = [key // 2 for key in members(bank) if key and key % 2 == 0]
    if code is None:
        clips = {i:f'cast/{actor}/{model}/base/{i}' for i in indices}
        if road and 3 not in clips and 153 in clips:
            # The flying locomotion family is offset by 30 * gait. EVD
            # request 12 points at state 2 / gait 5 rather than a walk
            # or run; use its actual idle and stride for the field graph.
            state, gait = tables[0]['requests'][12]
            require((state, gait) == (2, 5), 'Unknown aerial gait selector')
            clips = {key - 30*gait: path for key, path in clips.items()
                     if 1 <= key - 30*gait <= 6}
        profile = import_profile(clips, tables[0], field_gaits=field_rcad is not None)
        if field_rcad is not None:
            import struct
            from native_combat_locomotion_graphs import rcad_turn_rate
            profile['facing'] = rcad_turn_rate(field_rcad), struct.unpack_from('<f', field_rcad, 16)[0]
        if road and 'run' not in profile['entries'] and 'walk' in profile['entries']:
            # A chase uses the actor's available gait. Keep all authored
            # starts, alternate strides, transitions and stops intact.
            for target in (profile['entries'], profile['resumes'],
                           *(state['actions'] for state in profile['states'].values())):
                target['run'] = target['walk']
        return compile_graph(profile)
    clips = {i:f'combat/{actor}/{code >> 10}/{code & 1023}/{i}' for i in indices}
    return compile_graph(import_battle_locomotion(clips, tables[1]))


def _clip_bytes(clip, legacy, logical, initial, rig_cache=None):
    clip.update(meshes=[], emitters=[], motion_only=True)
    for node in clip['nodes']:
        node['mesh'] = ''
    source_scale=logical.startswith(('Scenes/Opening/', 'Scenes/Precombat/', 'Scenes/Motions/', 'Combat/Motions/'))
    if source_scale:
        # The original importer kept the unused geometry scale on an
        # externally positioned structural root, not the transform scale.
        root = clip['nodes'][0]
        root['geometry_scale'] = root['source_root_fields']['geometry_scale']
    if legacy:
        clip.pop('motion_duration', None)
    transition_policies(clip)
    if legacy:
        for track in clip['tracks']:
            # RNMOTN02 did not contain morph controllers. RNMOTN03 added
            # morphs but both versions held static values during pre-roll.
            if logical.startswith('Scenes/Motions/'):
                track['channels'] = [c for c in track['channels'] if c['property'] != 'morph_weight']
            for channel in track['channels']:
                if channel['source_binding_flags']:
                    channel['transition'] = 0
    if initial is not None:
        from export_native_field_effects import carry_tints
        if logical.endswith('-001.rmotion'):
            for track in clip['tracks']:
                track['channels'] = [c for c in track['channels'] if c['property'] != 'particle_color']
        else:
            require(carry_tints(initial, clip) == 3, 'Missing save flag activation tints')
    shared=rig_cache.setdefault(source_scale,bytearray()) if rig_cache is not None else None
    return compile_scene(clip,_motion_nodes=shared)


def _actor(actor, model, requests, disc, descriptor, output, scratch, tables):
    number = actor & 65535
    slots = None
    # No cross-model cache, and never reuse nodes for effect-specific rigs
    # whose geometry/UV/tints can be changed while binding individual clips.
    rig_cache={} if 0<actor<4001 else None
    blob = disc.resource(character_resource_id(number))
    component = character_component(blob, descriptor, number, 0, model)
    if any(path.endswith('.rmotion') for group in requests.values() for path, _, _ in group):
        geometry_data = unpack_asset(member(component, 1))
        token = f'actor-{actor:05d}-model-{model:02d}/member-0001/decoded-0000'
        base = extract_bytes(geometry_data,token,geometry_only=True,motion_rig=actor<4001)
        # Inspect the live geometry once, before pruning vertex streams.
        # This must agree with the RoadBattle rig for every clip of the actor.
        combat_binding = None
        if any(path.startswith('Combat/Motions/') for group in requests.values() for path,_,_ in group):
            combat_binding = bind_world_particles(geometry_data, base, 'actor', allow_radial_sprites=True,
                                                  actor_sprites=True)
        if actor < 4001:
            # Only morph identities, not geometry, are needed by the binder.
            base['meshes'] = [dict(id=m['id'], morphs=[dict(source_id=x['source_id'], node=x['node'])
                               for x in m.get('morphs', [])]) for m in base['meshes']]
    for code, paths in requests.items():
        bank = unpack_asset(member(component, 4)) if code is None else event_bank(blob, descriptor, number, code)
        initial = None
        if (actor, model, code) == (6555726, 1, 0x1401):
            initial = bind_clip(base, unpack_asset(member(bank, 2)), allow_incomplete=True, source_model=geometry_data)
        if actor == 4054:
            _, aura, _ = bake_constant_uv_modifiers(base, geometry_data, {i:member(bank, 2*i) for i in (1,2,3)})
        for logical, index, legacy in paths:
            if index is None:
                field_rcad = unpack_asset(member(component, 0)) if (actor, model, code) == (1, 3, None) else None
                result = _graph(bank, actor, model, code, tables, field_rcad=field_rcad,
                                road=logical.startswith('Scenes/Escort/') and 1000<=number<1500)
            else:
                if actor == 4054:
                    clip = aura[index]
                else:
                    cyclic = logical.startswith(('Scenes/Postcombat/', 'Scenes/Trainee/', 'Scenes/Meeting/', 'Scenes/Training/',
                                                 'Scenes/Departure/', 'Scenes/Escort/', 'Scenes/Arrival/', 'Scenes/Gate/',
                                                 'Scenes/Summons/', 'Scenes/Helencia/', 'Scenes/ElfBorder/', 'Combat/Motions/'))
                    data = unpack_asset(member(bank, 2*index))
                    # This _actor invocation has exactly one immutable rig.
                    # Validate/index it once; never share controller cursors.
                    if cyclic and slots is None:
                        slots = _cyclic_slots(base,geometry_data)
                    clip = bind_clip(base, data, allow_incomplete=True, source_model=geometry_data if cyclic else None,
                                     _motion_only=True, _pack_rotations=True, _rig_slots=slots if cyclic else None,
                                     stepped_emission=(actor,model,code,index)==(2236,1,0x1401,5))
                    if logical.startswith('Combat/Effects/'):
                        from export_native_combat_effect_visuals import disconnect_unadmitted_emitters
                        particles, _ = bind_world_particles(geometry_data, base, 'actor', mesh_births=True)
                        disconnect_unadmitted_emitters(clip, {e['node'] for e in particles})
                    elif logical.startswith('Combat/Motions/') and any(
                            c['property']=='emission_rate' for t in clip['tracks'] for c in t['channels']):
                        # Use the same admission rules as the RoadBattle model.
                        # Keep joint, material and visibility tracks even when
                        # the model has an unsupported particle primitive.
                        from export_native_combat_effect_visuals import disconnect_unadmitted_emitters
                        particles, gaps = combat_binding
                        rejected = disconnect_unadmitted_emitters(clip, {e['node'] for e in particles})
                        require({e['node'] for e in rejected} <= {g['node'] for g in gaps},
                                'Unresolved combat motion emitter')
                result = _clip_bytes(clip, legacy, logical, initial, rig_cache)
            _emit(output, logical, result)


def parse_path(logical):
    match = re.fullmatch(r'Scenes/([A-Za-z0-9_-]+)/Movement/(?:event-(\d+)/)?route-(\d+)\.waypoints', logical)
    if not match:
        raise ValueError(f'No route recipe for {logical}')
    scene, event, address = match.groups()
    offset = int(address)
    if event:
        return int(event), offset
    if scene == 'Trainee':
        return divmod(offset, 100000)
    return {'Opening':1, 'Precombat':2, 'Postcombat':3, 'Meeting':7}[scene], offset


def _paths(disc, descriptor, output, wanted, file=500):
    from native_waypoints import collision_command, compile_path, decode_path, model_collision_policy
    import struct

    # Read the selected event bank, not the entire archive, especially
    # when seeking directly in a CHD during the first playable scenes.
    from iso_dialogue import events
    group = events(disc, descriptor, file)
    rcad = {}
    for event in sorted({key[0] for key in wanted.values()}):
        script = member(unpack_asset(member(group, event)), 0)
        require(script[:4] == b'EVD\x01', 'Wrong movement script type')
        normal = None
        if file in (400,501,502) or event in (8, 9, 10):
            from iso_mission_script import mission_commands
            normal = {r['byte_offset'] for r in mission_commands(script,event,file)}
        elif event == 7:
            # Use the same normal-entry branch as the script linker; debug
            # setup can refer to Jack's collision before loading his model.
            from iso_dialogue import trainee_commands
            normal = {r['byte_offset'] for r in trainee_commands(script)}
        # Read only opcodes relevant to this actor's grounded / airborne
        # policy and move points. Keep separate offsets for linked events.
        collision = {}
        if file in (501,502):
            import iso_scenes
            for actor, variant in iso_scenes.inherited_models(disc, file, event).items():
                component = iso_scenes.model(disc, descriptor, actor, variant)
                collision[actor] = model_collision_policy(unpack_asset(member(component, 0)))
        at = 12
        targets = {offset for packet, offset in wanted.values() if packet == event}
        while at < len(script) and targets:
            op, count, flags, batch = struct.unpack_from('<4B', script, at)
            words = list(struct.unpack_from(f'<{count}I', script, at+4))
            where, at = at, at + 4*(count+1)
            if normal is not None and where not in normal:
                continue
            if file == 500 and (event == 1 and where < 1744 or event in (2,3) and 76 < where < {2:872,3:780}[event]):
                continue
            if op not in (0x20, 0x2f, 0x28):
                continue
            actor = 1 if words[0] == 9900 else words[0]
            if op == 0x20:
                if not words[1] & 1 or (model := words[2] & 255) == 255:
                    continue
                number = actor & 65535
                if (number, model) not in rcad:
                    raw = disc.resource(character_resource_id(number))
                    component = character_component(raw, descriptor, number, 0, model)
                    rcad[number, model] = model_collision_policy(unpack_asset(member(component, 0)))
                collision[actor] = rcad[number, model]
                continue
            command = dict(opcode=op, flags=flags, operands=[actor, *words[1:]], byte_offset=where)
            if op == 0x2f:
                collision_command(command, collision)
            elif where in targets:
                if flags == 11:
                    require(len(words) == 4 and words[-1] >> 24 == 0, 'Unsupported extended path action')
                    command['flags'] = 3
                # Flag 1 follows the path's authored Y values, without
                # projecting the points back onto the current walk mesh.
                if flags == 1:
                    command['flags'] = 3
                payload = compile_path(decode_path(command, grounded=flags != 1 and bool(collision[actor] & 2)))
                for logical, key in wanted.items():
                    if key == (event, where):
                        _emit(output, logical, payload)
                targets.remove(where)
        require(not targets, f'Missing waypoint command in {file}/{event}: {targets}')


def field_reactions(disc, scratch, escort=False):
    """Compile missing prop transform channels, in ascending map/name order."""
    from export_native_field_district import BASE_MAPS, ADDED
    from export_native_field_kick import map_events, reaction_curves
    from native_scene_assets import animation
    nodes, tracks = [], []
    if escort:
        from iso_road_fixtures import prop_events as map_events, prop_curves as reaction_curves
        from iso_scenes import WALKABLE_MAPS as FIELD_MAPS
    for area in sorted(FIELD_MAPS if escort else BASE_MAPS + ADDED):
        raw = disc.resource(area + 206)
        identity = f'map-{area:04d}/member-0003/decoded-0000'
        if escort:
            from iso_field_routes import map_nodes
            if not list(map_events(raw, area, map_nodes(unpack_asset(member(raw,3)), area, []), str)):
                continue
        base = geometry(unpack_asset(member(raw, 3)), scratch, identity)
        bindings = {n['source_name']:f'Map/{area}/'+n['name'] for n in base['nodes']}
        events = list(map_events(raw, area, bindings, str))
        targets = {name for e in events for name, _, _ in e['opening'] + e['closing']}
        subtrees = {e['opening'][0][0] for e in events if 'resume' in e}
        if subtrees:
            marked=set()
            for i,n in enumerate(base['nodes']):
                target=f'Map/{area}/'+n['name']
                if target in subtrees or (n['parent'] in marked and n['source_flags']>>24 in (1,9)):
                    marked.add(i)
                    targets.add(target)
        if not targets:
            continue
        fas = unpack_asset(member(raw, 4))
        source = animation(fas, retain_unsupported=True)
        mapped = bind_clip(base, fas, allow_incomplete=True)['tracks']
        for target in sorted(targets):
            name, = [key for key, val in bindings.items() if val == target]
            node, = [n for n in base['nodes'] if n['source_name'] == name]
            track, = [t for t in source if t['node'] == name]
            resident, = [t for t in mapped if t['node'] == node['name']]
            existing = {c['property'] for c in resident['channels']}
            extra = [c for c in reaction_curves(track, node) if c['property'] not in existing]
            require('control' in existing, f'No reaction marker: {target}')
            if extra:
                nodes.append(dict(node, name=target, parent=-1, mesh=''))
                tracks.append(dict(node=target, channels=extra))
    return compile_scene(dict(format='radiata-native-scene-v1', ticks_per_second=60, motion_only=True,
                              nodes=nodes, tracks=tracks, meshes=[], emitters=[]))


def recipe(name):
    """Recognise typed motion paths without touching the disc or destination."""
    if name in ('Scenes/Trainee/Motions/field-reactions.rmotion', 'Scenes/Escort/Motions/field-reactions.rmotion'):
        return True
    parser = {'.rgraph':parse_graph, '.rmotion':parse_clip, '.waypoints':parse_path}.get(Path(name).suffix)
    if not parser:
        return False
    try:
        parser(name)
    except (ValueError, KeyError):
        return False
    return True


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    require(all(recipe(name) for name in wanted), 'Unknown native motion path')
    if not wanted:
        return
    disc = Disc(iso)
    descriptor = disc.resource(5)
    by_actor = defaultdict(lambda: defaultdict(list))
    paths = defaultdict(dict)
    for logical in sorted(wanted):
        if logical.endswith('.rgraph'):
            actor, model, code = parse_graph(logical)
            index, legacy = None, False
        elif logical.endswith('.waypoints'):
            from iso_scenes import MISSION
            group = logical.split('/')[1]
            file = 400 if group == 'Earth' else MISSION.get(group, (500, ()))[0]
            paths[file][logical] = parse_path(logical)
            continue
        elif logical in ('Scenes/Trainee/Motions/field-reactions.rmotion', 'Scenes/Escort/Motions/field-reactions.rmotion'):
            _emit(output, logical, field_reactions(disc, scratch, logical.startswith('Scenes/Escort/')))
            continue
        else:
            actor, model, code, index, legacy = parse_clip(logical)
        by_actor[actor, model][code].append((logical, index, legacy))
    tables = None
    if any(name.endswith('.rgraph') for name in wanted):
        elf = disc.elf()
        tables = source_tables(elf), source_battle_tables(elf)
    for (actor, model), requests in by_actor.items():
        _actor(actor, model, requests, disc, descriptor, output, scratch, tables)
    for file, requests in paths.items():
        _paths(disc, descriptor, output, requests, file)
