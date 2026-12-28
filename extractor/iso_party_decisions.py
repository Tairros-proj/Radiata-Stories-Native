"""Project companion range rolls and support selectors from the US behavior banks.

V2 keeps the opener, optional second link and post-attack timer; each HP
band now also owns its state-zero idle/pursuit timing, post-strike motion
and roll intervals.
Distance and roll intervals are half-open. A timer pair is either a random
[min,max) interval or a fixed duration if equal. The attack's extra operands
are the caster's pre-strike withdrawal (gap,timeout), NOT its recovery.
Conditional utility/guard lanes remain distinct from ordinary attacks.
V3 adds self/ally healing, including the separate targeted order predicates.
The appended duel section uses the same behavior parser, but an independent
enemy roster, equipped motion bank, and lists of playable selector actions.
Does not execute the player order menu, curative status or guard-counter hooks.
"""
import struct

import iso_recruits
from native_combat_action_profile import action_profile, selection_key
from native_combat_behavior import behavior
from native_combat_motion_events import motion_combat_commands
from native_combat_strike import strike_schedule
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset


SELF, NONE = 0xfffffffe, 0xffffffff
G0, G1, G2, TIMER, SHARED = 0xff0001, 0xff0101, 0xff0201, 0xff0002, 0xff0004
RESULT, C0, C1, C2 = 0xff0005, 0xff0006, 0xff0106, 0xff0206
NE, LE, LT, GE, GT = (n << 24 for n in range(1, 6))
TARGET = 0xfffffffd
ATTACK, GUARD, RETREAT, UTILITY, CHECK_GUARD = range(1, 6)
STOP, RESET, NEXT = (0, 0, []), (1, 0, []), (2, 0, [])
FACE = (0x2006, 7, [0, TARGET])
LOCK = (0x200b, 0, [SHARED])
TIMER_RESULT = (0x1000, 0, [TIMER, RESULT])


def _timer(row):
    op, flags, bounds = row
    require((op, flags) == (6, 0) and len(bounds) == 2 and 0 <= bounds[0] < bounds[1] <= 3600,
            'Changed companion random timer')
    return tuple(bounds)


def _move(away):
    return (0x2001, 381, [0, 0x3f800000, 0x43340000 if away else 0, TARGET, 3])


def _movement(rows, index, group):
    """The decision hook is active DURING this wait and movement."""
    steps = group['states'][0]['steps']
    require(len(steps) == 5, 'Changed party movement state')
    _, idle, gate, move, finish = (index[s] for s in steps)
    away = rows[idle+1] == FACE
    i = idle+1+int(away)
    require(rows[idle] == (0x2000, 0, []) and rows[i+1:i+4] == [TIMER_RESULT, NEXT, STOP]
            and rows[gate:gate+4] == [(0x1007, 1, [LE|C0, TIMER, 0]),
                (0x1009, 4, [gate+3, C0]), (3, 0, [3]), STOP], 'Changed party movement wait')
    wait = _timer(rows[i])
    distance = 0
    if away:
        distance = rows[move+5][2][-1]
        require(0 < distance < 65536 and rows[move:move+8] == [
            (0x2018, 1, [SELF]), (0x1007, 1, [LE|C0, RESULT+512, 1]),
            (0x1009, 4, [move+4, C0]), RESET, (0x201b, 1, [TARGET]),
            (0x1007, 1, [GT|C0, RESULT, distance]), (0x1009, 4, [move+8, C0]), RESET]
            and rows[finish:finish+7] == [(0x201b, 1, [TARGET]),
            (0x1007, 1, [GT|C0, RESULT, distance]), (0x1007, 1, [LE|C1, TIMER, 0]),
            (0x1006, 0, [C0, C1]), (0x1009, 4, [finish+6, C0]), RESET, STOP],
            'Changed critical companion retreat')
        move += 8
    else:
        require(rows[move:move+10] == [(0x200c, 1, [SELF]), (0x1007, 1, [C0, RESULT, NONE]),
            (0x1009, 4, [move+10, C0]), (0x201f, 21, [15, 0, 0]),
            (0x201f, 21, [0x10010, 0, 0]), (0x201f, 21, [0x10000, 0, 0]),
            (0x1007, 1, [C0, RESULT, NONE]), (0x1009, 4, [move+9, C0]), RESET,
            (0x200b, 0, [RESULT])] and rows[finish:finish+4] == [
            (0x1007, 1, [LE|C0, TIMER, 0]), (0x1009, 4, [finish+3, C0]), RESET, STOP],
            'Changed companion pursuit')
        move += 10
    ticks = rows[move+1][2][-1]
    require(0 < ticks <= 3600 and rows[move:move+4] == [
        _move(away), (0x1000, 1, [TIMER, ticks]), NEXT, STOP], 'Changed movement timer')
    return (*wait, ticks, distance)


def _guard(rows, index, group, destination):
    op, flags, args = destination
    require((op,flags) == (4,0) and args[0]&65535 == group['index']
            and args[0]>>16 < len(group['states']), 'Unknown companion guard state')
    state = group['states'][args[0]>>16]
    if not any(state['hooks']) and len(state['steps'])==2:
        begin,end=(index[k] for k in state['steps'])
        require(rows[begin:begin+4]==[(0x2000,0,[]),(0x1000,0,[TIMER,G0]),NEXT,STOP]
                and rows[end:end+4]==[(0x1007,1,[LE|C0,TIMER,0]),(0x1009,4,[end+3,C0]),RESET,STOP],
                'Changed timed idle wait')
        return 6
    require(all(k in index for k in state['hooks']), 'Missing guard entry, update or exit')
    start, update, end = (index[k] for k in state['hooks'])
    require(rows[start:start+4] == [(0x200f, 1, [1]), FACE, (0x1000, 0, [TIMER, G0]), STOP]
            and rows[update:update+4] == [(0x1007, 1, [LE|C0, TIMER, 0]),
                (0x1009, 4, [update+3, C0]), RESET, STOP]
            and rows[end:end+3] == [(0x200f, 1, [0]), (0x2000, 0, []), STOP],
            'Changed companion guard hooks')
    return GUARD


