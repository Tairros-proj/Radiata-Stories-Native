"""Rebuild the native first-fight catalogs, animations and HUD from a US disc.

Each registered group is an independently runnable extraction step. No decoder
executables, captured game state or prior asset output are used.
"""
from pathlib import Path
from functools import cached_property, lru_cache
import json
import struct
import tempfile
import iso_attack_effects as attack_effects
import iso_cast_effects

from iso_source import Disc
from extract_radiata_resources import character_resource_id
from radiata_archive import member, members, unpack_asset
from native_actor_assets import character_component, event_bank
from native_scene_assets import compile_scene, extract, bind_world_particles

ACTORS = {1: 1, 3: 3}  # actor ID -> model slot
VISUALS = 'Combat/Visuals/map-0388/'
STATS = 'Combat/Stats/first-roster.rstats'
BOUNDARY = 'Combat/Maps/map-0388.rboundary'
AI = 'Combat/Behaviors/actor-0003.rbehavior'
TECH = {a: f'Combat/Techniques/actor-{a:04d}.rtech' for a in ACTORS}
GRAPHS = {a: VISUALS + f'locomotion-{a:04d}.rgraph' for a in ACTORS}
GROUPS = {}


def config(names):
    return [f'Config/combat-{key}.txt' for key in names.split()]


def group(*names):
    def register(function):
        if set(names) & set(recipes()):
            raise ValueError(f'Repeated battle recipe in {function.__name__}')
        GROUPS[function] = set(names)
        return function
    return register


def recipes():
    return set().union(*GROUPS.values())


def crlf(text):
    # Some native catalogs were built with write_text on Windows, others
    # with write_bytes. Preserve their exact hashes even on other hosts.
    return text.replace('\n', '\r\n').encode()


class Battle:
    def __init__(self, iso, tmp):
        self.disc = Disc(iso)
        self.read = self.disc.resource
        self.tmp = tmp
        self.archive = lru_cache(maxsize=3)(self._archive)
        self.component = lru_cache(maxsize=6)(self._component)

    @cached_property
    def index(self):
        return self.read(5)

    @cached_property
    def elf(self):
        return self.disc.elf()

    def external(self, number, descriptor, slot):
        start, end = members(range(self.disc.size(number)), member(self.index, descriptor))[slot]
        return unpack_asset(self.read(number, start, end-start))

    @cached_property
    def bootstrap(self):
        from story_event_reader import inventory
        story = self.external(186, 0, 800)
        event = unpack_asset(member(unpack_asset(member(story, 2)), 0))
        return inventory(event)['instructions']

    @cached_property
    def encounter(self):
        from story_event_reader import inventory
        from native_combat_assets import encounter_entry
        chapter = self.external(186, 0, 500)
        event = unpack_asset(member(unpack_asset(member(chapter, 2)), 0))
        return encounter_entry(inventory(event)['instructions'])

    def _archive(self, actor):
        return self.read(character_resource_id(actor))

    def _component(self, actor, group, slot):
        return character_component(self.archive(actor), self.index, actor, group, slot)

    def extract_scene(self, model, asset_id):
        source = self.tmp / 'source.fps'
        source.write_bytes(model)
        return extract(source, asset_id=asset_id, geometry_only=True)


@group('Config/roadbattle-calls.txt')
def reinforcements(src):
    from iso_road_calls import calls
    return {'Config/roadbattle-calls.txt': calls(src)}


@group('Config/roadbattle-decisions.txt')
def field_decisions(src):
    from iso_road_decisions import decisions
    return {'Config/roadbattle-decisions.txt': decisions(src)}


@group('Config/boss-decisions.txt')
def boss_decisions(src):
    from iso_boss_decisions import decisions
    return {'Config/boss-decisions.txt': decisions(src)}


@group('Config/party-actions.txt')
def ally_actions(src):
    from iso_party_actions import actions
    return {'Config/party-actions.txt': actions(src)}


@group('Config/party-decisions.txt')
def ally_decisions(src):
    from iso_party_decisions import decisions
    return {'Config/party-decisions.txt': decisions(src)}


@group('Config/roadbattle-options.txt')
def field_options(src):
    from iso_road_decisions import options
    return {'Config/roadbattle-options.txt': options(src)}


