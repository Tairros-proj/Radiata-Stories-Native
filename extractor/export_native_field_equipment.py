"""Export status equipment, attack list and collapsed Volty panel.

Run after export_native_field_status.py. The extra texture bindings reference
the same logical UI directory as the party card. No console data is required
at runtime: names are ordinary UTF-8 labels and gear IDs use the item bank.
"""
import hashlib
import json
import struct

from export_native_field_status import (ART, BASE, INDEX, MODULE, SOURCE, bank,
                                        decode_plane, elements, images, member,
                                        motion, pages, party_members, personal_tables, require, strings, unpack_asset)
from export_native_field_notices import textures
from inventory_reader import items, roster
from field_event_reader import commands, source
from radiata_archive import members
from native_combat_stats import (equipment_stats, effective_stats, party_attributes, roster_stats,
                                 selected_skill_stats)


OUT = BASE/'status-right2'
PANELS = ((170, 20), (190, 37), (210, 10))


def check_layouts():
    _, base, data = next(x for x in images() if x[0] == '30')
    for address, layout in ((0x40089c, 170), (0x4008d8, 172),
                            (0x3fe64c, 190), (0x3fe690, 192),
                            (0x4016f8, 210), (0x40173c, 212)):
        word, = struct.unpack_from('<I', data, address-base)
        require(word in (0x24050000+layout, 0x24060000+layout), 'Changed Status track')
    labels = strings(5)
    require([labels[i] for i in (15, 17, 18)] ==
            ['Equipment', 'Attacks', 'Volty Attacks'], 'Changed Status headings')


def display_stats(raw, equipped):
    # 40257c, 4025b8 -> 31ab00, 31a9f0, 31a320 sum personal attributes
    # and worn weapon/armour bonuses. The battle DEF formula also counts
    # agility and luck; that derived value is not used by this menu.
    gear = [equipment_stats(items, item) for item in equipped]
    skills = unpack_asset(member(member(raw, 5, member(INDEX, 25)), 2))
    choice = selected_skill_stats(roster, 1, skills)
    result = effective_stats(dict(seed=roster_stats(roster, 1), equipment=gear, skills=choice))
    require(gear[0]['attack_bonus'] == 8 and gear[1]['defense_bonus'] == 9 and
            [(x['effect'], x['parameter']) for x in gear[2:]+choice] ==
            [(0x201c, 2), (0x2071, 5), (0xc020, 3)], 'Changed starting passives')
    values = (result['attack'], result['base_v']+gear[1]['defense_bonus'],
              result['base_d'], result['base_l'])
    require(values == (33, 39, 15, 35), 'Changed initial status')
    return ' '.join(map(str, values))


def companion_stats(actor, skills, equipped):
    """The pause screen sums personal attributes, not derived battle defense."""
    return ' '.join(map(str, party_attributes(actor, roster, items, skills, equipped)))


def companion_actions(raw):
    # A single 0FDC archive may contain several different characters.
    # The first section's owner is not a file-wide actor selector.
    records = {}
    for begin, end in members(raw, member(INDEX, 25)).values():
        if raw[begin:begin+4] != b'0FDC':
            continue
        pos = begin + 16
        for _ in range(raw[begin+8]):
            size, = struct.unpack_from('<H', raw, pos+22)
            require(24 <= size <= end-pos, 'Invalid companion combo section')
            row = raw[pos:pos+size]
            records.setdefault(int.from_bytes(row[:3], 'little'), []).append(row)
            pos += size
    return records


def companion_gear(actor, actions):
    _, skills, _, personal = personal_tables()
    equipped = [0]*4
    for item in personal[actor]:
        category = items[28*item+20] >> 4
        slot = category-1
        # The 4-line panel always keeps body and primary in their ordinary
        # slots. The last line shows the second accessory OR second hand.
        if category in (1,3) and equipped[slot]:
            slot = 3
        require(0 <= slot < 4 and not equipped[slot], 'Unexpected companion equipment slot')
        equipped[slot] = item
    # Unlike the leader's four editable weapon styles, companion records
    # carry an actor, costume group and a fixed list of action indices.
    armor = equipped[1]
    costume, = struct.unpack_from('<H', items, armor*28)
    record, = (row for row in actions[actor] if row[3] in (0, costume))
    text = dict(pages(unpack_asset(record[24:])))
    choices = [n for n in record[5:10] if n != 255]
    if not choices:
        # Standalone actions, e.g. a caster without a chain.
        choices = [i for i, cost in enumerate(record[10:20]) if cost != 255]
    require(len(choices) <= 5 and all(i < 10 and record[10+i] == 0 for i in choices),
            'Unknown companion attack costs')
    # Pure casters have no standard chain; after the ten chain entries
    # and Volty entry their first independent spell starts on RMF page 22.
    names = [''.join(t.get('text', '') for t in text[2*i]).strip() for i in (choices or [11])]
    require(all(names), 'Missing companion action name')
    return [' '.join(map(str, (actor, *equipped, 0, len(names), int(record[20] != 255)))),
            *('0 '+json.dumps(label, ensure_ascii=False) for label in names),
            companion_stats(actor, skills, personal[actor])]


