"""Bind field combatants to the arena's RTA contact and support handlers.

The identity in each native table includes the instance number. Two copies
of one monster use the same disc RTA and technique page but independent
poses, envelope radii and contact histories.
"""
import math
import struct

from iso_battle import Battle
from iso_battle_arena import contacts
from field_event_reader import commands as event_commands
from iso_mission_visual import DUEL, ROAD_BATTLE, resident_gear, road_fighters, road_weapons
from iso_scenes import actor_name
from iso_scripts import node_bindings
from native_combat_geometry import decode_geometry
from native_combat_motion_events import motion_combat_commands
from native_combat_stats import equipment_stats
from native_combat_support_geometry import compile_support_geometry, support_spheres
from native_combat_techniques import techniques
from native_scene_assets import animation, records, require, scene_graph_layout
from radiata_archive import member, members, unpack_asset


REACH = 'Config/roadbattle-reach.txt'
TABLES = {group: tuple(f'Config/{group.lower()}-{kind}.txt' for kind in ('contacts', 'support'))
          for group in (ROAD_BATTLE, DUEL)}
MASK = 0x2c  # Both attack owners (4 and 8) and all receiver shapes (32).


def recipes():
    return {REACH, *(name for pair in TABLES.values() for name in pair)}


def _projection(geo):
    """Preserve owner order, child links, local offsets and complete chains.

    A few MoveAtr owners use a box. They are movement-only *leaves* and
    cannot participate in either side of a mask-12 vs mask-32 query. Remove
    just those chains, never coerce a box to a sphere or drop an attack.
    """
    owners, shapes = [], []
    mask = 0
    for joint in geo['owners']:
        owner = joint.copy()
        owners.append(owner)
        start = owner['first_shape']
        if start == -1:
            continue
        i = start
        while True:
            require(i < len(geo['shapes']), 'Unterminated field contact shape chain')
            if geo['shapes'][i]['flags'] & 32:
                break
            i += 1
        chain = geo['shapes'][start:i+1]
        if any(s['kind'] != 1 for s in chain):
            require(not owner['flags'] & MASK and owner['name'] == 'MoveAtr' and
                    owner['child'] is None and len(chain) == 1 and chain[0]['kind'] == 0,
                    'Unsupported field combat primitive')
            owner['first_shape'] = -1
            continue
        mask |= owner['flags'] & MASK
        owner['first_shape'] = len(shapes)
        shapes.extend(chain)
    return dict(geo, owners=owners, shapes=shapes), mask


