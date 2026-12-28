"""Compile the active resident schedule -> kick task -> encounter -> return path."""
from collections import defaultdict
from functools import lru_cache

from extract_radiata_resources import character_resource_id
from field_event_reader import commands
from iso_earth_story import leisure
from iso_road_encounters import _appointments, _jobs, assignment, elder_assignment
from iso_source import Disc
from native_actor_assets import character_component
from native_combat_assets import battle_setup
from native_scene_assets import require
from radiata_archive import keyed_slot, member, members, unpack_asset

CATALOG = 'Config/resident-challenges.txt'


def recipes():
    return (CATALOG,)


def _event(disc, index, file, script):
    group = unpack_asset(member(disc.resource(186), file, member(index, 0)))
    return commands(member(unpack_asset(member(group, script)), 0))


def _sources(disc, index):
    for (area, actor, *_), body in _jobs(disc, index):
        yield area, actor, 1, body, None
    for (area, actor, *_), body, slot, _ in leisure(disc, index):
        yield area, actor, slot, body, None
    (area, actor, *_), body, slot, _ = elder_assignment(disc, index)
    yield area, actor, slot, body, None
    # Resolve campaign replacements before consulting a fixed placement.
    # Both merchants have other days, including different guard parties.
    castle = {w[0]: w[1] & 65535 for _, op, mode, _, w in _event(disc, index, 500, 5)
              if (op, mode) == (0xc0, 1) and w[1] >> 16 == 5}
    flags = {w[0] & 65535: w[0] >> 16 for _, op, mode, _, w in _event(disc, index, 501, 1)
             if (op, mode) == (0x10, 0) and len(w) == 1}
    vendor = assignment(member(disc.resource(184), 304), 304, flags)
    require((castle[96], castle[299], vendor) == (2, 2, 2), 'Changed fixed assignment')
    days = disc.resource(185)
    for actor, slot, room in ((96, castle[96], 163), (299, castle[299], 170), (304, vendor, 8)):
        day = member(unpack_asset(member(days, actor, member(index, 7))), slot)
        (area, start, end, _, kind, tag), = _appointments(commands(day), {room})
        require((start, end, kind) == (0, 86400, 2), 'Changed fixed resident duty')
        bank = character_component(disc.resource(character_resource_id(actor)), index, actor, 7, slot)
        if actor == 96:
            require(_actions(commands(member(bank, 5))) == [(0, 0, [])], 'Unexpected roommate action')
            continue
        yield area, actor, slot, list(commands(member(member(bank, kind), tag))), actor * 100 + slot


def _setup(task):
    # Only the actor entries on the taken path count (including repeated guards).
    setup = None
    actors = []
    target = None
    for pc, op, mode, _, w in commands(task):
        if target is not None and pc != target:
            continue
        target = None
        if op == 2:
            require(mode == 0 and len(w) == 1 and w[0] < 0x800000, 'Unknown encounter branch')
            target = pc + 4 * (2 + w[0])
        elif op == 0x16:
            require(setup is None, 'Multiple challenge setups')
            setup = battle_setup(dict(opcode=op, flags=mode, operands=w))
            require(w[1:7] == [0, 0x50c, 0, 0, 1, 0x10325] and setup['map'] == 65535,
                    'Unknown challenge return event')
        elif op == 0x17:
            require(setup and mode == 1 and len(w) == 4 and w[2] == 20, 'Unknown challenge entry')
            actors.append(dict(actor=w[0], position=w[1], flags=w[3], pc=pc))
        elif (op, mode) == (10, 2):
            require(setup and len(actors) >= 2 and actors[0]['actor'] == 9900 and
                    actors[0]['position'] == 150 and actors[0]['flags'] == 16 and
                    all(e['actor'] != 9900 and e['flags'] & 15 == 1 for e in actors[1:]),
                    'Expected solo challenge setup')
            return setup['bgm'], setup['opaque_final'], actors[1:]
        elif op in (0, 4, 10):
            raise ValueError('Unresolved challenge call or early exit')
    raise ValueError('Missing challenge start')


