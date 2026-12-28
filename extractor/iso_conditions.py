"""US defenses, equipment procs and personal skill ranks for field combat actors."""
import struct
from iso_battle import Battle
from radiata_archive import member, unpack_asset
from iso_road_fighters import _equipment, _monster
from iso_mine_events import battles
from iso_mission_visual import road_fighters
from iso_recruits import roster

TARGET = "Config/battle-conditions.txt"


def recipes():
    return {TARGET}


def element_slots(code, base):
    # Effect constructor 2e8c00 indexes a signed-half array in the target's
    # modifier block. The four elements are not stored in skill ID order.
    def literal(pc):
        word, = struct.unpack_from('<I', code, pc-base)
        if word >> 16 != 0x2402:
            raise ValueError('Unexpected element selector')
        return word & 65535
    result = {literal(a): literal(b) for a,b in (
        (0x2e8c04,0x2e8c68),(0x2e8c1c,0x2e8c58),
        (0x2e8c28,0x2e8c48),(0x2e8c34,0x2e8c38))}
    if set(result) != set(range(0x26,0x2a)) or set(result.values()) != set(range(1,5)):
        raise ValueError('Invalid elemental defense layout')
    return result


def personal_skill(personal, actor, skills):
    # Resource 18 stores a one-based skill, starting tier and two counters.
    # The associated program can be shared by different skills, and some
    # parameters are float bit patterns. Keep the ID and all five raw words.
    ident, tier, fights, formations = struct.unpack_from('<4B', personal, actor*572+0x58)
    if not ident:
        return 0, 0, (0,)*9
    if ident > len(skills)//24 or not 1 <= tier <= 5:
        raise ValueError(f'Invalid personal skill {ident}:{tier} for actor {actor}')
    effect, *ranks = struct.unpack_from('<6I', skills, (ident-1)*24)
    return effect & 4095, ranks[tier-1], (ident, tier, *ranks, fights, formations)


def table(src):
    code = unpack_asset(src.read(2))
    base, = struct.unpack_from('<I', code, 8)
    timers = []
    for pc in struct.unpack_from('<9I', code, 0x372fa4-base):
        word, = struct.unpack_from('<I', code, pc-base)
        if pc == 0x2e9af8 and word == 0x1000000b:
            timers.append(0)  # max float; removed by explicit cure
        elif word >> 16 == 0x3c02:
            timers.append(int(struct.unpack('<f', struct.pack('<I', (word & 65535)<<16))[0]))
        else:
            raise ValueError('Changed condition timer')
    variants = {}
    for *_, enemies in battles(src.disc):
        for row in enemies:
            actor, variant = row['actor'], row['opaque_high']>>8 & 31
            if variants.setdefault(actor, variant) != variant:
                raise ValueError('Ambiguous monster resistance')
    actors = {key & 65535 for key, _, _ in road_fighters(src)}
    actors.update(a for a, _ in roster(src))
    personal, monsters, items = (unpack_asset(src.read(i)) for i in (18, 19, 23))
    skills = unpack_asset(member(src.external(206,25,5),2))
    if len(skills) != 50*24:
        raise ValueError('Unexpected personal skill table layout')
    elements = element_slots(code,base)
    lines = []
    for actor in sorted(actors):
        effect = power = skill = chance = element = reduction = program = parameter = 0
        progression = (0,)*9
        armor = []
        if actor >= 1000:
            row = _monster(monsters, actor, variants.get(actor,0))
            armor.append(struct.unpack_from('<I',row,80)[0])
        else:
            if actor != 1:
                for item in _equipment(src,actor,items):
                    if items[item*28+20]>>4 == 1:
                        effect,power = struct.unpack_from('<HI',items,item*28+6)
                    else:
                        armor.append(struct.unpack_from('<I',items,item*28+24)[0])
            program, parameter, progression = personal_skill(personal, actor, skills)
            if 0x62 <= program <= 0x6b:
                skill, chance = program-0x61, parameter
            if program in elements:
                element = elements[program]
                reduction = parameter
                if not 0 < reduction <= 100:
                    raise ValueError('Unknown elemental defense rank')
        rates = [max(((0,25,50,100)[bits>>(i*2)&3] for bits in armor),default=0) for i in range(10)]
        lines.append(' '.join(map(str,(actor,effect,power,skill,chance,*rates,element,reduction,
                                       program,parameter,*progression))))
    return ('\n'.join([f'RADIATA_CONDITIONS_V4 {len(lines)}',' '.join(map(str,timers)),*lines])+'\n').encode('ascii')


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    if wanted != recipes():
        raise ValueError('Unknown condition table')
    data = table(Battle(iso,scratch))
    path = output / TARGET
    path.parent.mkdir(exist_ok=True,parents=True)
    with path.open('xb') as f:
        f.write(data)
