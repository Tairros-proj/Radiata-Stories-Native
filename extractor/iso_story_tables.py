"""Link event-derived motion, rest and scene audio records to native assets."""
from pathlib import Path
import math
import struct

from extract_radiata_resources import character_resource_id
import field_event_reader as field
from iso_dialogue import EVENTS, MISSION_FILES, event_commands, events, scene_folder, text
from iso_media import recipe as media_recipe
from iso_motions import recipe as motion_recipe
from iso_source import Disc
from native_actor_assets import event_bank
from native_asset_layout import EFFECT_NAMES
from native_dialogue_assets import alphabet
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset

SPANS = "Config/opening-motion-spans.txt"
MOTIONS = "Config/opening-motions.txt"
REST = "Config/field-rest.txt"
SLEEP = "Config/field-extra-motions.txt"
DOOR = "Config/field-door-motions.txt"
AUDIO = {f"Config/{component}-audio.txt": component for component in EVENTS}
from iso_scenes import REPORT_FIELDS, SUMMONS_FIELDS, WALKABLE_MAPS as ESCORT_FIELDS
MISSION_FIELDS = {"escort": ESCORT_FIELDS}
INHERITED_FIELDS = {"arrival": 49, "gate": 49, "summons": 163, "helencia": 60, "elfborder": 248}
FIELD_AUDIO = {f"Config/{component}-{kind}.txt": component for component in MISSION_FIELDS
               for kind in ("ambient", "field-music")}
SHARED_FIELD_EFFECTS = (6, 7, 15, 23, 24, 50, 51)


def recipes():
    return (SPANS, MOTIONS, REST, SLEEP, DOOR, *AUDIO, *FIELD_AUDIO)


def _opening(disc, group, wanted):
    if SPANS in wanted:
        from iso_scripts import fragments, FRAGMENTS
        rows = [f'"{path}"' for path, _ in fragments(group, alphabet(disc.resource(26)))
                if path.startswith(FRAGMENTS + "motion-")]
        yield SPANS, text(["RADIATA_MOTION_SPANS_V1", str(len(rows)), *rows], crlf=True)
    if MOTIONS in wanted:
        rows = []
        for actor in (6, 7):
            bank = event_bank(disc.resource(character_resource_id(actor)), field.INDEX, actor, 0x1401)
            for slot in members(bank):
                require(slot % 2 == 0, "Unknown opening motion slot")
                clip = slot // 2
                path = f"Scenes/Motions/actor-{actor:04d}/event-1401/clip-{clip:03d}.rmotion"
                require(motion_recipe(path), "Unregistered opening motion")
                rows.append(f'"actor{actor}/event/{clip}" "Actor/{actor}:0" "{path}"')
        yield MOTIONS, text(["RADIATA_MOTIONS_V1", str(len(rows)), *rows], crlf=True)


def _f32(word):
    return struct.unpack("<f", struct.pack("<I", word))[0]


def _field_motions(jack, bank_id, clips):
    bank = event_bank(jack, field.INDEX, 1, bank_id)
    rows = []
    for clip in sorted(clips):
        member(bank, clip * 2)  # Each requested animation must exist.
        path = f"Scenes/Trainee/Motions/actor-0001/model-03/event-{bank_id:04x}-{clip:03d}.rmotion"
        require(motion_recipe(path), "Unregistered field motion")
        rows.append(f'"cast/1/3/event-{bank_id:04x}/{clip}" "Actor/1:0" "{path}" "MoveBox@1" "Actor/1:0/Model/3"')
    return text(["RADIATA_MOTIONS_V3", str(len(rows)), *rows])