def _paired_combat_rig(src, actor, model, slot, category, names):
    """Attach the paired battle model's static collision leaves to Root.

    Some resident models have only MoveAtr. Their paired model binds the
    *same* tagged combat motion bank and supplies the missing attack/target
    dummies. Only a static Y translation can be folded this way: the sector
    test also reads the bone XZ and forward axis. Reject any other rig.
    """
    from native_actor_assets import character_descriptor
    from native_combat_motion_selection import tagged_motion_slot
    require(model & 1 and names['Root'] == 'rig/Root@0', 'Unexpected field model pair')
    family, local = character_descriptor(actor)
    descriptor = member(unpack_asset(member(src.index, family)), local*10+4)
    require(tagged_motion_slot(descriptor, model=model+1, weapon_class=category) == slot,
            'Different motion bank for combat rig')
    component = src.component(actor, 0, model+1)
    data = unpack_asset(member(component, 1))
    raw = bytearray(unpack_asset(member(component, 2)))
    geo = decode_geometry(raw)
    # Read through the exact resource chain validated by decode_geometry.
    at = 0
    while raw[at:at+4] != b'RTA\0':
        at += struct.unpack_from('<I', raw, at+12)[0]
    (base, _, end), = (r for r in records(data) if r[1] == b'FSS\0')
    offsets, _ = scene_graph_layout(data, base, end)
    paired = node_bindings(data, 'rig')
    require(paired['Root'] == names['Root'], 'Unmatched combat rig root')
    folded = set()
    for index, owner in enumerate(geo['owners']):
        name = owner['name']
        if not (owner['flags'] & MASK):
            if name not in names:
                # A shape-less leaf with no attack or hurt mask cannot be
                # visited by either side of a strike. Keep its sibling link.
                require(owner['first_shape'] == -1 and owner['child'] is None,
                        'Missing paired movement binding')
                names[name] = names['Root']
            continue
        require(name not in names and owner['child'] is None and owner['first_shape'] >= 0,
                'Unsupported paired collision leaf')
        p = offsets[int(paired[name].rsplit('@', 1)[1])]
        parent, = struct.unpack_from('<I', data, p+4)
        trs = struct.unpack_from('<24f', data, p+36)
        identity = (0,0,0,1, 0,0,0,1, 1,1,1,1)
        require(not parent and all(i == 5 or abs(v - identity[i % 12]) < 1e-8
                                  for i, v in enumerate(trs)) and -1000 < trs[5] < 0,
                'Paired combat dummies must be static vertical offsets')
        # Both contact traversal and support projection need the offset.
        # Broad phase is a separate local sphere stored on the RTA owner.
        broad_y = at + 64 + index*32 + 20
        struct.pack_into('<f', raw, broad_y, struct.unpack_from('<f', raw, broad_y)[0]+trs[5])
        i = owner['first_shape']
        while True:
            shape = geo['shapes'][i]
            shape['center'][1] += trs[5]
            if shape['flags'] & 32:
                break
            i += 1
        names[name] = names['Root']
        folded.add(name)
    bank = src.component(actor, 3, slot)
    for entry in members(bank):
        if entry and not entry % 2:
            tracks = animation(unpack_asset(member(bank, entry)), retain_unsupported=True)
            require(not any(t['node'] in folded for t in tracks), 'Animated paired combat dummy')
    return raw, geo


def _rig(src, actor, model, slot, category):
    component = src.component(actor, 0, model)
    raw = unpack_asset(member(component, 2))
    geometry = decode_geometry(raw)
    names = node_bindings(unpack_asset(member(component, 1)), 'rig')
    if geometry['selected'] is None:
        require(not any(owner['flags'] & MASK for owner in geometry['owners']),
                'Incomplete field combat profile')
        raw, geometry = _paired_combat_rig(src, actor, model, slot, category, names)
    projected, mask = _projection(geometry)
    require(mask & 32, 'Missing field target')
    nodes = [dict(source_name=k, name=v.split('/', 1)[1]) for k, v in names.items()]
    return raw, geometry, projected, mask, nodes


def _actions(bank, src, actor, model, slot, category, *, companion=False):
    """Only the profile's actual motion bank can license a strike.

    3aa140 reads parameter zero for approach. A0/11 selects the strike
    parameter. The latter is also zero on all current direct field strikes;
    refuse to silently merge a future parameter change or a second window.
    Projectiles keep their own impact payload, not the launcher's geometry.
    """
    pages = techniques(unpack_asset(member(bank, actor)))['sections']
    page, = (p for p in pages if all(sel in (0, active) for sel, active in
             zip(p['selectors'], (0, model, category))))
    motions = src.component(actor, 3, slot)
    clips = members(motions)
    result = []
    if companion:
        from iso_recruits import move_set
        linked = move_set(page)
    for record in page['actions']:
        clip = record['action']
        if companion and clip not in linked:
            continue
        if not record['parameters'] or 2*clip not in clips:
            continue
        header = record['metadata'][:4]
        if header[2] not in (0, 1, 10) or header[3] not in (0, 3):
            continue  # Support, command and reaction actions aren't attacks.
        parameter = record['parameters'][0]
        commands = motion_combat_commands(unpack_asset(member(motions, 2*clip+1)))['commands']
        sets = [r['operands'] for r in commands if r['opcode'] == 0xa0 and
                r['header'] >> 16 & 255 == 11 and r['operands'] != [255]]
        if companion and sets:
            # This catalog projects the initial contact window only. Its
            # parameter is selected by the first enable command, not by the
            # final reset of a multi-window technique.
            index, = sets[0]
            parameter = record['parameters'][index]
        else:
            require(all(s==[0] for s in sets), 'Untranslated strike parameter change')
        result.append((clip, *header, parameter['flags_02'], parameter['parameter_u16_08'],
                       parameter['angle_degrees_0a'], parameter['parameter_u16_0c'],
                       parameter['flags_0e'], int(bool(sets))))
    require(result, 'Missing field attack profile')
    return result


