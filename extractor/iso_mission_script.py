"""Disc event selection and linking for the first overnight mission."""
import json
import math
import struct

from export_native_field_mesh import export as field_mesh
from story_event_reader import inventory
from native_event_script import EventCompiler, bind_event_lifetimes
from native_scene_assets import animation, records, require, scene_graph_layout
from native_scene_script import name_at, number
from native_story_assets import native_instruction as ins
from radiata_archive import member, unpack_asset


# Story bits shared with the first-trip timetable selectors. Only journal
# flags whose semantics are linked; later chapter unlocks aren't defaults.
RESIDENT_STORY_FLAGS = frozenset((240, 243, 1989, 4757))
FIELD_STORY_FLAGS = RESIDENT_STORY_FLAGS.union((241, 242, 249, 250, 4532, 4538, 4754))


def mission_commands(evd, event, file=500):
    """Validate extended lens commands and take the non-debug entry path."""
    raw = bytearray(evd)
    pc = 12
    while pc < len(raw):
        require(pc+4 <= len(raw), 'Truncated mission block')
        if raw[pc+3] & 127:
            require(raw[pc+3] & 127 == 1 and raw[pc] == 0x59 and
                    raw[pc+2] in (0x60, 0x70, 0xe0, 0x38), 'Unexpected mission camera command')
            raw[pc+3] ^= 1
        pc += 4 * (1 + raw[pc+1])
    rows = inventory(raw)['instructions']
    i = next((i for i, r in enumerate(rows) if r['opcode'] == 2 and
              r['operands'][1:] == [1009, 0]), -1)
    require(i >= 2, f'Missing normal entry in {file}/{event}')
    check = rows[i]
    require(rows[i-2]['opcode'] == 0x14 and rows[i-2]['operands'] == [16, 1009, 8000] and
            rows[i-1]['opcode'] == 0x10 and rows[i-1]['operands'] == [8000] and
            check['operands'][0] >> 24 == 2, 'Changed debug entry')
    at = check['byte_offset'] + 4*(4 + (check['operands'][0] & 0xffffff))
    require(any(r['byte_offset'] == at for r in rows), 'Missing mission entry')
    rows = rows[:i+1] + [r for r in rows if r['byte_offset'] >= at]
    if (file, event) == (500, 10):
        # The returning-visit test is the same as the one at 500/7. Keep
        # the branch frame, but don't admit the later chapter's transfer.
        check, transfer, stop, other, task, end = rows[-6:]
        require(check['opcode'] == 2 and check['operands'] == [0x1000003, 0x201d2, 3]
                and transfer['opcode'] == 1 and transfer['operands'] == [9]
                and stop['opcode'] == end['opcode'] == 0 and other['opcode'] == 6
                and task['opcode'] == 4 and other['byte_offset'] == check['byte_offset']+28,
                'Changed first mission continuation')
        rows = rows[:-6] + [dict(check, opcode=15, operands=[]), transfer, stop]
    return rows


def party_windows(rows):
    """Decode window 20's open, request, acknowledgement and close loop.

    A roster write by itself is *not* a request to show a banner. Window 5
    may be prepared with the same prefix during the preceding map change.
    """
    for i,(_,op,mode,args) in enumerate(rows):
        if (op,mode)!=(0x1b,1) or args[:1]!=[0x70014]:
            continue
        require(i and len(args)==2,'Invalid party window request')
        key=args[1]
        require([(o,f,w) for _,o,f,w in rows[i-1:i+9]]==[
            (27,0,[0x10014]),(27,1,[0x70014,key]),(27,0,[0xb0014]),(15,0,[]),
            (27,0,[0x50014]),(2,0,[0x82fffff9,18,1]),(27,0,[0xc0014]),
            (15,0,[]),(27,0,[0x50014]),(2,0,[0x82fffff9,18,0xffffffff])],
            'Changed party notice wait or dismissal')
        yield key


