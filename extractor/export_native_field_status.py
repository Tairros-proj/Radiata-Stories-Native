"""Extract the field menu's party card, gauges, clock, wallet and status sheet.

The slide anchors, texture regions and target tints are imported from 203:5.
Personal records select the full Friends roster, not the active field party.
No event code or disc files are used by the runtime renderer.
"""
import hashlib
import json
import struct
from functools import lru_cache
from types import SimpleNamespace
from PIL import Image
from export_native_field_notices import WORK, SOURCE, ROOT, INDEX, bank, decode_plane, wallet_plane
from export_native_field_store_ui import elements, motion, strings
from extract_radiata_assets import fis
from extract_radiata_resources import extract
from field_audio_reader import images
from field_event_reader import pages, source
from inventory_reader import roster, items, letters
from story_event_reader import inventory
from iso_recruits import equipment, roster_from_personal
from native_combat_stats import party_max_hp, roster_stats
from native_dialogue_windows import roster_names
from native_scene_assets import require
from radiata_archive import member, unpack_asset
from radiata_paf import frames

BASE=WORK.parent/'native-menu-20261213'
OUT=BASE/'status'
PERSONAL=BASE/'status-source'
MODULE=BASE/'module'
GROUPS=((10,3),(12,6),(502,4),(252,23),(512,34))
ART='Textures/UI/Menu/'


def party_members():
    """Catalog candidates, not active membership. The live save selects the rows."""
    return [actor for actor, _ in roster_from_personal(roster)]


@lru_cache(maxsize=1)
def personal_tables():
    data = (MODULE/'file-0206.bin').read_bytes()
    def entry(table, index):
        return unpack_asset(member(member(data,table,member(INDEX,25)),index))
    owner = SimpleNamespace(bootstrap=inventory(source('e/800/2/0'))['instructions'])
    gear = {actor:equipment(owner,actor) for actor in party_members()}
    return entry(5,1), entry(5,2), dict(pages(entry(4,2))), gear


def check_calls():
    # Confirm layout and animation pairings in the field pause module.
    _,base,data=next(x for x in images() if x[0]=='30')
    for address,layout in ((0x40ded8,252),(0x40df44,254),(0x40df24,256),
                           (0x40278c,512),(0x4027cc,280),(0x40e3d0,502),(0x40e3e0,504),
                           (0x40e5c0,12),(0x40e5d0,14),(0x40e808,10),(0x40e818,508)):
        word,=struct.unpack_from('<I',data,address-base)
        require(word&65535==layout and word>>16 in (0x2405,0x2406),'Changed field status track')


def portrait(actor):
    # 325830 -> 316210, 3168d0: keyed by actor + costume group*1000.
    # The first group is the fallback. Display only its inset 62x62 image.
    data=(PERSONAL/'file-0205.bin').read_bytes()
    n,=struct.unpack_from('<H',data,4)
    keys=struct.unpack_from('<'+str(n)+'I',data,8+4*n)
    require(keys.count(actor)==1,'Unknown portrait record')
    info,pixels=fis(unpack_asset(member(data,keys.index(actor))))
    require((info['width'],info['height'],info['psm'])==(64,64,20),'Changed portrait format')
    image=Image.frombytes('RGBA',(64,64),pixels)
    image.putalpha(image.getchannel('A').point(lambda n:min(255,n*2)))
    return image.crop((1,1,63,63))


