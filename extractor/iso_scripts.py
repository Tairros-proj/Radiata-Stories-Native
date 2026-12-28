"""Build native startup, intro and linked story bytecode from the disc.

The event group and dialogue ID assignment are shared with iso_dialogue.
Only script linking policy (entry points, alias IDs, etc.) lives here; all
game text, commands, animation bindings and geometry come from the image.
"""
from pathlib import Path

from export_native_event_dialogue import extract_beats
from export_native_motion_requests import extract_spans
from iso_dialogue import EVENTS, MISSION_FILES, event_commands, events, packet, scene_folder, trainee_commands
from iso_source import Disc
from native_dialogue_assets import alphabet
from native_scene_assets import attribute_blocks, compile_scene, extract, require, u32, unpack
from native_scene_script import compile_program, convert
from native_startup_dialogs import card_choice
from radiata_archive import member, unpack_asset

INTRO = 'Scenes/Intro/intro.rscene'
CARD = 'Scripts/Title/card-choice.rscript'
TITLE = {'Scripts/Title/title.rscript': 256, 'Scripts/Title/display-confirm.rscript': 257}
FRAGMENTS = 'Scenes/Events/Opening/'
SCENES = {f'Scenes/{scene_folder(name)}/event.rscript': name for name in EVENTS}
ESCORT_NOTICES = 'Config/escort-notices.txt'
SUMMONS_NOTICES = 'Config/summons-notices.txt'
ELF_NOTICES = 'Config/elfborder-notices.txt'
ROAD_EVENTS = 'Config/escort-events.txt'
ROAD_ENCOUNTERS = 'Config/escort-encounters.txt'
ROAD_POPULATIONS = 'Config/escort-populations.txt'


def recipes():
    yield INTRO
    yield CARD
    yield from TITLE
    yield from SCENES
    yield ESCORT_NOTICES
    yield SUMMONS_NOTICES
    yield ELF_NOTICES
    yield ROAD_EVENTS
    yield ROAD_ENCOUNTERS
    yield ROAD_POPULATIONS
    for kind, count in [('dialogue', 13), ('motion', 7)]:
        for i in range(1, count + 1):
            yield f'{FRAGMENTS}{kind}-{i:03d}.rscript'


def fragments(group, letters):
    commands, pages = packet(group, 1, letters)
    bank = dict(format='radiata.native-dialogue.v1', messages=pages, unresolved=[])
    for beat in extract_beats(commands, bank):
        yield f"{FRAGMENTS}dialogue-{beat['page']:03d}.rscript", compile_program(beat['program'])
    bindings = {(actor, 0, 3, clip): f'actor{actor}/event/{clip}'
                for actor, count in [(6, 7), (7, 8)] for clip in range(1, count + 1)}
    spans, _ = extract_spans(commands, bank, bindings)
    for i, span in enumerate(spans, 1):
        yield f'{FRAGMENTS}motion-{i:03d}.rscript', compile_program(span['program'])


def intro_v7(scene, data):
    """Use the shipped intro's single-material, single-palette v7 policy.

    The newer field compiler stores submesh bindings, including palette
    swaps, and interprets scalar colour masks per lane. Before v8 a white
    scalar in a repeated-row colour stream was expanded to all four lanes.
    Recover that value from the source block, not a corrected output mesh.
    """
    root = scene['nodes'][0]
    root['geometry_scale'] = root['source_root_fields']['geometry_scale']
    for mesh in scene['meshes']:
        mesh.pop('submeshes', None)
        mesh['material'].pop('depth_write', None)
        mesh['texture'] = mesh['texture'].partition('/palette-')[0]
        if not mesh['texture']:
            mesh['material']['blend'] = 'alpha'
        base = mesh['source_offset']
        a, b, material = unpack(data, base+16, '3I')
        table = u32(data, base+0x48)
        if not (table or material):
            continue
        start = base + min(n for n in (a, b) if n)
        stop = base + (16 + table if table else material)
        parts = iter(mesh['source_parts'])
        color = None
        for block in attribute_blocks(data, start, stop):
            if block['command'] == 0x62 and block['address'] == 0x15:
                part = next(parts)
                color = 0x15 + len(block['data']) + 2
            elif (color is not None and block['bits'] == 8 and block['components'] == 1 and
                  block['mask'] == 0x54545454 and block['address'] == color):
                require(block['count'] == part['vertex_count'], 'Changed intro colour stream')
                for i, value in enumerate(block['data'], part['first_vertex']):
                    mesh['vertices'][i][8:12] = [value/128] * 4
    result = compile_scene(scene)
    require(result.startswith(b'RNSCENE7'), 'Unsupported intro material format')
    return result


