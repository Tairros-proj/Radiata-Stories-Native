"""Build the training-arena cast, motion and combat links from the retail disc.

The meeting changes equipment before entering battle. Resolve combat banks
from the actual model/weapon pairing, not the preceding cutscene's costume.
Multiple training targets share one animation and texture payload while
retaining independent world nodes, animation clocks and particle emitters.
"""
import json
import struct

import iso_bindings
import iso_scenes
import iso_textures
from training_reader import inspect, target
from iso_battle import Battle
from iso_motions import actor_scene
from native_actor_assets import character_descriptor
from native_combat_motion_events import motion_combat_commands
from native_combat_motion_selection import direct_weapon_motion_slot, tagged_motion_slot
from native_combat_stats import roster_stats
from native_combat_strike import strike_schedule
from native_equipment_assets import equipment_visuals
from native_scene_assets import require
from native_scene_script import number
from radiata_archive import member, members, unpack_asset


SCENE = 'Scenes/Training/scene.rscene'
CONFIG = 'Config/training-{}.txt'
TABLES = ('cast-motions', 'equipment', 'fighters', 'scene-textures')
SHARED = {(1, 3): 'Trainee', (2, 1): 'Precombat'}
MATERIALS = 'Textures/Training/'


def recipes():
    for name in TABLES:
        yield CONFIG.format(name)


def apply_effect_scales(disc, scene):
    """Constant 0x32 actor-scale assignments, already active on each spawn."""
    tasks = inspect(disc)['tasks']
    actors = {w[0] for task in tasks.values() for op, flags, w in task.values()
              if (op, flags) == (0x20, 1) and w[1] == 17}
    nodes = {n['name']: n for n in scene['nodes']}
    for actor in actors:
        scale, = {tuple(w[2:]) for task in tasks.values() for op, flags, w in task.values()
                  if (op, flags) == (0x32, 1) and w[:2] == [actor, 0x40000800]}
        require(len(scale) == 4 and scale[0] == 0, 'Animated training effect scale')
        nodes[iso_scenes.actor_name(actor)]['scale'] = [number(word) for word in scale[1:]]


def _motion_slot(src, actor, model, weapon):
    if actor == 1:
        return direct_weapon_motion_slot(model=model, weapon_class=weapon)
    family, local = character_descriptor(actor)
    descriptor = member(unpack_asset(member(src.index, family)), local*10+4)
    return tagged_motion_slot(descriptor, model=model, weapon_class=weapon)


def _hp(src, actor):
    if actor < 1000:
        stats = roster_stats(unpack_asset(src.read(18)), actor)
        base, added, cap = (stats[k] for k in ('max_hp_base', 'max_hp_additive', 'max_hp_ceiling'))
    else:
        # Monster records share the four-word HP prefix and the embedded
        # character number at +0x26 with the personal roster.
        table = unpack_asset(src.read(19))
        # Some actors have multiple stat sets. Require an unambiguous match
        # instead of indexing this table by actor number.
        require(len(table) == 206*108, 'Bad training target roster')
        offset, = (i for i in range(0, len(table), 108)
                   if struct.unpack_from('<H', table, i+0x26)[0] == actor)
        base, added, cap = struct.unpack_from('<3i', table, offset+4)
    require(0 < base+added <= cap, 'Invalid training fighter HP')
    return base+added