def _integral_float(bits):
    value, = struct.unpack('<f', struct.pack('<I', bits))
    require(0 < value < 65536 and value.is_integer(), 'Invalid companion state operand')
    return int(value)


def _attack_withdrawal(rows, index, group, state, strike):
    if state == strike:
        return (0, 0)
    require(state < len(group['states']), 'Unbound companion attack')
    indirect = group['states'][state]
    require(len(indirect['steps']) == 1 and indirect['hooks'][0] in index, 'Unknown indirect attack state')
    begin, step = index[indirect['hooks'][0]], index[indirect['steps'][0]]
    require(rows[begin] == _move(True) and rows[begin+1][:2] == (0x1000, 3)
            and rows[begin+1][2][0] == TIMER and rows[begin+2] == STOP
            and rows[step] == (0x201b, 1, [TARGET]) and rows[step+1][:2] == (0x1007, 3)
            and rows[step+1][2][:2] == [GT|C0, RESULT] and rows[step+2:step+7] == [
                (0x1007, 1, [LE|C1, TIMER, 0]), (0x1006, 0, [C0, C1]),
                (0x1009, 4, [step+6, C0]), (4, 0, [group['index'] | strike<<16]), STOP],
            'Changed caster withdrawal')
    return _integral_float(rows[step+1][2][-1]), _integral_float(rows[begin+1][2][-1])


def _ranges(rows, i, lhs, dest):
    """Read contiguous [lower,upper) branches, preserving their destinations."""
    out = []
    while rows[i][:2] == (0x1007, 1):
        lo, hi = rows[i][2][-1], rows[i+1][2][-1]
        require(rows[i:i+3] == [(0x1007, 1, [GE|dest, lhs, lo]),
                                (0x1007, 1, [LT|(dest+256), lhs, hi]),
                                (0x1005, 0, [dest, dest+256])] and
                (lo^0x80000000) < (hi^0x80000000) and
                rows[i+3][:2] == (0x1009, 0) and rows[i+3][2][1] == dest,
                'Changed party behavior range')
        out.append((lo, hi, rows[i+3][2][0]))
        i += 4
    return out


def _bands(rows, start):
    # Program selector: no active order, no status override (mask 0x100).
    # Subtraction by one maps the integer health bands to inclusive 1..100.
    i = start
    if rows[i]==(0x2016,5,[27,SELF]):
        # Some recruits check an active personal command before the
        # ordinary no-order selector. Follow the false branch only.
        require(rows[i+1:i+3]==[(0x1000,0,[SHARED,RESULT]),(0x1007,1,[NE|C0,RESULT,0])]
                and rows[i+3][:2]==(0x1009,4), 'Changed personal command branch')
        i = rows[i+3][2][0]
        if rows[i][:2] == (0x1007,1) and rows[i][2][:2]==[C0,SHARED]:
            while rows[i][:2] == (0x1007,1) and rows[i][2][:2]==[C0,SHARED]:
                require(rows[i+1][:2]==(0x1009,0), 'Changed personal command case')
                i += 2
            require(rows[i][:2]==(0x1009,1) and rows[i][2][1]==1, 'Changed personal command exit')
            i = rows[i][2][0]
    require(rows[i:i+6] == [
        (0x2020, 1, [SELF]), (0x14, 0, [RESULT]), (0x1007, 1, [GT|C0, RESULT, 0]),
        (0x1009, 4, [i+6, C0]), (0x1002, 1, [RESULT, 1]), (5, 4, [0, RESULT, 0])],
        'Unknown party order selector')
    i += 6
    if rows[i:i+2] == [(4,0,[7]),STOP]:
        return [(1,100,7)]
    if rows[i] == (0x2016,5,[2,SELF]):
        require(rows[i:i+5] == [
        (0x2016, 5, [2, SELF]), (0x1000, 0, [C0, RESULT]), (0x1005, 1, [C0, 256]),
        (0x1009, 4, [i+5, C0]), (4, 0, [4])], 'Unknown status override')
        i += 5
    require(rows[i:i+3] == [(0x2016, 5, [0, SELF]),
        (0x1000, 0, [C0, RESULT]), (0x1002, 1, [C0, 1])], 'Unknown party group selector')
    result = []
    for lo, hi, to in sorted(_ranges(rows, i+3, C0, C1)):
        op, flags, words = rows[to]
        require((op, flags) == (4, 0) and words[0] < 65536 and
                lo == (result[-1][1] if result else 0), 'Ambiguous party health group')
        result.append((lo+1, hi, words[0]))
    require(result and result[-1][1] == 100, 'Incomplete party health policy')
    return result