def gear():
    # Follow the selected actor in the initial event, then the scripted
    # change of clothes in 500:5. Preserve accessory order.
    start = list(commands(source('e/800/2/0')))
    actor = 0
    equipped = []
    flags = {}
    for _, op, mode, _, words in start:
        if op == 0x15 and mode == 1:
            actor = words[0]
        if actor != 1:
            continue
        if op == 0x1a and mode == 2:
            equipped.append(words[0] & 65535)
        if op == 0x14 and words[0] == 0xf00 and words[1] >> 16 == 3:
            flags[words[1] & 65535] = words[2]
    require(equipped == [81, 338, 584, 586], 'Changed Jack equipment')
    swapped = [(op, words[1] & 65535) for _, op, mode, _, words in commands(source('e/500/5/0'))
               if op in (0x1a, 0x19) and mode == 3 and words[0] == 0x26ac]
    require(swapped[-2:] == [(0x1a, 339), (0x19, 338)], 'Changed clothing event')
    equipped[equipped.index(swapped[-1][1])] = swapped[-2][1]
    # 3fce70: the active weapon controls CP and selects one of four groups
    # of five four-bit selections via the main executable's flag table.
    bits, = struct.unpack_from('<H', items, equipped[0]*28+0x18)
    capacity, style = (bits >> 3) & 15, (bits >> 7) & 15
    require((capacity, style) == (4, 1), 'Changed Iron Edge')
    _, base, data = next(images())
    selectors = struct.unpack_from('<5H', data, 0x372680-base+10*(style-1))
    combo = [flags[n] for n in selectors]
    require(combo == [0, 1, 15, 15, 15], 'Changed Jack combo')
    combo = [n for n in combo if n != 15]
    # 3fcf80, 3fe41c: cost bytes are indexed directly, whereas RMF names
    # and descriptions are interleaved. 404338 skips the Volty tab for
    # actors with 0xff at +0x14, not for Jack.
    raw = (MODULE/'file-0206.bin').read_bytes()
    archive = member(raw, 9, member(INDEX, 25))
    require(archive[:4] == b'0FDC', 'Changed combo table')
    records = {}
    pos = 16
    for _ in range(archive[8]):
        actor, section = struct.unpack_from('<IB', archive, pos)
        size, = struct.unpack_from('<H', archive, pos+22)
        require(24 <= size <= len(archive)-pos and (actor, section) not in records,
                'Invalid combo section')
        records[actor, section] = archive[pos:pos+size]
        pos += size
    record = records[1, style]
    require(record[20] != 255, 'Changed Volty tab')
    text = dict(pages(unpack_asset(record[24:])))
    attacks = [(record[10+i], ''.join(t.get('text', '') for t in text[2*i]))
               for i in combo]
    require(attacks == [(1, 'Right Slash'), (1, 'Left Slash')], 'Changed combo actions')
    candidates = party_members()
    rows = [f'RADIATA_FIELD_GEAR_V2 {len(candidates)}',
            ' '.join(map(str, (1, *equipped, capacity, len(attacks), int(record[20] != 255)))),
            *(f'{cost} '+json.dumps(label, ensure_ascii=False) for cost, label in attacks),
            display_stats(raw, equipped)]
    actions = companion_actions(raw)
    for actor in candidates[1:]:
        rows.extend(companion_gear(actor, actions))
    # 3fe214 -> 3fcba0 -> 3255b0: index by weapon group, then action.
    # Each swing glyph is 32x32 at UV(160+32*index,224) in 189:36.
    _, base, data = next(x for x in images() if x[0] == '30')
    # 3fcf80: the active command offsets and the glyph selector are per
    # weapon group, not per actor. Keep the names and costs in the same
    # order as the motion selectors used by the combat handler.
    _, main_base, main = next(images())
    families = ['RADIATA_FIELD_ATTACKS_V2 4']
    for family in range(1, 5):
        keys = struct.unpack_from('<5H', main, 0x372680-main_base+10*(family-1))
        active = [flags[k] for k in keys if k and flags[k] != 15]
        require(0 < len(active) <= 5 and all(i < 10 for i in active), 'Invalid attack selectors')
        entry = records[1, family]
        messages = dict(pages(unpack_asset(entry[24:])))
        glyph_set = struct.unpack_from('<10I', data, 0x41aab0-base+40*(family-1))
        require(active==[0,1], 'Changed initial chain')
        families.append(f'{family} 10')
        for i in range(10):
            name = ''.join(t.get('text', '') for t in messages[2*i])
            require(name and glyph_set[i] < 11 and 0 < entry[10+i] <= 15, 'Invalid attack detail')
            families.append(f'{25+i} {entry[10+i]} {glyph_set[i]} '+json.dumps(name, ensure_ascii=False))
    glyphs = struct.unpack_from('<10I', data, 0x41aab0-base+40*(style-1))
    selected = [glyphs[i] for i in combo]
    require(selected == [5, 4], 'Changed opening swing glyphs')
    return rows, selected, families


