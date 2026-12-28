"""Compile technique contact sounds separately from timed animation cues."""
import struct

from iso_battle import Battle
from iso_battle_speech import Overlay, actor_lines, alphabet, rules
from iso_scenes import ROAD_ROSTER
import iso_recruits
from iso_mission_visual import road_fighters, road_weapons
from iso_story_tables import encounter_music, MISSION_FIELDS
from native_combat_motion_events import motion_combat_commands
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset

ATTACKS = 'Config/attack-audio.txt'
VOCALS = 'Config/attack-vocals.txt'
MIXER = 'Config/roadbattle-audio.txt'
SPEECH = 'Config/roadbattle-speech.txt'
RULES = 'Config/roadbattle-speech-rules.txt'
THEFT = 'Config/battle-theft.txt'
PORTRAITS = 'Config/roadbattle-portraits.txt'
WIN = 'Config/roadbattle-victory.txt'
DEFEAT = 'Config/roadbattle-defeat.txt'
DEFEAT_IMAGES = 'Config/roadbattle-defeat-textures.txt'
LETTERS = 'Combat/Effects/GameOver/letters.png'
STREAK = 'Combat/Effects/GameOver/streak.png'


def recipes():
    return {ATTACKS, VOCALS, MIXER, SPEECH, RULES, THEFT, PORTRAITS, WIN, DEFEAT, DEFEAT_IMAGES, LETTERS, STREAK}


def theft_tables(src):
    """All actor pages, including hostiles absent from the recruit move table."""
    catalog=unpack_asset(src.read(183))
    moves,slots={},{}
    for actor in members(catalog):
        for page in techniques(unpack_asset(member(catalog,actor)))['sections']:
            for move in page['actions']:
                for i,param in enumerate(move['parameters']):
                    for code,bits in param['effect_pairs']:
                        if code&4095!=21:
                            continue
                        key=(actor,move['action'],i)
                        power=struct.unpack('<f',struct.pack('<I',bits))[0]
                        require(code==0x1015 and 0<power<=10 and key not in moves,
                                'Changed theft technique')
                        moves[key]=power
    # 2cb808..2cb92c: the grant's optional operand marks a personal
    # inventory slot. Do not offer sale stock or unmarked equipment.
    owner=None
    for c in src.bootstrap:
        op,mode,w=c['opcode'],c['flags'],c['operands']
        if (op,mode)==(0x15,1):
            owner=w[0]&65535
        elif (op,mode)==(0x19,32):
            item=w[0]&65535
            require(owner and owner<=304 and 0<item<1024 and w[1]==1,
                    'Changed personal theft grant')
            slots.setdefault(owner,[]).append(item)
    rows=[f'RADIATA_BATTLE_THEFT_V1 {len(moves)} {len(slots)}']
    rows.extend(f'{a} {c} {p} {power:.9g}' for (a,c,p),power in sorted(moves.items()))
    rows.extend(' '.join(map(str,[a,len(items),*items])) for a,items in sorted(slots.items()))
    return {a for a,_,_ in moves if a<=304}, ('\n'.join(rows)+'\n').encode()


