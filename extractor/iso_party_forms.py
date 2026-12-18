"""Compile the US party form switch and the alternate model's own resources."""
from dataclasses import dataclass
import json
import re
import struct
import unicodedata

from iso_battle import Battle
from iso_battle_speech import actor_lines, alphabet, labels, rules
import iso_field_geometry as geo
import iso_party_visual as visual
import iso_recruits as recruits
from iso_mission_visual import _victory_pose
from iso_road_fighters import _target
from iso_scenes import catalog
from iso_textures import texture, _png
from native_actor_assets import character_descriptor
from native_combat_motion_selection import tagged_motion_slot
from native_scene_assets import require
from radiata_archive import member, unpack_asset

INDEX = 'Config/party-forms.txt'
PORTRAITS = 'Config/party-form-portraits.txt'
SPEECH = 'Config/party-form-speech.txt'
PREFIX = 'Combat/Forms/'


@dataclass(frozen=True)
class Form:
    actor: int
    flag: int
    dawn: int
    dusk: int
    weapon: int
    weapon_class: int
    day_model: int
    day_armor: int
    day_name: str
    day_slot: int
    model: int
    armor: int
    name: str
    slot: int

    @property
    def portrait(self):
        return self.actor+1000*(self.model-1)

    @property
    def image(self):
        return f'Textures/UI/Menu/Portraits/{self.portrait:04d}.png'

    @property
    def prefix(self):
        return f'{PREFIX}{self.actor:04d}/{self.model:02d}/'


def forms(src):
    # The staff only identifies the passive; the actual switch (002e5734)
    # checks membership, a story inhibit flag and the active clock modulo day.
    overlay = unpack_asset(src.read(2))
    base, = struct.unpack_from('<I',overlay,8)
    def imm(pc):
        return struct.unpack_from('<H',overlay,pc-base)[0]
    def pair(hi,lo):
        return imm(hi)<<16 | imm(lo)
    def name(hi,lo):
        pos = pair(hi,lo)-base
        text = overlay[pos:pos+24].split(b'\x00',1)[0].decode('cp932')
        return unicodedata.normalize('NFKC',text)
    require(base==0x1a2380 and imm(0x2e58c0)==imm(0x2e5734),'Unexpected form owner')
    actor,flag = imm(0x2e5734),imm(0x2e5758)
    period = pair(0x2e57e4,0x2e57ec)
    dawn,dusk = pair(0x2e57f0,0x2e57f4),pair(0x2e582c,0x2e5830)
    require(period==24*216000 and 0<dawn<dusk<period and
            dawn%216000==dusk%216000==0,'Unexpected form clock')
    day_model,day_armor = imm(0x2e5924),imm(0x2e5928)
    model,armor = imm(0x2e593c),imm(0x2e5940)
    require((day_model,model)==(imm(0x2e585c),imm(0x2e5854)),'Unexpected form test')
    items = unpack_asset(src.read(23))
    weapon,base_armor,_ = recruits.equipment(src,actor)
    require(base_armor==day_armor and struct.unpack_from('<H',items,28*weapon+6)[0]==0x2082,
            'Unexpected transformation equipment')
    weapon_class = struct.unpack_from('<H',items,28*weapon+24)[0]>>7 & 15
    family,local = character_descriptor(actor)
    descriptor = member(unpack_asset(member(src.index,family)),local*10+4)
    def slot(model):
        return tagged_motion_slot(descriptor,model=model,weapon_class=weapon_class)
    return (Form(actor,flag,dawn//216000,dusk//216000,weapon,weapon_class,
                 day_model,day_armor,name(0x2e5920,0x2e5930),slot(day_model),
                 model,armor,name(0x2e5938,0x2e5944),slot(model)),)


def recipe(path):
    if path in (INDEX,PORTRAITS,SPEECH):
        return True
    if path == 'Textures/UI/Menu/Portraits/2045.png':
        return True
    match = re.fullmatch(PREFIX+r'([0-9]{4})/[0-9]{2}/(.+)',path)
    return bool(match and visual.recipe(visual.PREFIX+match[1]+'/'+match[2]))