def _distances(rows, start, availability):
    i = start
    require(rows[i:i+8] == [
        (0x201f, 21, [15, 0, 0]), (0x201f, 21, [0x10006, 0, 0]),
        (0x1007, 1, [C0, RESULT, NONE]), (0x1009, 4, [i+5, C0]), (0, 0, []),
        (0x1000, 0, [SHARED, RESULT]), (0x2016, 5, [6, SELF]),
        (0x1007, 1, [C0, RESULT, 0])] and rows[i+8][:2] == (0x1009, 4)
        and rows[i+8][2][1] == C0 and availability in (0, 1, 2), 'Changed party attack query')
    i = rows[i+8][2][0] if availability else i+9
    require(rows[i] == (0x201b, 0, [SHARED]), 'Missing party surface gap')
    if rows[i+1] in ((0x1007, 1, [LT|C0, RESULT, 400]),(0x1007, 1, [LT|C0, RESULT, 800])):
        require(rows[i+2][:2] == (0x1009, 4) and rows[i+2][2][1] == C0, 'Unknown close range gate')
        return [(0, rows[i+1][2][-1], i+3)]
    ranges = _ranges(rows, i+1, RESULT, C0)
    require([(a,b) for a,b,_ in ranges[:2]] == [(0,400), (400,800)], 'Changed attack ranges')
    if availability:
        # Outside the caster roll ranges: property 10 gates selector 104;
        # do not silently promote this to a normal 108 opener.
        require(len(ranges) == 3 and ranges[2][:2] == (0x80000000,0x7fffffff),
                'Unknown companion caster range')
        j = ranges[2][2]
        require(rows[j:j+6] == [(0x2016,5,[10,SELF]), (0x1007,1,[C0,RESULT,1]),
            (0x1009,4,[j+7,C0]), LOCK, (0x1000,1,[G0,104]), (0x1000,1,[G1,0])],
            'Changed caster range fallback')
    else:
        require(len(ranges) == 2, 'Unknown melee pursuit range')
    return ranges[:2]


def _rolls(rows, roll):
    require(rows[roll] == (6, 0, [0, 100]), 'Unexpected party action roll')
    ranges = _ranges(rows, roll+1, RESULT, C0)
    require(ranges and ranges[0][0] == 0 and ranges[-1][1] == 100 and
            all(a[1] == b[0] for a,b in zip(ranges, ranges[1:])), 'Partial attack roll')
    return ranges


def _ordinary(rows, start, availability, group):
    """Follow the melee or ranged decision to selector 108, not a guard wait."""
    choices = set()
    for lo, _, roll in _distances(rows, start, availability):
        if group == 4 and lo:
            continue  # No ordinary attack in the far critical caster roll.
        leaves = [j for _,_,j in _rolls(rows, roll) if
                  rows[j:j+2] == [(0x200b, 0, [SHARED]), (0x1000, 1, [G0, 108])]]
        require(len(leaves) == 1, 'No unique ordinary attack branch')
        j = leaves[0]+2
        wait = 0
        if rows[j] == (0x1000, 1, [G1, 4]):
            wait = rows[j+1][2][-1]
            require(rows[j+1:j+3] == [(6, 0, [0, wait]), (0x1000, 0, [G2, RESULT])]
                    and 0 < wait <= 65535, 'Changed ranged attack wait')
            j += 2
        else:
            require(rows[j] == (0x1000, 1, [G1, 1]), 'Unknown attack flags')
        op, flags, words = rows[j+1]
        require((op,flags) == (4,0) and words[0]&65535 == group, 'Unresolved attack state')
        choices.add((words[0]>>16, wait))
    require(len({w for _,w in choices}) == 1, 'Range-dependent recovery needs separate profiles')
    return choices


def _critical(rows, index, group, j, distance, timeout):
    """A lone ally gets the property-11 guard check instead of withdrawal."""
    state = group['states'][2]
    begin, end = (index[x] for x in state['steps'])
    require(rows[begin] == (0x200f,1,[1]) and rows[begin+2:begin+5] == [TIMER_RESULT, NEXT, STOP]
            and rows[end:end+3] == [(0x1007,1,[LE|C0,TIMER,0]), (0x1009,4,[end+3,C0]), RESET]
            and rows[index[state['hooks'][2]]+1] == (0x200f,1,[0]),
            'Changed critical guard state')
    wait = _timer(rows[begin+1])
    withdraw = rows[j] == (0x2018,1,[SELF])
    k = j+3 if withdraw else j
    require(rows[k:k+5] == [(0x2016,5,[11,SELF]), (0x1007,1,[C0,RESULT,1]),
            (0x1009,4,[k+5,C0]), LOCK, (4,0,[0x20000|group['index']])],
            'Changed companion guard condition')
    if not withdraw:
        return (CHECK_GUARD, *wait), 0
    state = group['states'][1]
    begin, end = index[state['hooks'][0]], index[state['steps'][0]]
    require(rows[j+1:j+3] == [(0x1007,1,[LE|C0,RESULT+512,1]), (0x1009,4,[j+9,C0])]
            and rows[j+8:j+12] == [(0x1009,1,[j+12,1]), (0x1000,1,[G0,distance]),
                LOCK, (4,0,[0x10000|group['index']])]
            and rows[begin:begin+3] == [_move(True), (0x1000,1,[TIMER,timeout]), STOP]
            and rows[end:end+5] == [(0x201b,1,[TARGET]), (0x1007,0,[LT|C0,G0,RESULT]),
                (0x1007,1,[LE|C1,TIMER,0]), (0x1006,0,[C0,C1]), (0x1009,4,[end+7,C0])]
            and rows[end+5][:2] == (0x1000,1) and rows[end+5][2][0] == G0,
            'Changed companion retreat or fallback')
    _guard(rows, index, group, rows[end+6])
    return (RETREAT, distance, timeout), rows[end+5][2][1]