def defeat(src, wanted):
    """Common loss event. The lettering is an animated plane actor, not a font."""
    import io
    import tempfile
    from pathlib import Path
    from field_event_reader import commands
    from iso_motions import actor_scene
    from native_actor_assets import bind_clip
    from iso_texture_fis import texture
    def sub(data, i):
        return unpack_asset(member(data, i))
    events = sub(sub(src.external(187, 9, 1), 10), 0)
    rows = {p:(op,flags,w) for p,op,flags,_,w in commands(events)}
    def get(p, code, mode):
        op, flags, words = rows[p]
        require((op,flags)==(code,mode), 'Changed common defeat sequence')
        return words
    def fp(w):
        return struct.unpack('<f',struct.pack('<I',w))[0]
    song, fadein = get(0x40,0x70,1)
    music = song & 65535
    if not {DEFEAT, DEFEAT_IMAGES, LETTERS, STREAK} & wanted:
        return music, {}
    actor = get(0xc,0x20,0x41)[0]
    model = src.component(actor,0,1)
    outputs = {}
    atlas = {LETTERS:0x14080, STREAK:0x11a80}
    if DEFEAT_IMAGES in wanted:
        outputs[DEFEAT_IMAGES] = (f'RADIATA_TEXTURES_V2\n2\nletters "{LETTERS}" straight\nstreak "{STREAK}" straight\n').encode()
    for name, offset in atlas.items():
        if name in wanted:
            png = io.BytesIO()
            texture(sub(model,1)[offset:],authored=False).save(png,'PNG')
            outputs[name] = png.getvalue()
    if DEFEAT not in wanted:
        return music, outputs
    with tempfile.TemporaryDirectory() as td:
        actor_data = actor_scene(model,actor,1,Path(td))
    motion = src.component(actor,5,1)
    def clip(p, mode):
        i = get(p,0x23,mode)[2]
        require(i>>24==3, 'Changed defeat clip bank')
        return bind_clip(actor_data,sub(motion,(i&65535)*2),allow_incomplete=True)
    intro, loop = clip(0xd4,1),clip(0xe4,0x21)
    curves = {row['node']:{ch['property']:ch['keys'] for ch in row['channels']} for row in intro['tracks']}
    opacity = {}
    for gap in intro['unresolved']['actor_animation']:
        ch = gap['channel']
        require(ch['source_type']==0x4b, 'Changed loss material animation')
        opacity[gap['node']] = tuple(struct.iter_unpack('<4f',bytes.fromhex(ch['source_payload'])))
    require(len(set(opacity.values()))==1 and len(opacity)==len(curves), 'Changed loss opacity curves')
    for gap in loop['unresolved']['actor_animation']:
        if 'channel' in gap:
            ch = gap['channel']
            require(ch['source_type']==0x49 and struct.unpack('<4f',bytes.fromhex(ch['source_payload']))==(0,1,0,0),
                    'Changed loss loop material')
        else:
            require(not any(bytes.fromhex(gap['source_payload'])), 'Changed loss auxiliary')
    def line(*v):
        return ' '.join(f'{x:.9g}' for x in v)
    require(get(0x160,2,0)[1]==0x20000 and get(0x19c,10,5)==[], 'Unknown defeat dismissal')
    target = get(0xf8,0x55,1)
    camera = get(0x124,0x52,18)
    spin = get(0x144,0x52,2)
    require(camera[0]==15 and spin[0]==0xffff0001 and target[2]==9953,
            'Changed loss camera orbit or active actor')
    timing = [music,song>>16,get(0x30,0x72,1)[0],fadein,get(0x58,0x67,16)[0]&65535,
              fp(get(0x150,3,0)[1]),get(0x170,0x67,0)[0]&65535,get(0x178,0x72,1)[0],
              fp(get(0x188,3,0)[1]),intro['motion_duration'],loop['motion_duration']]
    lines = ['RADIATA_ROAD_DEFEAT_V1 '+line(*timing),line(fp(target[4]),*map(fp,camera[1:4]),fp(spin[1]))]
    keys = next(iter(opacity.values()))
    lines += [str(len(keys)),*(line(*k) for k in keys),str(len(loop['tracks']))]
    for track in loop['tracks']:
        name = track['node']
        n = next(n for n in actor_data['nodes'] if n['name']==name)
        mesh = next(m for m in actor_data['meshes'] if m['id']==n['mesh'])
        v = mesh['vertices']
        streak = name not in curves
        require(mesh['texture'].endswith(f"{atlas[STREAK if streak else LETTERS]:08x}") and
                mesh['material']['blend']=='add','Changed defeat mesh')
        # Actor is turned by pi, so the local positive X edge is screen left.
        lines.append(line(int(streak),-max(r[0] for r in v)*n['scale'][0],min(r[1] for r in v)*n['scale'][1],
                          -min(r[0] for r in v)*n['scale'][0],max(r[1] for r in v)*n['scale'][1],
                          min(r[6] for r in v),min(r[7] for r in v),max(r[6] for r in v),max(r[7] for r in v)))
        repeat = {ch['property']:ch['keys'] for ch in track['channels']}
        start = curves.get(name,{})
        path = (repeat if streak else start)['position']
        lines.append(str(len(path)))
        for k in path:
            lines.append(line(k['time'],*k['value'],*k['incoming'],*k['outgoing']))
        for rotation in (start,repeat):
            keys = rotation.get('quaternion',[])
            lines.append(str(len(keys)))
            for k in keys:
                lines.append(line(k['time'],*k['value'],k['incoming'],k['outgoing']))
    outputs[DEFEAT] = ('\n'.join(lines)+'\n').encode()
    return music, outputs