@lru_cache(maxsize=1)
def _bindings(disc):
    index = disc.resource(5)
    arenas, jobs = {}, defaultdict(set)
    for area, actor, slot, body, cue in _sources(disc, index):
        role, = {w[2] for _, op, _, _, w in body
                 if op == 0x14 and len(w) == 3 and w[0] == 0xf20 and w[1] >> 24 == 17}
        jobs[actor, slot].add((area, cue or 0x100000 + actor * 32 + role, role))
    result = {}
    for (actor, slot), placements in sorted(jobs.items()):
        bank = character_component(disc.resource(character_resource_id(actor)), index, actor, 7, slot)
        if 5 not in members(bank):
            continue
        kick = list(commands(member(bank, 5)))
        if not any((op, mode, w) == (4, 0x82, [300]) for _, op, mode, _, w in kick):
            continue
        routines = member(bank, 2)
        music, formation, enemies = _setup(member(routines, 300))
        duties = []
        for area, cue, role in sorted(placements):
            if area not in arenas:
                script = member(unpack_asset(member(disc.resource(area + 206), 2)), 0)
                arenas[area], = {w[1] for _, op, m, _, w in commands(script)
                                 if (op, m) == (0x4c, 0) and w[0] == 8}
            duties.append((area, cue, role, arenas[area]))
        result[actor, slot] = dict(music=music, formation=formation, enemies=enemies,
                                   duties=duties, kick=kick, after=list(commands(member(routines, 299))))
    return result


def battles(disc):
    for binding in _bindings(disc).values():
        for arena in sorted({d[3] for d in binding['duties']}):
            yield arena, binding['music'], binding['enemies']


def _actions(rows):
    return [(op, mode, w) for _, op, mode, _, w in rows]


def _behavior(kick, after):
    """Recognize the supported task-5 and task-299 programs, not page counts."""
    code = _actions(kick)
    blocked = {w[2] for op, _, w in code if op == 2 and len(w) == 3 and w[:2] == [0x8700000b, 0x110000]}
    for role in blocked:
        require(code[:3] == [(2, 0, [0x8700000b, 0x110000, role]), (0x32, 0, [0x4000, 60, 0, 1]),
                            (0x14, 0, [0xf10, 72, 0xffffffff])] and code[3] in
                            ((2, 0, [0x7a]), (2, 0, [0x78])), 'Changed duty exception')
    require((5, 7, [0x110000, 0]) in code, 'Unknown empty duty guard')
    require((0x14, 0, [0xf27, 0x1d000000, 1]) in code,
            'Changed meeting flag for challenge task')
    wait = (3, 0, [4])
    start = (4, 0x82, [300])
    pages = [w[0] for op, mode, w in code if (op, mode) == (0x89, 0xc2)]
    at = code.index((0x14, 0, [0xf21, 0x10000000, 1]))
    require(len(pages) == 4 and code[at-3:at] == [
        (0x14, 0, [0x210, 1, 0x1d000000]), (0x14, 0, [0xf16, 1, 128]), (2, 0, [0x82000026, 1, 0])]
        and code[at+1:at+5] == [(2, 0, [0x7000004, 0x40100000, 3]), (0x89, 0xc2, [pages[0]]),
                                 (2, 0, [30]), (2, 0, [0x8700000b, 0x100000, 3])]
        and all(code[i:i+4] == [(0x89, 0xc2, [page]), wait, start, (0, 0, [])]
                for i, page in ((at+6, pages[1]), (at+11, pages[2])))
        and code[at+15] == (0x89, 0xc2, [pages[3]]), 'Unknown challenge threshold or refusal')
    voices = [w for op, mode, w in code if (op, mode) == (0x75, 0x40)]
    require(len(voices) == 1 or (len(voices) == 2 and
            (2, 0, [0x7000006, 0x40100000, 2]) in code), 'Unknown challenge voice switch')
    code = _actions(after)
    at = code.index((0x14, 0, [0xf27, 0x1d000000, 128]))
    require(code[at-6] == (2, 0, [0x87000006, 0x1e0000, 0]) and
            code[at-1] == (2, 0, [0x7000008, 0x1e0000, 0]) and
            code[at+2] == (2, 0, [4]) and code[at+5] == wait and
            all(code[i][:2] == (0x75, 0x40) for i in (at-5, at-3)) and
            all(code[i][:2] in ((0x89, 0xc2), (0x89, 2)) for i in (at+1, at+3)), 'Unknown result branch')
    pages.extend((code[at+1][2][0], code[at+3][2][0]))
    sounds = [voices[0], voices[-1], voices[-1], voices[-1], code[at-3][2], code[at-5][2]]
    return pages, sounds, blocked