def _floats(words):
    values = struct.unpack(f'<{len(words)}f', struct.pack(f'<{len(words)}I', *words))
    require(all(map(math.isfinite, values)), 'Nonfinite projectile parameter')
    return values


def _flight_shape(src, actor, clip):
    """Fold static unscaled local owners into the projectile's yaw frame."""
    component = src.component(actor, 0, 1)
    data = unpack_asset(member(component, 1))
    geo = decode_geometry(unpack_asset(member(component, 2)))
    owner, = (o for o in geo['owners'] if o['flags'] & 4)
    shape, = geo['shapes']
    require(owner['first_shape'] == 0 and shape['kind'] in (0,1) and
            shape['flags'] & 48 == 32, 'Untranslated projectile RTA')
    names = node_bindings(data, 'rig')
    (base, _, end), = (r for r in records(data) if r[1] == b'FSS\0')
    offsets, _ = scene_graph_layout(data, base, end)
    center = list(shape['center'])
    chain = set()
    index = int(names[owner['name']].rsplit('@', 1)[1])
    while index:
        p = offsets[index]
        parent, = struct.unpack_from('<I', data, p+4)
        require(parent < index, 'Invalid projectile hierarchy')
        chain.add(index)
        values = struct.unpack_from('<24f', data, p+36)
        require(values[8:11] == values[20:23] == (1,1,1), 'Scaled projectile owner')
        if max(map(abs, values[:3])) > 1e-6:
            require(shape['kind'], 'Rotated projectile box')
            # FSS local quaternions are passive. The parent's inverse
            # rotation matters even when the sphere itself is centered.
            def cross(a, b):
                x, y, z = a
                i, j, k = b
                return [y*k-z*j, z*i-x*k, x*j-y*i]
            norm = math.sqrt(sum(v*v for v in values[:4]))
            axis = [-v/norm for v in values[:3]]
            turn = [2*v for v in cross(axis, center)]
            center = [x+values[3]/norm*y+z for x,y,z in zip(center, turn, cross(axis,turn))]
        center = [x+y for x,y in zip(center, values[4:7])]
        index = parent
    axes = (shape['radius'],)*3 if shape['kind'] else shape['extent']
    motion = unpack_asset(member(src.component(actor, 5, 1), clip*2))
    at, = struct.unpack_from('<I', motion, 12)
    size, = struct.unpack_from('<I', motion, at+4)
    require(motion[at:at+4] == b'HFAS', 'Unrecognized projectile motion')
    for track in animation(motion[:at+16+size], retain_unsupported=True):
        if int(names[track['node']].rsplit('@',1)[1]) not in chain:
            continue
        for channel in track['channels']:
            if channel['property'] == 'opacity':
                continue
            if channel['property'] == 'quaternion' and shape['kind']:
                require(max(map(abs, shape['center'])) < .001, 'Rotating offset projectile')
            elif channel['property'] == 'position':
                require(not any(v for k in channel['keys'] for lane in ('value','incoming','outgoing')
                                for v in k[lane]), 'Animated projectile position')
            else:
                axis = {0x145:0, 0x147:1, 0x149:2, 0x14b:0}.get(channel['source_type'])
                keys = list(struct.iter_unpack('<4f', bytes.fromhex(channel['source_payload'])))
                require(axis is not None and not any(keys[0]) and len(keys) > 1 and
                        all(v == axes[axis] and not a and not b for _,v,a,b in keys[1:]),
                        'Animated projectile hit extent')
    return center, axes, shape['kind']


