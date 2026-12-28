"""Compile story and walkable environments for the first escort mission.

The same outdoor scene is used by the gate event and field traversal. The
catalogue contains only bindings; every mesh, controller, placement, material
and movement path is resolved from the disc, including the two field flags.
"""
import json
import struct

import iso_bindings
import iso_scenes
import iso_scripts
import iso_textures
from export_native_field_district import room_name
from field_event_reader import commands
from iso_mission_script import mission_commands
from iso_source import Disc
from native_dialogue_assets import alphabet
from native_scene_assets import require
from native_waypoints import model_collision_policy
from radiata_archive import member, members, unpack_asset

EVENTS = iso_scenes.MISSION
ROAD_BATTLE = 'RoadBattle'
DUEL = 'Duel'
GROUPS = (*EVENTS, *iso_scenes.BATTLE_GROUPS)
SHARED = {(1, 3): 'Trainee', (2, 1): 'Precombat', (3, 1): 'Meeting',
          (90, 1): 'Postcombat', (68, 1): 'Departure',
          (6553602, 1): 'Arrival', (6553603, 1): 'Arrival', (6553668, 1): 'Arrival'}
TABLES = ('cast-motions', 'motion-graphs', 'scene-textures', 'waypoints', 'world')
MATERIALS = 'Textures/Mission/'
FLAG = (101 << 16) | 2126


def road_weapons(src):
    """Apply the escort party's equipment grants on top of bootstrap gear."""
    from native_equipment_assets import equipment_visuals, item_visual
    items = unpack_asset(src.read(23))
    gear = {}
    for actor, _ in iso_scenes.ROAD_ROSTER:
        visible = equipment_visuals(src.bootstrap, items, actor, category=1)['visuals']
        if visible:
            gear[actor], = visible
    event = member(unpack_asset(member(src.external(186,0,501),1)),0)
    current = None
    for row in mission_commands(event,1,501):
        op, flags, w = row['opcode'], row['flags'], row['operands']
        if op == 0x15 and flags == 1:
            current = w[0]
        if op == 0x1a and flags == 2 and w[0] >> 16 == 1:
            require(current in gear, 'Unknown mission gear owner')
            item = item_visual(items, w[0] & 65535)
            if item['category'] == 1:
                gear[current] = item
    return gear


def resident_gear(src, items):
    from native_equipment_assets import equipment_visuals
    return {identity: equipment_visuals(src.bootstrap, items, identity & 65535, category=1)['visuals']
            for identity, _ in iso_scenes.DUEL_ENEMIES if identity & 65535 < 1000}


def road_fighters(src, group=None):
    """Resolve every road battle instance's model and equipped motion slot."""
    from native_actor_assets import character_descriptor
    from native_combat_motion_selection import direct_weapon_motion_slot, tagged_motion_slot
    items = unpack_asset(src.read(23))
    gear = {k:[v] for k,v in road_weapons(src).items()}
    roster = list(iso_scenes.ROAD_ROSTER)
    if group in (None, ROAD_BATTLE):
        roster.extend(iso_scenes.ROAD_ENEMIES + iso_scenes.EVENT_ENEMIES)
    if group in (None, DUEL):
        roster.extend(iso_scenes.DUEL_ENEMIES)
        gear.update(resident_gear(src, items))
    result = []
    for identity, model in roster:
        actor = identity & 65535
        weapon = 0
        if gear.get(identity):
            weapon = (struct.unpack_from('<H',items,28*gear[identity][0]['item']+24)[0] >> 7) & 15
        if actor == 1:
            slot = direct_weapon_motion_slot(model=model,weapon_class=weapon)
        else:
            family, local = character_descriptor(actor)
            descriptor = member(unpack_asset(member(src.index,family)),local*10+4)
            slot = tagged_motion_slot(descriptor,model=model,weapon_class=weapon,role=int(actor in (1012,1019)))
        result.append((identity,model,slot))
    return result