def member_seed(actor, names=None):
    row=roster[actor*572:(actor+1)*572]
    record=roster_stats(roster,actor)
    level=record['level']
    skill,rank=row[0x58:0x5a]
    exp, skills, labels, gear = personal_tables()
    # 319340: three 99-level tables, indexed by growth group and current level.
    growth=row[0x11]>>1&3
    total,=struct.unpack_from('<I',row,0x50)
    require(len(exp)==3*99*4 and growth<3 and 1<=level<=99,'Changed XP table')
    left=struct.unpack_from('<I',exp,(99*growth+level)*4)[0]-total if level<99 else 0
    skill_text=labels[skill-1]
    label=''.join(t.get('text','') for t in skill_text)
    if names is None:
        names={str(i):s for i,s in roster_names(roster,letters).items()}
    name=names[str(actor)]
    require(name and label and 0 <= left and 0 < rank <= 5, 'Invalid party status')
    if actor == 1:
        require((level,growth,left,skill,rank)==(1,1,70,4,1), 'Changed opening party')
    hp = party_max_hp(actor,roster,items,skills,gear[actor])
    require(record['current_hp']==record['max_hp_base'], 'Changed recruit HP seed')
    values=(actor,json.dumps(name,ensure_ascii=False),level,hp,hp,
            record['volty'],left,skill,rank,json.dumps(label),*record['base'],total)
    return ' '.join(map(str,values))


def cards(group):
    # 40c0d0: the invisible four row template supplies the parent positions
    # for translated 252 instances. Return the first anchor and relative slide.
    row=list(elements(group,250,8))
    require([s[:2] for s in row[:4]]==[(676,9),(674,125),(676,241),(674,357)],
            'Changed party anchors')
    track=[(0,0)]
    for tick,n,data in frames(member(group,254)):
        while len(track)<tick:track.append(track[-1])
        off=0
        delta=set()
        for expected in range(n):
            slot,mask=struct.unpack_from('<II',data,off)
            require(slot==expected and mask in (0x20,0x21),'Changed party card animation')
            off+=16 if mask==0x21 else 8
            delta.add(struct.unpack_from('<hh',data,off))
            off+=4
        require(n==23 and off==len(data) and len(delta)==1,'Changed card translation')
        dx,dy=delta.pop()
        track.append((track[-1][0]+dx,track[-1][1]+dy))
    require(track[-1]==(-428,0),'Changed card target')
    return (row[0][0]-320+track[-1][0],row[0][1]-240),[(x+428,y) for x,y in track]


def tints(group,panel,n):
    values=[0]*n
    for tick,count,data in frames(member(group,{10:508,12:14,502:504}[panel])):
        require(tick in (1,2,3) and count==n and len(data)==n*12,'Changed fade duration')
        for i,(slot,mask,r,g,b,a) in enumerate(struct.iter_unpack('<II4b',data)):
            require(slot==i and mask==0x8000 and (r,g,b)==(0,0,0),'Changed fade-channel masks')
            values[i]+=a
    require(all(0<a<=128 for a in values),'Invalid final opacity')
    return values