def party_setup(rows):
    """Bind the first-party reset and the window 20 owner/acknowledgement loop.

    Window requests are not inferred from the roster. A join can change party
    membership without opening a window, including the leader's initial join.
    """
    result = []
    i = 0
    while i < len(rows):
        r = rows[i]
        op, flags, w = r['opcode'], r['flags'], r['operands']
        if (op, flags) == (0x18, 0x80):
            reset = rows[i:i+7]
            require([(c['opcode'], c['flags'], c['operands']) for c in reset] ==
                    [(0x18, 0x80, [a]) for a in range(9905, 9901, -1)] +
                    [(0x18, f, [1]) for f in (1, 2, 3)], 'Changed party initialization')
            result.append(dict(r, leader=reset[-1]['operands'][0], batch=reset[-1]['batch']))
            i += len(reset)
        elif op == 0x14 and w[0] == 0x220:
            # Restore this member to maximum HP, attach to the schedule and
            # initialize its party data in the same native join operation.
            actor = w[1]
            restore = rows[i:i+5]
            require([(c['opcode'], c['operands']) for c in restore] == [
                (0x14, [0x220, actor, 0x1000000 | actor]), (0xd5, [0x9013, actor, actor, 0]),
                (15, []), (0xc1, [actor, 0]), (0xc0, [actor, 0x50000])],
                'Changed party member preparation')
            result.append(restore[-1])
            i += len(restore)
        elif op == 0x1b and w[0] == 0x10014 and rows[i+1]['opcode'] == 0x1b:
            window = rows[i:i+10]
            require([c['opcode'] for c in window] == [0x1b,0x1b,0x1b,15,0x1b,2,0x1b,15,0x1b,2]
                    and [c['operands'][0] for c in window if c['opcode'] == 0x1b] ==
                    [0x10014,0x70014,0xb0014,0x50014,0xc0014,0x50014]
                    and window[5]['operands'] == [0x82fffff9,18,1]
                    and window[9]['operands'] == [0x82fffff9,18,0xffffffff],
                    'Unresolved party notice lifecycle')
            key = window[1]['operands'][1]
            require(key >> 16 == 1, 'Unknown party notification')
            result.append(dict(r, notice=key))
            i += len(window)
        elif op == 2 and w[0] == 0x87000004:
            # Character property 72 records that the member has joined before.
            # This route is for the first formation, not a later rejoin.
            actor = w[1] & 65535
            require(w[1:] == [0x480000 | actor, 0] and rows[i+1]['opcode'] == 0x14 and
                    rows[i+1]['operands'] == [0xf20, 0x48000000 | actor, 1],
                    'Unexpected party flag test')
            if result[-1]['opcode'] == 0x18 and 'leader' not in result[-1]:
                slot = result.pop()
                require(slot['flags'] == 3 and slot['operands'] == [actor],
                        'Unexpected explicit party slot change')
            result.append(dict(r, joined=actor))
            i += 2
        else:
            result.append(r)
            i += 1
    return result


def party_notices(disc, group, letters):
    from native_dialogue_assets import decode
    from native_dialogue_windows import roster_names
    names = roster_names(disc.resource(18), letters)
    data = member(unpack_asset(member(group, 1)), 0)
    rows = party_setup(mission_commands(data, 1, 501))
    requests = [r['notice'] for r in rows if 'notice' in r]
    require(requests and [k & 65535 for k in requests] == [r['joined'] for r in rows if 'joined' in r],
            'Party notices do not match the active party')
    # System-window text is in the shared notice RMF, not the event RMF.
    # Entries 45/46 are the leave/join suffixes; retain authored punctuation
    # and the leading space between a localized name and the suffix.
    common = unpack_asset(member(disc.resource(204), 7, member(disc.resource(5), 1)))
    messages = decode(common, letters)['messages']
    for number in (4,16):
        data=member(unpack_asset(member(group,number)),0)
        commands=mission_commands(data,number,501)
        requests.extend(party_windows([(r['byte_offset'],r['opcode'],r['flags'],r['operands'])
                                       for r in commands]))
    requests=list(dict.fromkeys(requests))
    out = [f'RADIATA_NOTICES_V1 {len(requests)}']
    for key in requests:
        if key==0x50000:
            text,end=messages[71]['tokens']
            label=text['text']
        else:
            require(key>>16 in (0,1),'Unknown party announcement')
            text,end=messages[45+(key >> 16)]['tokens']
            label=names[key & 65535]+text['text']
        require(text['op']=='text' and end['op']=='end' and label,'Unexpected party notice text')
        out.append(f'{key} 0 1 ' + json.dumps(label, ensure_ascii=False))
    return ('\n'.join(out)+'\n').encode('utf8')


