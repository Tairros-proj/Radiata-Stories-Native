"""Compile a battle teaching program into a native lesson graph.

The byte offsets below are link sites in the US event bank, NOT native
timings, dialogue IDs or a replay. Resolve their operands and verify the
branches before emitting any output. Gameplay supplies the result of each
PRACTICE; BRANCH routes that result back through the authored feedback,
formation resets and retries. No PS2 interpreter is needed at runtime.
"""
import math
import struct

from training_reader import inspect, target
from extract_radiata_resources import character_resource_id
from iso_source import Disc
from native_actor_assets import character_component
from native_combat_behavior import behavior
from native_combat_locomotion_graphs import rcad_turn_rate
from native_combat_placement import spawn_point
from native_scene_assets import require
from native_scene_script import number
from radiata_archive import member, unpack_asset


CONFIG = 'Config/training-tasks.txt'
COUNTER = 'Config/training-counter.txt'
RECOVERY = 'Config/training-recovery.txt'


def recipes():
    return {CONFIG, COUNTER, RECOVERY}


def integer(word):
    value = number(word)
    require(value.is_integer() and abs(value) < 65536, 'Bad training coordinate or duration')
    return int(value)


def wander_rules(bank):
    """Lower the four-step idle / free-heading travel state, not a lesson timer."""
    graph = behavior(bank)
    require(len(graph['groups']) == 1 and len(graph['groups'][0]['states']) == 1,
            'Unexpected training target states')
    state = graph['groups'][0]['states'][0]
    require(len(state['steps']) == 4 and not any(state['hooks']), 'Changed training target steps')
    rows = {r['offset']: r for r in graph['instructions']}
    idle, wait, walk, done = state['steps']

    def read(pc, op, flags=0, *pattern):
        row = rows.get(pc)
        require(row and (row['opcode'], row['flags']) == (op, flags) and
                len(pattern) == len(row['operands']) and
                all(a is None or a == b for a, b in zip(pattern, row['operands'])),
                f'Changed training target behavior at {pc:#x}')
        return row['next_offset'], row['operands']

    timer, result, cond = 0xff0002, 0xff0005, 0xff0006
    durations = []
    for start, test, comparison in ((idle, wait, 2), (walk, done, 3)):
        if start == idle:
            pc, _ = read(start, 0x2000)
        else:
            pc, (_, headings) = read(start, 6, 0, 0, None)
            pc, (_, scalar, _, _) = read(pc, 0x2004, 0x4d, 0, None, result, 3)
        pc, (_, ticks) = read(pc, 0x1000, 1, timer, None)
        pc, _ = read(pc, 2)
        read(pc, 0)
        # Idle ends at <=0 (select step 2); travel ends at <0 (restart).
        pc, _ = read(test, 0x1007, 1, comparison << 24 | cond, timer, 0)
        pc, (exit_pc, _) = read(pc, 0x1009, 4, None, cond)
        pc, _ = read(pc, 3, 0, 2) if start == idle else read(pc, 1)
        require(pc == exit_pc and 0 < ticks <= 36000, 'Changed training target timeout')
        read(pc, 0)
        durations.append(ticks)
    require(0 < headings <= 360 and 0 < number(scalar) <= 4, 'Invalid training target movement')
    return (*durations, headings, number(scalar))


def counter_rules(data):
    """Read the action manager's parry opportunity and accepted-strike timers."""
    base = 0x381180
    require(len(data) >= 0x39d530 - base and struct.unpack_from('<I', data, 8)[0] == base,
            'Unexpected battle overlay')

    def word(pc):
        return struct.unpack_from('<I', data, pc - base)[0]

    # Each source constant must be loaded into the register stored in
    # the correct Action timer. All three count down in the same tick pass.
    durations = []
    for load, store, tick, offset in ((0x39d528, 0x39d52c, 0x3990d8, 0x2a0),
                                       (0x399c64, 0x399c6c, 0x399100, 0x2a4),
                                       (0x399c68, 0x399c70, 0x399128, 0x2a8)):
        op = word(load)
        require(op >> 21 == 0x1e0 and word(store) >> 26 == 0x2b and
                word(store) & 0x1fffff == (op & 0x1f0000) | offset and
                word(tick) == 0xe6410000 | offset, 'Unlinked counter timer')
        ticks = integer((op & 65535) << 16)
        require(ticks > 0, 'Nonpositive counter timer')
        durations.append(ticks)
    require(word(0x399c54) == 0xc48102a0 and word(0x399ce0) == 0xae2002a0,
            'Expected consume-on-accept counter check')
    # The source measures the incoming vector from attacker to defender.
    # Convert the excluded rear angle to a native forward-facing half arc.
    require(word(0x39bac8) >> 16 == 0x3c02 and word(0x39bacc) >> 16 == 0x3442 and
            word(0x39badc) == 0x46010036, 'Unexpected parry facing check')
    rear = number((word(0x39bac8) & 65535) << 16 | (word(0x39bacc) & 65535))
    require(0 < rear < math.pi, 'Invalid parry angle')
    return ('RADIATA_TRAINING_COUNTER_V1 ' + ' '.join(map(str, durations)) +
            f' {math.pi-rear:.9g}\n').encode('ascii')


