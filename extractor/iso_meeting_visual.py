"""Link the meeting-room event to native meshes, motions and surface maps.

All clip IDs, paths, model policies and texture references originate in the
disc records. Shared base animations use their existing native file names.
"""
import json

import iso_bindings
import iso_scenes
import iso_scripts
import iso_textures
from iso_dialogue import trainee_commands
from story_event_reader import inventory
from native_scene_script import number
from iso_source import Disc
from native_scene_assets import require
from native_waypoints import model_collision_policy
from radiata_archive import member, unpack_asset


SCENE = 'Scenes/Meeting/scene.rscene'
CONFIG = 'Config/meeting-{}.txt'
TABLES = ('cast-motions', 'motion-graphs', 'scene-textures', 'waypoints', 'world')
GUARD = (100 << 16) | 1064
SHARED_BASE = {(1, 3): 'Trainee', (2, 3): 'Postcombat', (GUARD, 1): 'Trainee'}


def recipes():
    for name in TABLES:
        yield CONFIG.format(name)


def hall_guard(disc):
    """Read the nearby resident's own placement and motion from map 386 task 99."""
    from field_event_reader import commands
    from native_actor_assets import character_component
    from extract_radiata_resources import character_resource_id
    local = member(unpack_asset(member(disc.resource(386 + 206), 2)), 99)
    load, = (c['operands'] for c in inventory(local)['instructions']
             if c['opcode'] == 0x20 and c['flags'] == 1 and c['operands'][0] == GUARD)
    require((load[1] & 3) == 3 and (load[2] & 255) == 1 and load[3] >> 16 == 1,
            'Changed meeting guard load')
    actor = GUARD & 65535
    raw = disc.resource(character_resource_id(actor))
    task = character_component(raw, disc.resource(5), actor, 7, load[3] & 65535)
    rows = list(commands(member(unpack_asset(member(task, 2)), 1)))
    point, = (w for _, op, f, _, w in rows if (op, f) == (0x30, 0x80))
    turn, = (w for _, op, f, _, w in rows if (op, f) == (0x2d, 0))
    idle, = (w for _, op, f, _, w in rows if (op, f) == (0x23, 0))
    require(point[0] == 0x10000 and len(point) == 4 and turn[:5] == [0x101c8, 0, 0, 0, 0]
            and turn[6:] == [0] and idle == [7, 1], 'Changed meeting guard schedule')
    return GUARD, load[2] & 255, idle[1], [number(x) for x in point[1:]], number(turn[5])


def _links(disc, index):
    group = unpack_asset(member(disc.resource(186), 500, member(index, 0)))
    rows = trainee_commands(member(unpack_asset(member(group, 7)), 0))
    models, clips, nodes = iso_scripts.cast_bindings(disc, index, 'meeting', {7: rows})
    maps, _, _, _ = iso_scenes.GROUPS['Meeting']
    policies, moves, graphs, paths = {}, [], [], []
    local = set()
    for record in models:
        actor, model = record['actor'], record['model']
        component = iso_scenes.model(disc, index, actor, model)
        policies[actor] = model_collision_policy(unpack_asset(member(component, 0)))
        key = f'{actor}:{model}'
        root = nodes[key]['MoveBox'].rsplit('/', 1)[1]
        base = SHARED_BASE.get((actor, model), 'Meeting')
        for clip in clips:
            if (clip['actor'], clip['model']) != (actor, model):
                continue
            bank = clip['bank']
            scene = base if bank == 'base' else 'Meeting'
            # The shared guard graph is instance-specific; its base clips
            # are the same files as the earlier uninstanced castle guard.
            owner = actor
            if actor == GUARD and bank == 'base':
                scene, owner = 'Postcombat', actor & 65535
            name = (f'Scenes/{scene}/Motions/actor-{owner:04d}/model-{model:02d}/'
                    f'{bank}-{clip["clip"]:03d}.rmotion')
            moves.append((name, root, actor >> 16))
            if scene == 'Meeting':
                local.add(name)
        graph = f'Scenes/{base}/Movement/actor-{actor:04d}-model-{model:02d}.rgraph'
        graphs.append(graph)
        if base == 'Meeting':
            local.add(graph)
    active = {}
    for row in rows:
        if row['opcode'] not in (0x20, 0x28):
            continue
        words = row['operands']
        actor = 1 if words[0] == 9900 else words[0]
        if row['opcode'] == 0x20:
            if words[1] & 1 and (words[2] & 255) != 255:
                active[actor] = words[2] & 255
            continue
        offset = row['byte_offset']
        require(actor in policies and actor in active, 'Unbound meeting movement')
        name = f'Scenes/Meeting/Movement/route-{offset}.waypoints'
        paths.append((f'meeting/route/{offset}', iso_scenes.actor_name(actor),
                      f'cast/{actor}/{active[actor]}', name))
        local.add(name)
    world = [f'RADIATA_SCENE_WORLD_V1 {len(policies)} {len(maps)}']
    world.extend(f'{a} {p}' for a, p in sorted(policies.items()))
    world.extend(f'{area} 298' for area in maps)
    return local, {'cast-motions': ('clips', moves), 'motion-graphs': ('graphs', graphs),
                   'waypoints': ('routes', paths), 'world': ('rules', world)}