def field_triggers(disc, area):
    """Resolve contact -> map task -> first-visit dispatch; no inferred radius."""
    from field_event_reader import commands
    raw = disc.resource(area+206)
    tasks = unpack_asset(member(raw, 2))
    mesh = field_mesh(raw, area).decode('ascii').splitlines()
    counts = mesh[0].split()
    triangles = mesh[1+int(counts[2])+int(counts[3]):]
    triggers = {int(t.split()[1]) for t in triangles if t.startswith('1 ')}
    for contact in sorted(triggers):
        script = contact & 255
        if not 100 <= script < 200:
            continue
        rows = list(commands(member(tasks,script)))
        for i,(pc,op,f,_,w) in enumerate(rows):
            if (op,f,w) != (6,0,[501]) or rows[i+3][2] != 1:
                continue
            branch, load, clear, wait, transfer, stop = rows[i-1:i+5]
            require([r[1] for r in (branch,load,clear,wait,transfer,stop)] ==
                    [2,6,16,3,4,0] and branch[4][0] == 0x81000009 and branch[4][2] == 1
                    and clear[4] == [branch[4][1]] and wait[4] == [0x1000002]
                    and transfer[4][0] in (2,3), 'Unsupported road event trigger')
            yield area, contact, w[0], transfer[4][0], branch[4][1]


def road_gates(disc):
    """Read ordered RBAD denial tasks, not the unconditional fall-through.

    A blocked route calls a local EVD that selects one of the common
    warnings. Encode its optional first predicate as well as the outer
    route test. Keep destination, flag and message IDs disc-derived.
    """
    from iso_scenes import FIELD_MAPS
    from field_event_reader import commands
    for area in FIELD_MAPS:
        data = disc.resource(area+206)
        rbad = unpack_asset(member(data, 1))
        count, start = struct.unpack_from('<II', rbad, 8)
        tasks = unpack_asset(member(data, 2))
        for pc in range(start, start + count*40, 40):
            flag, value, *rest, mode, dest, trigger, event = struct.unpack_from('<9IHBB', rbad, pc)
            if dest or not event or not mode or flag not in (4532, 4754, 4538):
                continue
            require(not any(rest) and mode==0x81 and value==0, 'Changed road restriction')
            script = list(commands(member(tasks, event)))
            messages = [r[4][0] for i,r in enumerate(script) if r[1:3]==(4,129) and
                        script[i-1][1]==6 and script[i-1][4]==[809]]
            require(1<=len(messages)<=2, 'Changed road response')
            conditional = 0
            if len(messages)==2:
                branch = script[0]
                require(branch[1]==2 and branch[4][0]==0x81000002 and branch[4][2]==0
                        and script[1][1]==2, 'Unexpected road response selector')
                conditional = branch[4][1]
            yield area, trigger, flag, conditional, 80900+messages[0], 80900+messages[-1]


def road_events(disc):
    entries = list(field_triggers(disc,49))
    require([e[3] for e in entries] == [2,3], 'Missing first visit Earth Valley events')
    rows = [' '.join(map(str,e)) for e in entries]
    gates = [' '.join(map(str,row)) for row in road_gates(disc)]
    return ('\n'.join([f'RADIATA_ROAD_EVENTS_V2 {len(rows)}', *rows, str(len(gates)), *gates])+'\n').encode('ascii')


def rail_pose(raw, eye_name, actor):
    """Sample the paired camera and target at the actor's nearest field rail."""
    data = unpack_asset(member(raw, 3))
    (start, _, end), = (r for r in records(data) if r[1] == b'FSS\0')
    offsets, _ = scene_graph_layout(data, start, end)
    def label(p):
        at = p+struct.unpack_from('<H', data, p+2)[0]
        return data[at:at+16].partition(b'\0')[0].decode('shift_jis')
    camera, = (p for p in offsets if label(p) == eye_name)
    resource, = struct.unpack_from('<I', data, camera+8)
    require(data[resource:resource+4] == b'RMAC', 'No camera at field rail')
    fov, aim = struct.unpack_from('<fI', data, resource+16)
    tracks = animation(unpack_asset(member(raw, 4)), retain_unsupported=True)
    def channel(name):
        ch, = (ch for t in tracks if t['node'] == name for ch in t['channels']
               if ch['property'] == 'position')
        require(ch['interpolation'] == 'hermite', 'Unsupported field rail')
        return ch['keys']
    eyes, aims = channel(eye_name), channel(label(offsets[aim]))
    require(len(eyes) >= 2 and len(aims) >= 2 and
            (eyes[0]['time'], eyes[-1]['time']) == (aims[0]['time'], aims[-1]['time']),
            'Unpaired camera rail')
    def sample(keys, i, t):
        a, b = keys[i:i+2]
        return [(1-t)**2*((1+2*t)*x+t*u) + t*t*((3-2*t)*y+(t-1)*v)
                for x, y, u, v in zip(a['value'], b['value'], a['outgoing'], b['incoming'])]
    def error(i, t):
        return sum((a-b)**2 for a,b in zip(actor[::2], sample(aims, i, t)[::2]))
    _, segment, seed = min((error(i, j/16), i, j/16)
                           for i in range(len(aims)-1) for j in range(17))
    lo, hi = max(0, seed-1/16), min(1, seed+1/16)
    for _ in range(24):
        a, b = (lo*2+hi)/3, (hi*2+lo)/3
        if error(segment,a) <= error(segment,b):
            hi = b
        else:
            lo = a
    t = (lo+hi)/2
    time = aims[segment]['time'] + t*(aims[segment+1]['time']-aims[segment]['time'])
    i = next(i for i in range(len(eyes)-1) if time <= eyes[i+1]['time'])
    u = (time-eyes[i]['time'])/(eyes[i+1]['time']-eyes[i]['time'])
    return sample(eyes, i, u), sample(aims, segment, t), fov