def recovery_rules(main, battle):
    """Join the ailment manager thresholds with the player-input component.

    The manager accumulates stick travel and fresh button presses, not
    stick magnitude or held buttons. The half-unit test only requests
    the visual shake; even smaller movement contributes to recovery.
    """
    def reader(data, base, limit):
        require(len(data) >= limit - base and struct.unpack_from('<I', data, 8)[0] == base,
                'Unexpected ailment handler bank')
        return lambda pc: struct.unpack_from('<I', data, pc - base)[0]

    m = reader(main, 0x1a2380, 0x2e9ed8)
    b = reader(battle, 0x381180, 0x3a3970)
    require(m(0x2e9b54) == 0x24020007 and m(0x2e9b4c) == 0x24020003 and
            m(0x2e9b70) == m(0x2e9b80) == 0xae020024 and
            m(0x2e9ea4) == 0x46000840 and m(0x2e9eb4) == 0x46011036 and
            m(0x2e9ed4) == 0x46010036, 'Changed ailment escape check')
    require(all(m(i) >> 16 == 0x3c02 for i in (0x2e9b68, 0x2e9b78, 0x2e9ec8, 0x2bdf94)) and
            b(0x3a38fc) >> 16 == 0x3c02 and b(0x3a3900) >> 16 == 0x3443 and
            b(0x3a3910) == 0x46000802 and b(0x3a3944) == b(0x3a396c) == 0xe6a00038 and
            b(0x3a390c) >> 16 == b(0x3a3938) >> 16 == 0x3042, 'Changed struggle input')
    bind, freeze = (integer((m(i) & 65535) << 16) for i in (0x2e9b68, 0x2e9b78))
    scale = number((b(0x3a38fc) & 65535) << 16 | (b(0x3a3900) & 65535))
    shake = number((m(0x2e9ec8) & 65535) << 16)
    buttons = [b(i) & 65535 for i in (0x3a390c, 0x3a3938)]
    require(min(bind, freeze, shake) > 0 and
            abs(number((m(0x2bdf94) & 65535) << 16) * scale - 1) < 1e-6 and
            len(set(buttons)) == 2 and all(mask.bit_count() == 1 for mask in buttons),
            'Unexpected struggle input normalization')
    return (f'RADIATA_TRAINING_RECOVERY_V1 {bind} {freeze} {scale:.9g} {shake:.9g} '
            f'{buttons[0]} {buttons[1]}\n').encode('ascii')


