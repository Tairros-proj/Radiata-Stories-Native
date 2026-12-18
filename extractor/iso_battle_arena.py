"""Assemble the permanent combat arena and its instanced effects."""
import json
import struct
from native_actor_assets import bind_clip, event_bank
from native_scene_assets import bind_world_particles
from native_uv_modifiers import bake_constant_uv_modifiers
from native_story_assets import compose_actor
from native_combat_geometry import decode_geometry, compile_geometry
from native_map_occlusion import camera_policy, decode_boxes, compile_occlusion
from native_waypoints import model_collision_policy
from native_face_assets import bind as bind_face, compile_faces
from native_combat_support_geometry import compile_support_geometry, support_spheres
from native_environment_assets import compile_environment, static_ambient
from native_shadow_assets import compile_shadows
from export_native_combat_charge_aura import auto_scale
from export_native_battle_visuals import configure_world_depth
from export_native_field_scene import root
from radiata_archive import member, unpack_asset


def occlusion(archive, scene):
    evd = unpack_asset(member(unpack_asset(member(archive, 2)), 0))
    opcode, count, flags = struct.unpack_from('<BBH', evd, 0x260)
    policy = camera_policy(opcode, flags, list(struct.unpack_from(f'<{count}I', evd, 0x264)))
    boxes = decode_boxes(unpack_asset(member(archive, 8)))
    for box in boxes:
        box['node'], = [n['name'] for n in scene['nodes'] if n.get('source_name') == box['source_name']]
    return compile_occlusion(policy, boxes)


def contacts(raw, geo, nodes, actor, model, owner):
    # decode_geometry already checked the bounds and chain of RTA records.
    at = 0
    while raw[at:at+4] != b'RTA\0':
        at += struct.unpack_from('<I', raw, at+12)[0]
    owners, shapes = geo['owners'], geo['shapes']
    lines = [f'{actor} {model} "{owner}" {len(owners)} {len(shapes)}']
    for i, joint in enumerate(owners):
        bone, = [n['name'] for n in nodes if n.get('source_name') == joint['name']]
        offset = at + 64 + 32*i
        sphere = struct.unpack_from('<4f', raw, offset+16)
        child = joint['child'] if joint['child'] is not None else -1
        values = [joint['flags'], raw[offset+9], int(joint['sibling_end']), child, joint['first_shape']]
        lines.append(json.dumps(owner+'/'+bone) + ' ' + ' '.join(map(str, values)) + ' ' +
                     ' '.join(format(v, '.9g') for v in sphere))
    for shape in shapes:
        if shape['kind'] != 1:
            raise ValueError('Combat contacts require spherical geometry')
        values = [*shape['center'], shape['radius']]
        lines.append(str(shape['flags']) + ' ' + ' '.join(format(v, '.9g') for v in values))
    return lines


def add(scene, base, name, model, visible=False):
    parent = len(scene['nodes'])
    scene['nodes'].append(dict(root(name), visible=visible))
    compose_actor(scene, base, f'{name}/Model/{model}', in_place=True)
    scene['nodes'][parent+1]['parent'] = parent