def vocal_tracks(src, mode):
    """Resolve resident voice events by actual motion bank, not hit, target or weapon."""
    if mode == 'combat':
        from export_native_combat_trails import SELECTIONS
        tracks = [(actor, slot, clip) for actor, group, slot, clip in SELECTIONS if group == 3]
    else:
        require(mode in ('training', 'road'), 'Unknown voice roster')
        clips = {(actor, clip) for actor, clip, _, _ in attacks(src)}
        fighters = (road_fighters(src)+list(iso_recruits.fighters(src)[len(ROAD_ROSTER):])
                    if mode == 'road' else [(1, 3, 5), (2, 1, 1), (1139, 1, 1)])
        tracks = [(key, slot, clip) for key, _, slot in fighters
                  for actor, clip in clips if key & 65535 == actor]
        if mode == 'road':
            from iso_party_forms import forms
            for form in forms(src):
                tracks.extend((form.actor,form.slot,clip) for actor,clip in clips if actor==form.actor)
                # Collapse, like the cast, has a different vocal in each bank.
                tracks.extend((form.actor,slot,16) for slot in (form.day_slot,form.slot))
    banks = {}
    for key, slot, clip in sorted(tracks):
        actor = key & 65535
        if (actor, slot) not in banks:
            banks[actor, slot] = src.component(actor, 3, slot)
        event = unpack_asset(member(banks[actor, slot], 2*clip+1))
        for row in motion_combat_commands(event)['commands']:
            if row['opcode'] != 0x75:
                continue
            w = row['operands']
            # Both attached LOOK calls and unpositioned cast calls select
            # the speaker's 178 bank. 0x60 is common SFX, never a voice.
            if w[0] >> 16 not in (0x0f, 0x6f):
                continue
            frame = row['frame_marker']
            # -999 is motion setup, before the first time-indexed sample.
            if frame==-999:frame=0
            require(frame is not None and frame>=0 and len(w) >= 3 and w[2] <= 127, 'Invalid attack voice marker')
            yield f'combat/{key}/3/{slot}/{clip}', frame, 10000+actor, w[1], w[2]


def vocal_clips(src, mode):
    return {(bank, cue): f'Audio/Voice/Combat/actor-{bank-10000:04d}/resident-{cue:03d}.wav'
            for _, _, bank, cue, _ in vocal_tracks(src, mode)}


def victory(src):
    from field_event_reader import commands
    from native_story_assets import camera_curve
    script = unpack_asset(member(unpack_asset(member(src.external(187,9,1),1)),0))
    rows = {p:(op,flags,w) for p,op,flags,_,w in commands(script)}
    def get(p, code, mode):
        op, flags, words = rows[p]
        require((op,flags)==(code,mode), 'Changed common victory sequence')
        return words
    def fp(w):
        return struct.unpack('<f',struct.pack('<I',w))[0]
    music,fade = get(0x4c0,0x70,1)
    intro = get(0x4d4,0x67,16)[0]&65535
    wait = fp(get(0x704,3,0)[1])
    blur = fp(get(0x7b8,3,0)[1])
    limits = [get(p,2,0)[2] for p in (0x528,0x538)] + [get(0x518,0x14,0)[2]]
    lines = [f'RADIATA_ROAD_VICTORY_V1 {music&65535} {music>>16} {fade} {intro} {wait:g} {blur:g} {len(limits)}']
    for choice,offset in zip(limits,(0x558,0x5e4,0x670)):
        camera = get(offset,0x55,1)
        require(camera[2]==9953 and not camera[3] and not camera[5], 'Changed winner target')
        path = camera_curve(dict(opcode=0x56,flags=0,operands=get(offset+0x48,0x56,0)))['keys']
        lines.append(f'{choice} {fp(camera[4]):g} {len(path)}')
        for k in path:
            lines.append(' '.join(f'{v:.9g}' for v in (k['time'], *k['value'], *k['incoming'], *k['outgoing'])))
    return music&65535, ('\n'.join(lines)+'\n').encode()