def _rest(disc, jack):
    """Resolve the map-163 save contact, then follow the uniform branch in 800:5."""
    from export_native_field_mesh import export as mesh
    from iso_earth_story import castle_calendar
    area = 163
    raw = disc.resource(area + 206)
    tasks = unpack_asset(member(raw, 2))
    flag_id, = [w[0] for _, op, mode, _, w in field.commands(member(tasks, 99))
                if (op, mode) == (0x20, 1) and w[1:] == [33, 0x10001, 0x11401]]
    contact, = {int(p[1]) for row in mesh(raw, area).splitlines()
                if len(p := row.split()) == 11 and p[0] == b"1" and int(p[1]) >= 256}
    activation = [(op, w) for _, op, _, _, w in field.commands(member(tasks, contact & 255))]
    require((6, [800]) in activation and (4, [0x40005]) in activation, "Changed rest task")
    require({w[2] & 0xffffff for op, w in activation if op == 0x23 and w[0] == flag_id} == {1, 2, 3},
            "Changed save flag motions")
    commands = {pc: (op, w) for pc, op, _, _, w in field.commands(field.source("e/800/5/0"))}

    def at(pc, expected):
        op, words = commands[pc]
        require(op == expected, f"Unknown rest command at {pc}")
        return words

    require(at(1544, 2)[2] == area and at(1972, 2)[2] == 339, "Changed trainee branch")
    bank = at(2016, 0x20)[-1] & 65535
    clips = [at(pc, 0x23)[2] & 0xffffff for pc in (2192, 2212, 5796)]
    require(clips == [1, 2, 3] and bank == 0x1449, "Unrecognized sleep bank")
    yield SLEEP, _field_motions(jack, bank, clips)

    # 0x28 uses signed whole-unit X/Z, 0x30 supplies a 3D float position.
    # The two yaw encodings (270 and -90 degrees) name the same cardinal.
    def point(pc, yaw_pc):
        _, x, z, _ = at(pc, 0x28)
        signed = lambda v: (v ^ 32768) - 32768
        return signed(x), 0, signed(z), angle(at(yaw_pc, 0x2d)[-1])

    def angle(word):
        turns = _f32(word) / (math.pi / 2)
        require(abs(turns - round(turns)) < 1e-6, "Unrecognized rest orientation")
        return ((round(turns) + 2) % 4 - 2) * (math.pi / 2)

    start = point(2084, 2144)
    wake = (*map(_f32, at(5488, 0x30)[2:]), angle(at(5512, 0x2d)[-2]))
    finish = point(5828, 5892)
    hour = at(4316, 0xc5)[0] >> 8 & 255
    dark, light = (at(pc, 0x67)[0] & 65535 for pc in (2260, 5736))
    delay = _f32(at(5768, 3)[1])
    _, variable, delta = at(1324, 0x14)
    values = (*start, *wake, *finish, hour, dark, light, delay, variable, delta)
    yield REST, text(["RADIATA_REST_V1 1",
                      f'{area} {contact} "cast/{flag_id}/1/event-1401/" "cast/1/3/event-{bank:04x}/"',
                      " ".join(f"{x:.9g}" for x in values), castle_calendar(disc)])


def _door_clips(disc):
    # Area 165 uses both hinge directions and the standard knock. Include
    # only its requested clips, not every unrelated motion in the bank.
    tasks = unpack_asset(member(disc.resource(165 + 206), 2))
    clips = {w[1] & 0xffffff for slot, (pos, _) in members(tasks).items()
             if tasks[pos:pos + 4] == b"EVD\x01"
             for _, op, mode, _, w in field.commands(member(tasks, slot))
             if (op, mode) == (0x23, 2) and w[1] >> 24 == 2}
    require(clips == {1, 2, 7}, "Unknown door motion set")
    return clips


def mission_ambient(disc, area):
    """Static startup layers of map program 298, preceding any clock branches."""
    data = unpack_asset(member(disc.resource(area + 206), 2))
    rows = []
    if 298 not in members(data):
        return rows
    for _, op, flags, _, words in field.commands(member(data, 298)):
        if op in (0, 0x0f) or (op == 0x14 and words == [0xf10, 1000, 0]):
            break
        require(op == 0x75 and flags in (0, 0x82) and len(words) == (7 if flags else 4),
                f"Unknown map {area} sound setup")
        key, cue, volume, pan, *_ = words
        if key >> 16 == 8 and cue==207:
            # Smithy hammer: timed one-shot, not a continuous room loop.
            continue
        require(key >> 16 == 0x88 and volume >> 16 in (0, 12), "Unknown map sound bank")
        # Named source nodes follow the same centered policy as field routes.
        pan = 64 if flags else pan
        require(volume & 65535 <= 127 and pan <= 127, "Invalid map sound gain or pan")
        rows.append((area, cue, volume & 65535, pan))
    return rows


