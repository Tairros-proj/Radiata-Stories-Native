"""Compile first-visit field event dispatch, not a sequence of map warps.

EVDs are selected by the physical map's RBAD/task tests; text, speaker
identities, schedules, voice keys, party and state changes are read from
the corresponding normal-entry EVD/RMF. No event bytecode is shipped.
"""
from pathlib import Path
import struct

from field_event_reader import commands
from iso_source import Disc
from native_scene_assets import require
from radiata_archive import member, unpack_asset

STORY = 'Config/earth-story.txt'
REST = 'Config/escort-rest.txt'
REST_ACTOR = (102 << 16) | 2126
WAKE = 0xffffffff
# Stable native namespaces, separate from source addresses and field barks.
CUE_BASE = 0x510000
VOICE_BASE = 5000
PENDING = 0x55000001
NEXT_DAY = PENDING + 6
# Private bit pair for the two-bit register 0x2121f. Its low bit
# addresses a *field*, not boolean flag 4639.
LIQUOR_LOW, LIQUOR_HIGH = PENDING+201, PENDING+202


def recipes():
    return STORY, REST


def leisure(disc,index):
    """Appointments selected by the party release, not the default day."""
    from extract_radiata_resources import character_resource_id
    from iso_road_encounters import _activity, _appointments
    from native_actor_assets import character_component
    party = _terminal(_event(disc,501,4)[0],501)[4]
    days,keys=disc.resource(185),member(index,7)
    for actor,(bank,mode) in sorted(party.items()):
        day=member(unpack_asset(member(days,actor,keys)),bank)
        ((area,start,end,slot,kind,tag),)=_appointments(commands(day),{29,33})
        require(mode==5 and kind==2 and (start,end)==(0,86400),'Changed party appointment')
        source=character_component(disc.resource(character_resource_id(actor)),index,actor,7,bank)
        body=list(commands(member(member(source,2),tag)))
        pose,code,clip,route=_activity(body,slot,False)
        require((code,clip) in ((0,0),(0x803,51),(0x801,51)), 'Unknown leisure motion')
        yield (area,actor,1,start,end,pose,code,clip,route),body,bank,source


def _rows(disc, area, task):
    return list(commands(member(unpack_asset(member(disc.resource(area+206), 2)), task)))


def _dispatch(disc, area, contact):
    """Resolve the actual RBAD overlay and the map's non-debug task owner."""
    from map_surface_reader import _rbad
    task = 0
    if contact:
        surface = unpack_asset(member(disc.resource(area+206), 1))
        route, = [r for r in _rbad(surface, area)
                  if r['trigger'] == contact and r['condition'] and not r['destination']]
        expr = route['condition']
        require(expr[2:8] == [0]*6 and (expr[1], expr[8]) in ((1, 1), (0, 129)), 'Changed nonzero route test')
        task = route['task']
    rows = _rows(disc, area, task)
    i = next(i for i, r in enumerate(rows) if r[1] == 6)
    _, _, _, _, (group,) = rows[i]
    if rows[i+1][1:3] == (4, 0x81):
        require(contact and expr[-1] == 129, 'Missing denial predicate')
        return expr[0], group, rows[i+1][-1][0]
    test, clear, wait, event, stop = rows[i-1], *rows[i+1:i+5]
    flag, = clear[-1]
    require(test[1] == 2 and test[-1] == [0x81000009, flag, 1] and
            clear[1:3] == (16, 0) and wait[1] == 3 and wait[-1] == [0x1000002] and
            event[1:3] == (4, 1) and stop[1] == 0, 'Changed first-visit dispatch')
    if contact:
        require(expr[0] == flag, 'Route and event flag disagree')
    else:
        require(rows[0][1] == 2 and rows[0][-1][1:] == [220, 1], 'Changed normal entry guard')
    return flag, group, event[-1][0]


def _event(disc, family, number):
    from iso_dialogue import events
    from iso_mission_script import mission_commands
    from native_dialogue_assets import alphabet, decode
    packet = unpack_asset(member(events(disc, disc.resource(5), family), number))
    evd = member(packet, 0)
    if family in (400,501):
        rows = [(c['byte_offset'], c['opcode'], c['flags'], c['operands'])
                for c in mission_commands(evd, number, family)]
    else:
        rows = [(p, op, f, words) for p, op, f, _, words in commands(evd)]
    text = decode(member(packet, 1), alphabet(disc.resource(26)))
    require(not text['unresolved'], 'Unresolved quest dialogue source')
    return rows, {m['id']: m['tokens'] for m in text['messages']}


def _records(disc):
    routes = [(area, contact, *_dispatch(disc, area, contact))
              for area, contact in ((20, 5), (21, 1), (22, 0), (49, 0))]
    require([r[2:] for r in routes] == [(240,501,21), (4533,809,79), (243,501,4), (244,501,5)],
            'Changed first Earth Valley mission routes')
    for area, contact, flag, family, event in routes:
        rows, messages = _event(disc, family, event)
        yield area, contact, flag, family, event, rows, messages
    # 800/5 runs a sleep call, not an ordinary door or map load. 501/5
    # tests the sleep-only flag 844=2 before the normal entry path, then
    # performs Ganz's wake-up only inside Jack's assigned room.
    bed, = [w[2] for pc, op, f, w in rows if op == 2 and w[:2] == [0xc000045, 9900]]
    require(rows[0][3][1:] == [0x1034c, 2] and bed == 29, 'Changed morning branch')
    (pending,) = [w[0] for _, op, f, w in rows if (op, f) == (1, 1)]
    require(pending == 16 and rows[-2][1] == 1, 'Changed departure continuation')
    departure, dialogue = _event(disc, family, pending)
    yield area, 0, PENDING, family, pending, departure, dialogue


def _requests(event, rows):
    base = 0
    for _, op, mode, words in rows:
        if (op, mode) == (0x74, 31):
            base = words[0] * 1000
        elif op == 0x89:
            key, = words
            require(key < 128, 'Unexpected quest message')
            yield CUE_BASE + event*128 + key, key, base


