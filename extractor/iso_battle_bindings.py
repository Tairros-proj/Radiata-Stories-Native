"""Combat clip, camera, texture and face bindings from the encounter's banks."""
from copy import deepcopy
import json
import struct

from export_native_combat_motion_faces import facial_track
from export_native_combat_particle_controls import curves
from export_native_motion_parents import decode as parent_keys
from iso_battle_speech import Overlay
from iso_textures import CATALOG
from native_actor_assets import bind_clip, event_bank
from native_combat_placement import fighter_visual
from native_equipment_assets import equipment_visuals
from native_combat_motion_events import motion_combat_commands
from native_scene_assets import bind_particle_space, require
from native_story_assets import camera_curve
from radiata_archive import member, members, unpack_asset

EFFECTS = (4152, 4188, 4189)


def lines(rows, windows=False):
    end = '\r\n' if windows else '\n'
    return (end.join(rows)+end).encode()


def f32(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def entrance(src, scene):
    setup = src.encounter['setup']
    archive = src.external(187, 9, setup['battle_script'])
    event = unpack_asset(member(unpack_asset(member(archive, 1)), 0))
    require(setup['map'] == 388 and setup['battle_script'] == 1 and event[:4] == b'EVD\1',
            'Unexpected encounter script')
    commands = {}
    pos = 12
    while pos < len(event):
        op, n, flags, schedule = struct.unpack_from('4B', event, pos)
        operands = list(struct.unpack_from(f'<{n}I', event, pos+4))
        commands[pos] = dict(byte_offset=pos, opcode=op, flags=flags, operands=operands,
                             source_scheduler_flags=schedule)
        pos += 4 * (n+1)

    def read(at, op, flags=0):
        cmd = commands[at]
        require((cmd['opcode'], cmd['flags']) == (op, flags), f'Unexpected entry command {at}')
        return cmd['operands']

    overlay = Overlay(src)
    flag, = {overlay.imm(at) for at in (0x3d1d04, 0x3d119c, 0x3d0bd4)}
    require(read(1052, 0x10, 1) == [flag], 'Wrong combat readiness flag')
    _, selector, bound = read(132, 0x14)
    branches = {}
    for at in range(148, 148+16*bound, 16):
        words = read(at, 2)
        variant = 0 if len(words) == 1 else words[2]
        require(len(words) == 1 or words[1] == selector, 'Unexpected camera selector')
        branches[variant] = at + 4*(len(words)+1+(words[0] & 0xffffff))
    require(sorted(branches) == list(range(bound)), 'Missing camera branch')
    rails, captures = [], set()
    for key, start in sorted(branches.items()):
        cap = read(start+8, 0x55, 1)
        captures.add(tuple(map(f32, cap[3:6])))
        points = camera_curve(commands[start+84])['keys']
        rails.append([key] + [v for p in points for v in (p['time'], *p['value'])])
    capture, = captures
    fade_in, = read(680, 0x67, 32)
    fade_out, hold = read(944, 0x67, 16)
    camera, = [n['camera'] for n in scene['nodes'] if n.get('source_name') == 'RailCam01']
    header = [len(rails), bound, flag, *capture, fade_in & 65535, f32(read(708, 3)[1]),
              f32(read(908, 3)[1]), fade_out & 65535, camera['fov_horizontal'], camera['near'], camera['far'], hold]
    return lines(['RADIATA_COMBAT_ENTRY_V1', *(' '.join(format(v, '.9g') for v in row) for row in [header, *rails])])


def interface_textures():
    entries = {}
    for name in ('Embers', 'Glow', 'Streak'):
        entries[f'combat/hit/{name.lower()}'] = f'Textures/Combat/Effects/Hits/{name}.png'
    entries['combat/trail/slash'] = 'Textures/Combat/Effects/Slash.png'
    entries['cursor'] = 'Textures/Combat/HUD/Target.png'
    return entries


def textures(scene):
    sources = json.loads(CATALOG.read_text(encoding='utf-8'))
    ids = {value: key for key, value in sources.items() if key.startswith(
           ('Textures/Opening/', 'Textures/Precombat/', 'Textures/Combat/Effects/', 'Textures/Locations/map-0388/'))}
    used = {g['texture'] for mesh in scene['meshes'] for g in [mesh, *mesh.get('submeshes', [])] if g['texture']}
    used.update(e['texture'] for e in scene['emitters'])
    entries = {name: ids[name] for name in used}
    entries.update(interface_textures())
    rows = ['RADIATA_TEXTURES_V2', str(len(entries))]
    for key, path in sorted(entries.items()):
        mode = 'straight' if key == 'cursor' else 'authored128'
        rows.append(f'{key} "{path}" {mode}')
    return lines(rows)


def particles(src, scene):
    channels, spaces = {}, {}
    for actor in EFFECTS:
        key = f'combat-effect/{actor}/1'
        prefix = f'Actor/{actor}:0/Model/1/'
        token = f'actor-{actor:05d}-model-01/member-0001/decoded-0000'
        data = unpack_asset(member(src.component(actor, 0, 1), 1))
        base = src.extract_scene(data, token)
        motion = member(event_bank(src.archive(actor), src.index, actor, 0x1401), 2)
        clip = bind_clip(base, motion, allow_incomplete=True)
        owners = {n['source_name']: n['name'] for n in base['nodes'] if n['kind'] == 'emitter'}
        active = {}
        for resident in scene['emitters']:
            if not resident['node'].startswith(prefix):
                continue
            emitter = deepcopy(resident)
            active[resident['node'][len(prefix):]] = emitter
            bind_particle_space(emitter)
            modes = ('world_velocity', 'world_acceleration')
            if any(resident['source_modes'][k] != emitter['source_modes'][k] for k in modes):
                spaces[resident['node']] = tuple(emitter['source_modes'][k] for k in modes)
        for item in clip['unresolved']['actor_animation']:
            if item.get('node') not in owners:
                continue
            node = owners[item['node']]
            for kind, axis, keys in curves(item['channel'], active[node], clip['motion_duration']):
                channels[key, prefix+node, kind, axis] = keys
    rows = ['RADIATA_COMBAT_PARTICLE_CONTROLS_V1', str(len(channels))]
    for (motion, node, kind, axis), keys in sorted(channels.items()):
        rows.append(f'"{motion}" "{node}" {kind} {axis} {len(keys)}')
        rows.extend(' '.join(format(v,'.9g') for v in key) for key in keys)
    if spaces:
        rows.append(f'spaces {len(spaces)}')
        rows.extend(f'"{node}" {v} {a}' for node, (v, a) in sorted(spaces.items()))
    return lines(rows, True)


def parents(src, actor, model, slot, clip):
    data = unpack_asset(member(src.component(actor, 0, model), 1))
    base = src.extract_scene(data, f'actor-{actor:05d}-model-{model:02d}/member-0001/decoded-0000')
    motion = unpack_asset(member(src.component(actor, 4, slot), 2*clip))
    bound = bind_clip(base, motion, source_model=data, allow_incomplete=True)

    def node(name):
        key, = [n['name'] for n in base['nodes'] if n.get('source_name') == name]
        return f'Actor/{actor}:0/Model/{model}/{key}'

    bindings = []
    for entry in bound['unresolved']['actor_animation']:
        channel = entry.get('channel', {})
        if channel.get('source_type') != 0x1a:
            continue
        keys = parent_keys(channel)
        header = f'"combat/{actor}/4/{slot}/{clip}" "{node(entry["node"])}"'
        bindings.append([header, str(len(keys)), *(f'{at:.9g} "{node(parent)}"' for at, parent in keys)])
    return lines(['RADIATA_MOTION_PARENTS_V1', str(len(bindings)), *(v for row in bindings for v in row)], True)


def placement(src, scene):
    """Resolve initial coordinates, orientations and equipment from event 500/2."""
    points = unpack_asset(member(src.read(src.encounter['setup']['map']+206), 5))
    items = unpack_asset(src.read(23))
    spawns, mounts = [], []
    for participant in src.encounter['actors']:
        fighter = fighter_visual(participant, points)
        actor, model, spawn = fighter['actor'], fighter['model'], fighter['spawn']
        spawns.append(' '.join(map(str, [actor, model, *spawn['position'], *spawn['rotation']])))
        gear = equipment_visuals(src.bootstrap, items, actor, category=1)
        owner = f'Actor/{actor}:0/Model/{model}/'
        for item in gear['visuals']:
            for prop in item['attachments']:
                node, = [n['name'] for n in scene['nodes'] if n['name'].startswith(owner)
                         and n.get('source_name') == prop['mount']]
                mounts.append(f'{actor} {item["category"]} {prop["actor"]} {prop["model"]} "{node}"')
    return [str(len(spawns)), *spawns, str(len(mounts)), *mounts]


def catalogs(src, scene, visuals, configs, actors, prefix):
    configs['entry'] = entrance(src, scene)
    configs['particle-controls'] = particles(src, scene)
    visuals['textures'] = textures(scene)
    visuals['motion-parents'] = parents(src, 3, actors[3], 2, 1)
    faces = ['RADIATA_COMBAT_MOTION_FACES_V1', str(len(actors))]
    actions, motions, models = [], [], []

    def instance(actor, model, name=None):
        name = name or f'Actor/{actor}:0'
        models.append(f'{actor} {model} "{name}" "{name}/Model/{model}"')

    for actor, slot in ((1, 1), (3, 2)):
        model = actors[actor]
        instance(actor, model)
        tracks = []
        for group in (3, 4):
            bank = src.component(actor, group, slot)
            for i in sorted(members(bank)):
                if i % 2:
                    continue
                clip = i//2
                key = f'combat/{actor}/{group}/{slot}/{clip}'
                path = (f'Combat/Motions/actor-{actor:04d}/model-{model:02d}/'
                        f'group-{group:02d}-slot-{slot:04d}/clip-{clip:03d}.rmotion')
                motions.append(f'"{key}" {actor} {model} "{path}" "MoveBox@1"')
                if group == 3:
                    actions.append(f'{actor} {clip} "{key}"')
                    track = facial_track(motion_combat_commands(unpack_asset(member(bank, i+1))))
                    if track:
                        tracks.append((key, track))
        table = 'special-target-faces' if actor == 1 else 'special-faces'
        faces.append(f'{actor} "Actor/{actor}:0/Model/{model}" "Config/combat-{table}.txt" {len(tracks)}')
        for key, markers in tracks:
            faces.append(f'"{key}" {len(markers)}')
            for m in markers:
                faces.append(' '.join(str(m[k]) for k in ('frame', 'preset', 'blink', 'mouth', 'rate', 'minimum', 'spread')))

    for actor in (3001, 3042, *EFFECTS):
        instance(actor, 1)
    for actor in EFFECTS:
        path = f'Combat/Effects/actor-{actor:04d}/event-1401-001.rmotion'
        motions.append(f'"combat-effect/{actor}/1" {actor} 1 "{path}" ""')

    def aura(key, identity, clip):
        path = f'Combat/Effects/charge-aura/clip-{clip:03d}.rmotion'
        motions.append(f'"{key}/{clip}" {identity} 1 "{path}" ""')

    for actor in actors:
        for slot in range(11):
            identity = 0x800000 + actor*32 + slot
            instance(identity, 1, f'Effect/ChargeAura/{actor}/{slot}')
            for clip in (1, 2):
                aura(f'combat-charge-aura/{actor}/{slot}', identity, clip)
    instance(4054, 1)
    for clip in (1, 2, 3):
        aura('combat-script-aura/4054', 4054, clip)
    configs['motion-faces'] = lines(faces, True)
    visuals['action-motions'] = lines(['RADIATA_COMBAT_ACTION_MOTIONS_V1', str(len(actions)), *actions])
    rows = ['RADIATA_COMBAT_VISUALS_V2', f'"{prefix}scene.rscene"', f'"{prefix}textures.txt"', '"BttlCam01@50"',
            f'"{prefix}camera.txt"', f'"{prefix}action-motions.txt"', str(len(models)), *models, str(len(motions)), *motions,
            *placement(src, scene),
            '2', '1 "combat/1/3/1/1" 1 0 -1 1 1', '3 "combat/3/3/2/1" 1 0 -1 1 1']
    for name in ('support_geometry', 'map_visibility', 'motion_graphs', 'contact_geometry', 'motion_parents'):
        file = 'occlusion' if name == 'map_visibility' else name.replace('_', '-')
        rows.append(f'{name} "{prefix}{file}.txt"')
    visuals['visuals'] = lines(rows)
