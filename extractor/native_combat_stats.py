"""Native effective-stat data extraction and reference arithmetic.

This imports personal roster/item records, not executable code. Equipment
passives are explicitly applied once to a pristine seed; encounter arithmetic
and temporary effects are separate. Unsupported passive programs fail closed.
Source proof and initial-data audit: work/native-combat-20261104/stats.
"""
import copy
import hashlib
import struct


def require(ok, message):
    if not ok:
        raise ValueError(message)


def integer(value, minimum, maximum, name):
    require(type(value) is int and minimum <= value <= maximum, 'Invalid ' + name)
    return value


def signed_half(value):
    low = value & 65535
    return low if low < 32768 else low - 65536


def roster_stats(table, actor):
    integer(actor, 1, 304, 'personal actor')
    require(len(table) == 305 * 572, 'Invalid personal roster table')
    raw = table[actor * 572:(actor + 1) * 572]
    hp, base, additive, ceiling = struct.unpack_from('<4i', raw)
    pairs = struct.unpack_from('<8h', raw, 0x14)
    return dict(current_hp=hp, max_hp_base=base, max_hp_additive=additive,
                max_hp_ceiling=ceiling, volty=raw[0x24], level=raw[0x25],
                base=list(pairs[::2]), additive=list(pairs[1::2]),
                defense_element=(raw[0x10] >> 1) & 7,
                packed_resistances=struct.unpack_from('<I', raw, 0x50)[0],
                use_innate_resistances=False,
                source_sha256=hashlib.sha256(raw).hexdigest())


def party_max_hp(actor, roster, items, skills, equipped):
    """Permanent max HP plus the two passive sources; not a healing event."""
    record = roster_stats(roster, actor)
    hp = record['max_hp_base'] + record['max_hp_additive']
    for item in filter(None, equipped):
        effect, value = struct.unpack_from('<Hi', items, item*28+6)
        if effect == 0x206c:
            hp += value
    skill, tier = roster[572*actor+0x58:572*actor+0x5a]
    if skill and tier:
        require(1 <= tier <= 5 and 1 <= skill <= 50, 'Invalid party skill')
        values = struct.unpack_from('<6I', skills, (skill-1)*24)
        if values[0] & 0xfff == 0x6c:
            hp += values[tier]
    require(hp > 0 and record['max_hp_ceiling'] > 0, 'Invalid party HP')
    return min(hp, record['max_hp_ceiling'], 9999)


def party_attributes(actor, roster, items, skills, equipped):
    """Shared displayed STR, DEF, EVA, LCK, before derived combat defense."""
    seed = roster_stats(roster, actor)
    stats = [base + bonus for base, bonus in zip(seed['base'], seed['additive'])]
    for item in filter(None, equipped):
        row = items[item*28:(item+1)*28]
        category = row[20] >> 4
        bits, = struct.unpack_from('<I', row, 24)
        if category == 1:
            stats[0] += bits >> 11 & 255
        elif category == 2:
            stats[1] += bits >> 23 & 255
        effect, amount = struct.unpack_from('<Hi', row, 6)
        if effect in (0x201a, 0x201f, 0x201c, 0x2071):
            stats[{0x201a:0, 0x201f:1, 0x201c:2, 0x2071:3}[effect]] += amount
        else:
            # Non-attribute passives (e.g. 0x4d displacement resistance)
            # must not be added to STR, DEF, EVA or LCK here.
            require(effect in (0, 0x2037, 0x2039, 0x203b, 0x203c, 0x2040, 0x2041, 0x2042,
                               0x2043, 0x2044, 0x204d, 0x206c, 0x2073, 0x2075, 0x2076,
                               0x2077, 0x2078, 0x2082),
                    'Unknown party equipment effect')
    skill, tier = roster[actor*572+0x58:actor*572+0x5a]
    if skill and tier:
        require(1 <= tier <= 5 and 1 <= skill <= 50, 'Invalid party skill')
        values = struct.unpack_from('<6I', skills, (skill-1)*24)
        effect = values[0] & 0xfff
        if effect in (0x1a, 0x1f, 0x1c, 0x20):
            stats[{0x1a:0, 0x1f:1, 0x1c:2, 0x20:3}[effect]] += values[tier]
        else:
            # Passive resistances, conditional effects and HP bonuses do
            # not contribute to the four unconditioned display attributes.
            require(effect in (0x18, 0x19, 0x23, 0x24, 0x26, 0x27, 0x28, 0x29,
                               0x36, 0x37, 0x3e, 0x3f, 0x49, 0x4a, 0x4b, 0x4c,
                               0x4d, 0x4e) or 0x62 <= effect <= 0x70, 'Unknown party skill effect')
    return tuple(min(999, max(0, v)) for v in stats)