def node_bindings(data, prefix):
    """Use the geometry importer's stable FSS names without decoding vertices."""
    from native_scene_assets import records, scene_graph_layout
    (start, _, end), = (r for r in records(data) if r[1] == b'FSS\0')
    offsets, _ = scene_graph_layout(data, start, end)
    result = {}
    for i, p in enumerate(offsets):
        label = p + unpack(data, p+2, 'H')[0]
        name = data[label:label+16].partition(b'\0')[0].decode('shift_jis')
        result[name] = f'{prefix}/{name or "unnamed"}@{i}'
    return result


def cast_bindings(disc, index, name, sources):
    """Resolve the same actor identities and bank codes used for motion assets."""
    from extract_radiata_resources import character_resource_id
    from iso_scenes import GROUPS, actor_name
    from native_actor_assets import character_component, event_bank
    from radiata_archive import members

    loads = set()
    for rows in sources.values():
        for c in rows:
            w = c['operands']
            if c['opcode'] == 0x20 and len(w) == 4 and w[1] == 0x21:
                loads.add((1 if w[0] == 9900 else w[0], w[2] & 255, w[3] & 65535))
    maps, cast, _, _ = GROUPS[scene_folder(name)]
    models, motions, nodes = [], [], {}
    for bg in maps:
        data = unpack_asset(member(disc.resource(bg+206), 3))
        nodes[str(bg)] = node_bindings(data, f'Map/{bg}')
    for actor, *variants in cast:
        identity = actor & 65535
        resource = disc.resource(character_resource_id(identity))
        for model in variants:
            component = character_component(resource, index, identity, 0, model)
            data = unpack_asset(member(component, 1))
            nodes[f'{actor}:{model}'] = node_bindings(data, actor_name(actor))
            models.append(dict(actor=actor, model=model))
            banks = {}
            if 4 in members(component):
                banks[None] = unpack_asset(member(component, 4))
            for a, v, code in sorted(loads):
                if (a, v) == (actor, model):
                    banks[code] = event_bank(resource, index, identity, code)
            for code, data in banks.items():
                slot, label = (0, 'base') if code is None else (3, f'event-{code:04x}')
                for entry in members(data):
                    if entry and not entry % 2:
                        motions.append(dict(actor=actor, model=model, bank_slot=slot, bank=label,
                                            bank_code=code, clip=entry//2))
    return models, motions, nodes


def normal_entry(rows):
    """Select the non-debug entry, with debug flag 8000 initially clear."""
    by_offset = {r['byte_offset']: r for r in rows}
    query, clear, branch = (by_offset[at] for at in (52, 68, 76))
    require(query['opcode'] == 0x14 and query['operands'] == [0x10, 1009, 8000] and
            clear['opcode'] == 0x10 and clear['operands'] == [8000], 'Changed debug flag')
    target, variable, flag = branch['operands']
    require(branch['opcode'] == 2 and branch['flags'] == 0 and
            (target >> 24, variable, flag) == (2, 1009, 0), 'Changed debug branch')
    entry = 76 + 4 * (4 + (target & 0xffffff))
    require(entry in by_offset, 'Missing normal entry')
    return [row for row in rows if not 76 < row['byte_offset'] < entry]


def opening(compiler, sources):
    from native_event_script import bind_event_lifetimes
    code, coverage, starts = [], [], {}
    order = EVENTS['opening']
    # The frontend has already played movie 7. The continuation initializes
    # the player before starting the linked run of home, departure and arena.
    arena = {c['byte_offset']: c for c in sources[1]}
    for at in (1592, 1596, 1608, 1612, 1712, 1720):
        code.extend(compiler.one(arena[at]))
    returning = next(c for c in sources[17] if c['byte_offset'] == 2568)
    require(returning['opcode'] == 0x14 and returning['operands'] == [0xf10, 1008, 1]
            and arena[1536]['operands'] == [0x02000030, 1008, 1], 'Changed arena return')
    for event in order:
        rows = sources[event]
        selected = [c for c in rows if c['byte_offset'] >= 1744] if event == 1 else normal_entry(rows)
        compiler.path_namespace = f'event/{event}/'
        program = compiler.compile(selected)
        starts[event] = len(code)
        for op in program['instructions']:
            if op['op'] in ('jump', 'branch_flags', 'branch_variable', 'branch_buttons'):
                op['target'] += starts[event]
            code.append(op)
        coverage.append(dict(event=event, start=starts[event], end=len(code)))
    for event, other in zip(order, order[1:]):
        transfer, = (i for i in range(starts[event], starts[other])
                     if code[i]['op'] == 'service' and code[i]['name'] == 'next_event')
        require(code[transfer]['integers'] == [other] and code[transfer+1]['op'] == 'stop',
                'Changed story event chain')
        code[transfer].update(op='jump', name='', integers=[], numbers=[],
                              target=starts[other], batch=code[transfer+1]['batch'])
    return bind_event_lifetimes(dict(format='radiata.native-script.v1',
                                     instructions=code, coverage=coverage))


def trainee(disc, scratch, sources, args):
    from export_native_field_mesh import export as field_mesh
    from export_native_trainee import map_payload
    from iso_motions import geometry
    from link_native_trainee import TraineeCompiler, link_rows, resolve_anchors

    compiler = TraineeCompiler(*args, {9900: 1})
    compiler.map_sources = lambda bg: map_payload(disc.resource(bg+206))
    compiler.background = 165
    compiler.effects = None
    compiler.approx = []
    bg = 163
    raw = disc.resource(bg+206)
    data = unpack_asset(member(raw, 3))
    nodes = geometry(data, scratch, f'map-{bg:04d}/member-0003/decoded-0000')['nodes']
    mesh = field_mesh(raw, bg).decode('ascii').splitlines()
    compiler.anchors = resolve_anchors(raw, bg, nodes, mesh)
    rows = [row for commands in sources.values() for row in commands]
    return compiler.compile(link_rows(rows))


def story_script(disc, index, group, letters, scratch, name):
    from native_event_script import EventCompiler
    from native_postcombat_event import compile_event
    sources = {}
    pages = []
    for event in EVENTS[name]:
        evd, messages = packet(group, event, letters)
        rows = trainee_commands(evd) if name == 'meeting' else event_commands(name, event, evd)
        if name == 'trainee' and event == 18:
            messages = messages[:2]
        base = event*100 if name == 'opening' else len(pages)
        for m in messages:
            pages.append(dict(id=m['id'] + base))
        for c in rows:
            if c['opcode'] == 0x89:
                c['operands'][0] += base
            if name == 'trainee':
                c['source_event'] = event
                c['byte_offset'] += event * 100000
        sources[event] = rows

    args = (*cast_bindings(disc, index, name, sources), dict(messages=pages))
    if name == 'opening':
        from iso_field_routes import entry_holds
        compiler = EventCompiler(*args, {9900: 1})
        compiler.entry_holds = entry_holds(disc,sources)
        compiler.qualified_banks = True
        program = opening(compiler, sources)
    elif name == 'precombat':
        compiler = EventCompiler(*args, {9900: 1}, equipment_bindings={92: {1}})
        compiler.qualified_banks = True
        compiler.path_namespace = 'event/2/'
        compiler.selected = {1: 1}
        compiler.background = 135
        program = compiler.compile(normal_entry(sources[2]))
    elif name == 'postcombat':
        program = compile_event(sources[3], *args)
    elif name == 'trainee':
        program = trainee(disc, scratch, sources, args)
    elif name == 'meeting':
        from iso_meeting_script import compile_meeting
        program = compile_meeting(disc, sources[7], *args)
    elif name in MISSION_FILES:
        from iso_mission_script import compile_mission
        program = compile_mission(disc, index, name, sources, *args)
    else:
        raise ValueError(f'No native event linker for {name}')
    return compile_program(program)


def summons_notices(disc, group, letters, component='summons'):
    """Link window 20's actual requests, never the location label on window 5."""
    import json
    from iso_mission_script import mission_commands, party_windows
    from native_dialogue_assets import decode
    from native_dialogue_windows import roster_names
    roster=roster_names(disc.resource(18),letters)
    common=unpack_asset(member(disc.resource(204),7,member(disc.resource(5),1)))
    dictionary=decode(common,letters)['messages']
    requests=[]
    for event in EVENTS[component]:
        data=member(unpack_asset(member(group,event)),0)
        rows=mission_commands(data,event,MISSION_FILES[component])
        requests.extend(party_windows([(r['byte_offset'],r['opcode'],r['flags'],r['operands']) for r in rows]))
    expected={'summons':[0x10002,0x10003],'elfborder':[0x10008]}
    require(requests==expected[component], 'Unexpected party notice sequence')
    lines=[f'RADIATA_NOTICES_V1 {len(requests)}']
    for key in requests:
        text,end=dictionary[45+(key>>16)]['tokens']
        require(text['op']=='text' and end['op']=='end','Unknown summons party suffix')
        lines.append(f'{key} 0 1 '+json.dumps(roster[key&65535]+text['text'],ensure_ascii=False))
    return ('\n'.join(lines)+'\n').encode('utf8')


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    require(not wanted.difference(recipes()), 'Unknown event script or intro path')
    if not wanted:
        return
    disc = Disc(iso)
    result = {}
    scratch.mkdir(parents=True, exist_ok=True)
    if CARD in wanted:
        result[CARD] = compile_program(card_choice())
    if INTRO in wanted or wanted.intersection(TITLE):
        raw = disc.resource(1196)
        if INTRO in wanted:
            scene, curves = scratch / 'intro.rmac', scratch / 'intro.fas'
            data = unpack_asset(member(raw, 3))
            scene.write_bytes(data)
            curves.write_bytes(unpack_asset(member(raw, 4)))
            key = 'file-1196/member-0003/decoded-0000'
            result[INTRO] = intro_v7(extract(scene, curves, key), data)
        if wanted.intersection(TITLE):
            tasks = unpack_asset(member(raw, 2))
            for name in wanted.intersection(TITLE):
                result[name] = compile_program(convert(member(tasks, TITLE[name])))
    if wanted.difference(result):
        index = disc.resource(5)
        groups = {}
        def group(file):
            if file not in groups:
                groups[file] = events(disc, index, file)
            return groups[file]
        letters = alphabet(disc.resource(26))
        if any(name.startswith(FRAGMENTS) for name in wanted):
            result.update(fragments(group(500), letters))
        if ESCORT_NOTICES in wanted:
            from iso_mission_script import party_notices
            result[ESCORT_NOTICES] = party_notices(disc, group(MISSION_FILES['escort']), letters)
        if SUMMONS_NOTICES in wanted:
            result[SUMMONS_NOTICES] = summons_notices(disc,group(MISSION_FILES['summons']),letters)
        if ELF_NOTICES in wanted:
            result[ELF_NOTICES] = summons_notices(disc,group(MISSION_FILES['elfborder']),letters,'elfborder')
        if ROAD_EVENTS in wanted:
            from iso_mission_script import road_events
            result[ROAD_EVENTS] = road_events(disc)
        if ROAD_ENCOUNTERS in wanted:
            from iso_road_encounters import road_encounters
            result[ROAD_ENCOUNTERS] = road_encounters(disc, index)
        if ROAD_POPULATIONS in wanted:
            from iso_road_encounters import road_populations
            result[ROAD_POPULATIONS] = road_populations(disc)
        for name in sorted(wanted.intersection(SCENES)):
            scene = SCENES[name]
            result[name] = story_script(disc, index, group(MISSION_FILES.get(scene, 500)),
                                        letters, scratch, scene)
    for name in sorted(wanted):
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as target:
            target.write(result[name])