def _return_motion(rows, index, strike, flags, bank):
    """Step 8 requests BCB 2009 on flag 1; this is NOT a generic cooldown.

    Action+308 dispatch (US 398d84 -> 392c20) checks permission for state 6
    and presence of motion 10 (392c54). Like combat_actions.cpp, retain the
    request separately from live animation admission and completion.
    """
    ready, start, end = (index[x] for x in strike['steps'][7:10])
    require(rows[ready:ready+8] == [
        (0x2015,1,[SELF]), (0x1007,1,[C0,RESULT,6]), (0x1007,1,[C1,RESULT,7]),
        (0x1006,0,[C0,C1]), (0x1009,4,[ready+6,C0]), STOP, NEXT, STOP]
        and rows[start:start+6] == [(0x1000,0,[C0,G1]), (0x1005,1,[C0,1]),
            (0x1009,4,[start+4,C0]), (0x2009,0,[]), NEXT, STOP]
        and rows[end:end+4] == [(0x2015,1,[SELF]), (0x1007,1,[C0,RESULT,3]),
            (0x1009,4,[end+4,C0]), STOP], 'Changed companion return action')
    if not flags & 1:
        return 0
    require(20 in members(bank), 'Missing companion return motion')
    return 10


def _policy(rows, index, group, availability, bank):
    """Retain every destination, including unavailable selector 103 rolls."""
    movement = _movement(rows, index, group)
    attack, = (s for s in group['states'] if len(s['steps']) == 11)
    strike = attack['index']
    flags = set()
    retreat_guard = 0
    lanes = []
    start = index[group['states'][0]['hooks'][1]]
    for near, far, roll in _distances(rows, start, availability):
        rolls = _rolls(rows, roll)
        fallback = rows[roll+1+4*len(rolls)]
        end = fallback[2][0]
        require(fallback == (0x1009,1,[end,1]) and end-rolls[-1][2] in (4,6),
                'Unknown party roll fallback')
        for low, high, j in rolls:
            if rows[j:j+2] == [LOCK, (0x1000,1,[G0,108])]:
                # _ordinary validates the selector, flags and post-wait.
                require(not (near and group['index']==4), 'Changed far critical attack')
                flags.add(rows[j+2][2][1])
                k = j+5 if rows[j+2] == (0x1000,1,[G1,4]) else j+3
                action = (ATTACK, *_attack_withdrawal(rows, index, group, rows[k][2][0]>>16, strike))
            elif rows[j] == LOCK or rows[j][:2]==(6,0):
                if rows[j][:2]==(6,0):
                    j -= 1       # the guard-only roll does not lock a target
                if rows[j+1][:2] == (6,0):
                    delay = _timer(rows[j+1])
                    require(rows[j+2] == (0x1000,0,[G0,RESULT]), 'Changed companion wait register')
                    k = j+3
                else:
                    require(rows[j+1][:2] == (0x1000,1) and rows[j+1][2][0] == G0
                            and 0 < rows[j+1][2][1] <= 3600, 'Unknown fixed guard duration')
                    delay = (rows[j+1][2][1],)*2
                    k = j+2
                action = (_guard(rows, index, group, rows[k]), *delay)
            elif rows[j] == (0x2016,5,[7,SELF]):
                # Property 7 is checked against the equipped utility list
                # by the runtime at the selector, not inferred from names.
                require(j+6 == end and rows[j+1:end] == [(0x1007,1,[C0,RESULT,1]),
                    (0x1009,4,[end,C0]), (0x1000,1,[G0,103]), (0x1000,1,[G1,0]),
                    (4,0,[group['index']|strike<<16])], 'Changed companion utility check')
                action, k = (UTILITY, 0, 0), end-1
            else:
                require(movement[3], 'Unknown companion roll branch')
                action, after = _critical(rows, index, group, j, movement[3], movement[2])
                if action[0] == RETREAT:
                    require(0 < after <= 3600 and retreat_guard in (0, after), 'Changed retreat guard')
                    retreat_guard = after
                k = j+(11 if after else 4)
            require(k+1 == end or rows[k+1] == (0x1009,1,[end,1]), 'Changed party roll exit')
            lanes.append((near, far, low, high, *action))
    require(bool(movement[3]) == bool(retreat_guard), 'Missing companion retreat')
    require(len(flags)==1 and flags <= {1,4}, 'Range-dependent return needs distinct profiles')
    motion = _return_motion(rows, index, attack, flags.pop(), bank)
    return (*movement, retreat_guard, motion), lanes