def _mission_field(disc, component, areas=None):
    from iso_media import AMBIENT_LAYERS
    ambient, score = [], []
    for area in MISSION_FIELDS[component] if areas is None else areas:
        data = unpack_asset(member(disc.resource(area + 206), 2))
        cue, = [w[0] & 65535 for _, op, _, _, w in field.commands(member(data, 0)) if op == 0x70]
        score.append((area, cue))
        for owner, key, gain, pan in mission_ambient(disc, area):
            for part in range(len(AMBIENT_LAYERS.get(key,(None,)))):
                ambient.append((owner,key+part*1000,gain,pan))
    return score, ambient


def _mission_tables(component, routes):
    score, ambient = routes
    return {
        f"Config/{component}-ambient.txt": text(
            ["RADIATA_FIELD_AMBIENT_V1", str(len(ambient)),
             *(f"{area} {area} {cue} {gain} {pan}" for area, cue, gain, pan in ambient)]),
        f"Config/{component}-field-music.txt": text(
            [f"RADIATA_FIELD_MUSIC_V1 {len(score)}", *(f"{area} {cue}" for area, cue in score)]),
    }


def encounter_music(disc, areas):
    """Resolve map spawns to their bound field scripts, including alternate slots."""
    from native_actor_assets import character_component
    from native_combat_assets import battle_setup
    index = disc.resource(5)
    seen = {}
    for area in areas:
        tasks = unpack_asset(member(disc.resource(area + 206), 2))
        for _, op, flags, _, words in field.commands(member(tasks, 99)):
            if (op, flags) != (0x20, 1) or words[1] not in (3, 11) or words[2] != 0x10101:
                continue
            actor, slot = words[0] & 65535, words[3] & 65535
            if (actor, slot) in seen:
                continue
            bank = character_component(disc.resource(character_resource_id(actor)), index, actor, 7, slot)
            programs = member(bank, 2)
            tracks = set()
            if 10 in members(programs):
                for _, code, mode, _, w in field.commands(member(programs, 10)):
                    if code == 0x16:
                        setup = battle_setup(dict(opcode=code, flags=mode, operands=w))
                        require(setup["map"] == 65535, "Encounter leaves current field")
                        if setup["bgm"]:
                            tracks.add(setup["bgm"])
            seen[actor, slot] = tracks
    return set().union(*seen.values())


def _event_audio(component, group, disc=None):
    music, effects = set(), set()
    bank = prepared = None
    active = INHERITED_FIELDS.get(component)
    if active is not None:
        effects.update((area, key) for area, key, *_ in mission_ambient(disc, active))
        tasks = unpack_asset(member(disc.resource(active + 206), 2))
        music.update(w[0] & 65535 for _, op, _, _, w in field.commands(member(tasks, 0)) if op == 0x70)
    for event in EVENTS[component]:
        commands = member(unpack_asset(member(group, event)), 0)
        rows = event_commands(component, event, commands)
        for row in rows:
            op, flags, words = row["opcode"], row["flags"], row["operands"]
            if op == 0x70 and (track := words[0] & 65535):
                music.add(track)
            if op == 0x74 and flags == 9:
                bank = words[0]
            if op == 0x40:
                prepared = words[0]
            if op == 0x44:
                active = prepared
                if component in MISSION_FILES:
                    effects.update((area, key) for area, key, *_ in mission_ambient(disc, active))
                    if component in INHERITED_FIELDS:
                        tasks = unpack_asset(member(disc.resource(active + 206), 2))
                        music.update(w[0] & 65535 for _, op, _, _, w in field.commands(member(tasks, 0)) if op == 0x70)
            if op == 0x75:
                if (flags, words[0], len(words)) in ((0, 0x200000, 4), (0x41, 0x600000, 4), (0x82, 0x800000, 7)):
                    # Common effects attached to an actor or named map node.
                    owner = 0
                elif component in MISSION_FILES and words[0] >> 16 == 0x88:
                    require(active and (flags, len(words)) in ((0, 4), (0x82, 7)), "Unknown mission ambience")
                    owner = active
                else:
                    owner = {0x290000: bank, 0x280000: active}.get(words[0])
                    require(flags == 0 and owner, "Unknown event effect bank")
                effects.add((owner, words[1]))
    return music, effects