def _flight(src, projectile, origin):
    """Group 7 task 2/1 chooses the controller BEFORE the first event wait.

    2d2918 -> 29abc0 -> 2bef90: speed, elevation, gravity, restitution.
    2d2db0 -> 29aaf0 -> 2bec70: velocity, optional acceleration, minimum,
    maximum, and displacement cap. 4245's later 500-unit tail is post-hit.
    """
    task = member(member(src.component(projectile, 7, 1), 2), 1)
    commands = list(event_commands(task))
    if projectile == 4136:
        # 160:26 starts 2/1, NOT 2/4 (the latter attaches clip 2's small
        # volume to a bone). Clip 1 holds its radius for the one-frame motion.
        # Its later camera shake must not generate another strike.
        require(not any(origin) and not any(op == 0x2a for _,op,*_ in commands) and
                commands[0][1:3] == (0x23,0) and commands[0][-1] == [1,0x3000001] and
                commands[2][1] == 3 and commands[2][-1] == [0x10006,0],
                'Changed stationary special')
        component = src.component(projectile,0,1)
        data = unpack_asset(member(component,1))
        geo = decode_geometry(unpack_asset(member(component,2)))
        owner, = [o for o in geo['owners'] if o['flags'] & 4]
        first, second = geo['shapes']
        require(owner['first_shape']==0 and first['kind']==second['kind']==1 and
                not first['flags']&48 and second['flags']&48==32 and
                math.dist(first['center'], second['center'])+second['radius']<=first['radius'],
                'Special contact chain changed')
        (base,_,end), = (r for r in records(data) if r[1]==b'FSS\0')
        offsets,_ = scene_graph_layout(data,base,end)
        name = node_bindings(data,'rig')[owner['name']]
        p = offsets[int(name.rsplit('@',1)[1])]
        require(not struct.unpack_from('<I',data,p+4)[0] and
                struct.unpack_from('<24f',data,p+36)==(0,0,0,1,0,0,0,1,1,1,1,1)*2,
                'Special collision offset changed')
        motion = unpack_asset(member(src.component(projectile,5,1),2))
        h, = struct.unpack_from('<I',motion,12)
        size, = struct.unpack_from('<I',motion,h+4)
        duration, = struct.unpack_from('<f',motion,h+28)
        track, = animation(motion[:h+16+size],retain_unsupported=True)
        channel, = track['channels']
        radius = first['radius']
        require(duration==1 and track['node']==owner['name'] and channel['source_type']==0x14a and
                struct.unpack('<8f',bytes.fromhex(channel['source_payload']))==(0,0,0,0,0,radius,1,radius),
                'Special collision timeline changed')
        return [4, *first['center'], radius, int(duration)]
    _, _, mode, _, values = next(c for c in commands if c[1] == 0x2a)
    center, extent, sphere = _flight_shape(src, projectile, 2)
    if mode == 0x50:
        flags = values[0]
        require(flags in (8, 11) and len(values) == (5 if flags == 8 else 11) and
                not any(values[1:3]) and (flags == 8 or not any(values[4:6]+values[7:9])),
                'Unsupported projectile velocity axes')
        speed, limit = _floats([values[3], values[-1]])
        accel, minimum = _floats([values[6],values[9]]) if flags == 11 else (0,speed)
        kind, pitch, gravity, bounce = 1, 0, 0, 0
    else:
        require(mode == 0x30, 'Untranslated projectile motion')
        speed, pitch, gravity, bounce = _floats(values)
        kind, accel, minimum, limit = 2, 0, 0, 0
    center = [x+y for x,y in zip(center, origin)]
    positions = [(flags,w) for _,op,flags,_,w in commands if op == 0x30 and not flags & 1]
    if positions:
        require(kind == 2 and positions[0] == (0x20,[0,9954]) and len(positions) == 2 and
                positions[1][0] == 0x10 and positions[1][1][:2] == [0,0] and
                positions[1][1][3] == 0 and not any(origin), 'Changed falling shot')
        kind, origin = 3, _floats(positions[1][1][1:])
    result = [kind, *origin, *center, *extent, sphere, speed, accel, minimum, limit, pitch, gravity, bounce]
    children = [w[0] for _,op,flags,_,w in commands if op == 0x20 and flags == 0x41]
    if not children:
        return [*result, 0]
    child, = children
    require(any(op == 0xd0 and w == [9962,0x2ffffff,0xff0102ff] for _,op,_,_,w in commands),
            'Missing impact parameter 1')
    center, extent, sphere = _flight_shape(src, child, 1)
    events = motion_combat_commands(unpack_asset(member(src.component(child,5,1),3)))['commands']
    gates = [(r['frame_marker'],r['operands']) for r in events
             if r['opcode'] == 0x2f and r['frame_marker'] is not None]
    require(sphere and len(gates)==2 and gates[0]==(0,[0xc00000,0xc00000]) and
            gates[1][1]==[0xc00000,0], 'Changed detonation lifetime')
    return [*result, child, *center, extent[0], gates[1][0]]