def _window(bank, clip):
    data = unpack_asset(member(bank, 2*clip+1))
    if clip == 75:
        # Unlike the normal-attack sidecars, the blow has several additional
        # effect spawns and explicit retirements. Only project its contact
        # interval when no branch crosses the timed contact commands.
        rows = motion_combat_commands(data)['commands']
        offsets = {r['source_offset']: i for i, r in enumerate(rows)}
        contacts = []
        for i, row in enumerate(rows):
            op, w = row['opcode'], row['operands']
            if op == 2:
                end = offsets[target(row['source_offset'], w)]
                require(i < end and not any(r['opcode'] in (0xa0, 0xf0) for r in rows[i+1:end]),
                        'Conditional marker inside Volty Blow')
            elif op == 0xa0:
                require((row['header'] >> 16) & 255 == 11 and w in ([0], [255]),
                        'Unexpected Volty Blow contact')
                contacts.append((row['frame_marker'], w[0]))
            else:
                require(op in (0, 15, 0x14, 0x20, 0x21, 0x22, 0x23, 0x2a, 0x2d, 0x30,
                               0x32, 0x34, 0x35, 0xf0), 'Unknown Volty Blow command')
        start, end = contacts[0][0], contacts[1][0]
        require(contacts == [(start, 0), (end, 255), (None, 255)] and 0 <= start < end,
                'Invalid Volty Blow markers')
        return start, end
    schedule = strike_schedule(data, str(clip))
    hits = [row for row in schedule['events'] if row['kind'] != 'control3']
    require([row['kind'] for row in hits] == ['set', 'clear'] and
            0 <= hits[0]['frame'] < hits[1]['frame'], 'Expected one contact interval')
    return hits[0]['frame'], hits[1]['frame']