def _combo(rows, index, group, availability):
    states = group['states']
    choices = (_ordinary(rows, index[states[0]['hooks'][1]], availability, group['index'])
               if states[0]['hooks'][1] else {(1,0)})
    strike, = (s for s in states if len(s['steps']) == 11)
    for state, wait in choices:
        if state != strike['index']:
            # A close caster first waits for distance or an expired timer.
            require(state < len(states) and len(states[state]['steps']) == 1,
                    'Unknown indirect attack state')
            i = index[states[state]['steps'][0]]
            require(rows[i+5] == (4, 0, [group['index'] | strike['index']<<16]),
                    'Indirect attack does not reach the selected strike')
    step = [index[offset] for offset in strike['steps']]
    i = step[3]
    require(rows[i+16] == (0x2005, 4, [G0, 0]) and
            rows[i+28:i+30] == [(0x1007, 1, [C0, G0, 108]), (0x1009, 0, [i+35, C0])]
            and rows[i+35] == (3, 0, [4]), 'Ordinary attack no longer follows the combo gate')
    # Step 9 conditionally loads group register 2, only *after* the attack
    # and return motion have completed. Step 10 waits for timer <= 0.
    i = step[9]
    require(rows[i+4:i+7] == [(0x1000, 0, [C0, G1]), (0x1005, 1, [C0, 36]),
                               (0x1009, 4, [i+20, C0])] and
            rows[i+18:i+22] == [(0x1000, 0, [TIMER, G2]), (2, 0, []), (1, 0, []), (0, 0, [])]
            and rows[step[10]] == (0x1007, 1, [LE|C0, TIMER, 0]), 'Changed attack recovery')
    i = step[4]
    require(rows[i:i+10] == [
        (0x2015, 1, [SELF]), (0x1007, 1, [NE|C0, RESULT, 6]),
        (0x1007, 1, [NE|C1, RESULT, 7]), (0x1005, 0, [C0, C1]),
        (0x1009, 4, [i+6, C0]), (3, 0, [7]), (0x200c, 1, [SELF]),
        (0x1007, 1, [C0, RESULT, NONE]), (0x1009, 4, [i+10, C0]), (3, 0, [7])],
        'Changed combo target or action gate')
    i += 10
    if rows[i] == (0, 0, []):
        return 0, 0, wait
    if rows[i:i+2]==[(0x2029,1,[100]),STOP]:
        return 100,100,wait
    # 2029 raises the combo chance; no command on the <=1 path means 0.
    hit = step[5]-2
    require(rows[i:i+3] == [(0x2016, 5, [5, SELF]), (0x1007, 1, [LE|C0, RESULT, 1]),
                             (0x1009, 4, [hit, C0])] and hit in (i+4, i+5) and
            rows[hit-1] == (0x1009, 1, [hit+1, 1]) and rows[hit+1] == (0, 0, []),
            'Changed combo result branch')
    def chance(j):
        op,flags,args = rows[j]
        require((op,flags) == (0x2029,1) and len(args) == 1 and 0 <= args[0] <= 100,
                'Unsupported combo chance')
        return args[0]
    return chance(i+3) if hit == i+5 else 0, chance(hit), wait


def _profiles(graph):
    index = {r['offset']:i for i,r in enumerate(graph['instructions'])}
    rows = []
    for row in graph['instructions']:
        op, flags, args = row['opcode'], row['flags'], row['operands']
        if op == 0x1009:
            require(args[0] in index, 'Invalid companion jump destination')
            args = [index[args[0]], args[1]]
        rows.append((op, flags, args))
    return rows, index, _bands(rows, index[graph['hooks'][1]])


def _links(page, bank):
    defaults = page['default_actions']
    profile = action_profile(page['actions'], defaults)
    openers = iso_recruits.attack_clips(page,bank)
    require(16 in members(bank), 'Missing companion guard motion')
    if defaults[1] == 255:
        return profile['property6'], openers[0], 0, 0
    # The policy's primary branch controls combo eligibility. Subsequent
    # links and their own control markers live in the action program.
    require(defaults[:2] == [0,1] and 26 in {a['action'] for a in page['actions']}
            and 52 in members(bank) and 53 in members(bank), 'Unbound companion continuation')
    events = strike_schedule(unpack_asset(member(bank, 51)), '25')['events']
    branch, = (e for e in events if e['kind']=='control3')
    require([e['kind'] for e in events if e is not branch] == ['set', 'clear']
            and branch['parameter'] in (255, defaults[1])
            and 0 <= events[0]['frame'] <= branch['frame'],
            'Changed companion continuation marker')
    return profile['property6'], openers[0], 25+defaults[1], branch['frame']


def _support_destination(rows, index, group):
    # Selector 201 is resolved by 0013 before the strike handler. A
    # category-5 support action becomes selector 105, not an ordinary
    # combo or a random roll from the attack options.
    state, = (s for s in group['states'] if len(s['steps']) == 11)
    step = [index[s] for s in state['steps']]
    require(rows[step[2]+4] == (0x13,0,[G0]) and
            rows[step[3]+16:step[3]+20] == [(0x2005,4,[G0,0]),(0x1007,1,[C0,RESULT,0]),
                                             (0x1009,4,[step[3]+20,C0]),RESET] and
            rows[step[3]+32:step[3]+34] == [
                (0x1007,1,[C0,G0,105]), (0x1009,0,[step[4]-3,C0])],
            'Unresolved healing command dispatch')
    return (4,0,[group['index'] | (state['index']<<16)])


def _free_support(rows, index, group):
    begin, idle = (index[s] for s in group['states'][0]['steps'][:2])
    i, = (k-1 for k in range(begin+1,idle) if rows[k] == (0x2016,5,[12,SELF]))
    chance = 100
    if rows[i-3][:2] == (6,0):
        chance = rows[i-2][2][-1]
        require(0 < chance < 100 and rows[i-3:i] == [(6,0,[0,100]),
            (0x1007,1,[LT|C0,RESULT,chance]), (0x1009,4,[i+29,C0])],
            'Changed free healing gate')
    else:
        require(rows[i-1][0]==4 and rows[i-2]==(0x1009,4,[i,C0]), 'Unresolved free healing entry')
    own, other = rows[i+5][2][-1], rows[i+22][2][-1]
    entry = _support_destination(rows,index,group)
    reset = (0x1000,1,[G0,NONE])
    ready = (0x1007,1,[C0,RESULT,1])
    select = (0x1000,1,[G0,201])
    available = (0x1007,1,[NE|C0,G0,NONE])
    require(0 < own <= 100 and 0 < other <= 100 and rows[i:i+29] == [
        reset,(0x2016,5,[12,SELF]),ready,(0x1009,4,[i+9,C0]),
        (0x2016,5,[0,SELF]),(0x1007,1,[LT|C0,RESULT,own]),(0x1009,4,[i+9,C0]),
        (0x200d,1,[SELF]),select,available,(0x1009,4,[i+12,C0]),entry,
        reset,(0x2016,5,[14,SELF]),ready,(0x1009,4,[i+26,C0]),
        (0x201f,21,[0x8000d,0,0]),(0x201f,21,[0x90001,0,0]),
        (0x1007,1,[NE|C0,RESULT,NONE]),(0x1009,4,[i+26,C0]),
        (0x1000,0,[SHARED,RESULT]),(0x2016,1,[0,SHARED]),
        (0x1007,1,[LT|C0,RESULT,other]),(0x1009,4,[i+26,C0]),
        (0x200d,0,[SHARED]),select,available,(0x1009,4,[i+29,C0]),entry],
        'Changed free healing target or threshold')
    return chance, own, other