@group(*TECH.values(), AI, *config('resources actor-properties names action-policy'))
def actors(src):
    from native_combat_techniques import techniques
    from compile_native_combat_techniques import compile_catalog as actions
    from native_combat_behavior import behavior
    from compile_native_combat_behavior import compile_catalog as decisions
    from export_native_combat_actor_properties import rcad_property_3a
    from native_dialogue_windows import roster_names
    from native_dialogue_assets import alphabet
    from compile_native_combat_actions import compile_policy

    overlay = unpack_asset(src.read(29))
    base = struct.unpack_from('<I', overlay, 8)[0]
    orders = list(struct.unpack_from('<31b', overlay, 0x3f3a60 - base))
    catalog, _ = decisions(behavior(src.component(3, 8, 1)), orders)
    out = {AI: crlf(catalog)}
    out['Config/combat-action-policy.txt'] = crlf(compile_policy(src.read(29))[0])
    bank = unpack_asset(src.read(183))
    names = roster_names(src.read(18), alphabet(src.read(26)))
    properties = ['RADIATA_COMBAT_ACTOR_PROPERTIES_V1', str(len(ACTORS))]
    roster = [f'RADIATA_COMBAT_NAMES_V1 {len(ACTORS)}']
    registry = [f'RADIATA_COMBAT_RESOURCES_V3 1 {len(ACTORS)}', f'"{STATS}"',
                'map 388 "Scenes/Locations/map-0388/scene.rscene" "Config/map-0388-textures.txt" '
                f'"{VISUALS}visuals.txt" "{BOUNDARY}"']
    for actor, model in ACTORS.items():
        out[TECH[actor]] = actions(techniques(unpack_asset(member(bank, actor))), actor == 1)
        rcad = unpack_asset(member(src.component(actor, 0, model), 0))
        properties.append(f'{actor} {model} {rcad_property_3a(rcad)}')
        roster.append(f'{actor} "{names[actor]}"')
        registry.append(f'actor {actor} "{TECH[actor]}" "{AI if actor == 3 else "-"}"')
    out['Config/combat-actor-properties.txt'] = crlf('\n'.join(properties) + '\n')
    out['Config/combat-resources.txt'] = ('\n'.join(registry) + '\n').encode()
    out['Config/combat-names.txt'] = ('\n'.join(roster) + '\n').encode()
    return out


@group(STATS, *config('loadouts'))
def stats(src):
    from native_combat_stats import roster_stats, equipment_stats, serialize_catalog, selected_skill_stats
    from native_equipment_assets import bootstrap_equipment
    from native_bootstrap_flags import bootstrap_flag_prefix, command_defaults_from_writes

    rows, items = map(unpack_asset, (src.read(18), src.read(23)))
    skill_bank = src.external(206, 25, 5)
    skills = unpack_asset(member(skill_bank, 2))
    commands = src.bootstrap
    flags = bootstrap_flag_prefix(commands)['writes']
    # Resident command defaults: 4 rows of five 16-bit flag offsets.
    elf = src.elf
    start, base = struct.unpack_from('<II', elf, 52 + 32 + 4)
    offsets = struct.unpack_from('<20H', elf, start + 0x372680 - base)
    loadouts = ['RADIATA_COMBAT_LOADOUTS_V1', str(len(ACTORS))]
    definitions = []
    for actor, model in ACTORS.items():
        gear = bootstrap_equipment(commands, actor)['items']
        weapon, = [e['item'] for e in gear if items[28*e['item'] + 0x14] >> 4 == 1]
        field, = struct.unpack_from('<H', items, 28*weapon + 0x18)
        default = '0'
        if actor == 1:
            row = ((field >> 7 & 15) - 1) * 5
            slots = command_defaults_from_writes(offsets[row:row+5], flags)
            default = '2 ' + ' '.join(map(str, slots))
        loadouts.append(f'{actor} {model} {field} {default}')
        definitions.append(dict(actor=actor, active_effects=0, seed=roster_stats(rows, actor),
                                equipment=[equipment_stats(items, e['item']) for e in gear],
                                skills=selected_skill_stats(rows, actor, skills)))
    return {STATS: crlf(serialize_catalog(definitions)),
            'Config/combat-loadouts.txt': crlf('\n'.join(loadouts)+'\n')}


@group(BOUNDARY, VISUALS + 'camera-boundary.rcboundary', VISUALS + 'camera.txt')
def camera(src):
    from native_combat_boundary import boundary, compile_boundary
    import native_combat_camera as cam

    blocks = unpack_asset(member(src.read(594), 5))
    path = VISUALS + 'camera-boundary.rcboundary'
    recipe = dict(format='radiata.native-battle-camera-recipe.v1', captured_actor=1, map_root='Root@0',
                  capture=dict(offset=[0, -100, 0], initial_retention=1, retention=.4,
                               transition_ticks=30, minimum_y=-200, maximum_y=0),
                  orbit=dict(heading_offset=struct.unpack('<f', struct.pack('<I', 0x40490fdb))[0],
                             absolute_height_from_map_root=True, boundary_height_response=1),
                  boundary=path, focal_multiplier=1)
    return {BOUNDARY: compile_boundary(boundary(blocks)),
            path: cam.compile_boundary(cam.camera_boundary(blocks)),
            VISUALS + 'camera.txt': cam.compile_camera_config(recipe)}