def _victory_pose(bank):
    """Select group 4's win action and retain authored EVD frame seeks.

    A forward skip (Clive) and a backwards loop at the duration are distinct.
    Restarting the whole pose would replay the opening flourish every cycle.
    """
    from native_combat_motion_events import motion_combat_commands
    from native_scene_script import number
    clip = 5 if 10 in members(bank) else 6
    data = unpack_asset(member(bank, 2*clip))
    offset, = struct.unpack_from('<I', data, 12)
    require(data[:4] == b'FAS\0' and data[offset:offset+4] == b'HFAS', 'Missing victory motion header')
    duration, = struct.unpack_from('<f', data, offset+28)
    require(duration.is_integer() and 0 < duration < 65536, 'Invalid victory duration')
    cues = motion_combat_commands(unpack_asset(member(bank, 2*clip+1)))['commands']
    jumps = []
    for r in cues:
        if r['opcode'] != 0x24:
            continue
        frame, words = r['frame_marker'], r['operands']
        require(r['phase']=='frame' and 0 < frame <= duration and len(words)==2 and words[0]==4,
                'Unexpected victory motion seek')
        target = number(words[1])
        require(target.is_integer() and 0 <= target < duration and
                (not jumps or jumps[-1][0] < jumps[-1][1] < frame), 'Invalid victory motion sequence')
        jumps.append((frame,int(target)))
    # Several recruits have another copy of the loop after the backward
    # seek. The event repeats the earlier interval; never play that tail.
    require(jumps and jumps[-1][0]>jumps[-1][1] and
            0<=duration-jumps[-1][0]<=jumps[-1][0]-jumps[-1][1],
            'Missing victory hold')
    return clip, jumps


def duel_projection(disc):
    from iso_challenges import battles
    areas, instances = set(), set()
    for area, _, enemies in battles(disc):
        areas.add(area)
        counts = {}
        for row in enemies:
            actor = row['actor']
            instance = counts.get(actor,100)
            counts[actor] = instance + 1
            instances.add((actor | instance<<16, 1))
    require(instances == set(iso_scenes.DUEL_ENEMIES), 'Changed challenge battle cast')
    require(areas == set(iso_scenes.GROUPS[DUEL][0]), 'Changed challenge battle maps')
    return areas