def _line(evd,event,model):
    # Actor 7/20 issues one RMF page followed by a two-way voice branch.
    # A0=40:0000 == day model takes the first call; 02 skips the other.
    table,end = labels(evd)
    pos = table[event]
    stop = min([p for p in table.values() if p>pos]+[end])
    w = struct.unpack_from('<20I',evd,pos)
    require(stop-pos==80 and w[:2]==(0x800000f0+event*256,0x80020189) and
            w[3:6]==(0x80000302,0x87000006,0x400000) and w[11:13]==(0x80000102,4) and
            w[17:]==(0x103,4,0),'Unexpected form voice branch')
    start = 7 if w[6]==model else 13
    op,selector,sound,volume = w[start:start+4]
    require(op==0x80400375 and selector in (0x3e0000,0x2f0000) and
            sound<65536 and volume<=127,'Unexpected form voice command')
    return dict(page=w[2],selector=selector>>16,sound=sound,volume=volume)


def speech(src):
    events,_,_ = rules(src)
    events.extend((204,206,208,219,220,221))
    letters = alphabet(src.read(26))
    lines,clips = [],{}
    for f in forms(src):
        for model in (f.day_model,f.model):
            rows,audio = actor_lines(src,letters,f.actor,events,
                                     resolver=lambda evd,event:_line(evd,event,model))
            lines.extend(f'{model} {row}' for row in rows)
            clips.update(audio)
    return ('\n'.join([f'RADIATA_FORM_SPEECH_V1 {len(lines)}',*lines])+'\n').encode(),clips


def speech_clips(src):
    return speech(src)[1]


def _profile(src,f):
    # Reuse the actor's combat plan only if both banks bind the same
    # selectors, reach windows and collision mask. Contacts still come
    # from each rig's own geometry (different joints and target size).
    catalog_data = unpack_asset(src.read(183))
    def reach(model,slot):
        actions = geo._actions(catalog_data,src,f.actor,model,slot,0,companion=True)
        return actions,geo._rig(src,f.actor,model,slot,f.weapon_class)[3]
    require(reach(f.day_model,f.day_slot)==reach(f.model,f.slot),'Form needs a distinct action plan')
    target = _target(src,f.actor,f.model)
    clip,jumps = _victory_pose(src.component(f.actor,4,f.slot))
    return ' '.join(map(str,(f.actor,f.weapon,f.flag,f.dawn,f.dusk,f.day_model,f.day_armor,
                             f.model,f.armor,f.slot,f.portrait,json.dumps(f.name),*target,
                             clip,len(jumps),*(v for pair in jumps for v in pair))))


def pack(src,wanted=None):
    rows = forms(src)
    files,paths = {},set()
    if wanted is None or SPEECH in wanted:
        files[SPEECH] = speech(src)[0]
    if wanted is None or INDEX in wanted:
        files[INDEX] = catalog('RADIATA_PARTY_FORMS_V1',[_profile(src,f) for f in rows])
    if wanted is None or PORTRAITS in wanted:
        files[PORTRAITS] = catalog('RADIATA_TEXTURES_V2',[
            f'portrait-{f.portrait} "{f.image}" straight' for f in rows])
    for f in rows:
        if wanted is None or f.image in wanted:
            data = unpack_asset(src.read(205))
            count, = struct.unpack_from('<H',data,4)
            keys = struct.unpack_from(f'<{count}I',data,8+4*count)
            image = texture(unpack_asset(member(data,keys.index(f.portrait))),0)
            files[f.image] = _png(image.crop((1,1,63,63)))
        if wanted is None or any(p.startswith(f.prefix) for p in wanted):
            gear = recruits.weapons(src)[f.actor]
            payload,clips = visual.actor_pack(src,f.actor,f.model,f.slot,gear,unpack_asset(src.read(23)),
                                               wanted,prefix=f.prefix)
            files.update(payload)
            paths.update(clips)
    return files,paths


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    require(all(recipe(p) for p in wanted),'Invalid form path')
    files,_ = pack(Battle(iso,scratch),wanted)
    require(set(wanted)<=files.keys(),'Unknown party form')
    for path in wanted:
        target = output/path
        target.parent.mkdir(parents=True,exist_ok=True)
        with target.open('xb') as stream:
            stream.write(files[path])