class MissionCompiler(EventCompiler):
    qualified_banks = True

    def __init__(self, disc, index, models, motions, nodes, dialogue):
        super().__init__(models, motions, nodes, dialogue, {9900: 1})
        self.disc, self.index = disc, index
        self.placements, self.rotations, self.rates = {}, {}, {}
        self.effect_bank = self.entry = self.default_actor = None
        self.field_camera = None
        self.residents = set()
        self.field_switch = False
        self.inherited = {}

    def inherit_field(self, event):
        """Reconstitute residents normally supplied by the incoming field."""
        from field_event_reader import commands
        from iso_scenes import inherited_models
        self.inherited = inherited_models(self.disc,501,event)
        self.entry = 1
        self.background, _, _, _, flag = next(row for row in field_triggers(self.disc,49)
                                             if row[3] == event)
        data = self.disc.resource(self.background+206)
        init = list(commands(member(unpack_asset(member(data,2)),99)))
        result = [ins('service','story_flag',[flag,0]),
                  ins('enable',f'Map/{self.background}',[1,0])]
        if event == 3:
            # The volume ramps act on the map track already playing on entry.
            result += [self.field_music(),ins('service','scene_music_start',[0])]
        for actor, model in self.inherited.items():
            who = self.actor(actor)
            self.selected[actor] = model
            self.residents.add(actor)
            result.append(ins('select_model',who,[model]))
            if actor == 1:
                continue
            at, = (i for i,(_,o,f,_,w) in enumerate(init) if (o,f,w)==(0x15,1,[actor]))
            placement = init[at+1:at+8]
            if placement[0][1] != 0x22:
                # The gatekeeper is placed explicitly at the event start.
                continue
            require([r[1] for r in placement] == [0x22,0x3b,0x30,0x2d,0x2b,0x23,0x2f],
                    'Unknown resident initialization')
            for pc, op, flags, _, words in placement:
                result += self.one(dict(byte_offset=pc,opcode=op,flags=flags | 1,
                                        operands=[actor,*words],batch=True))
        for item in result:
            item.setdefault('batch',True)
            item.setdefault('target',0)
        return result

    def field_transition(self, c):
        """The map changes after the placement commands, not before them."""
        change = super().one(dict(c,batch=True))
        mesh = field_mesh(self.disc.resource(self.background+206),self.background).decode().splitlines()
        entries = mesh[1:1+int(mesh[0].split()[2])]
        source, = (line.split()[1:] for line in entries if int(line.split()[0]) == self.entry)
        x,y,z,yaw = map(float,source)
        self.placements[1], self.rotations[1] = [x,y,z], yaw
        self.field_switch = True
        other = sorted(self.residents-{1})
        self.residents.difference_update(other)
        return [*(ins('unload_actor',self.actor(a)) for a in other),
                *change, ins('position', self.actor(1),numbers=[x,y,z]),
                ins('rotation', self.actor(1),numbers=[0,yaw,0],batch=c['batch'])]

    def turn_rate(self, actor):
        from iso_scenes import model
        from native_combat_locomotion_graphs import rcad_turn_rate
        key = (actor, self.selected[actor])
        if key not in self.rates:
            data = model(self.disc, self.index, *key)
            self.rates[key] = rcad_turn_rate(unpack_asset(member(data, 0)))
        return self.rates[key]

    def field_music(self):
        from field_event_reader import commands
        tasks = unpack_asset(member(self.disc.resource(self.background+206), 2))
        music, = (w[0] for _, op, f, _, w in commands(member(tasks, 0)) if op == 0x70 and f == 0)
        return ins('service', 'scene_music_prepare', [0, music & 65535, music >> 16])

    def ambient(self):
        from iso_story_tables import mission_ambient
        rows = mission_ambient(self.disc, self.background)
        if not rows:
            return [ins('noop')]
        linked = [ins('service', 'effect_bank', [self.background])]
        for _, key, gain, pan in rows:
            linked.append(ins('service', 'sound_effect', [0x890000, key, gain, pan]))
        if self.effect_bank:
            linked.append(ins('service', 'effect_bank', [self.effect_bank]))
        return linked

    def one(self, c):
        op, f, w = c['opcode'], c['flags'], c['operands']
        def seq(*items):
            items[-1]['batch'] = c['batch']
            return list(items)
        def service(name, *args):
            return seq(ins('service', name, args))
        def adjusted(*words, flags=f):
            return super(MissionCompiler, self).one(dict(c, flags=flags, operands=list(words)))

        if 'linked' in c:
            # Release scene-local cast, not the whole shared map/mixer.
            release = [ins('unload_actor', self.actor(a)) for a in sorted(self.residents)]
            self.residents.clear()
            self.effect_bank = None
            self.banks.clear()
            return seq(*release, ins('noop'))
        if 'transfer' in c:
            return service('next_event', *c['transfer'])
        if 'field' in c:
            require(self.field_camera and self.entry is not None, 'No field spawn point')
            point = [self.background,self.entry]
            if not self.field_switch:
                point.extend(round(x*4096) for x in (*self.placements[1],self.rotations[1]))
            return [ins('service', 'enter_field', point), ins('stop')]
        if 'leader' in c:
            return service('party_join', self.identity(c['leader']))
        if 'joined' in c:
            return service('party_join', self.identity(c['joined']))
        if 'notice' in c:
            key = c['notice']
            return [ins('service', 'story_notice', [key]),
                    ins('wait_service', 'story_notice', [key & 65535], batch=False),
                    ins('set_variable', integers=[18,-1])]
        if op == 0x1b and f == 0 and w in ([0x10014], [0x20014]):
            return service('dialogue_cancel')
        if op == 0x14 and f == 0 and w[0] == 0xf00:
            return seq(ins('set_flags', integers=[w[1] & 65535, (w[1] >> 16)+1, w[2]]))
        if op == 0x15 and f == 1 and len(w) == 1:
            self.default_actor = self.identity(w[0])
            return seq(ins('noop'))
        if op == 0x19 and f in (0, 2) and len(w) == 1:
            require(self.default_actor and w[0] >> 16, 'Missing personal inventory owner')
            return service('inventory_adjust', self.default_actor, w[0] & 65535,
                           (-1 if f == 2 else 1) * (w[0] >> 16))
        if op == 0x1a and f == 2 and len(w) == 1:
            require(self.default_actor and w[0] >> 16 in (0, 1), 'Unbound equipment request')
            # Unequip is immediately paired with removing the same item.
            if w[0] >> 16:
                return service('equip_item', self.default_actor, w[0] & 65535)
            require('remove' in c, 'Unsupported standalone unequip')
            return seq(ins('noop'))
        if op == 0x1a and f == 0x41 and w == [9900, 1<<24]:
            return seq(ins('enable', self.actor(9900), [1,0]))
        if op == 0x1c:
            self.entry = w[0] >> 16
        if op == 0x10 and f == 0 and w[0] & 65535 in FIELD_STORY_FLAGS:
            return [ins('service','story_flag',[w[0]&65535,w[0]>>16]),*super().one(c)]
        if op == 0x12 and f == 0x10:
            return adjusted(*w, flags=0)
        if op == 0x13 and f in (0x40, 0x80) and not w:
            # 2cc820 → 2777d0: bits 6-7 select pause/resume for the
            # active clock. Keep the command in the skip projection too.
            return service('world_clock_running', (f >> 6) - 1)
        if op == 0x20:
            self.residents.add(self.identity(w[0]))
        if op == 0x21:
            if f == 0x81 and w[1:] == [1]:
                ids = [a for a in self.residents if a & 65535 == w[0]]
                require(ids,'Missing actor release')
                self.residents.difference_update(ids)
                return seq(*(ins('unload_actor', self.actor(a)) for a in sorted(ids)))
            if w[1] == 64 and f == 1:
                return seq(ins('stop_waypoints', self.actor(w[0])))
            self.residents.discard(self.identity(w[0]))
        if 'resident' in c:
            # Resume with Jack as the already-loaded field leader even if
            # this component was loaded directly or reached via skip.
            return [*super().one(dict(c['resident'],batch=True)), *super().one(c)]
        if op == 0x28 and f == 1:
            return adjusted(*w, flags=3)
        if op == 0x2d:
            actor = self.identity(w[0])
            policy = w[1] & 65535
            duration = w[1] >> 16
            if policy in (0x1c8,0x88) and f == 1:
                self.rotations[actor] = number(w[6] if policy == 0x1c8 else w[3])
            if policy in (0x251,0x281,0x291,0x28f,0x29f):
                require(w[2] == 0, 'Unexpected yaw offset')
                if policy in (0x251,0x291):
                    return adjusted(w[0], w[1] & ~0xc0, *w[3:])
                if policy == 0x281:
                    require(f == 3 and len(w) == 4, 'Unknown head target')
                    return seq(ins('head_aim', self.actor(actor)+'#'+self.skeleton(w[3])['LOOK'],
                                   [2,0], [0,0,0,0,-1 if duration == 65535 else duration]))
                require(f == 1 and len(w) == 3, 'Unexpected head release')
                return seq(ins('head_aim', self.actor(actor), [0, int(policy==0x29f)],
                               [0,0,0,0,-1 if duration == 65535 else duration]))
            if policy == 0x288 and f == 1 and len(w) == 4:
                return seq(ins('head_aim', self.actor(actor), [1,0],
                               [0,number(w[2])+number(w[3]),0,0,duration]))
            if policy == 0x290 and f == 1 and len(w) == 6:
                # A fixed gaze marker, not a character ID. Resolve the
                # authored horizontal angle at the stationary mark.
                x, _, z = self.placements[actor]
                yaw = math.atan2(number(w[3])-x, number(w[5])-z) - self.rotations[actor]
                return seq(ins('head_aim', self.actor(actor), [1,1],
                               [0,math.remainder(yaw+number(w[2]), math.tau),0,0,
                                -1 if duration == 65535 else duration]))
            if policy == 0x91 and f == 3 and len(w) == 4:
                return seq(ins('turn_to', self.actor(actor)+'#'+self.actor(w[3]),
                               numbers=[number(w[2]),self.turn_rate(actor),0,
                                        -1 if duration == 65535 else duration]))
            if policy == 0x9f and not duration and w[2:] == [0]:
                return seq(ins('rotation', self.actor(actor), numbers=[0,self.rotations[actor],0]))
            if policy == 0x10d8 and f == 1 and len(w) == 8:
                pitch,yaw = (number(a)+number(b) for a,b in zip(w[2:4],w[6:8]))
                self.rotations[actor] = yaw
                return seq(ins('turn',self.actor(actor),numbers=[pitch,yaw,0,number(w[4]),number(w[5])]))
            if policy in (0x98,0xa8,0x1098,0x10a8) and f == 1:
                require(len(w) == (6 if policy & 0x1000 else 4) and duration, 'Bad body turn')
                start = self.rotations[actor]
                yaw = math.remainder(number(w[2])+number(w[-1]), math.tau)
                self.rotations[actor] = yaw
                if policy & 0x1000:
                    rate, blend = number(w[3]), number(w[4])
                elif policy == 0xa8:
                    rate = abs(math.remainder(yaw-start,math.tau))/duration
                    blend = 0
                else:
                    rate, blend = self.turn_rate(actor), 0
                if not rate:
                    return seq(ins('rotation', self.actor(actor), numbers=[0,yaw,0]))
                return seq(ins('turn', self.actor(actor), numbers=[0,yaw,0,rate,blend]))
        if op == 0x30 and f == 0x81:
            self.placements[self.identity(w[0])] = list(map(number,w[2:]))
            if w[1] in (0x10002,2) and len(w) == 5:
                return seq(ins('position_keys', self.actor(w[0]), [1,1],
                               [w[1] & 65535, *map(number,w[2:])]))
        if op == 0x31 and f == 1:
            if w[1:3] == [0x26f,3] and len(w) == 14:
                return seq(ins('aim_weights',self.actor(w[0]), numbers=list(map(number,w[3:6]))))
            if w[1:] == [0x400]:
                return service('collision_active', self.identity(w[0]), 1)
        if op == 0x32 and f == 1:
            if w[1] == 0xe000014a:
                return adjusted(w[0],0x6000014a,*w[2:])
            if w[1] in (0x20000,0x148) and w[2] == 0 and len(w) == 4:
                return seq(ins('opacity',self.actor(w[0]),numbers=[number(w[3])]))
            if w[1:3] == [0x4000,1] and len(w) == 5 and w[4] == 1:
                require(number(w[3]) in (0,1), 'Unknown palette blend')
                actor = self.identity(w[0])
                return service('actor_palette', actor, self.selected[actor], int(number(w[3]))*w[4])
        if op in (0x33, 0x34):
            # Faces are keyed by (roster id, instance), including the party
            # doubles loaded by the field script rather than the event itself.
            actor = self.identity(w[0])
            if op == 0x33 and f == 5 and w[1:] == [0]:
                return service('eye_resume', actor & 65535, actor >> 16)
            command, = super().one(c)
            command['integers'][:2] = [actor & 65535, actor >> 16]
            return [command]
        if op == 0x39 and f & 0x60 == 0x40 and f & 31 == len(w):
            return seq(ins('service','ambient_remove', w),ins('service','ambient_autospawn',[1]))
        if op == 0x39 and f == 0x80 and not w:
            return service('ambient_autospawn',1)
        if op == 0x44 and 'switch' in c:
            return self.field_transition(c)
        if op == 0x48 and f in (0x80,0x81) and w == [4]:
            # Hide the automatic map group while the event owns the moving
            # gate. Keep the independently keyed door itself visible.
            return seq(ins('enable',self.nodes[str(self.background)]['EVA_DOORA01'],[1,0]))
        if op == 0x50 and f == 5 and w == [0x10001]:
            self.field_camera = f'RailCam{w[0]&65535:02d}'
            return seq(ins('camera','StoryCamera'))
        if op == 0x51 and f == 0x13 and w == [0]:
            return seq(ins('camera_reset','StoryCamera'))
        if op == 0x52 and f == 13 and len(w) == 7 and not w[6]:
            return adjusted(*w[:6], flags=5)
        if op == 0x55 and f == 1 and w == [0,0xbf800000,9900]:
            eye, aim, fov = rail_pose(self.disc.resource(self.background+206),
                                      self.field_camera, self.placements[self.identity(w[2])])
            return seq(ins('position','StoryCamera',numbers=eye),
                       ins('position','StoryAim',numbers=aim),
                       ins('camera_fov','StoryCamera',numbers=[fov]))
        if op == 0x56 and f in (12,28) and len(w) == 2 and w[1] >> 16:
            # Captured start plus one destination has no interior tangents.
            return adjusted(*w, flags=f & 16)
        if op == 3 and f == 0 and w[0] == 7 and w[1] in (0xff030000,0xb0000,0xf0000,0x30000):
            return seq(ins('wait_service', 'engine_idle', [32]))
        if op == 3 and f == 1 and w[0] in (0x1000a, 0x8001000a) and len(w) == 5:
            node = self.nodes[str(self.background)][name_at(struct.pack('<4I', *w[1:]),0)]
            return seq(ins('wait_clip',node))
        if op == 4 and f == 3 and w == [0xa00012a,0x3000000,0x9000012a]:
            return seq(*self.ambient())
        if op == 11 and f == 3 and w == [298]:
            return service('scene_effect_stop',4)
        if op == 11 and f == 3 and w == [256]:
            # The map's automatic door owner gives way to the explicit
            # gate clip. Release that exact subtree, not all map animation.
            require('gate' in c, 'Missing gate clip')
            return seq(ins('release_clip',self.nodes[str(self.background)][c['gate']],[1]))
        if op == 0x71 and f == 0 and not w:
            return [self.field_music(), *super().one(c)]
        if op == 0x74 and f == 9:
            self.effect_bank = w[0]
        if op == 0x75 and f == 0 and w[0] == 0x200000 and len(w) == 4:
            return service('sound_effect',0x280000,*w[1:])
        if op == 0x75 and w[0] >> 16 == 0x88 and f in (0,0x82):
            require(len(w) == (7 if f else 4), 'Invalid map ambient effect')
            if f:
                node = name_at(struct.pack('<4I',*w[3:]),0)
                require(node in self.nodes[str(self.background)],'Unresolved ambient source')
            return seq(ins('service','effect_bank',[self.background]),
                       ins('service','sound_effect',[0x890000,w[1],w[2],64 if f else w[3]]))
        if op == 0x75 and f == 0 and w[0] == 0x280000 and len(w) == 4:
            return seq(ins('service','effect_bank',[self.background]),
                       ins('service','sound_effect',[0x290000,*w[1:]]))
        if op == 0x79 and f == 4 and not w:
            return service('listener_player')
        if op == 0x8a and f in (0,0x80) and not w:
            return service('dialogue_cancel')
        if op == 0xc0 and f == 1 and w[1:] == [0x50000] and w[0] not in self.actors:
            return service('npc_schedule',w[0],0,5)
        return super().one(c)