def battle_links(src, group=ROAD_BATTLE):
    """Compile battle equipment, instanced motion bindings and actual RLF points."""
    from native_combat_placement import spawn_point
    from native_scene_assets import has_root_motion
    models = dict(iso_scenes.GROUPS[group][1])
    gear = {k:[v] for k,v in road_weapons(src).items()}
    if group == DUEL:
        gear.update(resident_gear(src, unpack_asset(src.read(23))))
    attached = set()
    instances = {}
    local, moves, gear_rows, spawns = set(), [], [], []
    rigs, poses = {}, []
    roots = {}
    def motion_root(actor, group, slot, clip, root):
        # The rig can have a MoveBox without this clip owning its transform.
        # E.g. one Tall Beast gesture addresses a non-existent "MoveBoxx".
        # Keep its bound skeleton, never invent a root by fuzzy matching.
        key = actor, group, slot, clip
        if key not in roots:
            data = unpack_asset(member(src.component(actor,group,slot),clip*2))
            bound = has_root_motion(data)
            roots[key] = root if bound else ''
        return roots[key]
    for identity, model, slot in road_fighters(src,group):
        actor = identity & 65535
        owner = iso_scenes.actor_name(identity)
        if actor not in rigs:
            part = src.component(actor,0,model)
            rigs[actor] = iso_scripts.node_bindings(unpack_asset(member(part,1)), 'rig')
        nodes = rigs[actor]
        root = nodes['MoveBox'].split('/',1)[1]
        for item in gear.get(identity, ()):
            for prop in item['attachments']:
                key = prop['actor']
                if identity >> 16:
                    instance = instances.get(key,100)
                    instances[key] = instance + 1
                    key |= instance << 16
                    attached.add((key,prop['model']))
                require(models.get(key) == prop['model'], 'Missing road battle prop')
                child = iso_scenes.actor_name(key)
                mount = nodes[prop['mount']].split('/',1)[1]
                gear_rows.append(f'"{owner}" {item["category"]} "{child}" {prop["model"]} "{owner}/Model/{model}/{mount}"')
        for entry in members(src.component(actor,3,slot)):
            if not entry or entry % 2:
                continue
            clip = entry//2
            path = (f'Combat/Motions/actor-{actor:04d}/model-{model:02d}/'
                    f'group-03-slot-{slot:04d}/clip-{clip:03d}.rmotion')
            key = f'combat/{identity}/3/{slot}/{clip}'
            motion = motion_root(actor,3,slot,clip,root)
            moves.append(f'"{key}" "{owner}" "{path}" "{motion}" "{owner}/Model/{model}"')
            if actor not in (1,2):
                local.add(path)
        if identity < 1000:
            clip, jumps = _victory_pose(src.component(actor,4,slot))
            poses.append(' '.join(map(str,(actor, slot, clip, len(jumps),
                                           *(v for pair in jumps for v in pair)))))
            path = (f'Combat/Motions/actor-{actor:04d}/model-{model:02d}/'
                    f'group-04-slot-{slot:04d}/clip-{clip:03d}.rmotion')
            key = f'combat/{identity}/4/{slot}/{clip}'
            motion = motion_root(actor,4,slot,clip,root)
            moves.append(f'"{key}" "{owner}" "{path}" "{motion}" "{owner}/Model/{model}"')
            local.add(path)
            base = members(unpack_asset(member(src.component(actor,0,model),4)))
            for clip in (1,31):
                if 2*clip in base:
                    scene = SHARED[actor,model]
                    path = f'Scenes/{scene}/Motions/actor-{actor:04d}/model-{model:02d}/base-{clip:03d}.rmotion'
                    moves.append(f'"cast/{identity}/{model}/base/{clip}" "{owner}" "{path}" "{root}" "{owner}/Model/{model}"')
    links = {
        'cast-motions': ('rules',['RADIATA_MOTIONS_V3',str(len(moves)),*moves]),
        'equipment': ('rules',['RADIATA_EQUIPMENT_V1',str(len(gear_rows)),*gear_rows])}
    if group == DUEL:
        require(attached == set(iso_scenes.DUEL_PROPS), 'Changed challenge prop set')
        return local, links
    selected = set()
    from iso_road_encounters import spawns as field_spawns
    # Scenery-only maps may name a battle stage but never launch a fight.
    for area in sorted({row[0] for row in field_spawns(src.disc) if row[5].get(1001)}):
        startup = member(unpack_asset(member(src.read(area+206),2)),0)
        arena, = (w[1] for _, op, f, _, w in commands(startup) if (op,f,w[0] if w else None)==(0x4c,0,8))
        selected.add(arena)
    from iso_mine_events import battles
    event_cast=set()
    for _,_,_,arena,enemies in battles(src.disc):
        selected.add(arena)
        counts={}
        for row in enemies:
            owner=row['actor']
            instance=counts.get(owner,100)
            counts[owner]=instance+1
            event_cast.add((owner | instance<<16, row['entry_byte3'] or 1))
    require(event_cast==set(iso_scenes.EVENT_ENEMIES), 'Changed event battle cast')
    require(selected==set(iso_scenes.GROUPS[ROAD_BATTLE][0]), 'Wrong road battle maps')
    selected.update(duel_projection(src.disc))
    for area in sorted(selected):
        points = unpack_asset(member(src.read(area+206),5))
        for marker in (*range(150,154), *range(160,170)):
            point = spawn_point(points,marker)
            spawns.append(' '.join(map(str,(area, marker, *point['position'], format(point['rotation'][1],'.9g')))))
    return local, {
        'poses': ('rules',[f'RADIATA_ROAD_VICTORY_V1 {len(poses)}',*poses]),
        **links,
        'spawns': ('rules',[f'RADIATA_ROAD_SPAWNS_V1 {len(spawns)}',*spawns])}


def config(group, table):
    return f'Config/{group.lower()}-{table}.txt'


def recipes():
    for group in EVENTS:
        for table in TABLES:
            yield config(group, table)
    yield config('Escort', 'fields')
    yield config('Escort', 'obstacles')
    for label in ('cast-motions','equipment','scene-textures','spawns','poses'):
        yield config(ROAD_BATTLE,label)
    for label in ('cast-motions','equipment','scene-textures'):
        yield config(DUEL, label)
    for area in battle_boundaries():
        yield f'Combat/Maps/map-{area:04d}.rboundary'
    for area in battle_boundaries()+[388]:
        yield f'Combat/Maps/map-{area:04d}.rvisibility'