def _strike_parameter(record):
    """Find the one contact payload, ignoring empty projectile launch slots."""
    params = record['parameters']
    if len(params) == 1:
        return params[0]
    # Some projectile techniques (e.g. 1072:25) reserve a silent launch
    # entry before the impact entry. Never fold multiple hits, status effects,
    # or authored sounds into a single contact. Launch cues live on the motion.
    active = [p for p in params if p['parameter_u16_18'] != 0xffff or
              p['parameter_u8_0f'] or p['parameter_float_10'] or p['parameter_float_14'] or
              p['parameter_u16_1a'] or any(a or b for a, b in p['effect_pairs'])]
    require(len(active) == 1, 'Ambiguous technique contact parameters')
    return active[0]


def _spell_release(src, motions, commands):
    """Release artist-authored chant effect. Its burst owns the cast sound."""
    start = motion_combat_commands(unpack_asset(member(motions, 2*13+1)))['commands']
    spawn, = [r for r in start if r['opcode']==0x20 and r['operands'][1]==17]
    release, = [r for r in commands if r['opcode']==0x23 and r['operands'][:2]==[9953,7]]
    actor, clip = spawn['operands'][0], release['operands'][2]
    require(clip>>24==3 and 4000<=actor<5000 and release['frame_marker'] is not None,
            'Unresolved spell release')
    bank = src.component(actor,5,1)
    burst = motion_combat_commands(unpack_asset(member(bank,2*(clip & 0xffffff)+1)))['commands']
    for row in burst:
        if row['opcode']==0x75:
            flags, cue, gain = row['operands']
            require(flags>>16==0x60 and 0<=gain<=127 and row['frame_marker'] is not None,
                    'Unresolved spell sound')
            yield release['frame_marker']+row['frame_marker'], cue, gain, 0