def item_flight(src):
    # Jack's motion dispatches a resident action (not a technique page).
    # Gate the native release markers against every supported weapon bank.
    for slot in range(1,6):
        motions=src.component(1,3,slot)
        for clip,frame,task in ((15,1,8),(65,28,9)):
            script=unpack_asset(member(motions,2*clip+1))
            calls=[(c['frame_marker'],c['operands']) for c in motion_combat_commands(script)['commands']
                   if c['opcode']==4 and c['header']>>16&15==2]
            require(calls==[(frame,[0x10000|task])],'Changed item release')
    script=member(member(src.component(1,7,20),2),9)
    rows={p:(op,mode,w) for p,op,mode,_,w in event_commands(script)}
    projectile=rows[0x38][2][0]
    origin=rows[0x68][2]
    require(rows[0x38][:2]==(0x20,0x41) and projectile==4020 and rows[0x68][:2]==(0x30,17)
            and origin[:2]==[9962,0] and len(origin)==5 and rows[0x10c]==(0x19,0x42,[0x103e8])
            and [w for op,mode,w in rows.values() if op==0xf0]==[[i] for i in range(856,865)],
            'Changed powder dispatch or debit')
    return ' '.join(f'{x:.9g}' for x in (1,65,projectile,*_flight(src,projectile,_floats(origin[2:]))))


def _flights(src, actions, volleys=None):
    from iso_cast_effects import VOLLEYS
    rows = []
    for (actor, model, slot, category), moves in actions.items():
        bank = src.component(actor, 3, slot)
        for clip, *_ in moves:
            commands = motion_combat_commands(unpack_asset(member(bank, 2*clip+1)))['commands']
            launches = set()
            timed = []
            for i, row in enumerate(commands):
                if row['opcode'] != 0x20 or row['operands'][1] != 19:
                    continue
                following = commands[i+1:]
                position = next(r for r in following if r['opcode']==0x30)
                words = position['operands']
                require(position['frame_marker']==row['frame_marker'] and words[:2]==[9962,0] and
                        len(words) in (2,5), 'Untranslated shot placement')
                child = row['operands'][0]
                offset = _floats(words[2:]) if len(words)==5 else (0,0,0)
                if (actor,clip,child) in VOLLEYS:
                    turn = next(r for r in following if r['opcode']==0x2d)
                    w = turn['operands']
                    require(turn['frame_marker']==row['frame_marker'] and len(w)==7 and
                            w[:4]==[9962,0x131c9,0,0],'Changed volley orientation')
                    timed.append((row['frame_marker'],*offset,*_floats(w[4:5])))
                    offset = (0,0,0)
                launches.add((child, offset))
            if timed:
                frames=[p[0] for p in timed]
                require(volleys is not None and frames==sorted(set(frames)) and 1<len(timed)<=16 and
                        volleys.setdefault((actor,clip),timed)==timed,'Ambiguous timed shot offsets')
            if launches:
                (projectile, origin), = launches
                fields = _flight(src, projectile, origin)
                rows.append(' '.join(f'{x:.9g}' for x in (actor,clip,projectile,*fields)))
    return [f'RADIATA_FIELD_FLIGHTS_V1 {len(rows)}', *rows]