def battle_visibility(disc,area):
    from native_map_occlusion import camera_policy,decode_boxes,compile_occlusion
    raw=disc.resource(area+206)
    script=member(unpack_asset(member(raw,2)),0)
    policy,=(camera_policy(op,flags,words) for _,op,flags,_,words in commands(script)
             if op==0x4f and flags in (0x20,0x22))
    boxes=decode_boxes(unpack_asset(member(raw,8)),field=area!=388,battle=True)
    for box in boxes:
        box['node']=f"Map/{area}/"+box['source_name']
    return compile_occlusion(policy,boxes,battle=True)


def battle_boundaries():
    # Training already owns 388 in iso_battle.
    return sorted({area for group in iso_scenes.BATTLE_GROUPS for area in iso_scenes.GROUPS[group][0]} - {388})


def collision_overlay(floor, identity, policies):
    """EVD 48 targets the RLF solid group, not the co-numbered event area."""
    from native_combat_boundary import boundary
    group, = (g for g in boundary(floor)['groups']
              if g['identity'] == identity and g['flags'] & 0x8007 == 0)
    start = group['source_offset']
    count, = struct.unpack_from('<H',floor,start+4)
    vertices, = struct.unpack_from('<I',floor,8)
    faces = []
    for j in range(count):
        a,b,c,_,policy,owner = struct.unpack_from('<6H',floor,start+48+12*j)
        require(policy in policies and owner == group['source_index'] << 8,
                'Unrecognized conditional collision face')
        faces.append(tuple(v+offset for point in (a,b,c) for v,offset in
                           zip(struct.unpack_from('<3f',floor,vertices+16*point), group['origin'])))
    require(faces, 'Empty field obstacle')
    return faces


def banner_hides(startup):
    """Separate the paired banner swap from collision-bearing obstacles.

    In map 60, either later story flag branches to the other banner.
    Current 502/2–4 field traversal has neither flag and is not in combat.
    Return both instructions for classification, but only the active hide
    is applied by field_rows. Do not consume an unrecognized conditional.
    """
    for i, (_,op,flags,_,w) in enumerate(startup):
        if (op,flags)!=(0x47,0x43) or i<3 or i+3>=len(startup):
            continue
        if [row[4] for row in startup[i-3:i]]!=[
                [0x1000014,8001,1],[0x100000b,1044,1],[0x1000007,1053,1]]:
            continue
        block=startup[i-3:i+4]
        require([r[1:3] for r in block]==[(2,0)]*3+[(0x47,0x43),(2,0),(0x47,0x43),(15,0)]
                and block[4][4]==[5] and
                [struct.pack('<4I',*r[4]).split(b'\0')[0] for r in (block[3],block[5])]
                ==[b'EVA_flag02',b'EVA_flag01'],'Unknown banner swap')
        return {block[3][0]:True,block[5][0]:False}
    return {}


def field_obstacles(raw, labels):
    """Match EVD's conditional mesh hide and RLF group disable by identity.

    These are solid overlays (high-bit floor faces), not navigation floor
    or door tasks. Hiding all 47.43 operands at startup removes both the
    planks on the surface and the breakable walls inside the tunnels.
    """
    startup = list(commands(member(unpack_asset(member(raw, 2)), 0)))
    banners = banner_hides(startup)
    for i, (pc, op, flags, _, w) in enumerate(startup):
        if (op, flags) != (0x47, 0x43) or pc in banners or not i or startup[i-1][1] != 2:
            continue
        test, disable = startup[i-1][4], startup[i+1]
        require(test[0] == 0x1000007 and 0 < test[1] < 8192 and test[2] == 0 and
                disable[1:3] == (0x48, 0x80) and len(disable[4]) == 1 and
                startup[i+2][0] == pc + 28, 'Unknown conditional field hide')
        key = struct.pack('<4I', *w).split(b'\0')[0].decode('ascii')
        node, = (v for k, v in labels.items() if k.startswith(key))
        floor = unpack_asset(member(raw, 5))
        identity = disable[4][0]
        yield node, test[1], identity, collision_overlay(floor, identity, (0xc2, 0xc4))