def _effect_path(component, owner, cue):
    path = f"Audio/Effects/{scene_folder(component)}/bank-{owner:03d}/cue-{cue:03d}.wav"
    media_recipe(path)
    return path


def _effect(component, bank, cue, *, alias=None):
    path = _effect_path(component, bank if alias is None else alias, cue)
    return f'{bank} {cue} "{path}"'


def field_effect_path(bank, cue):
    """Shared, event and actor-attached effects in the escort mixer."""
    if not bank and cue < len(EFFECT_NAMES):
        return f'Audio/Effects/{EFFECT_NAMES[cue]}.wav'
    if bank in SUMMONS_FIELDS:
        group,owner={216:('trainee',166),217:('departure',160),220:('escort',500)}.get(cue,('escort',bank))
        return _effect_path(group,owner,cue)
    if bank in REPORT_FIELDS:
        # Keep each emitter's own map key. Share only PCM-identical
        # programs, including the normal hinge program from the castle.
        group, owner = {225: ("escort",173), 217: ("departure",160),
                        180: ("escort",21), 265: ("escort",173),
                        285: ("trainee",384)}.get(cue, ("escort",bank))
        return _effect_path(group, owner, cue)
    group = "trainee" if not bank and cue in SHARED_FIELD_EFFECTS else "escort"
    return _effect_path(group, bank, cue)


def track_path(component, cue):
    folder = "Postcombat" if component == "meeting" and cue == 38 else scene_folder(component)
    if component in MISSION_FILES:
        folder = {35: "Opening", 103: "Trainee", 101: "Meeting",
                  16: "Escort", 45: "Escort"}.get(cue, folder)
        if component in ('summons','helencia'):
            folder = {6: 'Escort', 54: 'Escort'}.get(cue, folder)
        if component=='elfborder' and cue==11:
            folder='Escort'
    return f"Audio/Music/{folder}/track-{cue:03d}.wav"


def report_media(disc):
    """Exact refresh set for the report events and their castle district."""
    from iso_caravan import REPORT
    from iso_earth_story import story_media
    from iso_field_routes import report_gates, report_rooms
    from iso_field_speech import _warnings
    paths = story_media(disc, REPORT)
    paths.update(('Config/escort-ambient.txt','Config/escort-field-music.txt','Config/field-portraits.txt',
                  'Config/field-talk.txt','Config/field-lines.txt'))
    cues = {cue for (*_, first, second), _ in report_gates(disc) for cue in (first,second)}
    for area, _, _, doors, contacts in report_rooms(disc):
        paths.update(field_effect_path(*door['sound']) for door in doors)
        cues.update(cue for _,cue,*_ in contacts if cue)
    calls = dict(_warnings(disc))
    paths.update(f'Audio/Voice/Field/cue-{calls[c]:06d}.wav' for c in cues)
    score, ambient = _mission_field(disc,'escort',REPORT_FIELDS)
    paths.update(track_path('escort',cue) for _,cue in score if cue)
    paths.update(field_effect_path(area,cue) for area,cue,*_ in ambient)
    return paths