def export(*, names=None, render_portraits=True):
    if not PERSONAL.exists():extract(ROOT/'work/disc-image/radiata-stories.iso',PERSONAL,[18,205])
    if not MODULE.exists():extract(ROOT/'work/disc-image/radiata-stories.iso',MODULE,[206])
    check_calls()
    group=bank(5)
    base=(SOURCE/'file-0189.bin').read_bytes()
    resource=lambda slot:unpack_asset(member(base,slot,member(INDEX,11)))
    raw={1:unpack_asset((SOURCE/'file-0190.bin').read_bytes()),10:resource(31),11:resource(35)}
    sheets={}
    def sheet(slot,plane,clut):
        key=slot,plane,clut
        if key not in sheets:
            decode=wallet_plane if slot==10 else decode_plane
            sheets[key]=decode(raw[slot],plane,clut)
        return sheets[key]
    files=[]
    catalog=[]
    def path(logical):
        p=OUT/logical
        require(not p.exists() or p.stat().st_nlink==1,'Shared deployed file')
        p.parent.mkdir(exist_ok=True,parents=True)
        files.append(logical)
        return p
    def write(logical,rows):
        path(f'Config/field-status{logical}.txt').write_text('\n'.join(rows)+'\n',encoding='utf8')
    def save(key,file,image):
        image.save(path(ART+file+'.png'))
        catalog.append(f'status/{key} "{ART}{file}.png" straight')
        return 'status/'+key
    labels=strings(5)
    require([labels[i] for i in [0,1,2,3,4,33]]==
            ['STR','DEF','EVA','LCK','HP','Equipped Skill'],'Changed status labels')
    candidates=party_members()
    write('-roster',[f'RADIATA_FIELD_ROSTER_V2 {len(candidates)}',
                     *(member_seed(actor,names) for actor in candidates)])
    for actor in candidates:
        if render_portraits:
            save(f'portrait-{actor}',f'Portraits/{actor:04d}',portrait(actor))
        else:
            # Installed pixels are provided by the separate texture recipe.
            catalog.append(f'status/portrait-{actor} "{ART}Portraits/{actor:04d}.png" straight')
    symbols=sheet(11,0,1)
    save('digits','Numbers',symbols.crop((0,128,200,160)))
    save('slash','Slash',symbols.crop((200,128,220,160)))
    gauge=save('gauge','Gauge',symbols.crop((0,0,139,20)))
    for clut,label in ((0,'wallet-paper'),(2,'wallet-shadow')):
        catalog.append(f'status/panel-{clut} "Textures/UI/Inventory/{label}.png" straight')
    save('panel-4','Panel-4',sheet(10,4,4))
    cache={(10,4,n,0,0,256,256):f'status/panel-{n}' for n in (0,2,4)}
    result=[f'RADIATA_FIELD_MENU_HUD_V1 {len(GROUPS)}']
    for panel,count in GROUPS:
        if panel==252:(x0,y0),track=cards(group)
        elif panel==512:
            track=motion(group,278,count)
            x0,y0=0,-track[0][1]
        else:x0,y0,track=0,0,[(0,0)]
        alpha=tints(group,panel,count) if panel in (10,12,502) else None
        result.append(f'{panel} {count} {len(track)}')
        result.extend(f'{x} {y}' for x,y in track)
        for i,(x,y,w,h,sx,sy,rgba,u,v,image,plane,clut,turn) in enumerate(elements(group,panel,count)):
            require(plane in (36,44) and turn==0,'Unexpected status binding')
            if alpha:rgba=(*rgba[:3],alpha[i])
            x+=x0
            y+=y0
            shift=(plane-36)//2
            key=image,shift,clut,u,v,w,h
            if panel==252 and i==3:
                art='status/portrait-1'
            elif panel==12 and i==3:
                # 40e430 angles are quantized by the hour. Use all twelve
                # positions around the authored pivot; no handwritten hands.
                require((x,y,w,h,u,v)==(44,29,11,24,320,64),'Changed clock pivot')
                needle=sheet(image,shift,clut).crop((u,v,u+w,v+h))
                pad=Image.new('RGBA',(48,48))
                pad.paste(needle,(19,5))
                for hour in range(12):
                    save('hand-'+str(hour),f'Clock/Hand-{hour:02d}',
                         pad.rotate(-30*hour,resample=Image.Resampling.BICUBIC))
                art='status/hand-0'
                x,y,w,h=25,24,48,48
            elif (u,v)==(0,128) or (panel==252 and i in (5,6,21)) or (panel==512 and i==3):
                art='-'
            elif key[:5]==(11,0,1,0,0) and h<=20:
                art=gauge
            else:
                if key not in cache:
                    src=sheet(image,shift,clut)
                    require(u+w<=src.width and v+h<=src.height,'Unexpected status crop')
                    cache[key]=save(f'panel-{panel}-{i}',f'Panel-{panel}-{i}',src.crop((u,v,u+w,v+h)))
                art=cache[key]
            result.append(art+' '+' '.join(f'{v:.7g}' for v in (x,y,w,h,sx,sy,*rgba)))
    write('',result)
    write('-textures',['RADIATA_TEXTURES_V2',str(len(catalog)),*catalog])
    manifest=OUT/'manifest.json'
    require(not manifest.exists() or manifest.stat().st_nlink==1,'Shared manifest')
    manifest.write_text(json.dumps(dict(files=files,paf_sha256=hashlib.sha256(group).hexdigest()),indent=2)+'\n')
    print(len(files),'files;',len(catalog),'texture bindings')