def obstacle_rows(obstacles):
    rows = [f'RADIATA_FIELD_OBSTACLES_V1 {len(obstacles)}']
    for area, node, flag, identity, faces in obstacles:
        rows.append(f'{area} "{node}" {flag} {identity} {len(faces)}')
        rows.extend(' '.join(format(v,'.9g') for v in face) for face in faces)
    return rows


def field_rows(disc, nodes, obstacles):
    """Use member 6 labels and the FSS rail camera for each walkable map."""
    from iso_road_encounters import vendors
    maps = iso_scenes.WALKABLE_MAPS
    cast = list(vendors(disc))
    rows = [f'RADIATA_FIELDS_V3 {len(maps)} {len(cast)} 6 "Actor/1:0" 3 "cast/1/3" 2.3333333 8']
    letters = alphabet(disc.resource(26))
    for area in maps:
        raw = disc.resource(area + 206)
        # A save-menu-only request does not need the actor or event banks.
        # Match cast_bindings' map namespace and FSS layout exactly, while
        # sharing the same raw map read with its labels and startup rules.
        labels = (iso_scripts.node_bindings(unpack_asset(member(raw, 3)), f'Map/{area}')
                  if nodes is None else nodes[str(area)])
        camera = labels[min(k for k in labels if k.startswith('RailCam') and k[7:].isdigit())]
        hidden = []
        conditional = list(field_obstacles(raw, labels))
        obstacles.extend((area, *entry) for entry in conditional)
        guarded = {entry[0] for entry in conditional}
        startup = member(unpack_asset(member(raw, 2)), 0)
        program=list(commands(startup))
        banners=banner_hides(program)
        for pc, op, flags, _, w in program:
            if (op, flags) == (0x47, 0x43) and banners.get(pc,True):
                prefix = struct.pack('<4I', *w).split(b'\0')[0].decode('ascii')
                hidden.extend(value for key, value in labels.items()
                              if key.startswith(prefix) and value not in guarded)
        title = json.dumps(room_name(raw, letters))
        rows.append(f'{area} {title} "{camera}" {len(hidden)}' +
                    ''.join(f' "{name}"' for name in hidden))
    rows.extend(cast)
    return rows


def flag_load(disc):
    """The gate and the outdoor junction share one schedule instance."""
    loads = set()
    for area in iso_scenes.ROAD_MAPS:
        raw = member(unpack_asset(member(disc.resource(area + 206), 2)), 99)
        for _, op, _, _, w in commands(raw):
            if op == 0x20 and w[0] == FLAG:
                loads.add(tuple(w))
    load, = loads
    require(load[1] == 0x21 and load[2] & 255 == 3, 'Unexpected field flag model')
    return dict(opcode=0x20, operands=list(load))