def _field_audio(disc, jack, music, effects):
    from export_native_field_audio import DOORS, notifications
    from export_native_field_kick import kick_motion
    from export_native_field_knocks import contacts
    from export_native_field_vocals import requests
    from export_native_trainee import FIELD_MAPS
    from iso_field_routes import sound_rows

    ambient, overrides = sound_rows(disc)
    music.update(w[0] & 65535 for area in FIELD_MAPS
                 for _, op, _, _, w in field.commands(field.source(f"m/{area}/0")) if op == 0x70)
    score = dict.fromkeys(sorted(music))
    score.update(dict.fromkeys(int(row.split()[1]) for row in overrides))
    extra = {}
    for row in ambient:
        area, owner, key, _, _ = map(int, row.split())
        if area in FIELD_MAPS:
            effects.add((owner, key))
        else:
            extra[owner, key] = None
    bindings = dict.fromkeys(sorted(effects))
    bindings.update(extra)
    rows = [_effect("trainee", bank, cue) for bank, cue in bindings]
    *_, swing, contact = kick_motion(None, field.INDEX, jack, disc=disc)
    rows.extend(_effect("trainee", 0, i) for i in (swing, contact))
    rows.extend(f'0 {i} "Audio/Effects/{stem}.wav"' for i, stem in enumerate(EFFECT_NAMES))
    sparkle = event_bank(disc.resource(character_resource_id(4013)), field.INDEX, 4013, 0x1401)
    reward, = struct.unpack_from("<I", unpack_asset(member(sparkle, 9)), 24)
    rows.extend(_effect("trainee", 0, i) for i in sorted([*notifications(), reward, 23]))
    # Door effects share the same rendered one-shot in the native package.
    rows.extend(_effect("trainee", area, 285, alias=DOORS[0]) for area in DOORS)
    voices = dict(requests())
    # 96's repeat greeting is the same recorded line as the first one.
    calls = {pc: w for pc, op, _, _, w in field.commands(field.source("a/96/2/4")) if op == 0x75}
    require(calls[0x134] == calls[0x1f0], "Changed repeat greeting")
    voices[9614] = voices[9615] = voices[9602]
    rows.extend(f'176 {notice} "Audio/Voice/Field/cue-{key:06d}.wav"' for notice, key in voices.items())
    door_bank = event_bank(jack, field.INDEX, 1, 0x803)
    knock, = {cue for _, cue, *_ in contacts(7, door_bank)}
    rows.append(_effect("trainee", 0, knock))
    return score, rows


