"""Retail equipment records, combat prop rigs and material pages."""
import re
import struct

from iso_battle import Battle
from iso_mission_visual import road_fighters
from iso_mine_events import battles
import iso_scenes as scene
from iso_scripts import node_bindings
from iso_recruits import fighters
from native_combat_techniques import techniques
from iso_road_fighters import _equipment, _monster
from native_equipment_assets import item_visual
from native_scene_assets import require
from iso_textures import _png, selector, texture
from radiata_archive import member, unpack_asset


TARGET = 'Config/field-equipment.txt'
PREFIX = 'Combat/Gear/'


def recipes():
    return {TARGET}


def recipe(path):
    return bool(re.fullmatch(PREFIX+r'[0-9]{4}/(?:rig\.rscene|(?:models|equipment|textures)\.txt|materials/[0-9]{4}-[0-9a-f]{8}-[0-9]+\.png)',path))


def records(src):
    # Personal equipment shares inventory categories with Jack's gear. NPC
    # weapons and armor have 0 contribution at +24 and ??? in the US help.
    # Keep these records; do not try to mount dual daggers on Jack's rig.
    data = unpack_asset(src.read(23))
    names = unpack_asset(src.read(24))
    require(len(data)==28*1024 and len(names)==42*1024, 'Unexpected gear table')
    for item in range(1,1024):
        pos = item*28
        category = data[pos+20] >> 4
        if category not in (1,2,3):
            continue
        name = struct.unpack_from('<21H',names,item*42)
        # Deleted JP development rows do not belong in the English bag.
        localized = bool(name[0] and max(name)<159)
        require(data[pos+22]&8,'Unexpected non-equipped item')
        effect,operand,buy,sell,flags,bits = struct.unpack_from('<H5I',data,pos+6)
        contribution = bits>>11&255 if category==1 else bits>>23&255 if category==2 else 1
        model, = struct.unpack_from('<H',data,pos)
        yield item,category,int(localized and bool(contribution)),model,effect,operand,bits,buy,sell


def table(src):
    data,personal,monsters = (unpack_asset(src.read(k)) for k in (23,18,19))
    rows = list(records(src))
    variants = {}
    for *_,enemies in battles(src.disc):
        for row in enemies:
            actor,v = row['actor'],row['opaque_high']>>8&31
            require(variants.setdefault(actor,v)==v,'Ambiguous monster gear')
    models = {(key&65535, model if model&1 else model-1)
              for key,model,_ in (*road_fighters(src),*fighters(src))}
    actors = {a for a,_ in models}
    # Only element 5 inherits the weapon. Keep innate elemental attacks
    # separate, including actors shared by the ally and enemy rosters.
    bank = unpack_asset(src.read(183))
    actions = {}
    for a,model in sorted(models):
        pages = techniques(unpack_asset(member(bank,a)))['sections']
        page, = (p for p in pages if all(sel in (0,active) for sel,active in
                        zip(p['selectors'],(0,model,1 if a==1 else 0))))
        for row in page['actions']:
            key = a,row['action']
            element = row['flags_03']
            require(element<=5 and actions.setdefault(key,element)==element,'Conflicting technique element')
    bindings = []
    for a in sorted(actors):
        if a>=1000:
            body = _monster(monsters,a,variants.get(a,0))
            held = []
        else:
            body = personal[a*572:(a+1)*572]
            held = _equipment(src,a,data)
        bindings.append((a,body[16]>>1&7,len(held),*held))
    # 3818d0..381abc, 0DTH v1.1: ten regular unlocks plus one finisher
    # per weapon type. The menu and battle archives carry the same table.
    thresholds = unpack_asset(member(src.external(206,25,2),4))
    require(thresholds[:8]==b'0DTH\x01\0\x01\0' and
            thresholds==unpack_asset(member(src.external(206,25,1),2)), 'Changed weapon training table')
    training = [struct.unpack_from('<11H',thresholds,8+22*i) for i in range(4)]
    require(all(sorted(row)==list(row) for row in training),'Unordered weapon skills')
    # Task 10 only permits rear contact for groups with the 0x89
    # direction predicate. Other placements go straight to options=0.
    from iso_road_encounters import commands, spawns
    cones = {}
    checked = set()
    for _,actor,_,slot,_,params,_,_ in spawns(src.disc):
        who = actor&65535
        if not params.get(1001) or (who,slot) in checked:
            continue
        checked.add((who,slot))
        task = list(commands(member(member(src.component(who,7,slot),2),10)))
        choices = [w[1] for _,op,_,_,w in task if op==0x16]
        angle = 0
        if choices==[1,0]:
            idx, = (i for i,(_,op,f,_,w) in enumerate(task) if op==2 and w[:2]==[0x8900000b,9900])
            selector = task[idx][-1][2]>>16
            require(selector&31==16 and selector>>12==1 and task[idx+1][1]==0x16,'Unknown ambush direction')
            angle = ((selector>>5)&127)*2
        else:
            require(choices==[0],'Changed encounter options')
        require(cones.setdefault(who,angle)==angle,'Conflicting road ambush options')
    return ('\n'.join([f'RADIATA_FIELD_EQUIPMENT_V4 {len(rows)} {len(bindings)} {len(actions)} {len(cones)}',
                       *(' '.join(map(str,row)) for row in rows+bindings),
                       *(f'{actor} {clip} {value}' for (actor,clip),value in sorted(actions.items())),
                       *(f'{a} {angle}' for a,angle in sorted(cones.items())),
                       *(' '.join(map(str,row)) for row in training)])+'\n').encode('ascii')