def equipment_stats(table, item):
    integer(item, 1, 1023, 'equipment item')
    require(len(table) == 1024 * 28, 'Invalid equipment table')
    raw = table[item * 28:(item + 1) * 28]
    category = raw[0x14] >> 4
    require(category in (1, 2, 3) and raw[0x16] & 8, 'Item is not equippable')
    bits = struct.unpack_from('<I', raw, 0x18)[0]
    effect, parameter = struct.unpack_from('<HI', raw, 6)
    mode = (raw[0x1a] >> 3) & 3
    out = dict(item=item, category=category,
               attack_bonus=((bits >> 11) & 255) if category == 1 else 0,
               defense_bonus=((bits >> 23) & 255) if category == 2 else 0,
               attack_element=(bits & 7) if category == 1 else 0,
               defense_element=((bits >> 20) & 7) if category == 2 else 0,
               weapon_float_c4=((-20, 0, 20, 0)[mode]) if category == 1 else 0,
               packed_resistances=(bits & 0xfffff) if category != 1 else 0,
               effect=effect, parameter=parameter,
               source_sha256=hashlib.sha256(raw).hexdigest())
    validate_equipment([out])
    return out


def selected_skill_stats(roster_table, actor, skill_table):
    integer(actor, 1, 304, 'personal actor')
    require(len(roster_table) == 305*572 and len(skill_table) == 50*24, 'Invalid selected skill source tables')
    skill, tier = roster_table[actor*572+0x58:actor*572+0x5a]
    if not skill or not tier:
        return []
    integer(skill,1,50,'selected skill');integer(tier,1,5,'selected skill tier')
    row=skill_table[(skill-1)*24:skill*24]
    effect=struct.unpack_from('<I',row)[0]&0xfff
    out=[dict(skill=skill,tier=tier,effect=effect|0xc000,parameter=struct.unpack_from('<I',row,tier*4)[0],
              source_sha256=hashlib.sha256(row).hexdigest())]
    validate_skills(out)
    return out


def validate_roster(r):
    integer(r['current_hp'], 0, 2147483647, 'current HP')
    integer(r['max_hp_base'], -2147483648, 2147483647, 'max HP base')
    integer(r['max_hp_additive'], -2147483648, 2147483647, 'max HP additive')
    integer(r['max_hp_ceiling'], 0, 2147483647, 'max HP ceiling')
    integer(r['max_hp_base'] + r['max_hp_additive'], -2147483648, 2147483647, 'max HP arithmetic')
    integer(r['volty'], 0, 255, 'Volty')
    integer(r['level'], 0, 255, 'level')
    integer(r['defense_element'], 0, 7, 'defense element')
    integer(r['packed_resistances'], 0, 0xffffffff, 'roster resistance bits')
    require(type(r['use_innate_resistances']) is bool, 'Invalid innate resistance flag')
    require(len(r['base']) == len(r['additive']) == 4, 'Invalid attribute pairs')
    for v in r['base'] + r['additive']:
        integer(v, -32768, 32767, 'signed attribute')


def validate_equipment(items):
    require(len(items) <= 4, 'Equipment budget exceeded')
    ids = set()
    counts = {1: 0, 2: 0, 3: 0}
    for e in items:
        integer(e['item'], 1, 1023, 'equipment item')
        require(e['item'] not in ids, 'Duplicate equipment item')
        ids.add(e['item'])
        category = integer(e['category'], 1, 3, 'equipment category')
        counts[category] += 1
        require(counts[category] <= (2 if category == 3 else 1), 'Duplicate equipment category')
        for name in ('attack_bonus', 'defense_bonus'):
            integer(e[name], 0, 255, name)
        for name in ('attack_element', 'defense_element'):
            integer(e[name], 0, 7, name)
        integer(e['packed_resistances'], 0, 0xfffff, 'equipment resistance bits')
        integer(e['parameter'], 0, 0xffffffff, 'effect parameter')
        require(e['weapon_float_c4'] in (-20, 0, 20), 'Unsupported weapon float')
        require(category == 1 or not (e['attack_bonus'] or e['attack_element'] or e['weapon_float_c4']), 'Weapon fields on nonweapon')
        require(category == 2 or not (e['defense_bonus'] or e['defense_element']), 'Armor fields on nonarmor')
        require(category != 1 or not e['packed_resistances'], 'Resistance fields on weapon')
        require(e['effect'] in (0, 0x201a, 0x201c, 0x2071), 'Unresolved equipment effect')
        require(e['effect'] or not e['parameter'], 'Parameter without equipment effect')


def apply_equipment_stat_effects(seed, items):
    """Return a copy; caller must pass a pristine seed, never an equipped result."""
    validate_roster(seed)
    validate_equipment(items)
    out = copy.deepcopy(seed)
    offsets = {0x201a: 0, 0x201c: 2, 0x2071: 3}
    for e in items:
        if not e['effect']:
            continue
        i = offsets[e['effect']]
        out['additive'][i] = signed_half(out['additive'][i] + signed_half(e['parameter']))
    return out