def _links(disc, index, group):
    from functools import lru_cache
    from extract_radiata_resources import character_resource_id
    from native_actor_assets import event_bank
    from native_scene_assets import has_root_motion
    if group in iso_scenes.BATTLE_GROUPS:
        from iso_battle import Battle
        return battle_links(Battle(disc.path,None),group)
    file, events = EVENTS[group]
    from iso_dialogue import events as event_group
    bank = event_group(disc,index,file)
    sources = {e: mission_commands(member(unpack_asset(member(bank, e)), 0), e, file)
               for e in events}
    extra = {'field': [flag_load(disc)]} if group == 'Escort' else {}
    direct = set()
    if group == 'Escort':
        from iso_road_encounters import residents, activity_leads, activity_cycles, activity_bridges
        from iso_field_shots import links, meeting_links
        field_clips, field_routes = links(disc)
        pickup, meeting_paths = meeting_links(disc)
        import iso_caravan
        gestures,paths=iso_caravan.links(disc)
        field_clips.update(gestures,pickup)
        field_routes.extend(paths)
        field_routes.extend(meeting_paths)
        direct.update(field_clips)
        from iso_field_ladders import motion_keys
        from iso_mine_events import cast_motions
        from iso_road_fixtures import invitation
        direct.update(cast_motions(disc))
        direct.update(motion_keys(disc))
        # The scripted knock and entry use a local event bank, not Jack's
        # standard door poses. Link only the requests on the normal branch.
        direct.update(invitation(disc)['motions'])
        direct.update(activity_bridges(disc,index))
        from iso_earth_story import REST_ACTOR, leisure
        direct.update((a,m,code,clip) for (_,a,m,_,_,_,code,clip,_), *_ in leisure(disc,index) if code)
        for number in (1,2,3):
            direct.add((REST_ACTOR,1,0x1401,number))
            direct.add((1,3,0x1449,number))
        direct.update((a, m, code, clip) for _, a, m, _, _, _, code, clip, _ in residents(disc, index)
                      if code)
        direct.update((a, m, code, clip) for _, a, m, code, clip, _, _ in activity_leads(disc, index))
        for _, a, m, code, first, _, _, enter, second, _, _, leave in activity_cycles(disc, index):
            direct.update((a, m, code, clip) for clip in (first, enter, second, leave))
        extra['field'].extend(dict(opcode=0x20, operands=[a, 0x21, m, code])
                              for a, m, code, _ in sorted(direct))
    models, clips, nodes = iso_scripts.cast_bindings(disc, index, group, {**sources, **extra})
    road_cast = iso_scenes.field_cast(disc) if group == 'Escort' else set()
    local, routes, moves, graphs = set(), [], [], []
    if group == 'Escort':
        routes.extend(field_routes)
        local.update(row[3] for row in field_routes)
    for event, rows in sources.items():
        selected = {a: (m, None) for a, m in iso_scenes.inherited_models(disc, file, event).items()}
        for row in rows:
            if row['opcode'] not in (0x20, 0x23, 0x28):
                continue
            w = row['operands']
            actor = 1 if w[0] == 9900 else w[0]
            if row['opcode'] == 0x20:
                selected[actor] = (w[2] & 255, w[3] & 65535 if len(w) == 4 else None)
                continue
            if row['opcode'] == 0x23 and w[2] >> 24 == 0:
                # Locomotion requests (including Jack's pre-load idle)
                # resolve through the base graph, not an event clip.
                continue
            variant, code = selected[actor]
            if row['opcode'] == 0x23:
                if w[2] >> 24 == 4:
                    require(code is not None, 'Missing actor motion bank')
                    direct.add((actor, variant, code, w[2] & 0xffffff))
                continue
            offset = row['byte_offset']
            path = f'Scenes/{group}/Movement/event-{event}/route-{offset}.waypoints'
            routes.append((f'event/{event}/route/{offset}', iso_scenes.actor_name(actor),
                           f'cast/{actor}/{variant}', path))
            local.add(path)
    policies = {}
    @lru_cache(maxsize=4)
    def resident_bank(actor, code):
        return event_bank(disc.resource(character_resource_id(actor)), index, actor, code)

    @lru_cache(None)
    def root_bound(actor, code, number):
        # A seated gesture may animate only Bip01 and descendants (e.g.
        # 170/080e/52). The model's MoveBox is not a locomotion channel
        # unless this particular clip owns position or rotation curves.
        data = unpack_asset(member(resident_bank(actor,code), number*2))
        at, = struct.unpack_from('<I', data, 12)
        require(data[at:at+4] == b'HFAS', 'Missing resident animation controller')
        end = at+16+struct.unpack_from('<I', data, at+4)[0]
        return has_root_motion(data[:end])

    scheduled = set(iso_scenes.ROAD_RESIDENTS + iso_scenes.EARTH_CAST)
    for record in models:
        actor, model = record['actor'], record['model']
        component = iso_scenes.model(disc, index, actor, model)
        policies[actor] = model_collision_policy(unpack_asset(member(component, 0)))
        base = SHARED.get((actor, model), group)
        root = nodes[f'{actor}:{model}'].get('MoveBox', '').rsplit('/', 1)[-1]
        for clip in clips:
            if (clip['actor'], clip['model']) != (actor, model):
                continue
            code, number = clip['bank_code'], clip['clip']
            if code is not None and actor != FLAG:
                key = actor, model, code, number
                if key not in direct:
                    continue
                direct.remove(key)
            owner = actor
            scene = base if code is None else group
            if code is None and (actor & 65535, model) in SHARED:
                owner = actor & 65535
                scene = SHARED[owner, model]
            elif group == 'Escort' and (actor,model) in iso_scenes.EARTH_PROPS+iso_scenes.AMBUSH_PROPS:
                # Both Rockdiggers share the bank, not the playback clock.
                owner = actor & 65535
            elif code is None and (actor, model) in road_cast:
                # The schedule has separate actor instances. Their base
                # clips all reference the same model-local joint names.
                owner = actor & 65535
            path = (f'Scenes/{scene}/Motions/actor-{owner:04d}/model-{model:02d}/'
                    f'{clip["bank"]}-{number:03d}.rmotion')
            binding = root
            if (group == 'Escort' and code is not None and root and ((actor,model) in scheduled or code>>10==2)
                    and not root_bound(actor, code, number)):
                binding = ''
            moves.append((path, binding, actor >> 16))
            if scene == group:
                local.add(path)
        # A carried object can have a MoveBox without having locomotion.
        if root and 4 in members(component):
            graph = f'Scenes/{base}/Movement/actor-{actor:04d}-model-{model:02d}.rgraph'
            graphs.append(graph)
            if base == group:
                local.add(graph)
    require(not direct, f'Missing mission event clips {direct}')
    world = [f'RADIATA_SCENE_WORLD_V1 {len(policies)} 0']
    world.extend(f'{a} {p}' for a, p in sorted(policies.items()))
    tables = {'cast-motions': ('clips', moves), 'motion-graphs': ('graphs', graphs),
              'waypoints': ('routes', routes), 'world': ('rules', world)}
    if group == 'Escort':
        obstacles = []
        tables['fields'] = ('rules', field_rows(disc, nodes, obstacles))
        tables['obstacles'] = ('rules', obstacle_rows(obstacles))
    return local, tables