@group(VISUALS + 'motion-graphs.txt', *config('travel-settings'))
def locomotion(src):
    from native_combat_locomotion_graphs import source_battle_tables, import_battle_locomotion
    tables = source_battle_tables(src.elf)
    # The actual graph payloads are emitted by iso_motions.
    rows = ['RADIATA_COMBAT_MOTION_GRAPHS_V1', str(len(GRAPHS))]
    rows.extend(f'{actor} "{key}"' for actor, key in GRAPHS.items())
    settings = ['RADIATA_COMBAT_TRAVEL_SETTINGS_V1', str(len(GRAPHS))]
    for actor, slot in ((1, 1), (3, 2)):
        model = ACTORS[actor]
        bank = members(src.component(actor, 3, slot))
        clips = {i: f'combat/{actor}/3/{slot}/{i}' for i in range(1, 256) if 2*i in bank}
        graph = import_battle_locomotion(clips, tables)
        rcad = unpack_asset(member(src.component(actor, 0, model), 0))
        rate, tolerance = struct.unpack_from('<2f', rcad, 12)
        settings.append(f'{actor} {model} {rate:.9g} {tolerance:.9g} ' +
                        ' '.join(map(str, graph['source']['availability'])))
    return {VISUALS + 'motion-graphs.txt': crlf('\n'.join(rows) + '\n'),
            'Config/combat-travel-settings.txt': crlf('\n'.join(settings)+'\n')}


@group(*config('speech speech-rules speech-conditions audio'))
def speech(src):
    from iso_battle_speech import catalogs
    return {f'Config/combat-{key}.txt': crlf('\n'.join(lines)+'\n') for key, lines in catalogs(src, attacks=True).items()}


@group(*config('meter-layout meter-effects meters full hits total impact damage portrait-art'))
def hud(src):
    from export_native_combat_hud import load_layout, load_effects
    from export_native_combat_damage import track_text, total_rows, impact_rows
    from export_native_combat_full import full_rows
    from export_native_combat_hits import hit_rows

    bank = unpack_asset(member(src.read(203), 4, member(src.index, 10)))
    result = {'meter-layout': crlf(load_layout(bank)), 'meter-effects': crlf(load_effects(bank)),
              'full': crlf(track_text('RADIATA_COMBAT_FULL_V1', full_rows(bank))),
              'hits': crlf(track_text('RADIATA_COMBAT_HITS_V1', hit_rows(bank))),
              'total': track_text('RADIATA_COMBAT_TOTAL_V1', total_rows(member(bank, 270), member(bank, 276))).encode(),
              'impact': track_text('RADIATA_COMBAT_IMPACT_V1', impact_rows(member(bank, 10))).encode()}
    for name, entries in {'meters': [('meters', 'Meters'), ('fills', 'Fills')],
                          'damage': [('damage', 'Damage')],
                          'portrait-art': [('portrait/frame', 'PortraitFrame')]}.items():
        body = ''.join(f'{key} "Textures/Combat/HUD/{file}.png" straight\n' for key, file in entries)
        result[name] = crlf(f'RADIATA_TEXTURES_V2\n{len(entries)}\n{body}')
    return {f'Config/combat-{key}.txt': value for key, value in result.items()}


@group('Combat/Interface/Target.rscene')
def cursor(src):
    import export_native_combat_cursor as target
    archive = src.archive(target.ACTOR)
    model = unpack_asset(member(archive, target.MODEL))
    scene = src.extract_scene(model, 'cursor')
    return {target.SCENE: compile_scene(target.animated_cursor(scene, model, archive, src.index))}


@group(*config('impacts'), 'Combat/Effects/Hits/Critical.rscene', 'Combat/Effects/Hits/Impact.rscene')
def sparks(src):
    import export_native_combat_sparks as hits

    model = unpack_asset(member(src.component(hits.ACTOR, 0, 1), 1))
    bank = event_bank(src.archive(hits.ACTOR), src.index, hits.ACTOR, 0x1401)
    base = src.extract_scene(model, hits.PREFIX)
    base['emitters'], _ = bind_world_particles(model, base, hits.PREFIX)
    keys = {f'{hits.PREFIX}/embedded-fis-{offset:08x}': f'{hits.PREFIX}/{name.lower()}'
            for offset, name in hits.TEXTURES.items()}
    rows = ['RADIATA_COMBAT_IMPACTS_V1', str(len(hits.CLIPS))]
    out = {}
    for number, request, name, _ in hits.CLIPS:
        motion = unpack_asset(member(bank, 2 * number))
        clip = hits.build_clip(base, motion, model, keys)
        path = f'Combat/Effects/Hits/{name}.rscene'
        out[path] = compile_scene(clip)
        key = ' '.join(map(str, request))
        rows.append(f'{key} "{path}" {clip["motion_duration"]:g} "{clip["nodes"][1]["name"]}"')
    out['Config/combat-impacts.txt'] = ('\n'.join(rows) + '\n').encode()
    return out