def _links(src):
    plan = inspect(src.disc)
    maps, cast, _, _ = iso_scenes.GROUPS['Training']
    require(maps == [plan['setup']['map']], 'Changed training battle map')
    loads = {(flags, tuple(w)) for task in plan['tasks'].values()
             for op, flags, w in task.values() if op == 0x20}
    appearances = {w[0]: w[2] & 1023 for flags, w in loads if flags == 1 and w[1] == 64}
    targets = {w[0]: w[2] & 255 for flags, w in loads if flags == 65}
    effects = {w[0]: (w[2] & 255, w[3] & 65535) for flags, w in loads if flags == 1 and w[1] == 17}
    require({a for a in appearances} | {a & 65535 for a in targets} ==
            {x['actor'] for x in plan['fighters']}, 'Changed training encounter')
    fighters = {**appearances, **targets}
    local, moves, equipment, stats = set(), [], [], []
    models = dict(cast)
    require(fighters.items() <= models.items() and
            all(models[a] == model for a, (model, _) in effects.items()), 'Wrong training cast')
    items = unpack_asset(src.read(23))

    def bind(key, path, root, new=True):
        node = iso_scenes.actor_name(identity)
        moves.append(f'"{key}" "{node}" "{path}" "{root}" "{node}/Model/{model}"')
        if new:
            local.add(path)

    for identity, model in sorted(fighters.items()):
        actor, variant = identity & 65535, identity >> 16
        part = src.component(actor, 0, model)
        rig = actor_scene(part, actor, model, src.tmp)
        nodes = {n.get('source_name'): n['name'] for n in rig['nodes']}
        weapon = 0
        if identity in appearances:
            item, = equipment_visuals(src.bootstrap, items, actor, category=1)['visuals']
            prop, = item['attachments']
            require(models[prop['actor']] == prop['model'], 'Missing battle equipment')
            owner = iso_scenes.actor_name(identity)
            child = iso_scenes.actor_name(prop['actor'])
            mount = nodes[prop['mount']]
            weapon = (struct.unpack_from('<H', items, 28*item['item']+24)[0] >> 7) & 15
            equipment.append(f'"{owner}" {item["category"]} "{child}" {prop["model"]} "{owner}/Model/{model}/{mount}"')
        slot = _motion_slot(src, actor, model, weapon)
        bank = src.component(actor, 3, slot)
        clips = [i//2 for i in members(bank) if i and not i%2]
        first = _window(bank, 25)
        alternate = 75 if actor == 1 else 26 if 26 in clips else 25
        require(alternate in clips, 'Missing alternate training motion')
        second = _window(bank, alternate) if alternate != 25 else first
        stats.append(' '.join(map(str, [actor, variant, model, slot, _hp(src, actor), *first, *second, alternate])))
        for clip in clips:
            path = (f'Combat/Motions/actor-{actor:04d}/model-{model:02d}/'
                    f'group-03-slot-{slot:04d}/clip-{clip:03d}.rmotion')
            bind(f'combat/{identity}/3/{slot}/{clip}', path, nodes['MoveBox'])
        if identity in appearances:
            name = SHARED[actor, model]
            base = members(unpack_asset(member(part, 4)))
            for clip in (1, 31):
                if 2*clip in base:
                    path = f'Scenes/{name}/Motions/actor-{actor:04d}/model-{model:02d}/base-{clip:03d}.rmotion'
                    bind(f'cast/{identity}/{model}/base/{clip}', path, nodes['MoveBox'], new=False)

    for identity, (model, bank) in sorted(effects.items()):
        clips = {w[2] & 65535 for task in plan['tasks'].values() for op, _, w in task.values()
                 if op == 0x23 and w[0] == identity and w[2] >> 24 == 3}
        require(clips, 'Unbound training effect')
        for clip in sorted(clips):
            actor = identity & 65535
            path = f'Scenes/Training/Motions/actor-{actor:04d}/model-{model:02d}/event-{bank:04x}-{clip:03d}.rmotion'
            bind(f'cast/{identity}/{model}/event-{bank:04x}/{clip}', path, '')
    tables = {
        'cast-motions': ['RADIATA_MOTIONS_V3', str(len(moves)), *moves],
        'equipment': ['RADIATA_EQUIPMENT_V1', str(len(equipment)), *equipment],
        'fighters': [f'RADIATA_TRAINING_FIGHTERS_V1 {len(stats)}', *stats],
    }
    return local, tables


def _surfaces(src):
    scene, _ = iso_scenes.story(src.disc, src.index, src.tmp/'training.rmac', 'Training')
    ids = {g['texture'] for m in scene['meshes'] for g in (m, *m.get('submeshes', [])) if g['texture']}
    ids.update(e['texture'] for e in scene['emitters'] if e['texture'])
    catalog = json.loads(iso_textures.CATALOG.read_text(encoding='utf8'))
    shared = {}
    for path, token in sorted(catalog.items()):
        if not path.startswith(MATERIALS) and iso_textures.SOURCE_ID.fullmatch(token):
            shared.setdefault(iso_textures.selector(token), path)
    new, rows = {}, []
    for token in sorted(ids):
        key = iso_textures.selector(token)
        if key not in shared:
            path = MATERIALS + f'material-{len(new):03d}.png'
            new[path] = token
            shared[key] = path
        rows.append((shared[key], token, 'authored128'))
    # Both battles use the same marker and impact effect bindings.
    from iso_battle_bindings import interface_textures
    for name, path in interface_textures().items():
        rows.append((path, name, 'straight' if name == 'cursor' else 'authored128'))
    return new, list(iso_bindings.lines('textures', rows, {}))


def plan(iso, scratch):
    """New non-image files and additional image selectors for packaging."""
    scratch.mkdir(parents=True, exist_ok=True)
    src = Battle(iso, scratch)
    local, _ = _links(src)
    images, _ = _surfaces(src)
    local.update(recipes())
    local.add(SCENE)
    local.update(CONFIG.format(name) for name in iso_scenes.SUPPORT)
    return local, images


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unregistered training visual table')
    if not wanted:
        return
    scratch.mkdir(parents=True, exist_ok=True)
    src = Battle(iso, scratch)
    surfaces = CONFIG.format('scene-textures')
    tables = {}
    if wanted - {surfaces}:
        _, tables = _links(src)
    if surfaces in wanted:
        _, tables['scene-textures'] = _surfaces(src)
    for name, lines in tables.items():
        key = CONFIG.format(name)
        if key in wanted:
            path = output / key
            path.parent.mkdir(exist_ok=True, parents=True)
            with path.open('xb') as out:
                out.write(('\n'.join(lines)+'\n').encode('ascii'))
