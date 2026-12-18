"""Compile companion D2 calls and their transient allied combat rigs.

The earlier effect actor is not the summoned battler. Follow the actual
gated spawn, its entrance script, and that actor's own BCB and attack bank.
"""
import json
import re
import struct

import iso_field_geometry as geo
import iso_party_actions as actions
import iso_party_visual as visual
import iso_recruit_flights as flights
import iso_road_calls as calls
import iso_road_decisions as ai
import iso_road_fighters as fighters
from iso_battle import Battle
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, unpack_asset


INDEX = 'Config/party-summons.txt'
PREFIX = 'Combat/Summons/'
# Runtime source bindings. The D2 instruction, not the caller's name or
# animation duration, determines which creature to bind and when.
CALLERS = ((288, 1, 26),)


def recipe(path):
    return path == INDEX or bool(re.fullmatch(PREFIX+r'[0-9]{4}/(?:fighter\.txt|reach\.txt)',path)) or (
        path.startswith(PREFIX) and visual.recipe(visual.PREFIX+path[len(PREFIX):]))


def _row(*values):
    return ' '.join(map(str,values))


def _text(*rows):
    return ('\n'.join(rows)+'\n').encode('ascii')


def _call(src, actor, slot, clip):
    bank = src.component(actor,3,slot)
    duration = flights._duration(bank,clip)
    desc, frames = calls.attempts(flights._commands(bank,clip),duration)
    helper,cap,taskbank,rig,task = desc
    require(1000<=helper<2000 and 2<cap<=4 and rig==1,'Changed companion summon')
    # 2dc0ac: side one uses the 150..169 marker interval. Disabled map
    # points are rejected after shuffling, not removed from the draw.
    first,past = calls.markers(src)
    idle,fade = calls.entrance(src,helper,taskbank,rig,task)
    return (actor,clip,int(duration),helper,cap,idle,fade,first,past,len(frames),*frames)


def _fighter(src, actor, copies, prefix, wanted):
    model = slot = 1
    identities = [actor|(i<<16) for i in range(1,copies+1)]
    catalog = unpack_asset(src.read(183))
    page, = techniques(unpack_asset(member(catalog,actor)))['sections']
    action, = page['actions']
    require(page['default_actions']==[255]*5 and action['action']==25 and not action['metadata'][2],
            'Unresolved summon attack')
    bank = src.component(actor,3,slot)
    header,param,window = actions._move(src,actor,bank,action,0,0)
    require(header[4:]==(0,0,0,0,0,1,1,0,0) and window[2:]==[0,7] and
            all(r['opcode'] in (0xf0,0x34,0x2f,0xa0,0) for r in flights._commands(bank,action['action'])),
            'Unsupported summon strike or cue')
    profile = ai.Selector(src.component(actor,8,1)).profile()
    monsters = unpack_asset(src.read(19))
    body = fighters._monster(monsters,actor)
    hp, = struct.unpack_from('<i',body,4)
    stats,name = fighters._enemy(monsters,actor,fighters.alphabet(src.read(26)))
    bits, = struct.unpack_from('<I',body,80)
    resistance = [(0,25,50,100)[bits>>(i*2)&3] for i in range(10)]
    target = fighters._target(src,actor,model,bind_joint=False)
    require(target[0]=='""' and target[2:]==[0,0,0],'Unbound summon anchor')
    moves = geo._actions(catalog,src,actor,model,slot,0)
    mask = geo._rig(src,actor,model,slot,0)[3]
    files,paths = visual.actor_pack(src,actor,model,slot,[],b'',wanted,identities=identities,prefix=prefix)
    files[prefix+'fighter.txt'] = _text(
        _row('RADIATA_SUMMON_FIGHTER_V1',actor,model,slot,copies,json.dumps(name)),
        _row(hp,*stats[:5],target[1],body[16]>>1&7,*resistance),
        _row(header[0],header[3],*window[:2],action['metadata'][2],action['metadata'][4],*param),
        _row(actor,*profile))
    lines = [_row('RADIATA_FIELD_REACH_V1',len(identities))]
    for key in identities:
        lines.append(_row(key,model,mask,0,len(moves)))
        lines.extend(_row(*move) for move in moves)
    files[prefix+'reach.txt'] = _text(*lines)
    return files,paths


def pack(src, wanted=None):
    rows = [_call(src,*key) for key in CALLERS]
    files = {INDEX:_text(_row('RADIATA_PARTY_SUMMONS_V1',len(rows)),*(_row(*r) for r in rows))}
    paths = set()
    for _,_,_,actor,cap,*_ in rows:
        prefix = f'{PREFIX}{actor:04d}/'
        if wanted is None or any(p.startswith(prefix) for p in wanted):
            # Both the player and caller must be alive for this action.
            payload,clips = _fighter(src,actor,cap-2,prefix,wanted)
            files.update(payload)
            paths.update(clips)
    return files,paths


def generate(iso, output, scratch, wanted):
    if not wanted:
        return
    require(all(recipe(p) for p in wanted),'Invalid summon path')
    files,_ = pack(Battle(iso,scratch),wanted)
    require(set(wanted)<=files.keys(),'Unknown companion summon')
    for p in wanted:
        target = output/p
        target.parent.mkdir(parents=True,exist_ok=True)
        with target.open('xb') as stream:
            stream.write(files[p])
