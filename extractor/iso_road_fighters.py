"""Compile the current escort party and enemy slots into a native contact table.

Equipment is read from the same bootstrap and costume changes as the field.
Repeated combat instances share one resolved set of attack markers and stats.
"""
import json
import math
from pathlib import Path
import struct

from iso_battle import Battle
import iso_recruits
from iso_mission_visual import road_fighters
from iso_mission_script import mission_commands
from iso_training_visual import _hp, _window
from iso_scenes import ROAD_ROSTER
from training_reader import target
from native_combat_motion_events import motion_combat_commands
from native_combat_stats import party_attributes, party_max_hp, roster_stats
from native_dialogue_assets import alphabet, decode
from native_dialogue_windows import roster_names
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset
from radiata_paf import apply_frame, frames


FIGHTERS = "Config/roadbattle-fighters.txt"
STRIKES = "Config/roadbattle-strikes.txt"
HUD = "Config/roadbattle-hud.txt"
RESULTS = "Config/roadbattle-results.txt"
TEXTURES = "Config/roadbattle-textures.txt"
ITEMS = "Config/roadbattle-items.txt"


def recipes():
    return (FIGHTERS, STRIKES, HUD, TEXTURES, RESULTS, ITEMS)


def _textures(src):
    # The same portrait, icon and font resources as the party and item menus.
    paths = {
        "newgame/font": "UI/Fonts/menu",
        "paper": "Combat/HUD/Paper",
        "leader": "Combat/HUD/Leader",
        "level-up": "Combat/HUD/LevelUp",
        "meters": "Combat/HUD/Meters",
        "fills": "Combat/HUD/Fills",
        "ailments": "Combat/HUD/Ailments",
        "numbers": "UI/Menu/Numbers",
        **{f"portrait-{a}": f"UI/Menu/Portraits/{a:04d}" for a, _ in iso_recruits.roster(src)},
        **{f"items-{i}": f"UI/Inventory/items-{i}" for i in range(5)}
    }
    rows = [f'{key} "Textures/{value}.png" straight' for key, value in paths.items()]
    return ("\n".join(["RADIATA_TEXTURES_V2", str(len(rows)), *rows])+"\n").encode()


def _slide(bank, track, count):
    """The two scroll handles on the loot panel move with the visible group."""
    deltas = []
    for tick, n, data in frames(member(bank, track)):
        moves = list(struct.iter_unpack("<IIhh", data))
        require(tick == len(deltas) and len(moves) == n == count and
                all(m == (i, 32, moves[0][2], 0) for i, m in enumerate(moves)),
                "Changed results slide")
        deltas.append(moves[0][2])
    return deltas


def _panel(bank, panel, count):
    """Resolve authored entrance deltas before binding the dynamic fields."""
    (tick, n, payload), = frames(member(bank, panel))
    require(not tick and n == count, "Invalid result panel")
    rows = [{} for _ in range(n)]
    apply_frame(payload, n, rows, None, menu=True)
    if panel != 112:
        offset = sum(_slide(bank, panel+2, 31 if panel == 106 else count))
        for row in rows:
            x, y = row["xy"]
            row["xy"] = x+offset, y
    return rows


def _labels(src, letters, keys):
    text = decode(unpack_asset(member(src.external(206, 25, 2), 5)), letters)["messages"]
    labels = []
    for key in keys:
        first, end = text[key]["tokens"]
        require(first["op"] == "text" and end["op"] == "end", "Changed battle result label")
        labels.append(json.dumps(first["text"]))
    return " ".join(labels)


def _battle_items(src):
    """Quick menu (battle overlay), separate from field inventory and result loot."""
    from iso_battle_speech import Overlay
    ov = Overlay(src)
    # 3eaf20 scans the actor's inventory in 4-byte stacks. Read the category
    # and action mask owner, not a whitelist of today's healing items.
    require(ov.get(0x3eb030, 'I') == (0x24030007,) and
            ov.get(0x3eb044, 'I') == (0x90c40014,) and
            ov.get(0x3eb058, '4I') == (0x90c30015, 0x31f7c, 0x31fbe, 0x30630002),
            'Changed quick item predicate')
    flags = 1 << (ov.imm(0x3eb058)-20)*8
    flags *= ov.imm(0x3eb064) << 1
    setup = [ov.imm(p) for p in (0x3eb710,0x3eb714,0x3eb724,0x3eb728,0x3eb744,0x3eb754,
                                  0x3eccbc,0x3ecccc,0x3eb500,0x3ecc60)]
    require(setup == [8,42,44,46,36,38,62,64,3,4], 'Changed item list or target handler')
    visible, rest, _, _, listing, _, target, _, prompt, who = setup
    bank = src.external(203,10,4)
    out = ['RADIATA_BATTLE_ITEMS_V1 %d %d %d' % (ov.imm(0x3eb030),flags,visible),
           _labels(src, alphabet(src.read(26)), [prompt, who, 12])]
    for panel, count in ((listing,32), (target,13)):
        enter, leave = (_slide(bank,panel+k,count) for k in (2,4))
        require(len(leave)==len(enter) and sum(enter)==-sum(leave), 'Unbalanced quick panel')
        out.append(' '.join(map(str,(panel,len(enter),*enter,*leave))))
        rows = _panel(bank,panel,count)
        if panel==listing:
            # 3eb4c0 binds eight names and stack counters. The ninth pair is
            # the scroll buffer, not another row or an extra inventory slot.
            (tick,n,data), = frames(member(bank,rest))
            settled=[{} for _ in range(n)]
            apply_frame(data,n,settled,None,menu=True)
            require(tick==0 and len(rows)==len(settled) and
                    all(a['xy']==b['xy'] for a,b in zip(rows,settled)) and
                    rows[visible+1]['left'][3]==rows[visible+19]['left'][3]==0,
                    'Unexpected quick list scroll buffer')
        out.append(str(len(rows)))
        for i,row in enumerate(rows):
            image,plane,clut,blend=row['selector']
            expected_turn = panel==listing and i==31
            require(image==24 and not blend and row.get('pivot',(0,0))==(0,0) and
                    abs(row.get('turn',0)-(3.14159265 if expected_turn else 0))<1e-5,
                    'Unexpected quick menu pivot/turn')
            tex = {(44,1):'paper',(44,33):'fills',(44,65):'meters',(255,1):'-'}[plane,clut]
            x,y = row['xy']
            data = (x+320,y+240,*row['wh'],*row['scale'],*row['uv'],*row['left'],*row['right'])
            out.append(f'{panel} {i} {tex} ' + ' '.join(f'{value:.8g}' for value in data))
    return ('\n'.join(out)+'\n').encode()