def validate_skills(values):
    require(len(values)<=1,'Multiple selected active skills')
    for s in values:
        integer(s['skill'],1,50,'selected skill');integer(s['tier'],1,5,'selected skill tier')
        integer(s['parameter'],0,0xffffffff,'selected skill parameter')
        require(s['effect'] in (0xc020,0xc028),'Unresolved selected skill effect')


def apply_skill_stat_effects(input_roster, values):
    validate_roster(input_roster);validate_skills(values)
    out=copy.deepcopy(input_roster)
    for s in values:
        if s['effect']==0xc020:
            out['additive'][3]=signed_half(out['additive'][3]+signed_half(s['parameter']))
    return out


def calculate_stats(r, items, active_effects=0):
    validate_roster(r)
    validate_equipment(items)
    integer(active_effects, 0, 1, 'active effect mask')
    attrs = [min(999, max(0, a+b)) for a, b in zip(r['base'], r['additive'])]
    s, v, d, luck = attrs
    weapon = next((e for e in items if e['category'] == 1), None)
    armor = next((e for e in items if e['category'] == 2), None)
    packed = [e['packed_resistances'] for e in items if e['category'] != 1]
    if r['use_innate_resistances']:
        packed.append(r['packed_resistances'])
    resistance = [max([(0, 25, 50, 100)[(p >> ((2*(i-1)) & 31)) & 3]
                       for p in packed] or [0]) for i in range(11)]
    return dict(current_hp=r['current_hp'], max_hp=min(r['max_hp_ceiling'], max(0, r['max_hp_base']+r['max_hp_additive'])),
                volty=r['volty'], level=r['level'], base_s=s, base_v=v, base_d=d, base_l=luck,
                attack=min(999, s+(weapon['attack_bonus'] if weapon else 0)),
                defense=0 if active_effects else min(999, v+d//2+luck//5+(armor['defense_bonus'] if armor else 0)),
                secondary_a4=d//10+luck//20, flat_damage_a8=d//10+luck//20, secondary_ac=luck//8,
                attack_element=weapon['attack_element'] if weapon else 0,
                defense_element=armor['defense_element'] if armor else r['defense_element'],
                weapon_float_c4=weapon['weapon_float_c4'] if weapon else 0,
                equipment_resistances=resistance)


def initialize_roster(seed, restore_hp_and_volty=False):
    validate_roster(seed)
    require(type(restore_hp_and_volty) is bool, 'Invalid battle entry restore flag')
    out = copy.deepcopy(seed)
    hp = min(seed['max_hp_ceiling'], max(0, seed['max_hp_base'] + seed['max_hp_additive']))
    if out['current_hp'] == 0:
        out['current_hp'] = min(1, hp)
    if restore_hp_and_volty:
        out['current_hp'], out['volty'] = hp, 50
    return out


def effective_stats(definition):
    skills=definition.get('skills',[])
    out=calculate_stats(apply_skill_stat_effects(apply_equipment_stat_effects(definition['seed'], definition['equipment']),skills),
                        definition['equipment'], definition.get('active_effects', 0))
    out['skill_element_resistance_contributions']=[0]*5
    for s in skills:
        if s['effect']==0xc028:out['skill_element_resistance_contributions'][4]=signed_half(s['parameter'])
    return out


def serialize_catalog(definitions):
    require(0 < len(definitions) <= 304, 'Invalid stat catalog size')
    seen = set()
    lines = ['RADIATA_COMBAT_STATS_V2 ' + str(len(definitions))]
    for entry in definitions:
        actor = integer(entry['actor'], 1, 304, 'personal actor')
        require(actor not in seen, 'Duplicate combat stat actor')
        seen.add(actor)
        effective_stats(entry)
        r = entry['seed']
        fields = [actor, entry.get('active_effects', 0), r['current_hp'], r['max_hp_base'], r['max_hp_additive'], r['max_hp_ceiling'],
                  r['volty'], r['level'], r['defense_element'], r['packed_resistances'], int(r['use_innate_resistances'])]
        for pair in zip(r['base'], r['additive']):
            fields.extend(pair)
        fields.append(len(entry['equipment']))
        lines.append('actor ' + ' '.join(map(str, fields)))
        for e in entry['equipment']:
            fields = [e[n] for n in ('item', 'category', 'attack_bonus', 'defense_bonus', 'attack_element', 'defense_element',
                                     'weapon_float_c4', 'packed_resistances', 'effect', 'parameter')]
            lines.append('item ' + ' '.join(map(str, fields)))
        skills=entry.get('skills',[])
        lines.append('skills '+str(len(skills)))
        for s in skills:lines.append('skill '+' '.join(str(s[n]) for n in ('skill','tier','effect','parameter')))
    return '\n'.join(lines) + '\n'