def _surfaces(disc, index, group, scratch):
    scratch.mkdir(exist_ok=True, parents=True)
    scene, _ = iso_scenes.story(disc, index, scratch / 'mission.rmac', group)
    return scene_surfaces(scene, group)


def scene_surfaces(scene, group):
    """Resolve textures from the same imported scene used to compile the geometry."""
    require(group in GROUPS, 'Unknown mission texture group')
    ids = {g['texture'] for m in scene['meshes'] for g in (m, *m.get('submeshes', [])) if g['texture']}
    ids.update(e['texture'] for e in scene['emitters'] if e['texture'])
    catalog = json.loads(iso_textures.CATALOG.read_text(encoding='utf8'))
    shared = {}
    for path, token in sorted(catalog.items()):
        if not path.startswith(MATERIALS) and iso_textures.SOURCE_ID.fullmatch(token):
            shared.setdefault(iso_textures.selector(token), path)
    rows, new = [], {}
    for token in sorted(ids):
        key = iso_textures.selector(token)
        if key not in shared:
            selector = token
            owner = token.split('/')[0]
            if owner.startswith('actor-') and int(owner.split('-')[1]) != FLAG:
                identity, model = key[0][1]
                owner = f'actor-{identity:05d}-model-{model:02d}'
                selector = owner + '/' + token.split('/',1)[1]
            _, offset, palette = key
            suffix = f'-palette-{palette}' if palette else ''
            path = f'{MATERIALS}{owner}/material-{offset:08x}{suffix}.png'
            require(path not in new, 'Conflicting mission texture selectors')
            shared[key] = path
            new[path] = selector
        rows.append((shared[key], token, 'authored128'))
    if group == 'Escort':
        rows.extend((f'Textures/Trainee/Effects/{label}.png', f'field/kick/{label.lower()}', 'authored128')
                    for label in ('Flash', 'Stars'))
    if group in iso_scenes.BATTLE_GROUPS:
        from iso_battle_bindings import interface_textures
        from iso_attack_effects import MATERIALS as fx_materials
        import iso_cast_effects
        cast_materials = iso_cast_effects.DUEL_MATERIALS if group == DUEL else iso_cast_effects.MATERIALS
        rows.extend((path,token,'authored128') for token,path in cast_materials.items())
        rows.extend((path,token,'authored128') for token,path in fx_materials.items())
        rows.extend((path, token, 'straight' if token=='cursor' else 'authored128')
                    for token,path in interface_textures().items())
    return new, ('textures', rows)


