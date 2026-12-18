"""Trace the first meeting's battle-menu dispatch. Read-only, no staged assets.

The arena is shared, but the event selects a different script bank. Decode
only the plain choice packets; illustrated pages and lesson programs remain
owned by their original tasks, not flattened into a sequence of text.
"""
import argparse
from pathlib import Path
import struct

from field_event_reader import commands
from iso_dialogue import events, packet, trainee_commands
from iso_meeting_script import first_visit
from iso_source import Disc
from native_combat_assets import battle_setup, battle_character
from native_combat_placement import spawn_point
from native_dialogue_assets import alphabet
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


def plain_packet(raw, index, letters):
    require(len(raw) >= 24 and raw[:4] == b'RMF1', 'Missing menu text')
    version, tiles, end, count, tile_end = struct.unpack_from('<5I', raw, 4)
    require(version == 206 and tile_end == end + tiles <= len(raw)
            and 0 <= index < count <= 65536 and 24 + 4 * count <= end, 'Invalid RMF menu')
    offsets = (*struct.unpack_from(f'<{count}I', raw, 24), end)
    start, stop = offsets[index:index+2]
    require(24 + count * 4 <= start <= stop - 8 and stop <= end and not ((start|stop) & 3),
            'Invalid choice packet')
    budget, speakers = struct.unpack_from('<II', raw, start)
    pos = start + 8 + 4 * speakers
    require(speakers <= 10 and pos < stop, 'Bad choice speakers')
    chars = []
    for at in range(pos, stop, 2):
        word, = struct.unpack_from('<H', raw, at)
        if not word:
            require(not any(raw[at:stop]) and budget >= 0, 'Trailing choice text')
            return ''.join(chars)
        if word in (1, 10):
            chars.append(' ' if word == 1 else '\n')
            continue
        glyph = (word & 255) - 16 + (word >> 8) * 240
        require(word & 255 >= 16 and glyph < len(letters), 'Not a plain menu packet')
        budget -= 1
        chars.append(letters[glyph])
    raise ValueError('Unterminated menu')


def target(pc, args):
    offset = args[0] & 0xffffff
    if offset & 0x800000:
        offset -= 0x1000000
    return pc + 4 * (1 + len(args) + offset)


def dispatch(program, bank):
    """Resolve selector -> completion bit -> called task and its return."""
    windows = [(pc, w) for pc,(op,flags,w) in program.items()
               if (op, flags) == (0x1b, 1) and len(w) == 9 and w[0] == 0x70009]
    require(len(windows) == 2, 'Expected selection and confirmation')
    (menu, choice), (confirm, prompt) = windows
    require((choice[1]&65535) == (prompt[1]&65535) == 2, 'External choice text')
    result = []
    quit_at = None
    for pc, (op, flags, w) in program.items():
        if not menu < pc < confirm or (op, flags) != (2, 0):
            continue
        if len(w) == 1 and result:
            quit_at = target(pc,w)
            break
        if len(w) != 3 or w[0]>>24 != 2:
            continue
        slot = w[2]
        require(w[1] == 1001 and slot == len(result)+1, 'Unordered menu branches')
        to = target(pc, w)
        require(program.get(to) == (0x14, 0, [0xf17, 1002, 1 << (slot-1)]),
                'Unresolved lesson completion mask')
        call = program.get(to+16)
        require(call and call[:2] == (4, 129) and len(call[2]) == 1
                and call[2][0] in bank, 'Unresolved lesson task')
        back = program.get(to+24)
        require(back and back[:2] == (2, 0) and len(back[2]) == 1
                and target(to+24,back[2]) == menu-8, 'Lesson did not return to menu')
        result.append((call[2][0], 1 << (slot-1)))
    require(result and program.get(menu-8) == (0x1b,0,[0x10009]), 'Missing menu open')
    quit_test = program.get(quit_at)
    require(quit_test and quit_test[:2] == (2,0) and
            quit_test[2][1:] == [1002, (1 << len(result))-1], 'Unexpected tutorial exit test')
    require(program.get(confirm+96, ())[:2] == (2,0), 'Missing quit branch')
    cancel = program[confirm+96][2]
    require(cancel[0]>>24 == 0x82 and cancel[1:] == [1001,1] and target(confirm+96,cancel) == menu-8,
            'Unresolved confirmation return')
    return result, choice[1]>>16, prompt[1]>>16


def inspect(disc):
    index = disc.resource(5)
    letters = alphabet(disc.resource(26))
    evd, _ = packet(events(disc, index), 7, letters)
    rows = first_visit(trainee_commands(evd))
    setup, = [battle_setup(c) for c in rows if c['opcode'] == 0x16]
    transitions = [c for c in rows if c['opcode'] == 10 and c['flags'] == 6]
    require(len(transitions) == 1 and not transitions[0]['operands'], 'Missing training handoff')
    fighters = [battle_character(c) for c in rows if c['opcode'] == 0x17]
    points = unpack_asset(member(disc.resource(206 + setup['map']), 5))
    spawns = {c['actor']: spawn_point(points, c['entry_half0']) for c in fighters}
    require(len(spawns) == len(fighters), 'Duplicate training placement')
    start, end = members(range(disc.size(187)), member(index, 9))[setup['battle_script']]
    bank = unpack_asset(disc.resource(187, start, end-start))
    programs = {}
    for slot in members(bank):
        group = unpack_asset(member(bank, slot))
        source = unpack_asset(member(group, 0))
        require(source[:4] == b'EVD\1', 'Missing training task')
        programs[slot] = {pc:(op,flag,words) for pc,op,flag,_,words in commands(source)}
    rmf = member(unpack_asset(member(bank,1)),1)
    actions, menu, prompt = dispatch(programs[1], programs)
    def choice(i):
        return (plain_packet(rmf, i, letters).strip(), plain_packet(rmf, i+1, letters).splitlines())
    question, options = choice(menu)
    confirm, replies = choice(prompt)
    require(len(options) == len(actions)+1 and len(replies) == 2, 'Missing menu labels')
    return dict(setup=setup, fighters=fighters, spawns=spawns, tasks=programs, question=question,
                options=options, actions=actions, confirm=confirm, replies=replies)