class Course:
    def __init__(self, disc):
        self.info = inspect(disc)
        self.bank = self.info['tasks']
        self.task = 1
        self.rows = []
        self.labels = {}
        setup = self.info['setup']
        self.header = [setup[k] for k in ('battle_script', 'map', 'bgm', 'event_file', 'event_script')]
        require([n for n, _ in self.info['actions']] == [2, 3, 4, 5, 10], 'Unknown teaching task')
        points = unpack_asset(member(disc.resource(206 + setup['map']), 5))
        self.actors = []
        self.spawns = []
        # The reset helpers own placement, including the second instance
        # that only exists while the command exercise is in progress.
        for slot, pc in ((6, 12), (7, 80), (8, 64), (9, 64)):
            actor, marker, *_ = self.read(pc, 0x28, 3, slot)
            facing, = [w for op, f, w in self.bank[slot].values() if (op, f) == (0x2d, 1)]
            require(facing == [actor, 0x1009b, 0, marker], 'Changed formation direction')
            point = spawn_point(points, marker)
            self.actors.append(actor)
            self.spawns.append((actor & 65535, actor >> 16, marker, *point['position'],
                                format(point['rotation'][1], '.9g')))
        require([(c['actor'], c['entry_half0']) for c in self.info['fighters']] ==
                [(a, m) for a, _, m, *_ in self.spawns[:3]] and
                len(set(self.actors)) == 4, 'Invalid training formation')
        self.reset_ticks = self.ticks(100, task=6)
        actor, = {a & 65535 for a in self.actors[2:]}
        loads = {tuple(w[1:]) for task in self.bank.values() for op, flags, w in task.values()
                 if (op, flags) == (0x20, 65) and w[0] in self.actors[2:]}
        require(loads == {(1, 0x10001)}, 'Changed training target load')
        raw, index = disc.resource(character_resource_id(actor)), disc.resource(5)
        self.wander = wander_rules(character_component(raw, index, actor, 8, 1))
        model = character_component(raw, index, actor, 0, 1)
        self.turn_rate = rcad_turn_rate(unpack_asset(member(model, 0)))

    def read(self, pc, op, flags=0, task=None):
        slot = task or self.task
        row = self.bank[slot].get(pc)
        require(row and row[:2] == (op, flags), f'Unexpected training command {slot}:{pc}')
        return row[2]

    def check(self, pc, dest, condition=0, *values):
        words = self.read(pc, 2)
        require(words[0] >> 24 == condition and words[1:] == list(values)
                and target(pc, words) == dest and dest in self.bank[self.task],
                f'Unexpected training branch {self.task}:{pc}')

    def ticks(self, pc, timer=False, task=None):
        mode, word = self.read(pc, 3, 64 if timer else 0, task)
        ticks = integer(word)
        require(mode == 1 and ticks > 0, 'Expected training timer')
        return ticks

    def mark(self, label):
        require(label not in self.labels, 'Duplicate teaching label')
        self.labels[label] = len(self.rows)

    def emit(self, op, *args):
        require(len(args) <= 4, 'Too many teaching operands')
        self.rows.append((op, *args, *([0] * (4-len(args)))))

    def wait(self, pc):
        self.emit('WAIT', self.ticks(pc))

    def say(self, pc, bark=None):
        if bark is not None:
            bank, clip, _, _ = self.read(bark, 0x75)
            self.emit('SOUND', bank >> 16, clip)
        message, = self.read(pc, 0x89, 4)
        self.emit('SAY', self.task, message)

    def window(self, pc):
        w = self.read(pc, 0x1b, 1)
        require(w[0] == 0x70009 and w[1] & 65535 == 2, 'Unexpected training window')
        return w[1] >> 16

    def selector(self, pc, op, choices, back=0):
        flags = self.read(pc, 0x1b, 1)[4]
        focus = flags >> 24
        require(focus < choices and (flags >> 16) & 255 == 3, 'Unsupported default or cancel mode')
        self.emit(op, self.task, self.window(pc), back, focus)

    def reset(self, *sites):
        mask = 0
        for pc in sites:
            call, = self.read(pc, 4, 129)
            require(6 <= call & 65535 <= 9 and call >> 16 in (0, 4), 'Unknown formation helper')
            mask |= 1 << ((call & 65535) - 6)
        require(mask.bit_count() == len(sites) and mask & 1, 'Incomplete formation reset')
        self.emit('RESET', mask, self.reset_ticks)

    def fade(self, pc):
        actor, channel, ticks, start, end = self.read(pc, 0x32, 1)
        require(channel == 0x60000160 and {integer(start), integer(end)} == {0, 1}
                and actor in self.actors[2:] and ticks > 0, 'Unexpected dummy fade')
        self.emit('SPAWN', self.actors.index(actor), integer(end), ticks)

    def charge(self, pc):
        cmd, field, charge = self.read(pc, 0x14)
        require((cmd, field) == (0xf20, 0x3f000001), 'Expected player gauge change')
        self.emit('CHARGE', charge)

    def practice(self, kind, *failures, timer=None, goal=0, early=None):
        self.emit('PRACTICE', kind, self.ticks(timer, True) if timer else 0, goal,
                  self.ticks(early, True) if early else 0)
        for code, label in enumerate(failures, 1):
            if label:
                self.emit('BRANCH', code, label)

    def quit_feedback(self, pc, none, partial, all_done, end):
        # The program compares different literal masks before and after
        # confirmation. Do not "fix" them to a computed full set.
        _, reg, mask = self.read(pc, 2)
        self.check(pc, all_done, 2, reg, mask)
        self.check(pc+16, partial, 0x82, reg, 0)
        self.emit('IFMASK', mask, f'full{pc}')
        self.emit('IFMASK', 0, f'none{pc}')
        self.say(partial)
        self.emit('JUMP', end)
        self.mark(f'none{pc}')
        self.say(none)
        self.emit('JUMP', end)
        self.mark(f'full{pc}')
        self.say(all_done)
        self.mark(end)

    def menu(self):
        # This runs once on entry, before the menu loop. It copies the
        # player's actual HP cap (not the level-one value) into current HP.
        operation, actor, source = self.read(196, 0x14)
        require(operation == 0x220 and actor == self.actors[0] and source == 0x1000000 | actor,
                'Changed training entry recovery')
        self.emit('HP', 100, 1 << self.actors.index(actor))
        self.wait(524)
        self.say(584)
        self.mark('menu')
        self.selector(608, 'MENU', len(self.info['options']))
        self.quit_feedback(952, 984, 1008, 1032, 'confirm')
        self.check(1152, 600, 0x82, 1001, 1)
        self.selector(1056, 'ASK', len(self.info['replies']), 'menu')
        self.quit_feedback(1168, 1200, 1224, 1248, 'closing')
        self.say(1264)
        self.wait(1280)
        self.read(2112, 10, 1)
        self.emit('FINISH')

    def attack(self):
        self.say(112)
        self.wait(248)
        self.say(296)
        self.wait(304)
        self.fade(324)
        self.wait(480)
        self.say(492)
        self.mark('strike')
        self.charge(708)
        self.charge(792)
        self.wait(808)
        hits = self.read(884, 2)[2]
        self.check(852, 980, 0x87, 0xb0002, 0)
        self.check(884, 956, 2, 0x400003e9, hits)
        self.check(916, 956, 0x82, 1001, 0)
        self.check(1376, 604, 0x82, 1001, 2)
        self.practice(1, 'struck_coach', 'no_contact', timer=820, goal=hits)
        self.emit('JUMP', 'struck_dummy')
        for label, feedback in (('struck_coach', 1260), ('no_contact', 1236), (None, 1284)):
            self.mark(label or 'struck_dummy')
            self.wait(1096)
            self.say(feedback)
            self.wait(1308)
            self.reset(1320, 1328, 1356)
            self.wait(1364)
            if label:
                self.emit('JUMP', 'strike')
        self.say(1428)
        self.charge(1444)
        self.say(1468)
        self.wait(1476)
        cap = self.read(1540, 0x14)[2]
        self.check(1516, 1488, 0x87, 0x403f0001, cap)
        self.emit('CHARGE', cap, self.ticks(1488) * cap)
        self.mark('volty')
        self.charge(1540)
        self.check(1764, 1760, 7, 0x403f0001, cap)
        self.check(1888, 1984, 0x82, 1001, 0)
        self.check(1904, 1960, 0x87, 0xb0002, 0)
        self.check(2380, 1540, 0x82, 1001, 2)
        misses = self.read(2208, 2)[2]
        self.check(2208, 2288, 2, 0x400003eb, misses)
        self.practice(2, 'volty_wrong', 'miss', 'eventual', goal=misses)
        self.emit('JUMP', 'connected')
        for label, feedback, retry in (('volty_wrong', 2184, True), ('miss', 2160, True),
                                       ('eventual', 2288, False), ('connected', 2240, False)):
            self.mark(label)
            self.wait(2116)
            self.say(feedback)
            self.wait(2312)
            self.reset(2324, 2332, 2360)
            self.wait(2368)
            self.emit('JUMP', 'volty' if retry else 'attack_done')
        self.mark('attack_done')
        self.say(2416)
        self.fade(2432)
        self.wait(2572)

    def defend(self):
        self.say(76)
        self.mark('guard')
        self.charge(208)
        self.check(308, 452, 0x82, 1001, 0)
        self.check(340, 428, 0x82, 1001, 0)
        self.check(372, 288, 2, 1001, 0)
        self.check(884, 120, 0x82, 1001, 2)
        self.practice(3, 'hit', 'attacked')
        self.emit('JUMP', 'guarded')
        for label, feedback in (('hit', 748), ('attacked', 792), ('guarded', 816)):
            self.mark(label)
            self.wait(532)
            self.say(feedback)
            self.reset(840, 864)
            self.wait(872)
            if label != 'guarded':
                self.emit('JUMP', 'guard')
        self.say(904)
        self.mark('counter')
        self.charge(992)
        self.charge(1008)
        self.check(1124, 1180, 0x82, 1001, 0)
        self.check(1156, 1204, 0x82, 1001, 0)
        self.check(1584, 920, 2, 1001, 1)
        self.practice(4, 'counter_failed')
        self.emit('JUMP', 'countered')
        self.mark('counter_failed')
        self.wait(1284)
        self.say(1504)
        self.reset(1552, 1576)
        self.emit('JUMP', 'counter')
        self.mark('countered')
        self.wait(1284)
        self.say(1528)
        self.reset(1552, 1576)
        self.charge(1620)
        self.wait(1672)
        self.say(1684)

    def commands(self):
        self.say(92, 108)
        self.wait(224)
        for wait, page, delay, fade in ((432, 480, 488, 508), (744, 792, 800, 820)):
            self.wait(wait)
            self.say(page)
            self.wait(delay)
            self.fade(fade)
        self.wait(928)
        self.say(940)
        self.mark('command')
        self.charge(1140)
        captain, command, mode, count, actor = self.read(1436, 0xd6, 1)
        require([captain, command, mode, count] == [self.actors[1], 0x3000004, 1, 1]
                and actor in self.actors[2:], 'Unknown practice order')
        self.check(1356, 1732, 0x82, 1001, 0)
        self.check(1388, 1732, 0x82, 1001, 0)
        self.check(1608, 2388, 0x82, 1001, 0)
        self.check(1640, 1996, 0x82, 1001, 0)
        self.check(1656, 2192, 2, 1100, 0)
        self.check(1988, 1048)
        self.practice(5, 'wrong_target', 'late', 'early', timer=1576,
                      goal=self.actors.index(actor), early=1048)
        self.emit('JUMP', 'ordered')
        for label, wait, delay, page, hold in (('wrong_target', 2060, 2144, 2156, 2172),
                                                ('late', 2256, 2340, 2352, 2368)):
            self.mark(label)
            self.wait(wait)
            self.wait(delay)
            self.say(page)
            self.wait(hold)
            self.emit('JUMP', 'command_reset')
        self.mark('early')
        self.wait(1848)
        self.say(1880)
        self.mark('command_reset')
        self.wait(1896)
        self.reset(1924, 1952, 1960, 1968)
        self.wait(1976)
        self.emit('JUMP', 'command')
        self.mark('ordered')
        self.wait(2452)
        self.wait(2536)
        self.say(2548)
        self.reset(2580, 2608, 2616, 2624)
        self.wait(2652)
        self.say(2664, 2680)
        self.fade(2772)
        self.fade(2812)
        self.wait(3052)

    def items(self):
        self.charge(52)
        self.say(164)
        owner, item = self.read(308, 0x19, 1)
        require(owner == 1 and item >> 16 == 1 and
                self.read(744, 0x14)[2] == 0x6000000 | (item & 65535), 'Unexpected tutorial item')
        self.check(368, 416, 0x82, 1000, 0)
        self.check(828, 1324, 1, 0x1b5, 1)
        self.check(940, 1560, 2, 0xc0000001, 1009)
        self.check(1020, 1560, 2, 0x60000001, 0)
        self.check(1316, 416)
        self.check(1552, 208)
        item &= 65535

        def grant():
            self.emit('GIVE', item)
            self.emit('SAY', self.task, self.window(216))

        grant()
        self.say(400)
        self.mark('heal')
        self.say(416)
        require(self.read(592, 0x14) == self.read(692, 0x14) == [0xf14, 1, 2],
                'Changed exercise HP ratio')
        self.emit('HP', 50, 3)
        self.practice(6, 'discarded', 'reminder', timer=496, goal=item)
        self.emit('JUMP', 'used')
        self.mark('reminder')
        self.say(1208)
        self.wait(1216)
        self.wait(1304)
        self.emit('JUMP', 'heal')
        self.mark('discarded')
        self.wait(1388)
        self.say(1476)
        self.reset(1492)
        self.wait(1540)
        grant()
        self.emit('JUMP', 'heal')
        self.mark('used')
        self.wait(1636)
        self.wait(1648)
        self.say(1660)
        self.reset(1708)
        self.say(1756)
        for i, site in enumerate((1804, 1836)):
            actor = self.actors[i]
            require(self.read(site, 0x14) == [0x210, 1001, 0x1000000 | actor] and
                    self.read(site+16, 0x14) == [0x120, actor, 1001],
                    'Changed exercise recovery')
        self.emit('HP', 100, 3)

    def status(self):
        self.say(108)
        eye = list(map(integer, self.read(136, 0x54, 0x40)))
        aim = list(map(integer, self.read(156, 0x54, 0x41)))
        require(eye[0] == aim[0] > 0 and self.read(220, 3) == [0x10005],
                'Changed status camera interpolation')
        self.emit('CAMERA', *eye[1:], eye[0])
        self.emit('TARGET', *aim[1:], aim[0])
        self.emit('WAIT', eye[0] + self.ticks(228))
        for pc in range(240, 960, 80):
            flags, actor, subject, _ = self.read(pc, 0xd5, 3)
            effect = flags & 255
            require(flags >> 8 == 0xe0 and actor == subject == self.actors[1] and
                    self.read(pc+48, 0xd5, 3) == [effect+9, actor, actor, 0],
                    'Unpaired status demonstration')
            self.emit('STATUS', 1, effect)
            self.say(pc+20)
            self.wait(pc+36)
            self.emit('STATUS', 1, 0)
            self.wait(pc+68)
        fade, _ = self.read(960, 0x67, 16)
        self.emit('WAIT', fade & 65535)
        self.emit('CAMERA')
        self.wait(1024)
        self.say(1100)
        self.wait(1212)
        flags, actor, subject, _ = self.read(1224, 0xd5, 3)
        effect = flags & 255
        require(flags >> 8 == 0xe0 and actor == subject == self.actors[0] and
                self.read(1376, 0xd5, 3) == [effect+9, actor, actor, 0], 'Unknown recovery drill')
        self.check(1336, 1480, 2, 1, 0)
        self.check(1352, 1376, 2, 1100, 0)
        self.emit('STATUS', 0, effect)
        self.say(1244)
        self.say(1272)
        self.practice(7, None, 'bound', timer=1288, goal=effect)
        self.emit('STATUS', 0, 0)
        self.say(1528)
        self.emit('JUMP', 'recovered')
        self.mark('bound')
        self.emit('STATUS', 0, 0)
        self.wait(1408)
        self.say(1456)
        self.mark('recovered')
        self.say(1568)
        self.wait(1584)

    def compile(self):
        # Only the active portions of the strike, Volty and order drills
        # release the targets. All feedback paths put them on hold again.
        for task, who, release, stops in ((2, 2, 760, [1068]), (2, 2, 1728, [1844]),
                                         (4, 2, 1240, [1800, 2028, 2224, 2420]),
                                         (4, 3, 1288, [1816, 2044, 2240, 2436])):
            actor = self.actors[who]
            require(self.read(release-16, 0xd0, 1, task) == [actor, 0xff01ffff, 0xffffffff] and
                    self.read(release, 0xd6, 1, task) == [actor, 0x1000001, 0] and
                    all(self.read(pc, 0xd6, 1, task) == [actor, 0x1000001, 8] for pc in stops),
                    'Changed training target control')
        self.menu()
        lessons = []
        lower = {2: self.attack, 3: self.defend, 4: self.commands, 5: self.items, 10: self.status}
        for self.task, bit in self.info['actions']:
            lessons.append((self.task, bit, len(self.rows)))
            lower[self.task]()
            self.emit('RETURN')
        rows = [('RADIATA_TRAINING_TASKS_V2', *self.header), (len(self.spawns),), *self.spawns,
                ('WANDER', *self.wander, format(self.turn_rate, '.9g')),
                (len(lessons),), *lessons, (len(self.rows),)]
        for op, *args in self.rows:
            rows.append((op, *(self.labels[x] if isinstance(x, str) else x for x in args)))
        return ''.join(' '.join(map(str, row)) + '\n' for row in rows).encode('ascii')


def generate(iso, output, scratch, wanted):
    require(not wanted.difference(recipes()), 'Unregistered training task path')
    if not wanted:
        return
    disc = Disc(iso)
    if wanted & {COUNTER, RECOVERY}:
        battle = unpack_asset(disc.resource(29))
    for name in sorted(wanted):
        if name == CONFIG:
            data = Course(disc).compile()
        elif name == COUNTER:
            data = counter_rules(battle)
        else:
            data = recovery_rules(unpack_asset(disc.resource(2)), battle)
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as stream:
            stream.write(data)