def _results(src):
    """Compile the retail EXP ticker's party snapshots, slides and sparkle clip."""
    # 501/1 resets the player first and then explicitly designates a second
    # combat leader. Ordinary party join notices don't set this bit (3fa830).
    evd = member(unpack_asset(member(src.external(186, 0, 501), 1)), 0)
    roster = [a for a, _ in iso_recruits.roster(src)]
    leaders = [r["operands"][0] for r in mission_commands(evd, 1, 501)
               if (r["opcode"], r["flags"]) == (0x18, 3)]
    require(len(leaders) == 2 and leaders[0] == roster[0] and leaders[-1] in roster,
            "Changed battle leader assignment")
    out = [f"RADIATA_ROAD_RESULTS_V1 {leaders[-1]} {len(roster)}",
           _labels(src, alphabet(src.read(26)), range(14, 19))]
    personal, items = (unpack_asset(src.read(i)) for i in (18, 23))
    skills = unpack_asset(member(src.external(206, 25, 5), 2))
    for actor in roster:
        # The result card excludes weapon/armour attack and defence bonuses.
        accessories = [item for item in iso_recruits.equipment(src,actor)
                       if items[item*28+20] >> 4 == 3]
        attrs = party_attributes(actor, personal, items, skills, accessories)
        hp = roster_stats(personal, actor)["max_hp_base"]
        out.append(" ".join(map(str, (actor, hp, *attrs))))
    bank = src.external(203, 10, 4)
    for panel, count in ((100, 7), (106, 31), (114, 14), (120, 19)):
        enter, leave = (_slide(bank, panel+k, count) for k in (2, 4))
        require(len(enter) == len(leave) and sum(enter) == -sum(leave) != 0,
                "Inconsistent result panel animation")
        out.append(" ".join(map(str, (panel, len(enter), *enter, *leave))))
    # 3fb0c8 attaches PAF 210 at each increased value's anchor. The final
    # hidden frame terminates the animation instead of wrapping to frame 0.
    start, *changes, stop = frames(member(bank, 210))
    tick, count, data = start
    require((tick, count) == (0, 1) and struct.unpack_from("<II", data) == (0, 0x455555)
            and data[-4:] == struct.pack("<I", 0x8048) and stop[1] == 1 and
            struct.unpack("<4I", stop[2]) == (0, 1, 0x80000000, 0x80000000),
            "Changed level effect flags")
    row = {}
    apply_frame(struct.pack("<II", 0, 0x55555)+data[8:-4], 1, [row], (24, 44, 161, 0))
    require(row["xy"] == (0, 0), "Changed level effect origin")
    shape = (*row["pivot"], *row["wh"], *row["scale"], *row["left"], stop[0], len(changes)+1)
    out.append(" ".join(f"{v:.8g}" for v in shape))
    out.append("0 %d %d" % row["uv"])
    for t, n, data in changes:
        require(n == 1 and data[:-4] in (struct.pack("<2I", 0, 64), struct.pack("<3I", 0, 80, 0)),
                "Unexpected level effect change")
        out.append("%d %d %d" % (t, *struct.unpack("<2H", data[-4:])))
    return ("\n".join(out)+"\n").encode()


def _ailment_slots(src, bank):
    """Read the common PAF window, its relative motions and the US icon table."""
    from iso_battle_speech import Overlay
    overlay = Overlay(src)
    table = (overlay.imm(0x3f0804)<<16) + overlay.imm(0x3f080c)
    panel, track = overlay.imm(0x3f09fc), overlay.imm(0x3f0aa0)
    require((table, panel, track) == (0x3f3140, 250, 252), "Changed ailment controller")
    (tick, n, payload), = frames(member(bank, panel))
    require(not tick and n == 2, "Changed ailment window")
    rows = [{}, {}]
    apply_frame(payload, n, rows, None, menu=True)
    require(all(row['selector'] == (24,36,49,0) and row['pivot'] == (0,0)
                and not row['turn'] and row['left'] == row['right'] for row in rows),
            "Unknown ailment material")
    plate, icon = rows
    def sprite(key, index, row, xy, uv, tint):
        values = (*xy, *row['wh'], *row['scale'], *uv, *tint, *tint)
        return f'{key} {index} ailments ' + " ".join(f"{v:.8g}" for v in values)
    # Rows are not in ID order. The foreground inherits alpha from the
    # authored icon, not the padding byte next to the three colour channels.
    ids = set()
    for i in range(10):
        effect, u, v, r, g, b = overlay.get(table + 12*i, 'IHH3B')
        if effect == 0xffffffff:
            break
        require(1 <= effect <= 9 and effect not in ids, "Invalid ailment lookup")
        ids.add(effect)
        yield sprite(panel, effect, icon, icon['xy'], (u,v), (r,g,b,icon['left'][3]))
    require(len(ids) == 9 and effect == 0xffffffff, "Incomplete ailment lookup")
    # The two layers move as a unit. Preserve sparse ticks: 10..55 is a
    # long rest, not a single frame in a rapidly repeating tremor.
    x, y = plate['xy']
    for tick, count, data in frames(member(bank, track)):
        moves = list(struct.iter_unpack('<IIhh', data))
        require(count == len(moves) == 2 and moves[0][:2] == (0,32)
                and moves[1] == (1,*moves[0][1:]), "Unknown ailment motion")
        x += moves[0][2]
        y += moves[0][3]
        yield sprite(track, tick, plate, (x,y), plate['uv'], plate['left'])
    require((x,y) == plate['xy'] and tick == 55, "Incomplete ailment motion")