def attacks(src, parameters=None, contacts=None, *, recruits=True, effects=None):
    from iso_road_fighters import extra_strikes
    from iso_media import CAST_LIMIT
    # The same actor can be spawned many times. Instance number is not an
    # action selector. The actual weapon class selects Jack's technique page.
    roster = {(actor & 65535, model, slot) for actor, model, slot in road_fighters(src)}
    roster.add((1139, 1, 1))  # tutorial target
    shared = {a for a,_,_ in roster}
    companions = {}
    if recruits:
        for actor,model,slot,page,bank,clips in iso_recruits.profiles(src):
            kinds=iso_recruits.move_set(page)
            clips=tuple(c for c in sorted(kinds) if c not in (33,34))
            if actor in shared:
                require((actor,model if model&1 else model-1,slot) in roster,'Incompatible opponent action')
                clips=tuple(sorted(set(clips)|{25,26}))
            companions[actor]=clips
            roster.add((actor,model if model&1 else model-1,slot))
    bank = unpack_asset(src.read(183))
    weapon = road_weapons(src)[1]['item']
    category = struct.unpack_from('<H', unpack_asset(src.read(23)), 28*weapon+24)[0] >> 7 & 15
    extra = {}
    for actor,clip in extra_strikes(src):
        extra.setdefault(actor,[]).append(clip)
    for actor, model, slot in sorted(roster):
        pages = techniques(unpack_asset(member(bank, actor)))['sections']
        page, = (p for p in pages if all(sel in (0, active) for sel, active in
                 zip(p['selectors'], (0, model, category if actor == 1 else 0))))
        motions = src.component(actor, 3, slot)
        action = {row['action']: row for row in page['actions']}
        # Action 14 owns the support payload. Its looping preparation clip
        # 13 has only timed cues and a handoff to the release, not a strike.
        chants = (13,14) if actor in (53,57,68) else ()
        if chants:
            require(action[14]['metadata'][2]==7 and 13 not in action
                    and {26,27,28,29} <= members(motions).keys(), 'Changed support spell motions')
        requested = [*chants,*companions.get(actor,(25,26,*extra.get(actor,()),75))]
        if recruits and actor in (2,3):
            requested.extend(iso_recruits.move_set(page))
        if actor in companions and 14 in requested and 26 in members(motions):
            requested.append(13)
        for clip in dict.fromkeys(requested):
            if clip in (26,75) and (2*clip not in members(motions) or clip not in action):
                continue
            # Parameter +18 is the common-bank hit cue; 0xffff is silent.
            record = action[14 if clip==13 else clip]
            # A spell's first slot can be launch-only. Use the earliest
            # damaging parameter for this host's primary-contact projection.
            if (actor in companions or actor in (2,3)) and clip not in chants:
                param = next((p for p in record['parameters'] if p['parameter_u8_0f']),record['parameters'][0])
            else:
                param = _strike_parameter(record)
            hit = param['parameter_u16_18']
            if effects is not None:
                # The parameter that carries damage also owns its ordered
                # effect requests. Preserve all four slots verbatim, even
                # when the native handler does not yet interpret the ID.
                slots = [word for pair in param['effect_pairs'] for word in pair]
                require(len(slots) == 8, 'Changed technique effect slots')
                effects[actor,clip] = slots
            if clip in chants:
                require(hit==65535 and not param['parameter_u8_0f'] and not param['parameter_float_14']
                        and not param['parameter_u16_1a'], 'Support spell cannot deal strike damage')
            if parameters is not None:
                parameters[actor,clip] = (param['parameter_u8_0f'],param['parameter_float_14'],
                                          param['flags_02'],record['metadata'][2],record['metadata'][4])
            if contacts is not None:
                # 3860f0..386120 converts the selected contact's +1a halfword
                # into runtime +18. This is independent of an audio cue's
                # stop marker and is not taken from a projectile's launch slot.
                # 385f60..385fd0 scales raw +10 and +06 to a force and
                # pitch; keep source units for the native impulse handler.
                contacts[actor,clip] = (param['parameter_u16_1a'], param['angle_degrees_06'],
                                        param['parameter_float_10'])
            cues = []
            commands = motion_combat_commands(unpack_asset(member(motions, 2*clip+1)))['commands']
            for row in commands:
                if row['opcode'] != 0x75:
                    continue
                w = row['operands']
                # Actor-relative calls are scheduled separately in vocal_tracks.
                if w[0] >> 16 == 0x60 or (w[0]==0x200000 and w[1] in CAST_LIMIT):
                    stop = next((cmd['frame_marker'] for cmd in commands if cmd['opcode'] == 0x76
                                 and cmd['frame_marker'] is not None and cmd['frame_marker'] > row['frame_marker']), 0)
                    if w[1] in CAST_LIMIT:
                        # The charge motion loops until the AI releases or
                        # cancels it, so its stop is on the cleanup marker.
                        if not stop:
                            require(clip==13 and any(cmd['opcode']==0x76 and cmd['frame_marker'] is None
                                    for cmd in commands), 'Bounded effect missing its stop')
                            stop = row['frame_marker'] + CAST_LIMIT[w[1]]
                        require(0 < stop-row['frame_marker'] <= CAST_LIMIT[w[1]],
                                'Effect window exceeds rendered sound')
                    require((w[2]&65535) <= 255, 'Unsupported common cue gain')
                    cues.append((row['frame_marker'], w[1], w[2]&65535, stop))
                elif row['header']==0x80410475 and w[0]==0 and w[3]==9962:
                    # Object-relative common cue at the summon tick. 9962
                    # owns the effect, not a voice bank or a stop command.
                    frame=row['frame_marker']
                    require(any(r['frame_marker']==frame and r['opcode']==0x20 and
                                r['operands'][1]==17 and r['source_offset']<row['source_offset']
                                for r in commands) and 0<=w[2]<=127,
                            'Detached summon sound')
                    cues.append((frame,w[1],w[2],0))
            if clip==14 and chants:
                cues.extend(_spell_release(src,motions,commands))
            yield actor, clip, hit, cues


def common(cue):
    return f'Audio/Effects/Combat/Common/cue-{cue:03d}.wav'


def contact_overrides(overlay):
    """Miss, successful block and guard break replace the technique hit cue."""
    sites = (0x39d24c, 0x39d268, 0x39d280)
    cues = tuple(overlay.imm(pc) for pc in sites)
    require(all(overlay.get(pc, 'I')[0] >> 16 == 0x241e for pc in sites) and
            cues == (17, 67, 69) and overlay.imm(0x39d22c) == 112 and
            overlay.imm(0x39d248) == 220 and overlay.imm(0x39d274) == 3,
            'Changed battle contact sound overrides')
    return cues