def tables(src, wanted):
    require(wanted <= recipes(), 'Unknown field combat geometry output')
    rigs, roster = {}, {}
    items = unpack_asset(src.read(23))
    gear = {key: [weapon] for key, weapon in road_weapons(src).items()}
    if REACH in wanted or not wanted.isdisjoint(TABLES[DUEL]):
        gear.update(resident_gear(src, items))
    for group, pair in TABLES.items():
        if REACH not in wanted and wanted.isdisjoint(pair):
            continue
        contact_rows, support_rows = [], []
        for key, model, slot in road_fighters(src, group):
            actor = key & 65535
            category = (struct.unpack_from('<H', items, 28*gear[key][0]['item']+24)[0] >> 7 & 15
                        if gear.get(key) else 0)
            rig = actor, model, slot, category
            if rig not in rigs:
                rigs[rig] = _rig(src, *rig)
            raw, geometry, projected, mask, nodes = rigs[rig]
            previous = roster.setdefault(key, (model, slot, mask, category))
            require(previous == (model, slot, mask, category), 'Conflicting field combatant model')
            if wanted.isdisjoint(pair):
                continue
            root = f'{actor_name(key)}/Model/{model}'
            support_rows.append(dict(actor=key, model=model, model_root=root, covered_mask=MASK,
                                     spheres=support_spheres(geometry, nodes, root, MASK)))
            if pair[0] in wanted:
                contact_rows.extend(contacts(raw, projected, nodes, key, model, root))
        if pair[0] in wanted:
            rows = ['RADIATA_COMBAT_CONTACTS_V1', str(len(support_rows)), *contact_rows]
            yield pair[0], ('\n'.join(rows)+'\n').encode('ascii')
        if pair[1] in wanted:
            yield pair[1], compile_support_geometry(support_rows)
    if REACH not in wanted:
        return
    bank = unpack_asset(src.read(183))
    from iso_recruits import fighters as friends, weapons
    from iso_scenes import ROAD_ROSTER
    extra = friends(src)[len(ROAD_ROSTER):]
    gear.update(weapons(src))
    for actor,model,slot in extra:
        category = (struct.unpack_from('<H',items,28*gear[actor][0]['item']+24)[0]>>7&15) if gear[actor] else 0
        mask = _rig(src,actor,model,slot,category)[3]
        roster[actor] = model,slot,mask,category
    rows = [f'RADIATA_FIELD_REACH_V1 {len(roster)}']
    actions = {}
    companions = {a for a,_,_ in extra}
    for key, (model, slot, mask, category) in roster.items():
        actor = key & 65535
        equipped = [entry['item'] for entry in gear.get(key, ())]
        # Combat getter +c4 follows the primary weapon, not an unordered
        # set of both hands. This projection never evaluates passive effects.
        weapon = 0
        if equipped:
            offset = equipped[0]*28
            require(items[offset+20]>>4 == 1, 'Invalid primary weapon')
            weapon = (-20,0,20,0)[items[offset+26]>>3&3]
        binding = actor, model, slot, category if actor == 1 else 0
        if key in companions:
            moves = _actions(bank,src,*binding,companion=True)
        elif binding not in actions:
            actions[binding] = _actions(bank, src, *binding)
        if key not in companions:
            moves = actions[binding]
        rows.append(f'{key} {model} {mask} {weapon} {len(moves)}')
        rows.extend(' '.join(map(str, move)) for move in moves)
    from iso_recruit_flights import flight_rows
    # The same actor can be a recruited ally and an event enemy. The
    # runtime keys flights by underlying actor and clip, not instance.
    flights={}
    volleys={}
    for row in _flights(src,actions,volleys)[1:]+flight_rows(src):
        key=tuple(row.split()[:2])
        require(flights.setdefault(key,row)==row,'Conflicting actor projectile origins')
    require(('1','65') not in flights,'Technique shadows item motion')
    launches=[*flights.values(),item_flight(src)]
    rows.extend([f'RADIATA_FIELD_FLIGHTS_V1 {len(launches)}',*launches])
    if volleys:
        rows.append(f'RADIATA_FIELD_VOLLEYS_V1 {len(volleys)}')
        for (actor,clip),shots in sorted(volleys.items()):
            rows.append(f'{actor} {clip} {len(shots)}')
            rows.extend(' '.join(f'{v:.9g}' for v in shot) for shot in shots)
    yield REACH, ('\n'.join(rows)+'\n').encode('ascii')


def generate(iso, output, scratch, wanted):
    if not wanted:
        return
    require(wanted <= recipes(), 'Unknown field combat geometry output')
    for name, payload in tables(Battle(iso, scratch), wanted):
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as stream:
            stream.write(payload)