def export():
    check_layouts()
    files = []
    catalog = []

    def path(name):
        p = OUT/name
        require(not p.exists() or p.stat().st_nlink == 1, 'Shared deployed file')
        p.parent.mkdir(parents=True, exist_ok=True)
        files.append(name)
        return p

    def write(key, lines):
        path(f'Config/field-status-{key}.txt').write_text('\n'.join(lines)+'\n', encoding='utf8')

    rows, glyphs, families = gear()
    write('gear', rows)
    write('attacks', families)
    icons = next(image for name, image in textures() if name == 'items-0')
    for i, index in enumerate(glyphs):
        filename = ART+f'swing-{i}.png'
        u = 160+32*index
        image = icons.crop((u, 224, u+32, 256))
        require(image.getbbox() is not None, 'Empty swing icon')
        image.save(path(filename))
        catalog.append(f'status/swing-{i} "{filename}" straight')
    group = bank(5)
    art = unpack_asset(member((SOURCE/'file-0189.bin').read_bytes(), 35, member(INDEX, 11)))
    result = [f'RADIATA_FIELD_MENU_HUD_V1 {len(PANELS)}']
    for panel, count in PANELS:
        track = motion(group, panel, count)
        result.append(f'{panel} {count} {len(track)}')
        result.extend(f'{x} {y}' for x, y in track)
        # 190 key 4 is not present at tick 0, but the source translation
        # moves all 37 slots. Keep the hole to preserve original indices.
        slots = [i for i in range(count) if (panel, i) != (190, 4)]
        rows = dict(zip(slots, list(elements(group, panel, len(slots), slots))))
        for i in range(count):
            if i not in rows:
                result.append('- 0 0 1 1 1 1 0 0 0 0')
                continue
            x, y, w, h, sx, sy, rgba, u, v, image, plane, clut, turn = rows[i]
            require(not turn and plane in (36, 44), 'Changed status panel transform')
            key = '-'
            if plane == 44:
                key = {(0, 0, 4): 'status/panel-4',
                       (256, 210, 2): 'status/panel-252-1',
                       (256, 160, 2): 'status/panel-512-23'}.get((u, v, clut))
                if key is None:
                    name = {(190, 6): 'bracket', (210, 5): 'volty-1', (210, 9): 'volty-2'}[panel, i]
                    require(image == 11, 'Changed status atlas')
                    filename = ART+name+'.png'
                    texture = decode_plane(art, 4, clut)
                    require(u+w <= texture.width and v+h <= texture.height, 'Invalid status crop')
                    # The retail English atlas leaves slot 190/6 (the
                    # stretched combo bracket) transparent. Preserve that.
                    texture = texture.crop((u, v, u+w, v+h))
                    require((texture.getbbox() is None) == (name == 'bracket'),
                            'Unexpected status glyph coverage')
                    texture.save(path(filename))
                    key = 'status/'+name
                    catalog.append(f'{key} "{filename}" straight')
            x -= track[0][0]
            y -= track[0][1]
            result.append(key+' '+' '.join(f'{t:.7g}' for t in (x, y, w, h, sx, sy, *rgba)))
    shared = (BASE/'status/Config/field-status-textures.txt').read_text().splitlines()[2:]
    referenced = {row.split()[0] for row in result if row.startswith('status/panel-')}
    require(referenced == {'status/panel-4', 'status/panel-252-1', 'status/panel-512-23'},
            'Changed shared status panels')
    catalog.extend(row for row in shared if row.split()[0] in referenced)
    require(len(catalog) == 8, 'Missing shared status art')
    write('right', result)
    write('right-textures', ['RADIATA_TEXTURES_V2', str(len(catalog)), *catalog])
    manifest = OUT/'manifest.json'
    require(not manifest.exists() or manifest.stat().st_nlink == 1, 'Shared manifest')
    manifest.write_text(json.dumps(dict(files=files, paf_sha256=hashlib.sha256(group).hexdigest()),
                                   indent=2)+'\n')
    print(len(files), 'files;', len(catalog), 'texture bindings')