def _cue(actor, page):
    # Retain already published talk/page identities and mod overrides.
    if actor in (299, 304):
        return actor * 100 + page
    require(page < 64, 'Field dialogue namespace exceeded')
    return 0x200000 + actor * 64 + page


def dialogue(disc):
    """New pages only: 299 already has a bound refusal and all have 3 reactions."""
    for (actor, slot), binding in _bindings(disc).items():
        pages, _, _ = _behavior(binding['kick'], binding['after'])
        for page in pages[4 if actor == 299 else 3:]:
            yield _cue(actor, page), actor, slot, page


def _audio(disc):
    index = disc.resource(5)
    for (actor, _), binding in _bindings(disc).items():
        pages, voices, _ = _behavior(binding['kick'], binding['after'])
        for page, (selector, line, volume) in zip(pages, voices, strict=True):
            require(selector in (0x3d0000, 0x3e0000) and volume == 127, 'Unsupported field voice')
            key = line * 10000 + actor
            if selector == 0x3d0000:
                keyed_slot(member(index, 29), key)
                path = f'Audio/Voice/Field/cue-{key:06d}.wav'
            else:
                keyed_slot(member(index, 28), key)
                path = f'Audio/Voice/Combat/actor-{actor:04d}/cue-{line:03d}.wav'
            yield _cue(actor, page), path


def audio_events(disc, component):
    for cue, path in _audio(disc):
        # The original guard/shop catalog already owns these in the castle.
        if component == 'trainee' and 29903 <= cue <= 29906:
            continue
        if (component == 'trainee') == (29900 <= cue < 30000):
            yield f'176 {cue} "{path}"'


def assets(disc):
    from iso_dialogue import FIELD
    return {CATALOG, *FIELD[1:], 'Config/trainee-audio.txt', 'Config/escort-audio.txt',
            *(path for _, path in _audio(disc))}


def catalog(disc):
    bindings = _bindings(disc)
    index = disc.resource(5)
    result = _actions(_event(disc, index, 805, 1))
    at = result.index((4, 0x82, [299]))
    require(result[at-3:at] == [(0x14, 0, [0xf20, 30 << 24, 0]), (2, 0, [0xf000004, 0x200, 0]),
                                (0x14, 0, [0xf20, 30 << 24, 1])], 'Unknown challenge outcome mapping')
    days, selectors = disc.resource(185), disc.resource(184)
    yield f'RADIATA_RESIDENT_CHALLENGES_V1 {len(bindings)}'
    for (actor, slot), binding in bindings.items():
        day = member(unpack_asset(member(days, actor, member(index, 7))), slot)
        require(_actions(commands(day))[:5] == [
            (0x14, 0, [0xf20, 35 << 24, 1]), (0x14, 0, [0x210, 1, 74 << 24]),
            (2, 0, [0x82000008, 1, 0]), (0x14, 0, [0xf20, 15 << 24, 0]),
            (0x14, 0, [0xf20, 16 << 24, 0])] and
            (0x14, 0, [0xf26, 29 << 24, 127]) in _actions(commands(member(selectors, actor))),
            'Unknown duty reset behavior')
        pages, _, blocked = _behavior(binding['kick'], binding['after'])
        enemies, duties = binding['enemies'], binding['duties']
        yield ' '.join(map(str, (actor, slot, binding['music'], binding['formation'],
                                 len(enemies), len(duties), *(_cue(actor, page) for page in pages))))
        for enemy in enemies:
            yield f"{enemy['actor']} {enemy['position']} {enemy['flags']}"
        for area, cue, role, arena in duties:
            yield f'{area} {cue} {role} {arena} {int(not role or role in blocked)}'


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unknown challenge asset')
    if CATALOG in wanted:
        payload = '\n'.join(catalog(Disc(iso))) + '\n'
        dest = output / CATALOG
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('x', encoding='ascii', newline='\n') as stream:
            stream.write(payload)