def _audio(disc, group, component, jack, routes=None):
    music, effects = _event_audio(component, group, disc)
    if component == "trainee":
        score, rows = _field_audio(disc, jack, music, effects)
    elif component in MISSION_FILES:
        if routes is not None:
            score, ambient = routes
            from iso_field_routes import earth_doors, automatic_gates, entry_gates
            effects.update(d['sound'] for d in earth_doors(disc))
            effects.update(d['sound'] for d in automatic_gates(disc))
            effects.update(d['sound'] for d in entry_gates(disc) if d['sound'][1])
            effects.update((area,cue) for area in (446,448,449,451,459,460) for cue in (200,322))
            music.update(cue for _, cue in score if cue)
            effects.update((area, key) for area, key, *_ in ambient)
            music.update(encounter_music(disc, (500, 8, 1, 10)))
            if component=='escort':
                from iso_field_shots import audio_events, meeting_effects
                from iso_mine_events import shake_sounds
                effects.update(shake_sounds(disc))
                effects.update(meeting_effects(disc))
                tracks, cues = audio_events(disc)
                music.update(tracks)
                effects.update(cues)
                import iso_caravan
                tracks, cues = iso_caravan.audio_events(disc)
                music.update(tracks)
                effects.update(cues)
        score = sorted(music)
        rows = []
        for bank, cue in sorted(effects):
            # A cinematic can also request a regular interaction sound
            # (e.g. the common actor-bound knocks). The field owns one
            # catalog entry per (bank, cue), regardless of emitter type.
            if routes is not None and not bank and (cue < len(EFFECT_NAMES) or cue in SHARED_FIELD_EFFECTS):
                continue
            if (routes is not None and bank in REPORT_FIELDS) or bank in SUMMONS_FIELDS:
                rows.append(f'{bank} {cue} "{field_effect_path(bank,cue)}"')
                continue
            if (component,bank,cue)==('summons',819,316):
                from iso_media import AMBIENT_LAYERS
                for part in range(len(AMBIENT_LAYERS[cue])):
                    path=f'Audio/Effects/Summons/bank-{bank}/cue-{cue}-layer-{part}.wav'
                    media_recipe(path)
                    rows.append(f'{bank} {cue+part*1000} "{path}"')
                continue
            # Preserve each map owner in the mixer; identical loop samples
            # can share one file across scenes and field routes.
            sheet, alias = component, bank
            if bank in ESCORT_FIELDS and cue%1000 in (183,223):
                part, source = divmod(cue,1000)
                owner = {183:21,223:454}[source]
                path=f'Audio/Effects/Escort/bank-{owner:03d}/cue-{source}-layer-{part}.wav'
                media_recipe(path)
                rows.append(f'{bank} {cue} "{path}"')
                continue
            if 0 < bank < 1000:
                sheet, alias = {216: ("trainee", 166), 217: ("departure", 160),
                                220: ("escort", 500), 227: ("escort", 1),
                                181: ("escort", 49), 205: ("escort", 20)}.get(cue, (component, bank))
                if 20 <= bank <= 40 or 440 <= bank <= 467:
                    alias = {285:20,180:21,188:21,182:440,215:440,224:440}.get(cue,alias)
                if component=='summons':
                    sheet, alias = {180:("escort",21),225:("escort",173),240:("trainee",163),
                                    182:("escort",440)}.get(cue,(sheet,alias))
                # Opposite sides of the Earth Valley entrance share the
                # same sequence and samples but retain their map ownership.
                if (component,bank,cue)==("escort",49,287):
                    alias = 20
            rows.append(_effect(sheet, bank, cue, alias=alias))
        if routes is not None:
            # Menu, item notices, kicks and common interactions share the
            # already-installed effects with the first playable field.
            rows.extend(f'0 {i} "{field_effect_path(0,i)}"' for i in (*range(len(EFFECT_NAMES)), *SHARED_FIELD_EFFECTS))
            # The field and training player share Jack's weapon, hit and
            # reaction owners. The combat catalog also covers common cue 17.
            from iso_battle import Battle
            from iso_battle_speech import catalogs
            rows.extend(catalogs(Battle(disc.path, None))["audio"][2:])
    else:
        score = sorted(music)
        # The common door sounds are already installed with field interaction.
        rows = [_effect("trainee" if bank == 0 and cue in (23, 24) else component, bank, cue)
                for bank, cue in sorted(effects)]
    if component in ('trainee','escort'):
        from iso_challenges import audio_events as resident_audio
        rows.extend(resident_audio(disc, component))
        if component=='escort':
            from iso_field_speech import bindings
            rows.extend(f'176 {cue} "{path}"' for cue,path in bindings(disc).items())
        # 30:3f5ac0, successful restorative. Shared with the battle bag.
        from iso_attack_audio import common
        path = common(94)
        media_recipe(path)
        rows.append(f'0 94 "{path}"')
    # A party window uses the common acquisition cue even outside a
    # walkable field. Keep the binding in the same bundle as its notice.
    if component in ('summons','elfborder'):
        rows.append(_effect('trainee',0,6))
    tracks = [f'0 {cue} "{track_path(component,cue)}"' for cue in score]
    return text([f"RADIATA_SCENE_AUDIO_V1 {len(tracks)} {len(rows)}", *tracks, *rows],
                crlf=component == "opening")


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    if not wanted:
        return
    require(not wanted.difference(recipes()), "Unregistered story table")
    disc = Disc(iso)
    previous = field._disc
    try:
        field.set_disc(disc)
        group = events(disc, field.INDEX)
        rows = dict(_opening(disc, group, wanted))
        jack = disc.resource(character_resource_id(1))
        if wanted.intersection((SLEEP, REST)):
            rows.update(_rest(disc, jack))
        if DOOR in wanted:
            rows[DOOR] = _field_motions(jack, 0x803, _door_clips(disc))
        groups = {500: group}
        for component in EVENTS:
            path = f"Config/{component}-audio.txt"
            routes = None
            if component in MISSION_FIELDS and (path in wanted or
                    any(FIELD_AUDIO.get(p) == component for p in wanted)):
                routes = _mission_field(disc, component)
                rows.update(_mission_tables(component, routes))
            if path in wanted:
                file = MISSION_FILES.get(component, 500)
                if file not in groups:
                    groups[file] = events(disc, field.INDEX, file)
                rows[path] = _audio(disc, groups[file], component, jack, routes)
    finally:
        field.set_disc(previous)
    for path in sorted(wanted):
        target = output / path
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as stream:
            stream.write(rows[path])