def tables(src, wanted):
    if {THEFT,SPEECH,MIXER} & wanted:
        thieves, theft = theft_tables(src)
        if THEFT in wanted:
            yield THEFT, theft
    if {MIXER, DEFEAT, DEFEAT_IMAGES, LETTERS, STREAK} & wanted:
        loss, outputs = defeat(src, wanted)
        yield from outputs.items()
    if VOCALS in wanted:
        markers = sorted({row for mode in ('combat', 'training', 'road') for row in vocal_tracks(src, mode)})
        lines = [f'RADIATA_ATTACK_VOCALS_V1 {len(markers)}']
        lines.extend(' '.join(map(str, row)) for row in markers)
        yield VOCALS, ('\n'.join(lines)+'\n').encode()
    if {WIN, MIXER} & wanted:
        fanfare, win = victory(src)
        if WIN in wanted:
            yield WIN, win
    if PORTRAITS in wanted:
        from native_combat_geometry import decode_geometry
        from iso_party_forms import forms
        roster=[*iso_recruits.roster(src),*((f.actor,f.model) for f in forms(src))]
        lenses = [f'RADIATA_COMBAT_PORTRAITS_V1 {len(roster)}']
        for actor, model in roster:
            component = src.component(actor, 0, model)
            xyz = struct.unpack_from('<3f', unpack_asset(member(component, 0)), 0x30)
            geo = decode_geometry(unpack_asset(member(component, 2)))
            move, = [x for x in geo['owners'] if x['name'] == 'MoveAtr' and x['flags']&16 and x['first_shape'] >= 0]
            shape = geo['shapes'][move['first_shape']]
            require(shape['kind'] == 1 and shape['flags']&32, 'Unsupported movement anchor')
            height = shape['radius']-shape['center'][1]
            lenses.append(f'{actor} {model} ' + ' '.join(f'{v:.9g}' for v in (height,*xyz)))
        yield PORTRAITS, ('\n'.join(lenses)+'\n').encode()
    if {SPEECH, RULES, MIXER} & wanted:
        events, triggers, _ = rules(src)
        overlay = Overlay(src)
        ko = overlay.imm(0x39c478)
        require(ko == 208, 'Changed enemy knockout dispatch')
        # 3bdb60 evaluates the winner before tallying experience/restoring HP.
        victories = [overlay.imm(site) for site in (0x3bdbf0, 0x3bdc30)]
        require(victories == [219,221] and overlay.number(0x3bdbd4)==3600 and
                overlay.number(0x3bdc0c,0x3bdc10)==overlay.number(0x3af3d8,0x3af3dc),
                'Changed victory speech rules')
        # Jack can receive recovery but cannot be given an order.
        extra = [204, 206, ko, victories[0], 220, victories[1]]
        events.extend(extra)
        if RULES in wanted:
            # The item gain/loss events are conditional on the speaker's role.
            triggers[3] = str(len(events)+2)
            for event in extra+[225,226]:
                triggers.append(' '.join(map(str, (event,*overlay.get(0x3f3640 + 4*(event-200), 'BBH')))))
            yield RULES, ('\n'.join(triggers)+'\n').encode()
        if {SPEECH, MIXER} & wanted:
            lines, clips, letters = [], {}, alphabet(src.read(26))
            for actor, _ in ROAD_ROSTER:
                actor_rows, audio = actor_lines(src, letters, actor,
                    [e for e in events if e != 204 or actor != 1])
                lines.extend(actor_rows)
                clips.update(audio)
            for actor in [1,*sorted(thieves)]:
                actor_rows, audio = actor_lines(src,letters,actor,[226 if actor==1 else 225])
                lines.extend(actor_rows)
                clips.update(audio)
            if SPEECH in wanted:
                lines.insert(0, f'RADIATA_COMBAT_SPEECH_V2 {len(lines)}')
                yield SPEECH, ('\n'.join(lines)+'\n').encode()
    if not {ATTACKS, MIXER} & wanted:
        return
    parameters, contacts, effects = {}, {}, {}
    rows = list(attacks(src, parameters, contacts, effects=effects))
    if ATTACKS in wanted:
        # 39d904..39d9d0 applies the contact hold only when the target
        # or root attacker matches the current player (instance zero).
        overlay = Overlay(src)
        require([overlay.get(pc, 'I')[0] for pc in
                 (0x385f60, 0x385f84, 0x3860f0, 0x386120, 0x39d904, 0x39d930, 0x39d960, 0x39d980, 0x39d9b0, 0x39d9d0)] ==
                [0xc4a10010, 0x96630006, 0x9663001a, 0xe6800018, 0xc6740018, 0x94420830,
                 0x10430015, 0x94420830, 0x14620009, 0xe434f9c8],
                'Changed contact impulse, hold parameter or ownership')
        lines = [f'RADIATA_ATTACK_AUDIO_V4 {len(rows)}']
        for actor, clip, hit, cues in rows:
            kind,power,flags,gate,gain = parameters[actor,clip]
            hold,angle,extent = contacts[actor,clip]
            require(0 <= extent <= 1e6, 'Invalid contact impulse')
            lines.append(f'{actor} {clip} {hit} {len(cues)} {kind} {power:.9g} {flags} {gate} {gain} '
                         f'{hold} {angle} {extent:.9g} ' + ' '.join(map(str,effects[actor,clip])))
            lines.extend(f'  {frame} {cue} {volume} {stop}' for frame, cue, volume, stop in cues)
        yield ATTACKS, ('\n'.join(lines)+'\n').encode()
    if MIXER in wanted:
        # Entry 99/100, results panel confirm/dismiss/EXP/level reveal.
        sounds = {1, 3, 16, 18, 94, 99, 100, *contact_overrides(overlay)}
        import iso_cast_effects
        for owner,selection in iso_cast_effects.SUPPORT_CLIPS.items():
            key=owner&65535
            sounds.update(cue for _,cue,_,_ in iso_cast_effects.cues(src,key,{key:selection}))
        for selection in (iso_cast_effects.CLIPS,iso_cast_effects.DUEL_CLIPS):
            for actor in selection:
                sounds.update(cue for _, cue, _, _ in iso_cast_effects.cues(src, actor,selection))
        for _, _, hit, cues in rows:
            if hit != 65535:
                sounds.add(hit)
            sounds.update(cue for _, cue, _, _ in cues)
        from iso_mine_events import battles
        from iso_challenges import battles as challenges
        music = sorted({loss} | set(encounter_music(src.disc, MISSION_FIELDS['escort'])) |
                       {bgm for _, bgm, _ in challenges(src.disc)} |
                       {setup['bgm'] for _, _, setup, _, _ in battles(src.disc)})
        from native_asset_layout import EFFECT_NAMES
        # Jack's alternate weapon pages use a distinct activation sample
        # and third combat voice. Both are resident even when not equipped.
        style=src.component(1,3,2)
        events=motion_combat_commands(unpack_asset(member(style,2*75+1)))['commands']
        mounted={tuple(e['operands'][:2]) for e in events if e['opcode']==0x75}
        require({(0,174),(0xf0000,2)}<=mounted,'Changed weapon activation cues')
        sounds.add(174)
        from iso_weapon_styles import weapon_projectile
        sounds.update(cue for cue,_ in weapon_projectile(src)[0])
        clips[10001,2]='Audio/Voice/Combat/actor-0001/resident-002.wav'
        effects = [f'0 {cue} "{common(cue)}"' for cue in sorted(sounds)]
        effects.extend(f'0 {cue} "Audio/Effects/{EFFECT_NAMES[cue]}.wav"' for cue in (0,2) if cue not in sounds)
        clips.update(vocal_clips(src, 'road'))
        from iso_party_forms import speech_clips
        for key,path in speech_clips(src).items():
            require(clips.setdefault(key,path)==path,'Ambiguous form speech cue')
        effects.extend(f'{bank} {cue} "{path}"' for (bank,cue),path in sorted(clips.items()))
        tracks = [f'0 {track} "Audio/Music/Escort/track-{track:03d}.wav"' for track in music]
        tracks.append(f'0 {fanfare} "Audio/Music/Combat/track-{fanfare:03d}.wav"')
        lines = [f'RADIATA_SCENE_AUDIO_V1 {len(tracks)} {len(effects)}', *tracks, *effects]
        yield MIXER, ('\n'.join(lines)+'\n').encode()


def generate(iso, output, scratch, wanted):
    if not wanted:
        return
    require(wanted <= recipes(), 'Unknown battle audio output')
    for name, data in tables(Battle(iso, scratch), wanted):
        dest = output / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('xb') as stream:
            stream.write(data)