def _hud(src):
    # Retail result messages and three personal growth curves. Initial total
    # experience is distinct from the EXP earned since joining the party.
    letters = alphabet(src.read(26))
    personal = unpack_asset(src.read(18))
    names = roster_names(src.read(18), letters)
    growth = unpack_asset(member(src.external(206, 25, 5), 1))
    require(len(growth) == 3*99*4, "Changed experience curves")
    roster = iso_recruits.roster(src)
    out = [f"RADIATA_ROAD_HUD_V2 {len(roster)}", _labels(src, letters, (19, 20, 6))]
    for i in range(3):
        values = struct.unpack_from("<99I", growth, 396*i)
        require(values[0] == 0 and all(a < b for a,b in zip(values,values[1:])), "Invalid growth curve")
        out.append(" ".join(map(str, values)))
    for actor, _ in roster:
        row = personal[572*actor:572*(actor+1)]
        group = row[17] >> 1 & 3
        total, = struct.unpack_from("<I", row, 80)
        require(group < 3 and names[actor], "Missing party growth group")
        out.append(f"{actor} {group} {total} " + json.dumps(names[actor]))
    # 2add90 indexes five one-byte gains per actor and destination level.
    # Emit cumulative gains so a save can jump directly to its current level.
    gains = src.external(206, 25, 6)
    require(350*495 <= len(gains) < 350*495+2048, "Changed personal growth table")
    for actor, _ in roster:
        start = personal[572*actor+0x25]
        raw = gains[495*actor:495*(actor+1)]
        require(1 <= start < 99 and not any(raw[:5*start]), "Changed starting growth")
        totals = [0]*5
        for step in struct.iter_unpack("<5B", raw):
            totals = [v+delta for v,delta in zip(totals,step)]
            out.append(" ".join(map(str,totals)))
    bank = src.external(203, 10, 4)
    # 112 is the parent of the four independent character result cards.
    # Include the status anchors, not the unused order icons or scroll arrows.
    records = []
    for panel, count, slots in (
            (68, 27, [*range(9), *range(18,27)]), (100, 7, range(7)),
            (106, 29, range(27)), (112, 12, range(4,8)), (114, 14, range(14)),
            (120, 19, range(19))):
        rows = _panel(bank, panel, count)
        for slot in slots:
            r = rows[slot]
            require(r.get("pivot",(0,0)) == (0,0) and not r.get("turn"), "Unexpected result pivot")
            x, y = r["xy"]
            if panel not in (114, 120):
                x, y = x+320, y+240
            image, plane, clut, blend = r.get("selector",(24,255,1,0))
            require(image == 24 and not blend, "Unexpected results material")
            tex = "-" if plane == 255 else {
                (44,1):"paper", (44,33):"fills", (44,65):"meters", (44,97):"leader",
                (36,49):"ailments"}[plane,clut]
            values = (x, y, *r["wh"], *r["scale"], *r.get("uv",(0,0)), *r["left"], *r["right"])
            records.append(f'{panel} {slot} {tex} ' + " ".join(f"{x:.8g}" for x in values))
    records.extend(_ailment_slots(src, bank))
    return ("\n".join([*out, str(len(records)), *records])+"\n").encode()