def _lines(disc):
    from native_dialogue_assets import alphabet
    from native_dialogue_windows import roster_names
    names = roster_names(disc.resource(18), alphabet(disc.resource(26)))
    voices = {}
    from iso_caravan import messages as caravan_messages
    from itertools import chain
    for _, _, _, _, event, rows, messages in chain(_records(disc),caravan_messages(disc)):
        for cue, key, base in _requests(event, rows):
            tokens = messages[key]
            speaker, = [t['actor'] for t in tokens if t['op'] == 'speaker']
            name = names[speaker['character']]
            window, = [t for t in tokens if t['op'] == 'name_window']
            named = window['style'] == 2
            if named:
                name = ''.join(t.get('text', '') for t in messages[window['name_id']])
                require(name and not any(t['op'] == 'expression' for t in tokens), 'Invalid offscreen response')
            voice = None
            for t in tokens:
                if 'actor' in t:
                    # Variants 100/101 here are cinematic instances of
                    # the same field costume, not different characters.
                    a = t['actor']
                    require(a['variant'] == 0 or (a['character'],a['variant']) in ((176,100),(2,101)),
                            'Unresolved cinematic portrait')
                    t['actor'] = dict(character=0 if named else a['character'], variant=0)
                if t['op'] == 'voice':
                    require(base and t['channel'] == 31 and voice is None, 'Ambiguous quest speech request')
                    voice = base + t['clip']
                    voices.setdefault(voice, VOICE_BASE + 1 + len(voices))
            yield cue, name, tokens, (voice, voices[voice]) if voice else None


def voice_keys(disc):
    return {(31, key): clip for _, _, _, voice in _lines(disc) if voice for key, clip in (voice,)}


def voice_path(key):
    return f'Audio/Voice/Earth/clip-{key:08d}.wav'


def story_media(disc, events):
    """Exact page, voice, timing and audio inputs for staged 501 field events.

    Enumerate requests from EVD, not a numerical range of the voice archive.
    A dictionary speaker has no model but can still own a spoken line.
    """
    from iso_caravan import source, audio
    from iso_story_tables import field_effect_path, track_path
    bindings = {cue: voice for cue, _, _, voice in _lines(disc)}
    wanted = {STORY, 'Config/escort-audio.txt', 'Config/escort-voices.txt',
              'Config/escort-speech-markers.txt',
              *(f'Config/field-pages.{ext}' for ext in ('txt','rdialogue','rlayout','rtiming'))}
    for event in events:
        rows, _ = source(disc, event)
        for cue, _, _ in _requests(event, rows):
            require(cue in bindings, f'Unlinked 501/{event} field page {cue}')
            if voice := bindings[cue]:
                wanted.add(voice_path(voice[0]))
        for action in audio(rows).values():
            if action[0] == 'music' and action[2]:
                wanted.add(track_path('escort', action[2]))
            elif action[0] in ('sound', 'sound-actor'):
                wanted.add(field_effect_path(*action[1:3]))
    return wanted



def _decode_packet(payload, letters, local=None):
    from native_dialogue_assets import decode
    payload += bytes((-len(payload)) % 4)
    size = 28 + len(payload)
    one = decode(b'RMF1' + struct.pack('<6I',206,0,size,1,size,28) + payload, letters, local_glyphs=local)
    require(not one['unresolved'], 'Unknown quest RMF command')
    return one['messages'][0]['tokens']


def _choice(packet, letters):
    """Split the selectable last RMF run from the preceding voiced-style text.

    0x240f is a counted menu, not additional dialogue or a final text wait.
    Embedded 0x2004 controls reset the anchor on a wrapped option line.
    """
    at = packet.rfind(struct.pack('<H', 0x250f))
    require(at > 0 and packet[at-6:at-4] == b'\x0f\x20', 'Choice requires preceding authored wait')
    tokens = _decode_packet(packet[:at] + b'\0\0', letters)
    words = [x for x, in struct.iter_unpack('<H',packet[at:])]
    start = words.index(0x240f)
    require(words[start+1:start+3] == [0,2], 'Expected two-way selection')
    options = []
    i = start + 3
    for _ in range(2):
        label = ''
        while words[i]:
            w = words[i]
            i += 1
            if w == 0x2004:
                i += 2
            elif w in (1,10):
                label += ' '
            else:
                index = (w & 255) - 16 + (w >> 8)*240
                require((w & 255) >= 16 and index < len(letters), 'Unsupported selection glyph')
                label += letters[index]
        options.append(' '.join(label.split()))
        i += 1
    require(not any(words[i:]) and all(options), 'Changed selection payload')
    return tokens, options