def plan(iso, scratch, groups=None):
    """Return the exact new logical files and PNG selectors for packaging."""
    disc = Disc(iso)
    index = disc.resource(5)
    groups = GROUPS if groups is None else groups
    local = {path for path in recipes() if path.startswith(tuple('Config/'+group.lower()+'-' for group in groups))}
    selectors = {}
    for group in groups:
        paths, _ = _links(disc, index, group)
        images, _ = _surfaces(disc, index, group, scratch)
        local.update(paths)
        local.add(f'Scenes/{group}/scene.rscene')
        local.update(config(group, table) for table in iso_scenes.SUPPORT)
        require(all(selectors.get(k, v) == v for k, v in images.items()), 'Mission texture collision')
        selectors.update(images)
    if 'Escort' in groups:
        local.update(f'Config/field-{area}-mesh.txt' for area in iso_scenes.WALKABLE_MAPS)
    if any(group in groups for group in iso_scenes.BATTLE_GROUPS):
        local.update(path for path in recipes() if path.endswith('.rboundary'))
    return local, selectors


def duel_assets(iso, scratch):
    """All duel bindings and shared combat dependencies for manifest review."""
    import iso_attack_audio as audio
    import iso_attack_effects as effects
    import iso_cast_effects as casts
    import iso_road_fighters as fighters
    from iso_battle import Battle
    import shlex
    paths, selectors = plan(iso,scratch,(DUEL,))
    paths.update(selectors)
    paths.update(casts.duel_recipes())
    paths.update(casts.DUEL_MATERIALS.values())
    paths.update((effects.DUEL_CATALOG, fighters.FIGHTERS, audio.MIXER, audio.ATTACKS,
                  audio.VOCALS, audio.THEFT, config(ROAD_BATTLE,'spawns')))
    mixer, = audio.tables(Battle(iso,scratch),{audio.MIXER})
    paths.update(shlex.split(line)[2] for line in mixer[1].decode().splitlines()[1:])
    return paths


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unregistered mission visual table')
    if not wanted:
        return
    disc = Disc(iso)
    fields_only = wanted == {config('Escort', 'fields')}
    index = None if fields_only else disc.resource(5)
    for area in battle_boundaries()+[388]:
        name=f'Combat/Maps/map-{area:04d}.rvisibility'
        if name in wanted:
            path=output/name
            path.parent.mkdir(parents=True,exist_ok=True)
            with path.open('xb') as out:
                out.write(battle_visibility(disc,area))
    for area in battle_boundaries():
        name = f'Combat/Maps/map-{area:04d}.rboundary'
        if name in wanted:
            from native_combat_boundary import boundary,compile_boundary
            payload = compile_boundary(boundary(unpack_asset(member(disc.resource(area+206),5))))
            path = output/name
            path.parent.mkdir(exist_ok=True, parents=True)
            with path.open('xb') as out:
                out.write(payload)
    for group in GROUPS:
        request = {key for key in wanted if key.startswith('Config/'+group.lower()+'-')}
        surfaces = config(group, 'scene-textures')
        tables = {}
        if fields_only and request:
            tables['fields'] = ('rules', field_rows(disc, None, []))
        elif request - {surfaces}:
            _, tables = _links(disc, index, group)
        if surfaces in request:
            _, tables['scene-textures'] = _surfaces(disc, index, group, scratch)
        for table, (kind, rows) in tables.items():
            logical = config(group, table)
            if logical in wanted:
                path = output / logical
                path.parent.mkdir(exist_ok=True, parents=True)
                with path.open('xb') as out:
                    out.write(iso_bindings.payload(dict(type=kind, refs=rows, crlf=False), {}))