def _contact(rows, duration, repeats=None):
    """Project the contact markers, keeping projectile launch separate from melee."""
    offsets = {r["source_offset"]: i for i, r in enumerate(rows)}
    contacts, spawns, calls = [], [], []
    for i, row in enumerate(rows):
        op, words = row["opcode"], row["operands"]
        frame, mode = row["frame_marker"], row["header"] >> 16 & 255
        if op == 2:
            end = offsets[target(row["source_offset"], words)]
            require(i < end and not any(r["opcode"] in (0xa0, 0xf0) for r in rows[i+1:end]),
                    "Branch crosses road strike")
        elif op == 0xa0:
            if mode == 3 and words == [255]:
                # Combo close is independent of the actual contact gate.
                continue
            require(mode == 11 and words in ([0], [255]), "Unexpected road attack selector")
            contacts.append((frame, words[0]))
        elif op == 0x20 and mode == 65 and words[1] == 19:
            spawns.append((frame, words[0]))
        elif op == 4 and mode == 18 and words == [0x40001, 9962]:
            calls.append(frame)
        else:
            require(op in (0, 15, 0x14, 0x20, 0x21, 0x22, 0x23, 0x24, 0x2a, 0x2d, 0x2f,
                           0x30, 0x32, 0x34, 0x35, 0x75, 0x76, 0xd0, 0xf0), "Unknown strike control")
    if spawns or calls:
        # Spawn and invoke an independent field of effect in the same tick.
        # The one-tick window is a launch request, NOT a melee hit or travel time.
        require(spawns and not contacts and calls == [t for t,_ in spawns] and
                all(t is not None and 0 <= t < duration for t in calls) and
                calls==sorted(set(calls)) and len({a for _,a in spawns})==1 and
                4000 <= spawns[0][1] < 5000 and len(calls)<=16,
                "Unresolved road projectile")
        launch,identity=spawns[0]
        if len(calls)>1:
            require(repeats is not None,'Unrecorded multi-shot attack')
            repeats.extend(calls[1:])
        return launch, launch+1, identity
    require(contacts and contacts[-1] == (None, 255), "Missing road strike cleanup")
    if contacts[0][1] == 255:
        require(len(contacts) > 1 and contacts[0][0] == contacts[1][0], "Detached road strike reset")
        contacts.pop(0)
    if len(contacts)>3:
        # Later melee pairs reopen contact, independently of the combo gate.
        require(repeats is not None and len(contacts)%2==1 and len(contacts)<=17 and
                [v for _,v in contacts[:-1]]==[0,255]*((len(contacts)-1)//2),
                'Unpaired road contact edges')
        frames=[t for t,_ in contacts[:-1]]
        require(frames==sorted(set(frames)) and frames[-1]<=duration,'Invalid road contact sequence')
        repeats.extend(frames[2:])
        contacts=contacts[:2]
    require(len(contacts) in (2, 3) and contacts[0][1] == 0 and contacts[1][1] == 255,
            "Missing road contact interval")
    # A clear on the end marker follows the authored HFAS duration.
    start, end = contacts[0][0], contacts[1][0]
    if end is None:
        end = duration
    require(0 <= start < end <= duration, "Invalid road contact interval")
    return start, end, 0


def _attack(bank, actor, clip, repeats=None):
    if actor in (1, 2, 3):
        return (*_window(bank, clip), 0)
    data = unpack_asset(member(bank, clip*2))
    offset, = struct.unpack_from("<I", data, 12)
    require(data[:4] == b"FAS\0" and data[offset:offset+4] == b"HFAS", "Missing road motion end")
    duration, = struct.unpack_from("<f", data, offset+28)
    require(duration.is_integer() and 0 < duration < 65536, "Invalid road motion duration")
    rows = motion_combat_commands(unpack_asset(member(bank, clip*2+1)))["commands"]
    # Some skills only create a visual/ailment volume. Preserve the
    # animation duration, without manufacturing a touch damage window.
    if not any(r['opcode']==0xa0 or (r['opcode']==0x20 and r['operands'][1]==19) for r in rows) and any(
            r['opcode']==0x20 and r['operands'][:2] in ([4078,17],[4097,17],[4046,17]) for r in rows):
        require(not any(r['opcode']==4 for r in rows),'Unexpected skill dispatch')
        return int(duration),int(duration),0
    return _contact(rows, int(duration), repeats)


def _target(src,actor,model,*,bind_joint=True):
    from native_combat_geometry import decode_geometry
    from iso_scripts import node_bindings
    component=src.component(actor,0,model)
    desc=decode_geometry(unpack_asset(member(component,2)))
    if not bind_joint:
        # 2a2090..2a2160 stores the first owner-0x20 shape's radius
        # (box X extent at 30f140), or zero when there is no such owner.
        # This targeting distance is independent of the movement collider
        # and does not make an offset enemy sphere a joint-centred hitbox.
        return ['""',desc['target_radius'],0,0,0]
    anchor=desc['selected']
    owner=desc['owners'][anchor['owner']]['name']
    shape=desc['shapes'][anchor['shape']]
    require(shape['kind']==1 and shape['radius']>0,
            'Unsupported party target volume')
    names=node_bindings(unpack_asset(member(component,1)),'root')
    return [json.dumps(names[owner].split('/',1)[1]),shape['radius'],*shape['center']]


def _sphere_radius(channel, scale):
    """FAS 0x14b: shape selector followed by scalar Hermite keys.

    The loader at 22b5e8 binds category f3 to radius, *not* dummy translation.
    Preserve the V2 key stride by using only the first lane for kind 2.
    """
    data = bytes.fromhex(channel['source_payload'])
    size = channel['source_key_count']
    require(channel['source_type']==0x14b and not channel['source_binding_flags'] and
            channel['source_flags'] & 65535 == 0 and data[:16]==bytes(16) and
            len(data)==16*(1+size) and size>0, 'Unsupported summoned sphere binding')
    fields = [size]
    previous = -1
    for time, value, incoming, outgoing in struct.iter_unpack('<4f',data[16:]):
        require(time > previous and value>=0 and
                all(map(math.isfinite,(time,value,incoming,outgoing))), 'Invalid summoned sphere curve')
        fields.extend((time, value*scale,0,0, incoming*scale,0,0, outgoing*scale,0,0))
        previous = time
    return fields


def _volumes(src,bank,clip,duration):
    """Handle each independent spawn with its own position, scale and attack gate."""
    rows=motion_combat_commands(unpack_asset(member(bank,clip*2+1)))['commands']
    starts=[i for i,r in enumerate(rows) if r['opcode']==0x20 and r['operands'][1]==17]
    require(starts, 'Missing summoned volume')
    return [_spawn_volume(src,rows[i:j],duration) for i,j in zip(starts,starts[1:]+[len(rows)])]


def _volume(src,bank,clip,duration):
    volume, = _volumes(src,bank,clip,duration)
    return volume


def _spawn_volume(src,rows,duration):
    """Import skill volumes from summoned actor RTA, FAS and gate commands.

    Keep shape windows on the effect's clock. In particular a rock can
    still strike after its caster has completed the summoning animation.
    """
    from native_combat_geometry import decode_geometry
    from native_scene_assets import animation
    from iso_earth_story import _float
    effect=rows[0]
    actor=effect['operands'][0]
    launch=effect['frame_marker']
    def command(op):
        row, = [r for r in rows if r['opcode']==op and r['operands'][0]==9962]
        require(row['frame_marker']==launch,'Detached skill placement')
        return row['operands']
    anchor=command(0x30)
    targeted=anchor==[9962,0x10000,9953]
    if targeted:
        offset=[0,0,0]
    else:
        fixed = actor==4046 and not any(r['opcode']==0x2a for r in rows)
        # Paired rocks have a local XYZ offset in the 5-word command.
        # Do not treat the mode bit alone as a 3-word target reference.
        require((anchor[:2]==[9962,0] or (fixed and anchor[:2]==[9962,0x10000])) and len(anchor)==5 and
                (fixed or command(0x2a)[2:5]==anchor[2:]),'Unknown skill anchor')
        offset=list(map(_float,anchor[2:]))
    require(command(0x2d)[2:]==[0,0,0,0x40490fdb,0] and command(0x23)==[9962,0xe0007,0x3000001]
            and command(0x2f)==[9962,0xc00000,0],'Unknown skill activation')
    scale, = set(map(_float,command(0x32)[-3:]))
    source=src.component(actor,5,1)
    gates=[(r['frame_marker'],r['operands'][1]) for r in
           motion_combat_commands(unpack_asset(member(source,3)))['commands']
           if r['opcode']==0x2f and r['frame_marker'] is not None and r['operands'][0]==0xc00000]
    start,mask=gates[0]
    require(mask==0xc00000,'Missing skill activation')
    if len(gates)==1:
        require(any(r['opcode']==0x23 and r['operands']==[9953,7,0x3000002] and r['frame_marker'] is None
                    for r in rows) and any(r['opcode']==0x2f and r['operands']==[0xc00000,0]
                    for r in motion_combat_commands(unpack_asset(member(source,5)))['commands']),
                'Effect not closed by cast end')
        stop=duration-launch
    else:
        (_, _),(stop,clear)=gates
        require(clear==0,'Missing skill cleanup')
    data=decode_geometry(unpack_asset(member(src.component(actor,0,1),2)))
    owner, = [t for t in data['owners'] if t['flags']&4 and t['first_shape']>=0]
    shape=data['shapes'][owner['first_shape']]
    tracks=animation(unpack_asset(member(source,2)),retain_unsupported=True)
    if actor==4046:
        radius, = [c for t in tracks if t['node']==owner['name'] for c in t['channels']]
        require(shape['kind']==1 and not any(shape['center']) and not targeted and fixed and
                0<=launch<duration and 0<=start<stop, 'Unsupported summoned sphere')
        return [actor,launch,start,stop,0,2,*offset,1,1,1,*_sphere_radius(radius,scale)]
    position, = [c for t in tracks if t['node']==owner['name'] for c in t['channels'] if c['property']=='position']
    require(position['before']==position['after']=='clamp' and position['interpolation']=='hermite'
            and shape['kind'] in (0,1) and max(map(abs,shape['center']))<.001
            and 0<=launch<duration and 0<=start<stop, 'Unsupported summoned volume')
    extents=shape['extent'] if not shape['kind'] else [shape['radius']]*3
    fields=[actor,launch,start,stop,int(targeted),shape['kind'],*offset,*(scale*v for v in extents),
            len(position['keys'])]
    for key in position['keys']:
        fields.append(key['time'])
        for part in ('value','incoming','outgoing'):
            fields.extend(v*scale for v in key[part])
    return fields


def _monster(table, actor, variant=0):
    require(len(table) == 206*108, "Changed monster catalog")
    matches = [table[i:i+108] for i in range(0, len(table), 108)
               if struct.unpack_from("<H", table, i+38)[0] == actor]
    # Overlay 3b0588..3b0604: low five bits of participant order +0x12
    # select monster record +0x10 bits 5..8. 3b0614..3b068c falls back
    # to variant zero, not the first matching actor ID in the table.
    def select(index):
        return [row for row in matches if struct.unpack_from("<H",row,16)[0]>>5&15==index]
    row, = select(variant) or select(0)
    return row


def _enemy(table, actor, letters, variant=0):
    row = _monster(table, actor, variant)
    attributes = struct.unpack_from("<8h", row, 20)
    stats = [a+b for a, b in zip(attributes[::2], attributes[1::2])]
    money, xp = struct.unpack_from("<HH", row, 40)
    name = []
    for word in struct.unpack_from("<18H", row, 44):
        if not word:
            break
        index = (word & 255) - 16 + (word >> 8)*240
        require(word == 1 or 0 <= index < len(letters), "Unknown monster name glyph")
        name.append(" " if word == 1 else letters[index])
    # Five four-byte slots followed by a 0..100 drop threshold. This field
    # route only contains single-slot rewards; do not turn a later loot pool
    # into a guaranteed first-slot grant.
    item, qty, policy = struct.unpack_from("<HBB", row, 84)
    chance, = struct.unpack_from("<I", row, 104)
    require(name and not any(row[88:104]) and
            ((item, qty, policy, chance) == (0, 0, 0, 0) or
             (0 < item < 1024 and qty == 1 and policy == 2 and 0 < chance <= 100)),
            "Unresolved enemy reward table")
    return (row[37], *stats, money, xp, item, qty, chance), "".join(name)


def _equipment(src, actor, items):
    equipment = list(iso_recruits.equipment(src,actor))
    if actor not in dict(ROAD_ROSTER):
        return equipment
    # Jack's uniform change happens before the escort, followed by the
    # script-owned weapon and armor handoff to the active party member.
    for file, event in ((500, 5), (501, 1)):
        evd = member(unpack_asset(member(src.external(186, 0, file), event)), 0)
        if file == 500:
            from iso_dialogue import trainee_commands
            rows = trainee_commands(evd)
        else:
            rows = mission_commands(evd, event, file)
        current = None
        for row in rows:
            op, flags, w = row["opcode"], row["flags"], row["operands"]
            if (op, flags) == (0x15, 1):
                current = w[0]
            if op != 0x1a or flags not in (2, 3) or w[-1] >> 16 != 1:
                continue
            owner = current if flags == 2 else w[0]
            if (1 if owner == 9900 else owner) != actor:
                continue
            item = w[-1] & 65535
            category = items[item*28 + 20] >> 4
            require(category in (1, 2), "Unexpected party equipment change")
            equipment = [k for k in equipment if items[k*28+20] >> 4 != category] + [item]
    return equipment


def _passives(actor, personal, items, skills, equipment):
    """Only effects with confirmed owners. Do not apply stat bonuses twice.

    Resource 18's selected skill and currently equipped items are independent
    sources, including for hostile personal actors. In the battle overlay
    38a838 and 2dfa70..2dfc68 initialize nonparty variant zero actors. Native
    scene instance numbers are not variants in the actor record.
    """
    selected,tier=personal[actor*572+0x58:actor*572+0x5a]
    sources=[struct.unpack_from('<Hi',items,n*28+6) for n in equipment if n]
    if selected and tier:
        require(1<=selected<=50 and 1<=tier<=5,'Invalid battle skill')
        values=struct.unpack_from('<6I',skills,(selected-1)*24)
        sources.append((0xc000|(values[0]&0xfff),values[tier]))
    cure=anchor=0
    for effect,amount in sources:
        if effect in (0x2037,0xc037):
            # 2e8860/2e8880: flat HP, not a percent of maximum.
            require(0<amount<=99999,'Unconnected negative periodic skill')
            cure+=amount
        elif effect in (0x204d,0xc04d):
            # 2e7570 contributes to +b0/24: resistance to displacement,
            # never an incoming damage reduction or blanket stun immunity.
            require(0<=amount<=100,'Unexpected displacement modifier')
            anchor+=amount
    return cure,min(anchor,100)


def extra_strikes(src):
    """Source selector 108 can choose more than two actions, including gaps.

    Use the same classified profile as the option table.  Never expose a
    support action, summon or effect-53 follow-up as an independent opener.
    """
    from iso_road_decisions import _roster
    from iso_scenes import EVENT_ENEMIES, DUEL_ENEMIES
    from native_combat_action_profile import action_profile, selection_key
    from native_combat_techniques import techniques
    # Resident duels and personal event enemies do not enter the field
    # monster selector. Bind one schedule per underlying actor/clip even
    # when several instances share it (e.g. the heavy guards).
    actors={(k&65535,m) for k,m in EVENT_ENEMIES if k&65535 < 1000}
    actors.update((k&65535,m) for k,m in DUEL_ENEMIES)
    table=unpack_asset(src.read(183))
    for actor,model in sorted(actors):
        pages = techniques(unpack_asset(member(table,actor)))['sections']
        page, = (p for p in pages if all(x in (0,y) for x,y in zip(p['selectors'],selection_key(model,None))))
        profile = action_profile(page['actions'],page['default_actions'])
        for row in profile['entries']:
            if row['category'] in (0,1) and row['source_action']>26:
                yield actor,row['source_action']
    for actor, profile, motions in _roster(src):
        for row in profile['entries']:
            clip = row['source_action']
            if row['category'] in (0,1) and clip > 26:
                require(clip < 35 and 2*clip in motions and 2*clip+1 in motions,
                        'Missing selector-108 strike motion')
                yield actor,clip


def strikes(src):
    """Extend the first two fighter slots by actor/clip, not instance order."""
    slots = {}
    for key, _, slot in road_fighters(src):
        actor = key & 65535
        require(slots.setdefault(actor,slot)==slot,'Ambiguous extra strike motion bank')
    lines = []
    for actor,clip in extra_strikes(src):
        bank = src.component(actor,3,slots[actor])
        repeat = []
        start,end,projectile = _attack(bank,actor,clip,repeat)
        volumes = _volumes(src,bank,clip,start) if start==end else []
        fields = [actor,clip,start,end,projectile,len(repeat),*repeat,len(volumes)]
        for volume in volumes:
            fields.extend(volume)
        lines.append(' '.join(map(str,fields)))
    return ('\n'.join([f'RADIATA_ROAD_STRIKES_V1 {len(lines)}', *lines])+'\n').encode('ascii')


def _recovery_ticks(src):
    """3970a0: live player, instance zero, action 14 -> 1 only.

    This secondary protection starts *after* get-up. It is separate
    from the A0/0c commands on the motion itself.
    """
    from iso_battle_speech import Overlay
    overlay = Overlay(src)
    def word(pc):
        return overlay.get(pc,'I')[0]
    require([word(pc) for pc in (0x3970a0,0x3970a4,0x3970a8,0x3970ac,0x3970c4,0x3970cc,
                                  0x3970dc,0x3970e0,0x3970f8,0x397100,0x39861c,0x39863c)] ==
            [0x2402000e,0x16020018,0x24040001,0x16240016,0x94420830,0x14620008,
             0x93a203d8,0x14400003,0x14620003,0xaea202ac,0xc64102ac,0xe64102ac] and
            word(0x3970fc)>>16==0x3c02,'Unexpected player get-up protection')
    duration = overlay.number(0x3970fc)
    require(duration.is_integer() and 0<duration<=65535,'Invalid player get-up duration')
    return int(duration)


def _protection(rows,stage):
    """Motion-local A0/8c enables Action+2c0 bit 0 until A0/0c at exit.

    16/66 returns a local frame, or -1 if the clip lacks a gate. 17/67
    and 18/68 return policy 0 absent, 1 conditional, 2 unconditional.
    Property 3b reads Action+2c2. When it equals 1 the branch jumps
    past exactly the one enable command, not the end-marker cleanup.
    """
    controls = [(i,(r['header']>>16)&255) for i,r in enumerate(rows)
                if r['opcode']==0xa0 and (r['header']>>16)&63==12]
    if not controls:
        require(stage!=18,'Missing rise protection')
        return -1 if stage==16 else 0
    require([mode for i,mode in controls]==[0x8c,0x0c],'Invalid recovery gate commands')
    on,off = (i for i,_ in controls)
    start,stop = rows[on],rows[off]
    frame = start['frame_marker']
    require(not start['operands'] and not stop['operands'] and stop['phase']=='end_marker' and
            start['phase']=='frame' and (0<=frame<65536 if stage==16 else frame==-999),
            'Unexpected recovery protection interval')
    if stage==18:
        require(not any(r['opcode']==2 for r in rows[:on]),'Unresolved conditional rise')
        return 2
    before,after = rows[on-1],rows[on+1]
    require(on>0 and before['opcode']==2 and before['operands']==[0x07000001,0x3b0000,1] and
            before['frame_marker']==frame and after['opcode']==15 and after['frame_marker']==frame and
            after['source_offset']==start['source_offset']+4,'Unlinked conditional recovery protection')
    return frame if stage==16 else 1


def _falls(bank):
    """A0/1 in each directional fall binds physical phases to skeletal frames.

    Motion 16 alone can be a dedicated defeat (160), not a live fall.
    A paired -1 ends the physical handoff on first landing (e.g. 1020).
    """
    slots = members(bank)
    for clip in (16,66):
        if not all(2*i in slots for i in (clip,clip+1,clip+2)):
            continue
        rows = motion_combat_commands(unpack_asset(member(bank,clip*2+1)))['commands']
        command, = (r for r in rows if r['opcode']==0xa0 and (r['header']>>16)&255==1)
        words = command['operands']
        require(command['frame_marker']==-999 and len(words)==5 and words[0]==0xc479c000,
                'Unlinked fall phase command')
        data = unpack_asset(member(bank,clip*2))
        offset, = struct.unpack_from('<I',data,12)
        end, = struct.unpack_from('<f',data,offset+28)
        phases = struct.unpack('<4f',struct.pack('<4I',*words[1:]))
        a,b,c,d = phases
        require(0<a<b<=end and (c==d==-1 or b<c<d<=end) and all(p.is_integer() for p in phases),
                'Unsupported fall phase boundaries')
        protection = [_protection(rows,16)]
        for delta in (1,2):
            commands = motion_combat_commands(unpack_asset(member(bank,2*(clip+delta)+1)))['commands']
            protection.append(_protection(commands,16+delta))
        require(protection[0]<=end,'Fall protection past motion end')
        yield (clip,*map(int,phases),*protection)


def _wake(src, actor):
    """3d8184: BCB +28 is the downed hook, dispatched at 3d75a0..24."""
    if actor == 1:  # Player controller 3a428c..a4, no BCB.
        return (0,0)
    from native_combat_behavior import instruction
    bank = src.component(actor,8,1)
    at, = struct.unpack_from('<I',bank,0x28)
    def read():
        nonlocal at
        r = instruction(bank,at)
        at = r['next_offset']
        return (r['opcode'],r['flags'],r['operands'])
    off = at
    first = read()
    wake = (0x2008,0,[])
    if first==wake:
        return (0,0)
    # Conditional hook: timer set on first downed tick. Wake if alone,
    # nearest opponent in range, or timer expired.
    rows = [first]+[read() for _ in range(20)]
    c,r,t = 0xff0006,0xff0005,0xff0002
    def branch(k):return (0x1009,4,[off+k,c])
    def test(op,a,b,flags=1):return (0x1007,flags,[(op<<24)|c,a,b])
    def query(k):return (0x201f,21,[k,0,0])
    reset = (1,0,[])
    ticks = rows[2][2][1]
    gap = rows[13][2][2]
    require(rows==[test(0,0xff0004,0),branch(0x28),(0x1000,1,[t,ticks]),
        query(13),test(0,r,0xffffffff),branch(0x5c),wake,reset,
        query(15),query(0x10000),test(1,r,0xffffffff),branch(0xc4),(0x201b,0,[r]),
        test(2,r,gap,3),branch(0xc4),wake,reset,test(2,t,0,3),branch(0xe8),wake,reset],
        'Unresolved conditional wake hook')
    distance,=struct.unpack('<f',struct.pack('<I',gap))
    require(0<ticks<=65535 and distance.is_integer() and 0<distance<=65535,'Invalid wake limits')
    return ticks,int(distance)


def fighters(src):
    from iso_mine_events import battles
    from iso_attack_audio import attacks
    from iso_recruit_flights import strike
    params = {}
    list(attacks(src, params, recruits=False))
    variants={}
    for _,_,_,_,enemies in battles(src.disc):
        for row in enemies:
            actor,selection=row['actor'],row['opaque_high']>>8&31
            require(variants.setdefault(actor,selection)==selection,'Conflicting event monster records')
    letters = alphabet(src.read(26))
    names = roster_names(src.read(18), letters)
    personal, monsters, items = (unpack_asset(src.read(i)) for i in (18, 19, 23))
    skills = unpack_asset(member(src.external(206, 25, 5), 2))
    resolved, lines, passives, falls = {}, [], [], {}
    allies = {a: (m, s, clips) for a, m, s, _, _, clips in iso_recruits.profiles(src)}
    extra = ((a, m, s) for a, (m, s, _) in allies.items())
    for identity, model, slot in [*road_fighters(src), *extra]:
        actor, variant = identity & 65535, identity >> 16
        if actor<1000:
            equipment=_equipment(src,actor,items)
            hp_tick,anchor=_passives(actor,personal,items,skills,equipment)
            if hp_tick or anchor:
                passives.append(f'{actor} {variant} {hp_tick} {anchor}')
        key = (actor, model, slot, bool(variant))
        if key not in resolved:
            bank = src.component(actor, 3, slot)
            if (actor,slot) not in falls:
                falls[actor,slot] = list(_falls(bank))
            alternate = 26 if 52 in members(bank) else 25
            if alternate==26 and (actor,26) in params:
                kind,power,_,category,_ = params[actor,26]
                if category==5 and not kind and not power:
                    # A non-striking action (137,139,297) is not an AI
                    # follow-up attack, even if it carries a cleanup marker.
                    alternate=25
            # Clip 26 for these actors summons another unit (D2/4.18) and has no attack
            # marker. Keep it out of the direct strike selector.
            if actor in (1022,1023) and alternate==26:
                actions=motion_combat_commands(unpack_asset(member(bank,53)))['commands']
                require(any(r['opcode']==0xd2 for r in actions) and not any(r['opcode']==0xa0 for r in actions),
                        'Changed mine reinforcement action')
                alternate=25
            repeat,other=[],[]
            if identity in allies:
                clips = allies[identity][2]
                alternate = clips[-1]
                first,repeat,vol1 = strike(src,bank,clips[0])
                second,other,vol2 = strike(src,bank,alternate) if len(clips)>1 else (first,repeat,vol1)
                volumes = [*vol1,*vol2]
            else:
                first = _attack(bank, actor, 25, repeat)
                second = _attack(bank, actor, alternate, other) if alternate != 25 else first
                if alternate==25:
                    other=repeat
            if actor == 1:
                # Square is the equipped Volty blow, not combo link #2.
                alternate = 75
                second = (*_window(bank, alternate), 0)
            if actor < 1000:
                hp = party_max_hp(actor,personal,items,skills,equipment) if identity in allies else _hp(src, actor)
                # 3bbbec / 3bbe2c copy the same pair into the runtime
                # records for personal and monster enemies respectively.
                # The reward accessors 3ae3e0 and 3ae3f0 read those fields.
                rewards = struct.unpack_from('<HH',personal,actor*572+40) if variant else (0,0)
                stats = (roster_stats(personal, actor)['level'],
                         *party_attributes(actor,personal,items,skills,equipment),*rewards,0,0,0)
                name = names[actor]
            else:
                selection=variants.get(actor,0)
                base, added, cap = struct.unpack_from("<3i", _monster(monsters, actor, selection), 4)
                hp = base+added
                require(0 < hp <= cap, 'Invalid road fighter HP')
                stats, name = _enemy(monsters, actor, letters, selection)
            target = _target(src,actor,model,bind_joint=not variant)
            if identity not in allies:
                volumes=[]
                for clip,action in ((25,first),(alternate,second)):
                    volumes.extend(_volume(src,bank,clip,action[0]) if action[0]==action[1] else [0])
            resolved[key] = (hp, *first[:2], *second[:2], alternate, *stats,
                                     first[2], second[2], len(repeat), *repeat, len(other), *other,
                                     *target,*volumes,
                                     json.dumps(name, ensure_ascii=False))
        lines.append(" ".join(map(str, (actor, variant, model, slot, *resolved[key]))))
    from iso_party_forms import forms
    for form in forms(src):
        falls[form.actor,form.slot] = list(_falls(src.component(form.actor,3,form.slot)))
    phases = [' '.join(map(str,(*key,*row))) for key in sorted(falls) for row in falls[key]]
    wakes = [f'{actor} {ticks} {gap}' for actor in sorted({a for a,k in falls if falls[a,k]})
             for ticks,gap in [_wake(src,actor)] if ticks]
    return ("\n".join([f"RADIATA_ROAD_FIGHTERS_V3 {len(lines)}", *lines,
                       f"RADIATA_ROAD_PASSIVES_V1 {len(passives)}", *passives,
                       f"RADIATA_ROAD_FALLS_V2 {len(phases)} {_recovery_ticks(src)}", *phases,
                       f"RADIATA_ROAD_WAKE_V1 {len(wakes)}", *wakes]) + "\n").encode("utf8")


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    if not wanted:
        return
    require(wanted.issubset(recipes()), "Unknown road fighter output")
    src = Battle(iso, scratch)
    for name in sorted(wanted):
        payload = _textures(src) if name == TEXTURES else {
            HUD:_hud, RESULTS:_results, FIGHTERS:fighters, STRIKES:strikes, ITEMS:_battle_items}[name](src)
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as stream:
            stream.write(payload)