def _ordered_support(rows, index, group, order):
    i = index[group['states'][0]['steps'][0]]
    prelude = [(0x2020,1,[SELF]),(0x1007,1,[NE|C0,RESULT,order]),
               (0x1007,1,[C1,RESULT+256,NONE]),(0x1006,0,[C0,C1]),
               (0x1009,4,[i+7,C0]),(0x2022,1,[order]),RESET,(0x1000,0,[SHARED,RESULT+256])]
    if order == 2:
        chance, end = 100, i+23
        prelude += [(0xe001,4,[SHARED,SELF]),(0x1000,0,[SHARED+256,RESULT]),
            (0x1007,1,[C0,SHARED+256,0]),(0x1009,4,[i+14,C0]),
            (0x2016,5,[14,SELF]),(0x1009,1,[i+15,1]),(0x2016,5,[12,SELF]),
            (0x1007,1,[C0,RESULT,1]),(0x1009,4,[end,C0])]
    else:
        chance, end = rows[i+12][2][-1], i+20
        prelude += [(0x2016,5,[14,SELF]),(0x1007,1,[C0,RESULT,1]),(0x1009,4,[end,C0]),
            (6,0,[0,100]),(0x1007,1,[LT|C0,RESULT,chance]),(0x1009,4,[end,C0])]
    threshold = rows[end-5][2][-1]
    require(0 < threshold <= 100 and 0 < chance <= 100 and rows[i:end] == prelude + [
        (0x2016,1,[0,SHARED]),(0x1007,1,[LT|C0,RESULT,threshold]),(0x1009,4,[end,C0]),
        (0x200d,0,[SHARED]),(0x1000,1,[G0,201]),_support_destination(rows,index,group)],
        'Changed ordered healing condition')
    return order,1,100,chance,threshold if order==2 else 0,threshold


def _support(src, actor, page, bank, graph, rows, index, bands):
    from iso_battle_speech import Overlay
    profile = action_profile(page['actions'],page['default_actions'])
    entries = [r for r in profile['entries'] if r['support_mask']]
    require(len(entries)==1 and entries[0]['support_mask']==1 and entries[0]['category']==5 and
            entries[0]['action']==-3 and not entries[0]['restricted_target'], 'Unknown support profile')
    clip = entries[0]['source_action']
    technique, = (a for a in page['actions'] if a['action']==clip)
    parameter, = technique['parameters']
    (effect,percent),*rest = parameter['effect_pairs']
    require(effect==0x17 and 0<percent<=100 and rest==[[0,0]]*3, 'Unsupported support effect')
    overlay = Overlay(src)
    # 3d5c20..94 selects 105; -3 uses the alternate charge owner,
    # not the 39a620 tiered attack's randomized duration.
    require([overlay.get(k,'I')[0] for k in (0x3d5c94,0x3d5f3c,0x3def94,0x3df010,
            0x39a548,0x39a54c,0x398b20)] == [0x24130069,0xa0225300,0x1203001a,
            0x8f3901c8,0x46000801,0x46020028,0x46140034], 'Changed alternate spell owner')
    prep = overlay.imm(0x392074)
    charge = _integral_float(overlay.imm(0x39a538)<<16)
    require(clip==overlay.imm(0x391f78)==14 and prep==13,'Changed support motion')
    # Effect 3c modifies the cast-time field at +0xe (2e8254). Do not
    # treat another equipment bonus or a status duration as cast haste.
    from iso_road_fighters import _equipment
    items = unpack_asset(src.read(23))
    equipment = _equipment(src,actor,items)
    passive = [struct.unpack_from('<Hi',items,num*28+6) for num in equipment if num]
    selected,tier = unpack_asset(src.read(18))[actor*572+88:actor*572+90]
    if selected and tier:
        skills = unpack_asset(member(src.external(206,25,5),2))
        values = struct.unpack_from('<6I',skills,(selected-1)*24)
        passive.append((values[0],values[tier]))
    charge = max(0,charge-sum(amount for code,amount in passive if (code&0xfff)==0x3c))
    def frames(key):
        data = unpack_asset(member(bank,2*key))
        at, = struct.unpack_from('<I',data,12)
        require(data[:4]==b'FAS\0' and data[at:at+4]==b'HFAS', 'Missing support animation')
        return _integral_float(struct.unpack_from('<I',data,at+28)[0])
    require(frames(prep)>0 and 0<=charge<=3600, 'Invalid charge timing')
    duration = frames(clip)
    commands = motion_combat_commands(unpack_asset(member(bank,2*clip+1)))['commands']
    release, = (c['frame_marker'] for c in commands if c['opcode']==2 and c['operands']==[0x8e000006,9962,0])
    require(0<release<duration, 'Invalid support dispatch frame')
    rules = [(0,low,high,*_free_support(rows,index,graph['groups'][group])) for low,high,group in bands]
    for order in (2,3):
        group, = overlay.get(0x3f3a60+order,'b')
        require(0<group<=len(graph['groups']), 'Missing order group')
        rules.append(_ordered_support(rows,index,graph['groups'][group-1],order))
    return [' '.join(map(str,fields)) for fields in [(actor,prep,charge,clip,release,duration,percent,len(rules)),*rules]]


