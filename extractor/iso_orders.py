"""US battle commands (AP-T0), original PAF list and ally Volty event handoff."""
import json
import struct

from iso_battle import Battle
from iso_road_fighters import _panel, _slide
from iso_recruits import fighters
from iso_recruit_flights import _duration
from native_combat_motion_events import motion_combat_commands
from native_combat_techniques import techniques
from native_dialogue_assets import alphabet, decode
from native_story_assets import literal_actor_position
from native_scene_assets import require
from story_event_reader import inventory
from radiata_archive import member, unpack_asset


ORDERS = 'Config/battle-orders.txt'
PANEL = 'Config/battle-orders-panel.txt'
BLASTS = 'Config/ally-volty.txt'
LINKS = 'Config/battle-links.txt'


def recipes():
    return {ORDERS, PANEL, BLASTS, LINKS}


def _text(src, index):
    messages = unpack_asset(member(src.external(206,25,2),index))
    return [row['tokens'][0].get('text','') for row in decode(messages,alphabet(src.read(26)))['messages']]


def _quote(text):
    return json.dumps(text.replace('\n',' '),ensure_ascii=False)


def links(src):
    from iso_battle_speech import Overlay
    o = Overlay(src)
    labels = _text(src,6)
    require(len(labels)==10 and len(set(labels))==10, 'Unexpected Link list')
    # Each constructor dispatches to its own controller. Retain all calls to
    # the member modifier routine, including zero arguments and dormant IDs.
    modifiers = {1:(0x3c4c58,0x3c4c6c),4:(0x3c33ec,0x3c3400,0x3c3414),
                 8:(0x3c216c,),10:(0x3c1898,)}
    calls = [pc for pc in range(0x3c1000,0x3c5000,4) if o.get(pc,'I')[0]==0x0c0f1404]
    require(calls==sorted(pc for group in modifiers.values() for pc in group),'Unknown Link modifier')
    costs = [o.imm(0x3953f0),o.imm(0x395138),o.number(0x3c5b28),o.number(0x3c5b08),
             o.number(0x3c34b4),o.imm(0x3c5b64)]
    rows = [f'RADIATA_BATTLE_LINKS_V1 {len(labels)}',' '.join(f'{v:g}' for v in costs),_quote(_text(src,5)[13])]
    for n,label in enumerate(labels,1):
        params = []
        for pc in modifiers.get(n,()):
            key,_,value=o.get(pc-4,'III')
            require(key>>16==0x2406 and (value>>16==0x2407 or value==0x382d),'Unrecognized Link parameter')
            params.extend((key&65535,0 if value==0x382d else value&65535))
        rows.append(' '.join(map(str,[n,_quote(label),len(params)//2,*params])))
    return rows


def orders(src):
    apt = unpack_asset(member(src.external(206,25,2),1))
    labels, helptext = _text(src,2), _text(src,7)
    prompts = _text(src,5)
    count, = struct.unpack_from('<H',apt,8)
    require(apt[:4]==b'0TPA' and count==30 and len(labels)==len(helptext)==count+1, 'Unexpected command table')
    personal = unpack_asset(src.read(18))
    goblins = [i for i in range(305) if personal[572*i+0x55] in (12,13)]
    lines = [f'RADIATA_BATTLE_ORDERS_V1 {count}', ' '.join(map(_quote,[*prompts[:3],prompts[12]])),
             ' '.join(map(str,[len(goblins),*goblins]))]
    at=12
    for n in range(1,count+1):
        key,params = struct.unpack_from('<HB',apt,at)
        require(n==key and params<=3,'Unexpected order parameter list')
        visual,variant = struct.unpack_from('<HH',apt,at+8)
        cost,scope,target,duration = struct.unpack_from('<BBBxH',apt,at+16)
        lines.append(' '.join(map(str,[key,cost,scope,target,duration,visual,variant,params,
                                      _quote(labels[key]),_quote(helptext[key])])))
        at+=24
        for p in range(params):
            require(apt[at]==p,'Unordered command params')
            # Retain all contact properties, including dormant branches.
            lines.append(' '.join(map(str,struct.unpack_from('<15I',apt,at))))
            at+=60
    require(at==len(apt),'Trailing AP-T0 data')
    return lines


def panel(src):
    bank=src.external(203,10,4)
    enter,leave=(_slide(bank,k,23) for k in (52,54))
    require(len(enter)==len(leave) and sum(enter)==-sum(leave),'Changed command slide')
    lines=['RADIATA_ORDER_PANEL_V1',' '.join(map(str,(50,len(enter),*enter,*leave))),'23']
    for i,row in enumerate(_panel(bank,50,23)):
        image,plane,clut,blend=row['selector']
        require(image==24 and not blend and row.get('pivot',(0,0))==(0,0) and
                abs(row.get('turn',0)-(3.14159265 if i==22 else 0))<1e-5,'Changed command list slot')
        tex={(44,1):'paper',(44,33):'fills',(44,65):'meters',(255,1):'-'}[plane,clut]
        x,y=row['xy']
        data=(x+320,y+240,*row['wh'],*row['scale'],*row['uv'],*row['left'],*row['right'])
        lines.append(f'50 {i} {tex} '+' '.join(f'{v:.8g}' for v in data))
    return lines


def _curves(event):
    curves={}
    for r in event:
        if r['opcode']!=0x56:
            continue
        kind=r['flags']>>4
        require(kind in (0,1,4,5) and (r['flags']&15) in (0,2) and kind not in curves,
                'Unknown Volty camera owner')
        words=r['operands']
        raw=struct.pack(f'<{len(words)}I',*words)
        pts=[]
        for *point,time in struct.iter_unpack('<hhhH' if kind<2 else '<fHH',raw):
            if kind>=2:
                require(point.pop()==0,'Unknown scalar key')
            require((not pts and time==0) or (pts and time>pts[-1][0]),'Unordered camera path')
            pts.append((time,*point))
        curves[kind]=[r['flags']&15,len(pts),*(x for p in pts for x in p)]
    require({0,1,4}<=curves.keys(),'Missing Volty camera')
    return [curves.get(kind,[0,0]) for kind in (0,1,4,5)]


def blasts(src):
    table=unpack_asset(src.read(183))
    rows=[]
    for a,m,s in fighters(src):
        if a==1:
            continue
        pages=techniques(unpack_asset(member(table,a)))['sections']
        page,=(p for p in pages if all(x in (0,y) for x,y in zip(p['selectors'],(0,m if m&1 else m-1,0))))
        for action in page['actions']:
            if action['action']!=12:
                continue
            file=unpack_asset(member(src.component(a,7,20),2))
            ev=inventory(unpack_asset(member(file,15)))['instructions']
            index,=(i for i,r in enumerate(ev) if r['opcode']==0x23 and r['operands']==[9953,0xe0007,0x4000001])
            target,=(literal_actor_position(r)['position'] for r in ev[index:]
                     if r['opcode']==0x30 and r['operands'][0]==9954)
            require(target[:2]==[0,0] and literal_actor_position(ev[index-1])['position']==[0,0,0],
                    'Unknown Volty placement')
            bank=src.component(a,4,s)
            stream=motion_combat_commands(unpack_asset(member(bank,3)))['commands']
            hits=[]
            sounds=[]
            for r in stream:
                at=r['frame_marker']
                w=r['operands']
                if r.get('combat',{}).get('kind')=='volty_damage':
                    require(w[1:]==[9955,9956] and w[0]>>24==7,'Unexpected damage target')
                    param=action['parameters'][w[0]&255]
                    # Reaction policy belongs to this APC parameter, not
                    # to the cutaway or its final camera frame.
                    hits.append([at,w[0]&255,param['parameter_u8_0f'],param['parameter_float_14'],
                                 param['parameter_u16_18'],param['flags_02']])
                if r['opcode']==0x75 and at is not None and at>=0:
                    # Attached and unpositioned one-shots share the same
                    # low-word gain. Preserve the source selector; 0x0f and
                    # 0x6f are resident voice, not common effects. Tagged
                    # looping tracks must not be started as one-shots.
                    selector=w[0]>>16
                    if selector in (0,0x60,0x0f,0x6f):
                        require(len(w)>=3 and (w[2]&65535)<=127,'Invalid Volty cue')
                        sounds.append([at,selector,w[1],w[2]&65535])
            path=f'Combat/Motions/actor-{a:04d}/model-{m:02d}/group-04-slot-{s:04d}/clip-001.rmotion'
            duration=_duration(bank,1)
            require(hits and all(0<=h[0]<duration for h in hits),'Missing Volty hits')
            rows.append(([a,m,s,duration,target[2],_quote(path),len(hits),len(sounds)],*hits,*sounds,*_curves(ev[index:])))
    return [f'RADIATA_ALLY_VOLTY_V3 {len(rows)}',*(' '.join(map(str,r)) for event in rows for r in event)]


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    require(wanted<=recipes(),'Unknown command recipe')
    src=Battle(iso,scratch)
    for name in sorted(wanted):
        result={ORDERS:orders,PANEL:panel,BLASTS:blasts,LINKS:links}[name](src)
        path=output/name
        path.parent.mkdir(parents=True,exist_ok=True)
        with path.open('xb') as f:
            f.write(('\n'.join(result)+'\n').encode('utf-8'))