def link_rows(rows, following=None):
    """Bind adjacent transfer, equipment and map-task commands before emission."""
    rows = [dict(c) for c in rows]
    require(rows and rows[-1]['opcode'] == 0, 'Missing event exit')
    if following is not None:
        require(rows[-2]['opcode'] == 1 and rows[-2]['flags'] == 1 and
                rows[-2]['operands'] == [following], 'Changed next scene')
        rows[-2]['linked'] = following
        rows.pop()
    elif rows[-3]['opcode'] == 6 and rows[-2]['opcode'] == 4:
        group, event = rows[-3:-1]
        require(group['flags'] == 0 and event['opcode'] == 4 and event['flags'] == 1 and
                len(group['operands']) == len(event['operands']) == 1, 'Changed file handoff')
        group['transfer'] = group['operands'] + event['operands']
        group['batch'] = True
        del rows[-2]
    else:
        if rows[-2]['opcode'] == 0x1b:
            # The location banner belongs to the receiving field controller.
            require(rows[-3]['opcode'] == 6 and rows[-3]['operands'] == [809] and
                    rows[-2]['operands'] == [0x70005,50,0x80008000,0xffff0000],
                    'Changed field entrance banner')
            del rows[-3:-1]
        require((rows[-2]['opcode'],rows[-2]['operands']) in ((0x8a,[]),(0x10,[0])) and
                any(c['opcode'] == 0x55 for c in rows), 'No field camera at story end')
        activation = next((r for r in reversed(rows) if r['opcode'] == 0x44),None)
        if activation:
            activation['switch'] = True
        rows[-1]['field'] = True
    for i, c in enumerate(rows):
        op, f, w = c['opcode'], c['flags'], c['operands']
        if op == 0xb and f == 3 and w == [256]:
            gate = next((r for r in rows[i+1:i+4] if r['opcode'] == 0x45), None)
            require(gate and gate['flags'] & 8, 'Missing door task takeover')
            c['gate'] = name_at(struct.pack('<4I', *gate['operands'][1:5]), 0)
        if op == 0x1a and f == 2 and not w[0] >> 16:
            other = rows[i+1]
            require(other['opcode'] == 0x19 and other['flags'] == 2 and
                    other['operands'] == [0x10000|w[0]], 'Unexpected unequip destination')
            c['remove'] = True
        if op == 2 and w[0] == 0x90000002:
            # This is the initial kit on the party's first formation.
            # The item is granted only if not owned; the skip target still
            # equips the same item. Keep unrelated dynamic branches live.
            grant, equip = rows[i+1:i+3]
            require(w[2] == 0 and grant['opcode'] == 0x19 and grant['flags'] == 0 and
                    grant['operands'] == [0x10000 | (w[1] >> 14)] and
                    equip['opcode'] == 0x1a and equip['flags'] == 2 and
                    equip['operands'] == grant['operands'] and
                    equip['byte_offset'] == c['byte_offset']+24,
                    'Unknown equipment grant condition')
            c.update(opcode=15, operands=[])
    return rows