def _captain(src, actor, graph, rows, index, bands):
    """Actor hook 9 is the automatic order issuer, not a player input."""
    if not graph['hooks'][9]:
        return None
    from iso_battle_speech import Overlay
    overlay = Overlay(src)
    require(overlay.get(0x3f28a8,'I')==(0x3d91a0,) and
            overlay.get(0x3d91cc,'I')==(0xae000070,) and overlay.imm(0x3dccdc)==0x216,
            'Changed captain timer or exclusion mask')
    delay = _integral_float(overlay.imm(0x396af4)<<16)
    gates = []
    for low,high,group in bands:
        steps = graph['groups'][group]['states'][0]['steps']
        i, = (n for n in range(index[steps[0]],index[steps[1]]) if rows[n]==(0x2016,5,[8,SELF]))
        begin, wait = rows[i+4][2][-1],rows[i+7][2][-1]
        skip = (0x1009,4,[i+11,C0])
        require(rows[i:i+11]==[(0x2016,5,[8,SELF]),(0x1007,1,[C0,RESULT,1]),skip,
                (10,0,[]),(0x1007,1,[GE|C0,RESULT,begin]),skip,
                (0x2016,5,[20,SELF]),(0x1007,1,[GE|C0,RESULT,wait]),skip,
                (0x15,0,[]),(0x1000,0,[SHARED,RESULT])],'Changed captain timing')
        gates.append((begin,wait))
    require(len(gates)>1 and len(set(gates[1:]))==1 and gates[0][0]==gates[1][0],
            'Unresolved captain timing variation')
    begin,wait = gates[1]
    i = index[graph['hooks'][9]]
    safe,mean,hurt = (rows[i+j][2][-1] for j in (10,23,36))
    def query(key,extra=0):return (0x201f,21,[key,extra,0])
    def skip(at):return (0x1009,4,[i+at,C0])
    def gate(limit,test):return (0x1007,1,[test|C0,RESULT,limit])
    def issue(kind,flags,who,target):return (0x2021,flags,[kind,who,target])
    done = gate(1,0)
    require(rows[i:i+51]==[
        query(0x8000d),query(0x10011,3),query(0x10003),gate(NONE,NE),skip(16),
        (0x1000,0,[SHARED,RESULT]),(0x2020,0,[SHARED]),
        (0x1007,1,[NE|C0,RESULT+256,NONE]),skip(16),(0x2016,1,[0,RESULT+256]),
        gate(safe,GE),skip(16),issue(7,17,SHARED,NONE),done,skip(16),STOP,
        query(0x8000e),query(0x10012),gate(NONE,0),skip(21),STOP,
        query(0x8000e),(0x2017,1,[0]),gate(mean,LE),skip(29),
        issue(21,21,NONE,NONE),done,skip(29),STOP,query(0x8000d),
        (0x1007,1,[NE|C0,RESULT+256,NONE]),skip(51),query(0x8000e),query(0x10001),
        (0x1000,0,[SHARED,RESULT]),(0x2016,1,[0,SHARED]),gate(hurt,LE),skip(51),
        query(0x8000d),query(0x10012),query(0x30011,3),query(0x30001),
        (0x1007,0,[C0,RESULT,SHARED]),skip(45),(0x1000,0,[RESULT,RESULT+256]),
        gate(NONE,NE),skip(51),issue(3,1,RESULT,SHARED),done,skip(51),STOP],
        'Changed automatic order priorities or recipients')
    # AP-T0 (3844b0..45a0, 385c00): 24-byte order header, then
    # count * 60-byte parameters. Duration ffff is unbounded, not 0s.
    data = unpack_asset(member(src.external(206,25,2),1))
    require(data[:4]==b'0TPA' and struct.unpack_from('<I',data,4)[0]>>8==0x105,
            'Unexpected order catalog')
    orders,at = {},12
    for _ in range(struct.unpack_from('<H',data,8)[0]):
        key,n = struct.unpack_from('<HB',data,at)
        stop = at+24+60*n
        require(stop<=len(data) and key not in orders,'Invalid order record')
        orders[key] = data[at:stop]
        at = stop
    backup,song = orders[3],orders[21]
    effect,variant = struct.unpack_from('<HH',song,8)
    require(backup[16:19]==bytes([0,0,1]) and backup[20:22]==b'\xff\xff' and
            song[2]==1 and song[17:19]==bytes([1,0]) and variant==1 and effect==4043,
            'Changed backup target, lifetime or song visual')
    code,percent,*rest = struct.unpack_from('<8I',song,24+28)
    require(code==23 and 0<percent<=100 and not any(rest),'Unresolved song effect')
    return (actor,begin,wait,bands[0][1],gates[0][1],safe,hurt,mean,backup[16],song[16],percent,effect,delay)


def _valkyrie(rows,index,group,low,high):
    """Valkyrie uses direct slot selectors, not the usual 108 dispatch.

    Her first and second attack rolls both enter state 1 but select
    different equipped attacks. Keep the guard and distance boundaries.
    """
    i=index[group['states'][0]['steps'][0]]
    require(rows[i+43]==(0x2016,5,[0,SELF]) and rows[i+44]==(0x1007,1,[LE|C0,RESULT,50])
            and rows[i+70]==(0x201b,1,[TARGET]),'Unexpected direct attack policy')
    distance = _integral_float(rows[i+71][2][2])
    lanes=[]
    near=high<=50
    for start,stop,j in ([(0,65535,i+46)] if near else [(0,distance,i+73),(distance,65535,i+97)]):
        for first,last,k in _rolls(rows,j):
            require(rows[k][:2]==(0x1000,1) and rows[k][2][0]==G0,'Unexpected direct selector')
            pick=rows[k][2][1]
            require(pick in (0,3,180),'Unresolved direct action')
            values=(GUARD,pick,pick) if pick==180 else (ATTACK,0,0)
            lanes.append((start,stop,first,last,*values))
    return (0,0,1,0,0,0),lanes