@group(*iso_cast_effects.recipes())
def cast_effects(src):
    return iso_cast_effects.compile_casts(src)


@group(*iso_cast_effects.duel_recipes())
def duel_cast_effects(src):
    return iso_cast_effects.compile_casts(src, duel=True)


@group(attack_effects.CATALOG, *attack_effects.STYLE_FILES, *(attack_effects.scene_name(label) for label in attack_effects.LAYERS.values()))
def road_effects(src):
    return attack_effects.compile_attack(src)


@group(attack_effects.DUEL_CATALOG)
def duel_effects(src):
    return attack_effects.compile_attack(src, duel=True)


@group(*config('swings strikes'), *(f'Combat/Effects/Swings/slash_{style}.rscene'
                                   for style in ('thin120', 'thick90', 'thick120')))
def swings(src):
    import export_native_combat_trails as trail
    from native_combat_strike import strike_schedule, compile_strikes

    archive = src.archive(trail.TRAIL)
    model = unpack_asset(member(archive, 1))
    bank = event_bank(archive, src.index, trail.TRAIL, 0x1401)
    base = src.extract_scene(model, 'swing')
    rows = ['RADIATA_COMBAT_SWINGS_V1', str(len(trail.SELECTIONS))]
    out, strikes = {}, []
    for selection in trail.SELECTIONS:
        actor, group, slot, clip = selection
        event = unpack_asset(member(src.component(actor, group, slot), clip*2 + 1))
        row = trail.swing(event, selection)
        strikes.append(strike_schedule(event, row['motion']))
        motion = unpack_asset(member(bank, 2*row['clip']))
        binary, part, duration = trail.selected_scene(base, model, motion)
        path = row['scene'] = f'Combat/Effects/Swings/{part}.rscene'
        if out.setdefault(path, binary) != binary:
            raise ValueError(f'Conflicting swing effects at {path}')
        values = [row['start'], row['detach'], duration, *row['scale'], *row['position'], *row['rotation']]
        rows.append(' '.join([json.dumps(row[k]) for k in ('motion', 'scene', 'mount')] +
                             [format(v, '.9g') for v in values]))
    out[trail.SCHEDULE] = ('\n'.join(rows) + '\n').encode()
    out['Config/combat-strikes.txt'] = compile_strikes(strikes)
    return out


@group(VISUALS + 'dynamics.txt')
def fighter_dynamics(src):
    """Only the active map's fighter models; no story bystanders or effect rigs."""
    from native_dynamics_assets import bind_dynamics, compile_dynamics
    chains = []
    for actor, model in ACTORS.items():
        data = unpack_asset(member(src.component(actor, 0, model), 1))
        token = f'actor-{actor:05d}-model-{model:02d}/member-0001/decoded-0000'
        chains.extend(bind_dynamics(data, src.extract_scene(data, token), f'Actor/{actor}:0/Model/{model}'))
    return {VISUALS + 'dynamics.txt': compile_dynamics(chains)}


@group(*config('charge-auras geometry portraits special-faces special-target-faces'),
       VISUALS + 'scene.rscene', VISUALS + 'shadows.txt', VISUALS + 'occlusion.txt',
       VISUALS + 'support-geometry.txt', VISUALS + 'environment.txt', VISUALS + 'contact-geometry.txt',
       VISUALS + 'visuals.txt', VISUALS + 'action-motions.txt', VISUALS + 'textures.txt',
       VISUALS + 'motion-parents.txt', *config('entry motion-faces particle-controls'))
def world(src):
    from iso_battle_arena import arena
    from iso_battle_bindings import catalogs
    scene, visuals, configs = arena(src, ACTORS)
    catalogs(src, scene, visuals, configs, ACTORS, VISUALS)
    return {VISUALS + 'scene.rscene': compile_scene(scene),
            **{VISUALS + key + '.txt': data for key, data in visuals.items()},
            **{f'Config/combat-{key}.txt': data for key, data in configs.items()}}


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    unknown = wanted - recipes()
    if unknown:
        raise ValueError(f'Unknown battle outputs: {sorted(unknown)}')
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='fight-', dir=scratch) as folder:
        src = Battle(iso, Path(folder))
        for build, paths in GROUPS.items():
            if not paths & wanted:
                continue
            assets = build(src)
            if assets.keys() != paths:
                raise ValueError(f'Unexpected {build.__name__} outputs: {assets.keys() ^ paths}')
            for key in sorted(paths & wanted):
                dest = output / key
                dest.parent.mkdir(parents=True, exist_ok=True)
                with dest.open('xb') as f:
                    f.write(assets[key])