def compile_mission(disc, index, name, sources, models, motions, nodes, dialogue):
    from iso_dialogue import EVENTS
    order = EVENTS[name]
    compiler = MissionCompiler(disc, index, models, motions, nodes, dialogue)
    if name not in ('arrival','gate'):
        compiler.background = next(r['operands'][0] for r in sources[order[0]] if r['opcode'] == 0x40)
    code, coverage = [], []
    for event, following in zip(order, (*order[1:], None)):
        rows = link_rows(party_setup(sources[event]), following)
        if name == 'escort':
            leader = next(r for r in rows if r['opcode'] == 0x20 and r['operands'][0] == 1)
            start = next(r for r in rows if r['opcode'] == 0x23)
            require(start['operands'] == [9900,1,1] and start['byte_offset'] < leader['byte_offset'],
                    'Unexpected escort leader entry')
            start['resident'] = leader
        compiler.path_namespace = f'event/{event}/'
        offset = len(code)
        if name in ('arrival','gate'):
            code.extend(compiler.inherit_field(event))
        fragment = compiler.compile(rows)
        start = len(code)
        for op in fragment['instructions']:
            if op['op'] in ('jump', 'branch_flags', 'branch_variable', 'branch_buttons'):
                op['target'] += start
            code.append(op)
        coverage.append(dict(event=event,start=offset,end=len(code)))
    return bind_event_lifetimes(dict(format='radiata.native-script.v1',
                                     instructions=code, coverage=coverage))
