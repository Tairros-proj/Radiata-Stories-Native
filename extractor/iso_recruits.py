"""Resolve combat-ready friends directly from the US personal records.

The Friends book selector (3ab520) uses community at +0x55. This is *not*
the current unlock flag at +0x11. Reading it must not change story state.
"""
import struct

from native_actor_assets import character_descriptor
from native_combat_motion_selection import tagged_motion_slot
from native_equipment_assets import bootstrap_equipment, item_visual
from native_scene_assets import require
from radiata_archive import member, unpack_asset


# The odd rig of these actor pairs has no flag-32 combat hit owner.
# Its paired even model supplies the target and uses the same BCB slot.
BATTLE_PAIR = frozenset((74,137,140,205,206,213,214,233,297,301))


def roster(src):
    return roster_from_personal(unpack_asset(src.read(18)))


def roster_from_personal(personal):
    from iso_scenes import ROAD_ROSTER
    require(len(personal) == 305*572, 'Unexpected personal record layout')
    ids = [a for a in range(305) if personal[572*a+0x55]]
    active = dict(ROAD_ROSTER)
    require(len(ids)==177 and 0 not in ids and active.keys() <= set(ids),
            'Incomplete friend book table')
    return (*ROAD_ROSTER, *((a,2 if a in BATTLE_PAIR else 1) for a in ids if a not in active))


def equipment(src, actor):
    # 800/2 contexts include a high-word qualifier for the three thieves
    # and Valkyrie. Keep their own unconditional gear prefix (0x15), not
    # their conditional inventory or the preceding actor's equipment.
    commands = src.bootstrap
    if actor in (83,84,85,238,202):
        commands = list(commands)
        start, = (i for i,c in enumerate(commands) if c['opcode']==0x15 and
                  c['flags']==1 and c['operands'][0]&0xffff==actor)
        word, = commands[start]['operands']
        require(word>>16 == (0 if actor==202 else 203 if actor==238 else 204),
                'Unexpected personal bootstrap qualifier')
        commands[start] = dict(commands[start],operands=[actor])
        if actor==202:
            # Gob's third item is equipped before the immediately adjacent
            # grant. Require the exact pair before normalizing this prefix.
            i = start+5
            require([(r['opcode'],r['flags'],r['operands']) for r in commands[i:i+2]]
                    == [(26,2,[0x10249]),(25,0,[0x10249])], 'Unexpected pending accessory')
            commands[i],commands[i+1] = commands[i+1],commands[i]
    return tuple(r['item'] for r in bootstrap_equipment(commands,actor)['items'])


def weapons(src):
    from iso_mission_visual import road_weapons
    from iso_scenes import ROAD_ROSTER
    items = unpack_asset(src.read(23))
    gear = {a:[v] for a,v in road_weapons(src).items()}
    for a,_ in roster(src)[len(ROAD_ROSTER):]:
        gear[a] = [item_visual(items,n) for n in equipment(src,a) if items[n*28+20]>>4==1]
    return gear


def fighters(src):
    from iso_mission_visual import road_fighters
    from iso_scenes import ROAD_ROSTER
    items = unpack_asset(src.read(23))
    gear = weapons(src)
    result = list(road_fighters(src)[:len(ROAD_ROSTER)])
    families = {}
    for actor,model in roster(src)[len(ROAD_ROSTER):]:
        family,local = character_descriptor(actor)
        if family not in families:
            families[family] = unpack_asset(member(src.index,family))
        descriptor = member(families[family],local*10+4)
        weapon = 0
        if gear.get(actor):
            weapon = (struct.unpack_from('<H',items,28*gear[actor][0]['item']+24)[0] >> 7) & 15
        slot = tagged_motion_slot(descriptor,model=model,weapon_class=weapon)
        result.append((actor,model,slot))
    return tuple(result)


def attack_clips(page,bank):
    """Primary selector 108 and the first equipped continuation.

    Base fighter rows carry a pair of ordinary motions for compatibility.
    Full dispatch (including auxiliary controllers) uses move_set() and
    the action program; never infer the complete roster from this pair.
    """
    from native_combat_action_profile import action_profile
    defaults = page['default_actions']
    profile = action_profile(page['actions'], defaults)
    ordinary = [r['source_action'] for r in profile['entries'] if r['category'] in (0,1)]
    require(ordinary and ordinary[0] in (14,25,26), 'Missing primary companion strike')
    opener = ordinary[0]
    if len(ordinary)>1 and opener==25:
        from native_combat_motion_events import motion_combat_commands
        commands = motion_combat_commands(unpack_asset(member(bank,2*opener+1)))['commands']
        if not any(r['opcode'] in (0xa0,0x20) for r in commands):
            require(ordinary[1]==26 and any(r['opcode']==4 for r in commands),
                    'Unknown auxiliary action')
            opener = ordinary[1]
    if defaults[1] == 255:
        return (opener,)
    require(defaults[:2] == [0,1] and opener==25, 'Changed first equipped link')
    return opener,26


def move_set(page):
    """Physical motions, including linked attacks but excluding unbound slots.

    AP-T0 selector 108 filters the *opener*, not its continuation chain.
    Types 6/7 use shared preparation/release (13,14) even for variants 33/34.
    """
    from native_combat_action_profile import action_profile
    entries = action_profile(page['actions'], page['default_actions'])['entries']
    kinds = {e['source_action']: e['category'] for e in entries}
    for cmd in page['default_actions'][1:]:
        if cmd == 255:
            break
        kinds[25+cmd] = 6
    if any(e['source_action_type']==0 and
           any(code&4095==0x53 for code,_ in a['parameters'][0]['effect_pairs'])
           for e in entries for a in page['actions'] if a['action']==e['source_action']):
        for a in page['actions']:
            if a['parameters'] and any(code&4095==0x53 for code,_ in a['parameters'][0]['effect_pairs']):
                kinds[a['action']+1]=6
    return kinds


def profiles(src):
    """One technique-page dispatch per new ally (not per enemy instance)."""
    from iso_scenes import ROAD_ROSTER
    from native_combat_techniques import techniques
    catalog = unpack_asset(src.read(183))
    for actor,model,slot in fighters(src)[len(ROAD_ROSTER):]:
        pages = techniques(unpack_asset(member(catalog,actor)))['sections']
        page, = (p for p in pages if all(x in (0,y) for x,y in
                 zip(p['selectors'],(0,model if model&1 else model-1,0))))
        bank = src.component(actor,3,slot)
        yield actor,model,slot,page,bank,attack_clips(page,bank)