def pack(src,item,wanted=None):
    gear = dict((r[0],r) for r in records(src))[item]
    require(gear[1] in (1,2) and gear[2], 'Not a player model')
    prefix = f'{PREFIX}{item:04d}/'
    files = {}
    if gear[1]==1:
        prop, = item_visual(unpack_asset(src.read(23)),item)['attachments']
        # Independent of any companion or challenge actor sharing the weapon.
        child = prop['actor'] | (2000<<16)
        cast = [(child,prop['model'])]
        nodes = node_bindings(unpack_asset(member(src.component(1,0,3),1)),'Actor/1:0/Model/3')
        mount = nodes[prop['mount']]
        # Category 4 is a separate, inactive mount table used instead of
        # the default sword. The runtime never displays both.
        binding = f'"Actor/1:0" 4 "{scene.actor_name(child)}" {prop["model"]} "{mount}"'
        files[prefix+'equipment.txt'] = scene.catalog('RADIATA_EQUIPMENT_V1',[binding])
    else:
        cast = [(1|(2001<<16),gear[3])]
    data = dict(format='radiata-native-scene-v1',ticks_per_second=60,nodes=[],meshes=[],tracks=[],emitters=[])
    models,*_ = scene.append_cast(data,src.disc,src.index,src.tmp/'equipment.fps','RoadBattle',cast,{k for k,_ in cast})
    files[prefix+'models.txt'] = scene.catalog('RADIATA_ACTOR_MODELS_V1',models)
    for mesh in data['meshes']:
        mesh['material']['depth_write'] = mesh['material']['blend']=='opaque'
    files[prefix+'rig.rscene'] = scene.compile_scene(data)
    tokens = {g['texture'] for m in data['meshes'] for g in (m,*m.get('submeshes',[])) if g['texture']}
    tokens.update(e['texture'] for e in data['emitters'] if e['texture'])
    entries = []
    for token in sorted(tokens):
        (_, (who,variant), index),offset,palette = selector(token)
        path = f'{prefix}materials/{who:04d}-{offset:08x}-{palette}.png'
        entries.append(f'{token} "{path}" authored128')
        if path in files or wanted is not None and path not in wanted:
            continue
        block = unpack_asset(member(src.component(who,0,variant),index))
        size, = struct.unpack_from('<I',block,offset+4)
        files[path] = _png(texture(block[offset:offset+size+16],palette))
    files[prefix+'textures.txt'] = scene.catalog('RADIATA_TEXTURES_V2',entries)
    return files


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    src = Battle(iso,scratch)
    scratch.mkdir(parents=True,exist_ok=True)
    require(all(k==TARGET or recipe(k) for k in wanted),'Invalid equipment path')
    pending = set(wanted)
    def emit(name,data):
        if name in pending:
            path = output / name
            path.parent.mkdir(parents=True,exist_ok=True)
            with path.open('xb') as f:
                f.write(data)
            pending.remove(name)
    if TARGET in pending:
        emit(TARGET,table(src))
    for item in sorted({int(p.split('/')[2]) for p in pending}):
        for name,data in pack(src,item,wanted).items():
            emit(name,data)
    require(not pending,'Missing equipment output')