def _quest(disc):
    """Link a time-gated resident task, its two choices and the pub overlay."""
    import json
    from extract_radiata_resources import character_resource_id
    from field_event_reader import raw_page, symbols
    from native_actor_assets import character_component
    from native_dialogue_assets import alphabet
    from native_dialogue_windows import roster_names
    from map_surface_reader import _rbad

    letters = alphabet(disc.resource(26))
    names = roster_names(disc.resource(18), letters)
    resident = 167
    bank = character_component(disc.resource(character_resource_id(resident)),disc.resource(5),resident,7,1)
    source = member(bank,1)
    local = {n:label for n,label,_,_ in symbols(source)}
    talk = {p:(o,w) for p,o,_,_,w in commands(member(bank,4))}
    # The resting branch goes straight to ordinary duty text, bypassing
    # even a first introduction. The introduction returns before the job.
    require(talk[0xfc]==(2,[0x8700000b,0x110000,3]) and talk[0x130]==(2,[38])
            and talk[0x13c]==(20,[0x210,1,0x1d000000]) and talk[0x14c]==(20,[0xf16,1,1])
            and talk[0x15c]==(2,[0x8200000c,1,0]) and talk[0x16c]==(20,[0xf27,0x1d000000,1])
            and talk[0x18c]==(0x89,[8]) and talk[0x194]==(2,[793]),
            'Changed first meeting or off-duty precedence')
    from iso_road_encounters import _appointments
    from iso_scenes import WALKABLE_MAPS
    shifts=unpack_asset(member(disc.resource(185),resident,member(disc.resource(5),7)))
    resting=[]
    for area,begin,stop,slot,kind,tag in _appointments(commands(member(shifts,1)),WALKABLE_MAPS):
        require(area==31 and slot==1,'Changed bartender appointment')
        script=member(member(bank,2 if kind==2 else 0),tag)
        activity,={w[2] for _,o,_,_,w in commands(script) if o==20 and w[:2]==[0xf20,0x11000000]}
        if activity==talk[0xfc][1][2]:
            if resting and begin==resting[-1][1]:
                resting[-1]=(resting[-1][0],stop)
            else:
                resting.append((begin,stop))
    require(resting,'Missing bartender rest period')
    welcome=' '.join(map(str,[resident,0x20000+resident,len(resting),*[v for r in resting for v in r]]))
    require(talk[0x1c0] == (2,[0x81000072,272,0]) and talk[0x398] == (2,[0x1000050,353,1])
            and talk[0x3a8] == (2,[0x1000035,325,1]), 'Changed pub quest progression')
    _, offer = talk[0x464]
    accepted, = offer
    require(accepted == 0x10145 and talk[0x444] == (2,[0x5000004,0,1]) and
            talk[0x564] == (2,[0x5000072,0,2]), 'Changed acceptance or reply branch')
    reward = talk[0x634][1]
    require(talk[0x634] == talk[0x8d4] == (0x1b,reward) and reward[0] == 0x70018 and
            reward[1] >> 16 == 1 and talk[0x884][1][1:] == [0x600003e8,100], 'Unknown item reward')
    item = reward[1] & 65535

    lines, options, registered = [], {}, {}
    def bind(slot, name, tokens):
        cue = 0x520000 + slot
        require(cue not in registered, 'Duplicate quest link')
        registered[cue] = True
        lines.append((cue,name,tokens,None))
        return cue

    def at(pc):
        opcode, (key,) = talk[pc]
        require(opcode == 0x89, 'Changed resident dialogue sequence')
        if key+0x520000 in registered:
            return key+0x520000
        data = raw_page(source,key)
        if key in (23,26):
            tokens, options[key] = _choice(data, letters)
        else:
            tokens = _decode_packet(data, letters, local)
        for token in tokens:
            if 'actor' in token and not token['actor']['character']:
                token['actor'] = dict(character=resident,variant=0)
        return bind(key,names[resident],tokens)

    outer = 20
    overlay = unpack_asset(member(disc.resource(outer+206),1))
    door, = [r for r in _rbad(overlay,outer) if r['destination'] == 31]
    inner, contact = door['destination'], door['trigger']
    task, = [w[0]&65535 for _,o,f,_,w in _rows(disc,outer,door['task']) if (o,f)==(4,0x83) and w[0]>>16==255]
    gate = {p:(o,w) for p,o,_,_,w in _rows(disc,outer,task)}
    require(gate[0x3c][1][1:] == [325,1] and gate[0xa4]==(6,[400]) and gate[0xbc]==(4,[1]) and
            gate[0x1c][1][:2]==[0x400002b,0x40000007] and gate[0x2c][1][:2]==[0x84000027,0x40000007],
            'Changed timed pub access')
    start, end = (gate[p][1][2]//60 for p in (0x2c,0x1c))
    sign = raw_page(unpack_asset(member(disc.resource(outer+206),6)),gate[0x60][1][0])
    # A nameless map notice indexes speaker zero instead of supplying an
    # actor table. Supply a neutral layout owner; no portrait or name strip.
    require(sign[4:8] == bytes(4) and sign.count(b'\x0e\x20\0\0') == 1 and
            sign.count(b'\x0e\x4e\0\0\0\0') == 1, 'Changed notice format')
    sign = (sign[:4]+struct.pack('<II',1,0)+sign[8:]).replace(b'\x0e\x20\0\0',b'\x0e\x20\x01\0')
    sign = sign.replace(b'\x0e\x4e\0\0\0\0',b'\x0e\x4e\x01\0\x01\0')
    sign_tokens = _decode_packet(sign,letters)
    speeds = [i for i,t in enumerate(sign_tokens) if t['op']=='text_speed']
    require(len(speeds)==2 and sign_tokens[speeds[1]]['value']==0,'Changed notice speed')
    # Instant speed overrides the default before the first glyph.
    del sign_tokens[speeds[0]]
    closed = bind(120,'-',sign_tokens)
    rows, packets = _event(disc,400,1)
    inside, outside = [], []
    here = outer
    for pc,op,mode,w in rows:
        if (op,mode) == (0x40,1):
            here, = w
        elif op == 0x89:
            page, = w
            tokens = packets[page]
            window = next(t for t in tokens if t['op']=='name_window')
            actor = window['actor']['character']
            name = names[actor]
            if window['style'] == 2:
                name = ''.join(t.get('text','') for t in packets[window['name_id']])
            # Style five is the still-unidentified group before Jack
            # encounters the burglars. The caller uses no name or portrait.
            if window['style']==5:
                name = '-'
            for t in tokens:
                if 'actor' in t:
                    a = t['actor']
                    require(a['variant']==0 or (a['character'],a['variant'])==(3,1),
                            'Unknown pub cutscene variant')
                    t['actor'] = dict(character=0 if name=='-' or window['style']==2 else a['character'],variant=0)
                if t['op']=='name_window' and t['style']==5:
                    t['style']=1
            (inside if here==inner else outside).append(bind(256+page,name,tokens))
    marks = {w[0]&65535:1 for _,op,mode,w in rows if (op,mode)==(16,0) and w[0]>>16==1 and w[0]&65535}
    require(353 in marks and len(inside)==9 and len(outside)==6, 'Changed pub scene boundary')
    return_at, = [r for r in _rbad(unpack_asset(member(disc.resource(inner+206),1)),inner)
                  if r['destination']==outer]
    rules = []
    def branch(location, point, actor, checks, cues, writes=None, *, during=None, choice=0,
               answers=(0,0), transfer=(0,0), award=0, full=0):
        writes = writes or {}
        args = [location,point,actor,*(during or (0,86400)),*transfer,len(checks),len(cues),len(writes),
                award,full,*answers]
        for opt in options[choice] if choice else ('',''):
            args.append(json.dumps(opt,ensure_ascii=False))
        rules.append(' '.join(map(str,[*args,*[v for pair in checks.items() for v in pair],*cues,
                                        *[v for pair in writes.items() for v in pair]])))

    # Branch labels are converter-local. Only quest completion, the report
    # stage (actor property 18), and authored event flags enter the journal.
    report, declined, returning, retry = range(PENDING+1,PENDING+5)
    branch(inner,0,resident,{272:1,353:0,325:0,declined:0},[at(0x424),at(0x434)],choice=23,answers=(1,2))
    branch(0,1,0,{},[at(0x47c)],{accepted & 65535:1})
    branch(0,2,0,{},[at(0x454)],{declined:1})
    branch(inner,0,resident,{272:1,353:0,325:1},[at(0x4d8)])
    branch(outer,contact,0,{325:0},[closed],during=(start,end))
    branch(inner,0,0,{272:1,325:1},inside,{325:0,returning:1},during=(start,end),
           transfer=(return_at['destination'],return_at['point']))
    branch(outer,0,0,{returning:1},outside,{**marks,returning:0})
    branch(inner,0,resident,{272:1,353:1,report:0},[at(0x554)],choice=26,answers=(3,4))
    branch(0,3,0,{},[at(0x584),at(0x594)],{report:1},award=item,full=at(0x76c))
    branch(0,4,0,{},[at(0x74c)],{report:1})
    branch(inner,0,resident,{272:1,353:1,report:1,retry:1},[at(0x834)],{retry:0},award=item,full=at(0x76c))
    # Both answers commit property 18=2 and jump back to regular duty on
    # subsequent visits. The adjacent page 30 block has no incoming edge.
    require(talk[0x4e8]==(2,[0x7ffff36,0x120000,2]) and talk[0x4f8]==(2,[0x70000b4,0x120000,3])
            and talk[0x574]==talk[0x73c]==talk[0x7d8]==(20,[0xf20,0x12000000,2])
            and talk[0x75c]==(20,[0xf20,0x12000000,3]), 'Changed bartender report or retry')
    # Only property 15 (conversation count) expires. Story bits and
    # property 18 (e.g. the bartender's report) are NOT part of the reset.
    cooldowns = []
    def cooldown(actor,task,*latches):
        require(task[0x38]==(0x12,[1]) and task[0x40]==(20,[0x112,1,0x54])
                and task[0x50]==(2,[0x82000004,0x40000001,216000])
                and task[0x60]==(20,[0xf20,0xf000000,0]) and task[0x70]==(0x12,[0x54]),
                'Changed elapsed-time talk reset')
        cooldowns.append(' '.join(map(str,[actor,task[0x50][1][-1]//60,len(latches),*latches])))

    # Captain, Ridley and Clive use alternate character banks while on
    # leave. 0x30698 switches their first/second-day speech.
    for job,_,bank_number,bank in leisure(disc,disc.resource(5)):
        area,actor=job[:2]
        task={p:(o,w) for p,o,_,_,w in commands(member(bank,4))}
        require(any(o==2 and w[1:]==[0x40030698,1] for o,w in task.values()),
                'Changed party day predicate')
        goblin={2:4635,3:4636,68:4637}[actor]
        require((16,[goblin]) in task.values(),'Missing post-pub reaction')
        texts=member(bank,1)
        offered={}
        def route(page):
            if page in offered:return offered[page]
            require((0x89,[page]) in task.values(),'Missing party dialogue command')
            raw=_decode_packet(raw_page(texts,page),letters)
            for t in raw:
                if 'actor' in t and t['actor']['character']==9900:t['actor']['character']=1
            starts=[i for i,t in enumerate(raw) if t['op']=='glyph_run']
            # Distinct speakers (e.g. Ridley answering a question put
            # to Ganz) need distinct name windows and expression owners.
            result=[]
            for i,j in enumerate(starts):
                part=raw[j:starts[i+1] if i+1<len(starts) else -1]
                speaker,=[t['actor']['character'] for t in part if t['op']=='speaker']
                require(speaker in (1,2,3,68) and i<16,'Unknown party speaker')
                result.append(bind(1024+actor*256+page*16+i,names[speaker],part+[raw[-1]]))
            offered[page]=result
            return result
        # Property 15 starts at zero, and increments AFTER the <=1
        # comparison (inverted >1). New threshold keys deliberately do
        # not reinterpret old single-page 'seen' bits as talk counts.
        once=PENDING+300+actor*3
        twice,third=once+1,once+2
        cooldown(actor,task,once,twice,*([third] if actor==68 else []))
        def speak(checks,pages,effects=None):
            branch(area,0,actor,{272:1,**checks},[cue for page in pages for cue in route(page)],effects)
        if actor==2:
            require(task[0xcc]==(2,[0x1000025,4638,0]) and task[0x170]==(16,[65536+4638])
                    and task[0x128]==(2,[0x100004f,goblin,1]) and task[0x274]==(16,[goblin])
                    and task[0x138]==(2,[0x1000053,4691,1]) and task[0x27c]==(16,[65536+4691]),
                    'Changed captain greeting or goblin response')
            require(task[0x158]==(2,[0x87000053,0x600f0000,1])
                    and task[0x178]==task[0x2b4]==(20,[0xf21,0xf000000,1]),'Changed captain counter')
            speak({4638:0},[0,1],{4638:1,once:1})
            speak({goblin:1},[5],{goblin:0,4691:1})
            speak({4691:1},[5])
            speak({NEXT_DAY:1},[2])
            speak({once:0},[3],{once:1})
            speak({twice:0},[3],{twice:1})
            speak({},[4])
        else:
            # Both scripts test 4636, but Clive clears 4637. Deliberately
            # preserve that asymmetry: talking to Ridley first matters.
            pc,clear = (0xcc,0xf4) if actor==3 else (0x140,0x168)
            require(task[pc]==(2,[0x1000006,4636,1]) and task[clear]==(16,[goblin]),
                    'Changed party goblin branch')
            comparisons=(0x140,0x1d0) if actor==3 else (0x190,0x208)
            require(all(task[p][1][1:]==[0x600f0000,1] and task[p][1][0]>>24==0x87 and
                        task[p+16+4*(task[p][1][0]&0xffffff)]==(20,[0xf21,0xf000000,1])
                        for p in comparisons) and task[clear+8]==(20,[0xf21,0xf000000,1]),
                    'Changed party conversation counter')
            reaction=task[pc][1][1]
            for latch in (once,twice,third)[:2 if actor==3 else 3]:
                speak({reaction:1,latch:0},[4 if actor==3 else 5],{goblin:0,latch:1})
            speak({reaction:1},[4 if actor==3 else 5],{goblin:0})
            later=2 if actor==3 else 3
            speak({NEXT_DAY:1,once:0},[later],{once:1})
            speak({NEXT_DAY:1,twice:0},[later],{twice:1})
            speak({NEXT_DAY:1},[later+1])
            speak({once:0},[0],{once:1})
            speak({twice:0},[0],{twice:1})
            if actor==68:
                require(task[0x1a0]==(2,[0x700000a,0xf0000,2])
                        and task[0x1d8]==(20,[0xf21,0xf000000,1]),'Changed Clive follow-up')
                speak({third:0},[1],{third:1})
            speak({},[1 if actor==3 else 2])
    from iso_road_encounters import elder_assignment
    index = disc.resource(5)
    def dialogue(actor,bank,pcs):
        task = {p:(o,w) for p,o,_,_,w in commands(member(bank,4))}
        text = member(bank,1)
        dictionary = {n:label for n,label,_,_ in symbols(text)}
        pages = {}
        for pc in pcs:
            op,(page,) = task[pc]
            require(op==0x89 and page<256 and page not in pages,'Changed resident quest dialogue')
            tokens = _decode_packet(raw_page(text,page),letters,dictionary)
            for t in tokens:
                if 'actor' in t:
                    require(t['actor']['character'] in (0,actor),'Unexpected conversation participant')
                    t['actor'] = dict(character=actor,variant=0)
            pages[page] = bind(65536+256*actor+page,names[actor],tokens)
        return task,pages
    # The elder's house bank is selected by the same task that changes
    # his schedule. The next-day branch changes pages, not quest status.
    job,_,_,bank = elder_assignment(disc,index)
    area,elder = job[:2]
    task,pages = dialogue(elder,bank,[0x1a8,0x1c8,0x1d8,0x218,0x238,0x248,0x268,0x278])
    require(task[0x140]==(2,[0x1000042,4633,1]) and task[0x150]==(2,[0x1000046,4933,1])
            and task[0x160][1][1:]==[0x40030698,1] and task[0x258]==(16,[4633])
            and task[0x260]==(16,[65536+4933]) and marks[4633], 'Changed elder response')
    branch(area,0,elder,{272:1,4633:1},[pages[6]],{4633:0,4933:1})
    branch(area,0,elder,{272:1,4933:1},[pages[7]])
    counters=range(PENDING+300+elder*3,PENDING+303+elder*3)
    cooldown(elder,task,*counters)
    for day in (0,1):
        pc=0x178+day*0x70
        require(task[pc]==(2,[0x700000c,0xf0000,2]) and task[pc+16]==(2,[0x7000010,0x400f0000,3])
                and task[pc+32]==task[pc+64]==(20,[0xf21,0xf000000,1]),'Changed elder conversation count')
        for latch,page in zip(counters,(0,0,1)):
            branch(area,0,elder,{272:1,NEXT_DAY:day,latch:0},[pages[day*3+page]],{latch:1})
        branch(area,0,elder,{272:1,NEXT_DAY:day},[pages[day*3+2]])
    # Grigory's incident report advances only during distillery work
    # (activity property 17 == 4). The thank-you takes precedence over
    # that test even when he is out walking or drinking in the pub.
    actor = 168
    bank = character_component(disc.resource(character_resource_id(actor)),index,actor,7,1)
    task,pages = dialogue(actor,bank,[0x554,0x5c0,0x47c,0x4d8])
    require(task[0xf4]==(2,[0x10000bf,4634,1]) and task[0x104]==(2,[0x10000de,4934,1])
            and task[0x114]==(2,[0x87000008,0x110000,4])
            and task[0x124][1][1:]==[0x2121f,2] and task[0x134][1][1:]==[0x2121f,1]
            and task[0x410]==(16,[4634]) and task[0x418]==(16,[65536+4934])
            and task[0x420]==(20,[0xf00,0x2121f,0]) and marks[4634], 'Changed brewer response')
    schedules = unpack_asset(member(disc.resource(185),actor,member(index,7)))
    shifts = list(_appointments(commands(member(schedules,1)),WALKABLE_MAPS))
    for area in sorted({s[0] for s in shifts}):
        branch(area,0,actor,{4634:1},[pages[30]],{4634:0,4934:1,LIQUOR_LOW:0,LIQUOR_HIGH:0})
        branch(area,0,actor,{4934:1},[pages[31]])
    for area,start,stop,slot,kind,tag in shifts:
        script = member(member(bank,2 if kind==2 else 0),tag)
        activity, = {w[2] for _,o,_,_,w in commands(script) if o==20 and w[:2]==[0xf20,0x11000000]}
        if activity==4:
            for page in (28,29):
                require(task[0x4f8 if page==28 else 0x564]==(20,[0xf02,0x2121f,1]),
                        'Changed brewer progress decrement')
                branch(area,0,actor,{272:1,LIQUOR_LOW:int(page==29),LIQUOR_HIGH:int(page==28)},
                       [pages[page]],{LIQUOR_LOW:int(page==28),LIQUOR_HIGH:0},during=(start,stop))
    from iso_mine_events import append_notices, append_jobs
    turns=[]
    append_notices(disc, letters, names, bind, branch,turns)
    stages=[]
    append_jobs(disc, letters, names, bind, branch, stages)
    from iso_caravan import append
    append(disc,branch)
    # The diner owner comments on both directions of the fixture's
    # hinge. The second phase requests a separate event (0x12a).
    data=disc.resource(inner+206)
    task={p:(o,f,w) for p,o,f,_,w in _rows(disc,inner,202)}
    reactions=[]
    for phase,offset in enumerate((0x1e4,0x3e8)):
        require(task[offset]==(2,0,[0x8e000011,resident,0]) and
                task[offset+16]==(2,0,[0x700000d,0x110000+resident,3]),
                'Changed fixture resident guard')
        op,mode,args=task[offset+68]
        require((op,mode)==(0x89,0xc6) and task[0x5f4]==(0xb,3,[0x12a]),'Changed hinge response')
        packet=raw_page(unpack_asset(member(data,6)),args[0])
        tokens=_decode_packet(packet,letters)
        # Western RMF punctuation fallback used for the local apostrophe.
        for token in tokens:
            if token['op']=='text':token['text']=token['text'].replace('\ufffd',"'")
        require(all(t['actor']['character']==resident for t in tokens if t['op']=='speaker'),
                'Changed fixture speaker')
        cue=bind(0xa200+phase,names[resident],tokens)
        branch(inner,0x10000+2*202+phase,0,{},[cue])
        reactions.append(f'{inner} 202 {phase} {resident} {0x100000+resident*32+3}')
    return lines, [f'RADIATA_FIELD_BRANCHES_V1 {len(rules)} {retry}',*rules,
                   f'RADIATA_FIELD_COOLDOWNS_V1 {len(cooldowns)}',*cooldowns,
                   f'RADIATA_FIELD_INTERACTIONS_V1 {len(turns)} {len(reactions)}',*turns,*reactions,
                   'RADIATA_FIELD_GREETINGS_V1 1',welcome], stages


def append_dialogue(disc, bank, actions, cues, names):
    from export_native_postcombat_dialogue import compile_runs
    from iso_field_transports import warnings
    for cue, name, tokens, voice in (*_lines(disc), *_quest(disc)[0], *warnings(disc)):
        require(cue not in cues, 'Duplicate quest cue')
        # compile_runs links local voice IDs; replace its one-page scratch
        # namespace with the persistent shared story voice binding.
        source = dict(id=0, tokens=tokens)
        native, info, linked = compile_runs(dict(bank, messages=[source]), {0: 0})
        require(bool(voice) == bool(linked), 'Unresolved field voice')
        if voice:
            page, = native['messages']
            token, = [t for t in page['tokens'] if t['op'] == 'voice']
            token['clip'] = voice[1]
        names[cue], cues[cue] = name, []
        for page in native['messages']:
            i = len(bank['messages']) + 1
            require(i < 65536, 'Too many dialogue pages')
            bank['messages'].append(dict(page, id=i))
            actions[i] = dict(info[page['id']], follow=None)
            cues[cue].append(i)


def _float(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def _stages(disc):
    """Snapshot absolute world poses at speech waits, not debug starts.

    The caravan instead derives its anchors from the live shot sequence,
    because its actor doubles and exits can switch mid-window.
    Attached props, additive rotations and walking tasks are not absolute
    actor placement commands.
    """
    allowed = {
        (501,4): {1, 2, 3, 68, 163},
        (400,1): {1, 202, 210, 211, 0x10003},
    }
    for (group, event), cast in allowed.items():
        rows, _ = _event(disc, group, event)
        poses, hidden = {}, set()
        start = CUE_BASE + event*128 if group==501 else 0x520100
        for i, (pc, op, mode, words) in enumerate(rows):
            if op == 0x89:
                cue = start + words[0]
                snapshot = {}
                for instance, pose in poses.items():
                    if instance in hidden:
                        continue
                    owner = instance & 65535
                    require(owner not in snapshot, 'Overlapping event copies')
                    snapshot[owner] = pose
                require(1 in snapshot, 'Missing player at speech wait')
                yield cue, snapshot
                continue
            if not words:
                continue
            actor = 1 if words[0]==9900 else words[0]
            if actor not in cast:
                continue
            if (op, mode) == (0x21,1) and words[1] == 1:
                poses.pop(actor,None)
            elif (op, mode) == (0x32,1):
                if words[1]==328:
                    alpha = _float(words[3])
                elif words[1]==0x6000014a:
                    alpha = _float(words[-1])
                else:
                    continue
                require(alpha in (0,1), 'Unknown actor stage opacity')
                (hidden.discard if alpha else hidden.add)(actor)
            elif (op, mode) == (0x30,0x81) and words[1] in (0,65536):
                offset, turn, kind, rotate = rows[i+1]
                require(len(words)==5 and (offset,turn,kind)==(pc+24,0x2d,1) and
                        rotate[:2]==[words[0],0x101c8], 'Incomplete field stage pose')
                poses[actor] = (*map(_float,words[2:]),_float(rotate[-2]))


def _terminal(rows, family):
    dest = point = 0
    hour = 255
    flags, shifts, party, pose = {}, {}, None, None
    if family != 501:     # Warning only. Never project control cleanup into a save.
        return dest, point, hour, flags, shifts, party, pose
    at = {p:(op, f, w) for p, op, f, w in rows}
    for pc, op, mode, w in rows:
        if op == 16 and mode == 0:
            flag, value = w[0] & 65535, w[0] >> 16
            if 0 < flag < 8000:
                require(value <= 1, 'Nonboolean field flag write')
                flags[flag] = value
        elif (op,mode)==(16,2) and w[0]&65535==4639:
            value=w[0]>>16
            require(value<=3,'Changed brewer progress')
            flags[LIQUOR_LOW],flags[LIQUOR_HIGH] = value&1,value>>1
        elif (op, mode) == (0x40, 1):
            dest, = w
        elif (op, mode) == (0x40,0x81):
            # The post-report sleep call reloads the room stored in register
            # 73. Resolve the assignment instead of treating 73 as a map.
            require(w==[73] and [a[2] for p,k,b,a in rows if p<pc and (k,b)==(0x14,0)
                    and a[:2]==[0xf10,w[0]]]==[dest] and at[pc+8]==(3,0,[0x200002]),
                    'Unresolved sleep return room')
        elif (op, mode) == (0x44, 0x33):
            if at[pc-8]==(3,0,[0x200002]) and at.get(pc-16)==(0x40,0x81,[73]):
                require(dest and point,'Reload without prior transfer')
                continue
            require(at[pc-8][:2] == (0x1c,2), 'Transfer without point')
            point = at[pc-8][-1][0] >> 16
        elif (op, mode) == (0xc5, 0):
            # C5 always writes HH:MM:00.00. FF:FF copies the current
            # hour/minute; it is not the same as no clock instruction.
            require(len(w)==1 and w[0]>>16==65535 and
                    (w[0]==0xffffffff or (w[0]&65535)<0x1800 and not w[0]&255),
                    'Unsupported field clock stamp')
            hour = 254 if w[0]==0xffffffff else (w[0] >> 8) & 255
        elif (op, mode) == (0xc0,1) and w[0] in (2,3,68):
            shifts[w[0]] = (w[1] & 65535, w[1] >> 16)
        elif (op, mode) == (0x18,1) and w == [1]:
            require(at[pc+8] == (0x18,2,[1]) and at[pc+16] == (0x18,3,[1]), 'Changed party clear')
            party = []
        elif (op, mode) == (0x1b,1) and w[0] == 0x70014 and w[1] >> 16 == 1:
            actor = w[1] & 65535
            require(party is not None and shifts[actor] == (0,5), 'Unprepared party member')
            party.append(actor)
        elif (op, mode) == (0x30,0x81) and w[0] == 1 and w[1] == 65536:
            rotate = at.get(pc+24)
            if rotate and rotate[:2] == (0x2d,1) and rotate[2][:2] == [1, 0x101c8]:
                pose = [*map(_float, w[2:]), _float(rotate[2][-2])]
    return dest, point, hour, flags, shifts, party, None if dest else pose


def _clock(disc):
    """Resolve a scheduler-owned calendar callback independent of map loads.

    The inn's task calls the global timer owner (265), not a synthetic quest
    marker. Its second task bank is installed by the elder's event. Both
    sleep and awake paths disarm the bit before dispatching the same event.
    """
    from extract_radiata_resources import character_resource_id
    from native_actor_assets import character_component
    rows, _ = _event(disc,501,4)
    program = {pc:(op,w) for pc,op,f,w in rows}
    _, countdown, days = program[0x2b94][1]
    owner, bank = program[0x2be0][1]
    require(owner == 265 and bank == 0x50002 and 1 <= days <= 7, 'Changed timer owner')
    timer = character_component(disc.resource(character_resource_id(owner)), disc.resource(5),owner,7,bank&65535)
    tasks = member(timer,2)
    setup = {p:(o,w) for p,o,_,_,w in commands(member(tasks,1))}
    task, = setup[0x24][1]
    test = {p:(o,w) for p,o,_,_,w in commands(member(tasks,task))}
    flag, zero = test[0xc][1]
    require(zero == 0 and program[0x2b8c] == (16,[65536|flag]) and test[0x210] == test[0x234] == (16,[flag])
            and test[0x220] == test[0x318] == (6,[501]) and test[0x228] == test[0x320] == (4,[5]),
            'Changed timer dispatch')
    day = {p:(o,w) for p,o,_,_,w in commands(member(disc.resource(184),0))}
    require(day[0x2158][1][1:] == [countdown,0] and day[0x2168] == (0x14,[0xf02,countdown,1])
            and test[0x28][1][1:] == [0x60000000|countdown,1] and
            test[0x7c][1][1:] == [0x60000000|countdown,0], 'Changed day countdown')
    require(test[0x38][1][1:] == test[0x90][1][1:] == [0x1034c,2] and
            test[0x48][1][2] == 7*216000 and test[0xa0][1][2] == 0 and
            test[0x58][1][2] == test[0xb0][1][2] == test[0xe4][1][2],
            'Changed rest branch')
    return f'RADIATA_FIELD_TIMER_V1 {flag} {days} {test[0xd4][1][2]//60} {test[0xe4][1][2]//60}'


def _report_countdown(rows):
    """Decode the report's assignment to a packed config-flag run."""
    program = {pc:(op,f,w) for pc,op,f,w in rows}
    flag = program[0x2a30][2][0] & 65535
    op, mode, (control, packed, days) = program[0x2a38]
    first, width = packed & 65535, (packed >> 16)+1
    require(program[0x2a30]==(16,0,[65536|flag]) and (op,mode,control)==(20,0,0xf00)
            and 0 < first < first+width < 8000 and width<=8 and 0<days<1<<width,
            'Changed report timer assignment')
    return flag, packed, first, width, days


def castle_calendar(disc):
    """Bind all three paths into the same event, including the rest interrupt.

    Calendar ownership is global (resource 184), not an animation or a map
    arrival delay. Do not infer the room summons from Earth Valley's task 5.
    """
    from extract_radiata_resources import character_resource_id
    from native_actor_assets import character_component

    def task(bank,slot):
        return {pc:(o,f,w) for pc,o,f,_,w in commands(member(bank,slot))}

    rows = _event(disc,501,24)[0]
    flag, packed, first, width, days = _report_countdown(rows)
    report = {pc:(op,f,w) for pc,op,f,w in rows}
    owner, bank = report[0x2a84][2]
    require(report[0x2a84]==(0xc0,1,[265,0x50002]) and report[0x2554]==(0x13,0x80,[]),
            'Changed report scheduler')
    day = task(disc.resource(184),0)
    require(day[0x14]==(20,0,[0xf14,1000,24*60*60*60])
            and day[0x24]==(2,0,[0x2000871,0x80000025,1000])
            and day[0x34]==(20,0,[0x110,37,1000])
            and day[0x2158]==(2,0,[0x1000004,packed,0])
            and day[0x2168]==(20,0,[0xf02,packed,1]), 'Changed calendar day counter')
    timer = character_component(disc.resource(character_resource_id(owner)),disc.resource(5),
                                owner,7,bank&65535)
    tasks = member(timer,2)
    run = task(tasks,1)[0x44]
    require(run==(4,2,[10]),'Changed room timer owner')
    test = task(tasks,run[2][0])
    pending, = test[0x18][2]
    room = test[0x2b0][2][2]
    family, = test[0x3b8][2]
    event, = test[0x3c0][2]
    fade = test[0x2e4][2][0]&65535
    require(test[0xc]==test[0x24]==test[0x3e0]==(5,1,[flag,0])
            and test[0x74]==(2,0,[0x1ffffe7,0x60000000|packed,0])
            and test[0x2b0]==(2,0,[0x8c000044,9900,room])
            and test[0x2e4]==(0x67,0,[0x130000|fade])
            and test[0x3d4]==(16,0,[65536|pending])
            and test[0x18]==test[0x464]==test[0x474]==(16,0,[pending])
            and test[0x3b8]==test[0x568]==(6,0,[family])
            and test[0x3c0]==test[0x570]==(4,1,[event]), 'Changed room summon dispatch')
    # The clock mask 6 reads hours and minutes only. Both upper bounds
    # are exclusive. Sleep jumps to 474 *before* the countdown test at 74.
    start, end, night = (test[p][2][-1] for p in (0x88,0x98,0x50))
    require(test[0x88]==(2,0,[0x84000006,0x40000006,start])
            and test[0x98]==(2,0,[0x04000002,0x60000006,end])
            and test[0x430]==(2,0,[0x84000008,0x40000006,start])
            and test[0x440]==(2,0,[0x04000004,0x60000006,end])
            and test[0x30]==test[0x3ec]==(2,0,[0x8100000c,0x1034c,2])
            and test[0x40]==test[0x3fc]==(2,0,[0x84000008,0x40000006,0])
            and test[0x50]==test[0x40c]==(2,0,[0x04000004,0x60000006,night])
            and test[0x60]==(2,0,[(0x474-0x68)//4])
            and test[0x41c]==(2,0,[(0x474-0x424)//4])
            and all(v%3600==0 for v in (start,end,night)), 'Changed summon time windows')
    rest = {pc:(o,f,w) for pc,o,f,w in _event(disc,800,5)[0]}
    skip = rest[0xf88][2][1]
    hour = (test[0x560][2][0]>>18)&31
    require(rest[0x20]==(2,0,[0x20003e6,1000,10000])
            and rest[0xf88]==(2,0,[0x81000059,skip,0])
            and rest[0xf98]==(16,1,[0x2034c]) and rest[0xfa0]==(4,0x12,[1,owner])
            and rest[0xfac]==(3,0,[1,0x42700000])
            and test[0x3b0]==test[0x558]==rest[0x10bc]==(16,1,[844])
            and test[0x560]==(0x12,0,[0xff800000|(hour<<18)]),'Changed sleep interrupt')
    entry = {pc:(o,f,w) for pc,o,f,_,w in _rows(disc,room,0)}
    guards = [entry[p][2][1] for p in (0xc,0x1c,0x54)]
    require(guards==[220,1661,4414] and entry[0x8c]==(2,0,[0x81000009,pending,1])
            and entry[0x9c]==test[0x3b8] and entry[0xa4]==test[0x18]
            and entry[0xb4]==test[0x3c0], 'Changed room entry priority')
    target = {pc:(o,f,w) for pc,o,f,w in _event(disc,family,event)[0]}
    require(target[0x34]==(16,0,[flag]) and target[0x368]==(16,0,[pending]),
            'Changed summon disarm')
    return ' '.join(map(str,('RADIATA_ROOM_CALENDAR_V1',flag,pending,room,family,event,first,width,
                            days,start//3600,end//3600,night//3600,hour,fade,skip,*guards)))


def _report(disc):
    """Join the approach and two script jumps, not the map prefetches."""
    from iso_caravan import REPORT, messages, report_entry, report_reward, report_wake
    entry=report_entry(disc)
    require(not report_reward(disc) and report_wake(disc)[-1]==7, 'Unresolved overnight report')
    guards=(248,PENDING+212,PENDING+213)
    by_event={e:(r,m) for _,_,_,_,e,r,m in messages(disc) if e in REPORT}
    for i,(area,event) in enumerate(zip((169,174,169),REPORT)):
        rows,pages=by_event[event]
        yield area,entry if i==0 else 0,guards[i],501,event,rows,pages


def compile_story(disc):
    from iso_mission_script import mission_commands, party_setup, party_windows
    from iso_dialogue import events
    # Property 72 is separate from party slots. This field chapter begins
    # after 501/1; its two initial marker keys survive even when cleared.
    first=unpack_asset(member(events(disc,disc.resource(5),501),1))
    initial=mission_commands(member(first,0),1,501)
    friends=[r['joined'] for r in party_setup(initial) if 'joined' in r]
    markers=[r['operands'][0]&65535 for r in initial if r['opcode']==16 and
             r['operands'] in ([0x100f1],[0x100f2])]
    require(len(friends)==len(set(friends))==3 and markers==[241,242],'Changed companion introductions')
    friend_row=' '.join(map(str,['RADIATA_FIELD_FRIENDS_V1',len(markers),*markers,len(friends),*friends]))
    rules = []
    from iso_caravan import REPORT
    from itertools import chain
    resumes=[]
    for area, contact, guard, family, event, rows, messages in chain(_records(disc),_report(disc)):
        dest, point, hour, flags, shifts, party, pose = _terminal(rows, family)
        notices=list(party_windows(rows))
        if notices:
            require(party is not None and notices==([0x10000+a for a in party] or [0x50000]),
                    'Unresolved party window ownership')
        if event == 5:
            require(hour == 6 and dest == 49 and flags.get(272) == 0, 'Changed wake-up')
            flags[4432] = 0
            flags[PENDING] = 1
        if guard == PENDING:
            require(party == [2,3,68] and pose and flags[245] and len(notices)==3, 'Changed caravan departure')
            flags[PENDING] = 0
        if event == 4:
            require(party == [] and notices==[0x50000] and flags[272] and not flags[4538], 'Missing party/mine transition')
            require(not any(op==20 and w[1]>>24==72 for _,op,_,w in rows),'Changed friend status on disband')
        cues = [cue for cue,key,_ in _requests(event, rows) if key in messages]
        require(cues and len(cues) == len(set(cues)), 'Unresolved quest cue sequence')
        if family==501 and event in REPORT:
            i=REPORT.index(event)
            require((dest,point)==((174,1),(169,1),(163,1))[i],'Changed report landing')
            flags[guard]=0
            if i+1<len(REPORT):
                flags[PENDING+212+i]=1
            else:
                require(party==[] and notices==[0x50000] and flags[4449], 'Missing disband before forced wake')
                # Assignment 14.00 f00 writes a bit field, not one boolean.
                _,_,first,width,days = _report_countdown(rows)
                flags.update({first+bit:(days>>bit)&1 for bit in range(width)})
                resumes.append(f'{cues[0]} {dest} 800 5')
        def rule(location, trigger, required):
            header = [location, trigger, required, event, dest, point, hour, len(cues), len(flags),
                      len(shifts), -1 if party is None else len(party), int(bool(pose)), len(notices)]
            parts = [header, cues, *sorted(flags.items()), *((a, *v) for a,v in sorted(shifts.items()))]
            if party:
                parts.append(party)
            if pose:
                parts.append(pose)
            if notices:
                parts.append(notices)
            rules.append('\n'.join(' '.join(map(str, row)) for row in parts))
        rule(area, contact, guard)
        if event == 5:
            rule(29, WAKE, 272)
    stages = []
    from iso_mine_events import battle_table, shot_table
    from iso_caravan import cue_tests, sequence
    caravan=list(sequence(disc))
    _, branches, jobs = _quest(disc)
    for cue, poses in (*_stages(disc), *jobs, *((c,p) for c,p,*_ in caravan)):
        stages.append(' '.join(map(str,[cue,len(poses),*[v for actor, pose in sorted(poses.items())
                                                         for v in (actor,*pose)]])))
    return ('\n'.join([f'RADIATA_EARTH_STORY_V2 {len(rules)}', *rules, *branches, friend_row, _clock(disc),
                       f'RADIATA_FIELD_STAGE_V1 {len(stages)}', *stages, *battle_table(disc),
                       *shot_table(disc,[(c,*shot) for c,_,*shot in caravan]), *cue_tests(disc),
                       f'RADIATA_FIELD_RESUMES_V1 {len(resumes)}',*resumes]) + '\n').encode()


def compile_rest(disc):
    from iso_dialogue import events
    from export_native_field_mesh import export as mesh
    rest = unpack_asset(member(events(disc, disc.resource(5), 800), 5))
    tasks = {pc:(o, w) for pc,o,f,r,w in commands(member(rest, 0))}

    def at(pc, op):
        code, words = tasks[pc]
        require(code == op, 'Unexpected sleep command')
        return words

    require(at(0x618,2)[-1] == 29 and at(0x1238,2)[-1] == 29 and at(0xf98,16) == [0x2034c],
            'Changed inn rest/wake hooks')
    flag = at(0x978,0x32)[0]
    bank = at(0x940,0x20)[-1] & 65535
    require(flag == REST_ACTOR and bank == 0x1449 and at(0x978,0x32)==[flag,328,30,0] and
            at(0x19d4,0x32)==[flag,328,30,0x3f800000], 'Changed flag fade or sleep costume')

    def step(pc, yaw_pc):
        _, x, z, _ = at(pc,0x28)
        return (x^32768)-32768, 0, (z^32768)-32768, _float(at(yaw_pc,0x2d)[-1])

    start = step(0x98c,0x9c8)
    wake = (*map(_float, at(0x1884,0x30)[2:]), _float(at(0x189c,0x2d)[-2]))
    finish = step(0x19b4,0x19f4)
    hour = at(0x10dc,0xc5)[0] >> 8 & 255
    dark, light = (at(pc,0x67)[0] & 65535 for pc in (0xa3c,0x1958))
    delay = _float(at(0x1978,3)[1])
    _, variable, delta = at(0x52c,0x14)
    values = (*start, *wake, *finish, hour, dark, light, delay, variable, delta)
    contacts = {int(p[1]) for row in mesh(disc.resource(235),29).splitlines()
                if len(p := row.split()) == 11 and p[0] == b'1' and int(p[1]) >= 256}
    lines = [f'RADIATA_REST_V1 {len(contacts)}']
    for contact in sorted(contacts):
        activation = [(op,w) for _,op,_,_,w in _rows(disc,29,contact & 255)]
        require((6,[800]) in activation and (4,[0x40005]) in activation, 'Changed inn contact')
        lines.extend([f'29 {contact} "cast/{flag}/1/event-1401/" "cast/1/3/event-{bank:04x}/"',
                      ' '.join(f'{x:.9g}' for x in values)])
    return ('\n'.join(lines)+'\n').encode()


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    require(not wanted.difference(recipes()), 'Unregistered field story table')
    disc = Disc(iso)
    for name in sorted(wanted):
        path = output/name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as stream:
            stream.write((compile_story if name == STORY else compile_rest)(disc))
