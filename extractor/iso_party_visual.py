"""Self-contained recruit rigs. Only the active party is merged into an arena."""
import re
import struct
from pathlib import Path

from iso_battle import Battle
import iso_scenes as scene
from iso_scripts import node_bindings
from iso_mission_visual import _victory_pose
import iso_recruits
import iso_field_geometry as geo
from native_scene_assets import require, animation
from iso_textures import selector, _png, texture
from radiata_archive import member, members, unpack_asset

PREFIX = 'Combat/Party/'
TABLES = ('models','equipment','dynamics','shadows','faces','aim','textures','motions','contacts','support')
POSES = 'Config/party-victory.txt'


def recipe(path):
    return path == POSES or bool(re.fullmatch(PREFIX+r'[0-9]{4}/(?:rig\.rscene|(?:'+'|'.join(TABLES)+r')\.txt|materials/[0-9]{4}-[0-9a-f]{8}-[0-9]+\.png)',path))


def moves(src, actor, model, slot, root, *, identities=None):
    rows = []
    paths = set()
    for group in ((3,) if identities else (3,4)):
        bank = src.component(actor,group,slot)
        clips = [i//2 for i in members(bank) if i and not i%2] if group==3 else [_victory_pose(bank)[0]]
        for clip in clips:
            path = f'Combat/Motions/actor-{actor:04d}/model-{model:02d}/group-{group:02d}-slot-{slot:04d}/clip-{clip:03d}.rmotion'
            data = unpack_asset(member(bank,clip*2))
            # As in bind_clip, auxiliary data following the terminal HFAS
            # isn't another animation controller.
            at, = struct.unpack_from('<I',data,12)
            require(data[at:at+4]==b'HFAS','Missing party motion controller')
            end = at+16+struct.unpack_from('<I',data,at+4)[0]
            tracks = animation(data[:end], retain_unsupported=True)
            motion = root if any(t['node']=='MoveBox' and any(c['property'] in
                                ('position','rotation','quaternion') for c in t['channels']) for t in tracks) else ''
            for identity in identities or (actor,):
                key = f'combat/{identity}/{group}/{slot}/{clip}'
                owner = scene.actor_name(identity)
                rows.append(f'"{key}" "{owner}" "{path}" "{motion}" "{owner}/Model/{model}"')
            paths.add(path)
    return scene.catalog('RADIATA_MOTIONS_V3',rows),paths


def actor_pack(src,actor,model,slot,gear,items,wanted=None,*,identities=None,prefix=None):
    prefix = prefix or f'{PREFIX}{actor:04d}/'
    part = src.component(actor,0,model)
    nodes = node_bindings(unpack_asset(member(part,1)), 'rig')
    owner = scene.actor_name(actor)
    root = f'{owner}/Model/{model}'
    # Temporary reinforcements share the disc clip bank and textures, but
    # each must own its pose, contacts, support spheres and root transform.
    require(not identities or not gear,'Unbound helper equipment')
    cast = [(key,model) for key in identities or (actor,)]
    equipment = []
    for weapon in gear:
        for prop in weapon['attachments']:
            # Distinct instances even for two users holding the same prop.
            child = prop['actor'] | ((actor*2+len(equipment)+1000)<<16)
            cast.append((child,prop['model']))
            mount = nodes[prop['mount']].split('/',1)[1]
            equipment.append(f'"{owner}" 1 "{scene.actor_name(child)}" {prop["model"]} "{root}/{mount}"')
    data = dict(format='radiata-native-scene-v1',ticks_per_second=60,nodes=[],meshes=[],tracks=[],emitters=[])
    models,dynamics,faces,aims = scene.append_cast(data,src.disc,src.index,src.tmp/'party.fps',
                                                 'RoadBattle',cast,{k for k,_ in cast})
    for mesh in data['meshes']:
        mesh['material']['depth_write'] = mesh['material']['blend']=='opaque'
    tokens = {g['texture'] for m in data['meshes'] for g in (m,*m.get('submeshes',[])) if g['texture']}
    tokens.update(e['texture'] for e in data['emitters'] if e['texture'])
    entries = []
    files = {}
    for token in sorted(tokens):
        (_, (who,variant), index),offset,palette = selector(token)
        path = f'{prefix}materials/{who:04d}-{offset:08x}-{palette}.png'
        entries.append(f'{token} "{path}" authored128')
        if path in files or wanted is not None and path not in wanted:
            continue
        block = unpack_asset(member(src.component(who,0,variant),index))
        size, = struct.unpack_from('<I',block,offset+4)
        files[path] = _png(texture(block[offset:offset+size+16],palette))
    category = (struct.unpack_from('<H',items,28*gear[0]['item']+24)[0]>>7&15) if gear else 0
    raw,geometry,projected,_,bones = geo._rig(src,actor,model,slot,category)
    support,contacts = [],[]
    for key in identities or (actor,):
        root = f'{scene.actor_name(key)}/Model/{model}'
        support.append(dict(actor=key,model=model,model_root=root,covered_mask=geo.MASK,
                            spheres=geo.support_spheres(geometry,bones,root,geo.MASK)))
        contacts.extend(geo.contacts(raw,projected,bones,key,model,root))
    motions,paths = moves(src,actor,model,slot,nodes['MoveBox'].split('/',1)[1],identities=identities)
    files.update({prefix+k:v for k,v in {
        'rig.rscene':scene.compile_scene(data),
        'models.txt':scene.catalog('RADIATA_ACTOR_MODELS_V1',models),
        'motions.txt':motions,
        'equipment.txt':scene.catalog('RADIATA_EQUIPMENT_V1',equipment),
        'shadows.txt':scene.compile_shadows(data,{},actor_only=True),
        'dynamics.txt':scene.compile_dynamics(dynamics),
        'faces.txt':scene.compile_faces(faces) if faces else scene.catalog('RADIATA_FACES_V2',[]),
        'aim.txt':scene.compile_aim(aims),
        'contacts.txt':(f'RADIATA_COMBAT_CONTACTS_V1\n{len(support)}\n'+'\n'.join(contacts)+'\n').encode(),
        'support.txt':geo.compile_support_geometry(support),
        'textures.txt':scene.catalog('RADIATA_TEXTURES_V2',entries)
    }.items()})
    return files,paths


def generate(iso, output, scratch, wanted):
    require(all(recipe(p) for p in wanted),'Invalid party resource')
    src = Battle(iso,scratch)
    cast = iso_recruits.fighters(src)[len(scene.ROAD_ROSTER):]
    gear = iso_recruits.weapons(src)
    items = unpack_asset(src.read(23))
    pending = set(wanted)
    def write(path,payload):
        if path in pending:
            target = output / path
            target.parent.mkdir(parents=True,exist_ok=True)
            with target.open('xb') as stream:
                stream.write(payload)
            pending.remove(path)
    if POSES in wanted:
        rows = []
        for actor,model,slot in cast:
            clip,jumps = _victory_pose(src.component(actor,4,slot))
            rows.append(' '.join(map(str,(actor,slot,clip,len(jumps),*(v for pair in jumps for v in pair)))))
        write(POSES,scene.catalog('RADIATA_ROAD_VICTORY_V1',rows))
    for actor,model,slot in cast:
        if any(p.startswith(f'{PREFIX}{actor:04d}/') for p in pending):
            files,_ = actor_pack(src,actor,model,slot,gear[actor],items,pending)
            for path,payload in files.items():
                write(path,payload)
    require(not pending,f'Unknown party asset: {sorted(pending)[:1]}')