def arena(src, actors):
    archive = src.read(594)
    geometry, fas = (unpack_asset(member(archive, n)) for n in (3, 4))
    token = 'map-0388/member-0003/decoded-0000'
    scene = bind_clip(src.extract_scene(geometry, token), fas, allow_incomplete=True)
    scene['emitters'], _ = bind_world_particles(geometry, scene, token)
    configure_world_depth(scene)
    names = [n['name'] for n in scene['nodes']]
    ambient = compile_environment(static_ambient(scene, 'Root@0'))
    visuals = {'occlusion': occlusion(archive, scene)}
    configs = {}
    supports, targets = [], []
    contact_rows = ['RADIATA_COMBAT_CONTACTS_V1', str(len(actors))]
    portraits = [f'RADIATA_COMBAT_PORTRAITS_V1 {len(actors)}']

    for actor, model in [*actors.items(), (3001, 1), (3042, 1), (4152, 1),
                         (4188, 1), (4189, 1), (4054, 1)]:
        token = f'actor-{actor:05d}-model-{model:02d}/member-0001/decoded-0000'
        data = unpack_asset(member(src.component(actor, 0, model), 1))
        base = src.extract_scene(data, token)
        if actor < 4000:
            for mesh in base['meshes']:
                mesh['material']['depth_write'] = mesh['material']['blend'] == 'opaque'
        if actor in actors:
            component = src.component(actor, 0, model)
            rcad = unpack_asset(member(component, 0))
            raw = unpack_asset(member(component, 2))
            geo = decode_geometry(raw)
            owner = f'Actor/{actor}:0/Model/{model}'
            supports.append(dict(actor=actor, model=model, model_root=owner, covered_mask=0x2c,
                                 spheres=support_spheres(geo, base['nodes'], owner, 0x2c)))
            targets.append(dict(actor=actor, model=model, target_radius=geo['target_radius'],
                                movement_policy=model_collision_policy(rcad)))
            contact_rows.extend(contacts(raw, geo, base['nodes'], actor, model, owner))
            key = 'special-target-faces' if actor == 1 else 'special-faces'
            configs[key] = compile_faces([bind_face(rcad, base, owner)]).replace(b'\n', b'\r\n')
        if actor in (4152, 4188):
            base['emitters'], _ = bind_world_particles(data, base, token, mesh_births=True)
            # Keep the native pool order: original sprites, then the large
            # impact followed by secondary smoke, added in subsequent passes.
            later = ('P_HitL', 'P_Smoke02')
            def order(effect):
                node = effect['node'].split('@')[0]
                return later.index(node) + 1 if node in later else 0
            base['emitters'].sort(key=order)
        if actor == 4054:
            bank = event_bank(src.archive(actor), src.index, actor, 0x1401)
            base, _, _ = bake_constant_uv_modifiers(base, data, {i: member(bank, 2*i) for i in (1, 2, 3)})
            catalog = charge_instances(src, scene, base, actors)
        add(scene, base, f'Actor/{actor}:0', model, actor < 4000)
        if actor in actors:
            xyz = struct.unpack_from('<3f', rcad, 0x18 + 24)
            height = auto_scale(scene, actor, model, geo)['height']
            portraits.append(f'{actor} {model} {height:.9g} ' + ' '.join(format(v,'.9g') for v in xyz))
    visuals['shadows'] = compile_shadows(scene, {'Root@0': geometry}, background_nodes={'Root@0': names})
    visuals['environment'] = ambient
    visuals['support-geometry'] = compile_support_geometry(supports)
    visuals['contact-geometry'] = ('\r\n'.join(contact_rows)+'\r\n').encode()
    configs['charge-auras'] = catalog
    configs['geometry'] = compile_geometry(targets)
    configs['portraits'] = ('\r\n'.join(portraits)+'\r\n').encode()
    return scene, visuals, configs


def charge_instances(src, scene, base, actors):
    # One active plus ten fading instances for a 20-tick lifetime, following
    # export_native_combat_charge_aura. Reuse one immutable model for all.
    rows = ['RADIATA_COMBAT_CHARGE_AURAS_V1', str(len(actors))]
    for actor, model in actors.items():
        geometry = decode_geometry(unpack_asset(member(src.component(actor, 0, model), 2)))
        scale = auto_scale(scene, actor, model, geometry)['scale']
        rows.append(f'{actor} {scale:.9g} 20 11')
        for slot in range(11):
            add(scene, base, f'Effect/ChargeAura/{actor}/{slot}', 1)
            identity = 0x800000 + actor*32 + slot
            key = f'combat-charge-aura/{actor}/{slot}'
            rows.append(f'{identity} 1 "{key}/1" "{key}/2"')
    return ('\n'.join(rows)+'\n').encode()