def _policy_rows(actor, graph, bank, links, rows, index, bands, *, direct=False, selectors=()):
    mode, first, second, frame = links
    for low, high, group in bands:
        state = graph['groups'][group]
        miss, hit, wait = _combo(rows, index, state, mode)
        combo = (second, frame, miss, hit) if second and (miss or hit) else (0,0,0,0)
        movement, lanes = (_valkyrie(rows,index,state,low,high) if direct
                           else _policy(rows, index, state, mode, bank))
        yield (actor, low, high, first, *combo, wait, *movement, len(lanes), *selectors), lanes


def _duel_fighters(src):
    """Resolve the actual task-300 opponents, including guards sent instead of the resident."""
    from iso_challenges import _bindings
    from iso_mission_visual import DUEL, road_fighters
    instances = set()
    for binding in _bindings(src.disc).values():
        counts = {}
        for enemy in binding['enemies']:
            actor = enemy['actor']
            instance = counts.get(actor,100)
            instances.add(actor | instance<<16)
            counts[actor] = instance+1
    slots = {}
    for identity,model,slot in road_fighters(src,DUEL):
        if identity < 65536:
            continue  # The friendly party is loaded into the very same scene.
        actor = identity & 65535
        require(identity in instances and slots.setdefault(actor,(model,slot))==(model,slot),
                'Unbound or ambiguous duel opponent')
        instances.remove(identity)
    require(slots and not instances, 'Missing duel opponent motion bank')
    return sorted(slots.items())


def _duel_selectors(page, bank):
    """Property 6 drives the stance; selectors 108/103 have separate playable lists."""
    available = members(bank)
    actions = {a['action']:a for a in page['actions']}
    ordinary, utility = [], []
    for entry in action_profile(page['actions'],page['default_actions'])['entries']:
        clip = entry['source_action']
        if entry['category'] in (0,1):
            require(2*clip in available and 2*clip+1 in available, 'Missing duel opener motion')
            ordinary.append(clip)
        elif entry['category']==3:
            # No direct attack or effect parameters on these utility actions.
            # A breath visual (4072) or guard call (4045) does not by itself
            # establish a damaging contact. Keep the 103 roll but no opener.
            action = actions[clip]
            require(entry['source_action_type']==5 and all(
                not (p['parameter_u8_03'] or p['parameter_u16_04'] or p['parameter_u16_08'] or
                     p['parameter_u16_1a'] or any(k or v for k,v in p['effect_pairs']))
                for p in action['parameters']), 'Unresolved duel utility action')
    require(ordinary, 'No ordinary duel attack')
    return (len(ordinary),len(utility),*ordinary,*utility)


def _duel_decisions(src, catalog):
    lines = []
    count = 0
    for actor,(model,slot) in _duel_fighters(src):
        sections = techniques(unpack_asset(member(catalog,actor)))['sections']
        key = selection_key(model,None)
        page, = (s for s in sections if all(x in (0,k) for x,k in zip(s['selectors'],key)))
        bank = src.component(actor,3,slot)
        links = _links(page,bank)
        selectors = _duel_selectors(page,bank)
        require(links[1] in selectors[2:], 'Duel opening attack absent from selector 108')
        graph = behavior(src.component(actor,8,1))
        for fields,lanes in _policy_rows(actor,graph,bank,links,*_profiles(graph),selectors=selectors):
            lines.append(' '.join(map(str,fields)))
            lines.extend(' '.join(map(str,lane)) for lane in lanes)
            count += 1
    return [f'RADIATA_DUEL_DECISIONS_V1 {count}', *lines]


def decisions(src):
    catalog = unpack_asset(src.read(183))
    lines = []
    count = 0
    support = []
    captains = []
    for actor, model, slot in iso_recruits.fighters(src):
        if not 1 < actor < 1000:
            continue  # No player, hostile instances, or summoned actors.
        sections = techniques(unpack_asset(member(catalog, actor)))['sections']
        page, = (s for s in sections if all(x in (0, value) for x,value in
                 zip(s['selectors'], (0, model if model&1 else model-1, 0))))
        bank = src.component(actor, 3, slot)
        links = _links(page, bank)
        graph = behavior(src.component(actor, 8, 1))
        rows, index, bands = _profiles(graph)
        table = _support(src,actor,page,bank,graph,rows,index,bands) if actor in (53,57,68) else []
        if table:
            support.append(table)
        captain = _captain(src,actor,graph,rows,index,bands) if actor in (2,3,68) else None
        if captain:
            captains.append(captain)
        if actor==238:
            require(bands==[(1,100,7)],'Changed direct policy')
            bands=[(1,50,7),(51,100,7)]
        for fields,lanes in _policy_rows(actor,graph,bank,links,rows,index,bands,direct=actor==238):
            lines.append(' '.join(map(str,fields)))
            lines.extend(' '.join(map(str, lane)) for lane in lanes)
            count += 1
    require(count, 'No field companions')
    lines.append(f'RADIATA_SUPPORT_V1 {len(support)}')
    for table in support:
        lines.extend(table)
    lines.append(f'RADIATA_CAPTAINS_V1 {len(captains)}')
    lines.extend(' '.join(map(str,row)) for row in captains)
    lines.extend(_duel_decisions(src,catalog))
    return ('\n'.join([f'RADIATA_PARTY_DECISIONS_V3 {count}', *lines])+'\n').encode('ascii')