def _surfaces(disc, index, scratch):
    scratch.mkdir(parents=True, exist_ok=True)
    scene, _ = iso_scenes.story(disc, index, scratch / 'meeting.rmac', 'Meeting')
    ids = {g['texture'] for m in scene['meshes'] for g in (m, *m.get('submeshes', [])) if g['texture']}
    ids.update(e['texture'] for e in scene['emitters'] if e['texture'])
    catalog = json.loads(iso_textures.CATALOG.read_text(encoding='utf8'))
    shared = {token: path for path, token in catalog.items()}
    # Distinct field instances keep separate mesh IDs for the same FIS.
    bindings = json.loads(iso_bindings.CATALOG.read_text(encoding='utf8'))
    for path, alias, _ in bindings['Config/trainee-scene-textures.txt']['refs']:
        if alias in ids:
            require(iso_textures.selector(catalog[path]) == iso_textures.selector(alias),
                    'Mismatched resident texture alias')
            shared[alias] = path
    i = 0
    for token in sorted(ids - shared.keys()):
        iso_textures.selector(token)
        while f'Textures/Meeting/material-{i:03d}.png' in catalog:
            i += 1
        shared[token] = f'Textures/Meeting/material-{i:03d}.png'
        i += 1
    new = {shared[t]: t for t in sorted(ids) if shared[t].startswith('Textures/Meeting/')}
    rows = [(shared[token], token, 'authored128') for token in sorted(ids)]
    # The event's separate hand-contact actor uses the same knock as field doors.
    rows.append(('Textures/Trainee/Effects/Flash.png', 'field/kick/flash', 'authored128'))
    return new, ('textures', rows)


def plan(iso, scratch):
    """Return the local scene manifest and additional PNG selectors for staging."""
    disc = Disc(iso)
    index = disc.resource(5)
    local, _ = _links(disc, index)
    new, _ = _surfaces(disc, index, scratch)
    local.update(recipes())
    local.add(SCENE)
    local.update(CONFIG.format(name) for name in iso_scenes.SUPPORT)
    return local, new


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unregistered meeting visual table')
    if not wanted:
        return
    disc = Disc(iso)
    index = disc.resource(5)
    surfaces = CONFIG.format('scene-textures')
    tables = {}
    if wanted - {surfaces}:
        _, tables = _links(disc, index)
    if surfaces in wanted:
        _, tables['scene-textures'] = _surfaces(disc, index, scratch)
    for name, (kind, refs) in tables.items():
        logical = CONFIG.format(name)
        if logical in wanted:
            path = output / logical
            path.parent.mkdir(exist_ok=True, parents=True)
            with path.open('xb') as out:
                out.write(iso_bindings.payload(dict(type=kind, refs=refs, crlf=False), {}))
