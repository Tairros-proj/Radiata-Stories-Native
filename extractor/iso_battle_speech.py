"""Read combat triggers from the US overlay and resolve speaker data from RMF."""
import json
import struct

from export_native_combat_speech import alphabet, resolve_event, context_page, labels
from native_scene_assets import require
from radiata_archive import member, unpack_asset


class Overlay:
    def __init__(self, src):
        self.data = unpack_asset(src.read(29))
        self.base, = struct.unpack_from('<I', self.data, 8)
        if self.base != 0x381180:
            raise ValueError('Unrecognized battle overlay')

    def get(self, address, fields):
        return struct.unpack_from('<' + fields, self.data, address - self.base)

    def imm(self, address):
        return self.get(address, 'H')[0]

    def number(self, high, low=0):
        value = self.imm(high) << 16
        if low:
            value |= self.imm(low)
        return struct.unpack('<f', struct.pack('<I', value))[0]


def rules(src):
    overlay = Overlay(src)
    imm, number = overlay.imm, overlay.number
    calls = (0x3af410, 0x39c564, 0x39c614, 0x3be428, 0x3be4f0, 0x39cd04)
    events = [imm(call+4) for call in calls]
    if events != [205, 212, 213, 216, 217, 224]:
        raise ValueError('Unexpected battle speech triggers')
    rows = [(event, *overlay.get(0x3f3640 + 4*(event-200), 'BBH')) for event in events]
    statuses = overlay.get(0x3f23a0, '16B')
    threshold, protect, retry = number(0x3af3d8, 0x3af3dc), number(0x3be578), number(0x3be680, 0x3be684)
    triggers = ['RADIATA_COMBAT_SPEECH_RULES_V1', f'{events[0]} {threshold:.9g} {protect:g} {retry:.9g}',
                ' '.join(map(str, statuses)), str(len(rows)), *(' '.join(map(str, row)) for row in rows)]
    reaction = [overlay.get(0x39cc80, 'I')[0] >> 16 & 31, imm(0x39cc74),
                imm(0x3bccd4), imm(0x3bccc8), imm(0x3bd418), imm(0x3bd40c)]
    conditions = ['RADIATA_COMBAT_SPEECH_CONDITIONS_V1', f'{events[3]} {number(0x3be398):g}',
                  f'{events[4]} {number(0x3be448):g} {imm(0x3be470)} {imm(0x3be474)}',
                  f'{events[5]} {number(0x39cca8):g} ' + ' '.join(map(str, reaction))]
    return events, triggers, conditions


def theft_event(evd,event):
    """E1/E2 bind the queued item to a local register before speaking."""
    table,end=labels(evd)
    pos=table[event]
    stop=min([p for p in table.values() if p>pos]+[end])
    require(stop-pos in (52,56) and not any(evd[pos+52:stop]),'Unknown theft event tail')
    label,bind,kind,reg,source,say,page,play,selector,sound,vol,wait,ticks=struct.unpack_from('<13I',evd,pos)
    require((label,bind,kind,reg,source)==(0x800000f0+(event<<8),0x80000314,0x210,0x22,0x42000000)
            and (say,play,selector,wait,ticks)==(0x80020189,0x80400375,0x3e0000,0x103,4)
            and vol<=127 and sound<65536,'Unknown theft event controls')
    return dict(page=page,selector=selector>>16,sound=sound,volume=vol,register=reg)


def actor_lines(src, letters, actor, events, *, resolver=None):
    bundle = src.component(actor, 7, 20)
    rmf, evd = member(bundle, 1), member(bundle, 4)
    lines, clips = [], {}
    for event in events:
        decode = resolver or (theft_event if event in (225,226) else resolve_event)
        block = decode(evd,event)
        line = context_page(rmf, letters, actor, block['page'],item_register=block.get('register'))
        direct = block['selector'] == 0x3e
        bank, cue = (1, block['sound']*10000+actor) if direct else (10000+actor, block['sound'])
        kind = 'cue' if direct else 'resident'
        path = f'Audio/Voice/Combat/actor-{actor:04d}/{kind}-{block["sound"]:03d}.wav'
        clips[bank, cue] = path
        fields = [actor, event, block['page'], *line['q12'], *line['rgba'], *line['wait'],
                  bank, cue, block['volume'], line['window_y'], len(line['lines'])]
        for run in line['lines']:
            fields.extend([*run['xy'], json.dumps(run['text'], ensure_ascii=False)])
        lines.append(' '.join(map(str, fields)) + ' ' + json.dumps(path))
    return lines, clips


def catalogs(src, *, attacks=False):
    events, triggers, conditions = rules(src)
    lines, clips = actor_lines(src, alphabet(src.read(26)), 1, events)
    # The field reuses a subset of these sounds but doesn't own attacks.
    # Training and road battles load their own participants' motion banks.
    if attacks:
        from iso_attack_audio import vocal_clips
        clips.update(vocal_clips(src, 'combat'))
    lines.insert(0, f'RADIATA_COMBAT_SPEECH_V2 {len(lines)}')

    def common(cue):
        return f'0 {cue} "Audio/Effects/Combat/Common/cue-{cue:03}.wav"'

    effects = [common(17), common(54), '4000003 1 "Audio/Effects/Combat/Bank-4000003/cue-001.wav"',
               *(f'{k} {v} "{path}"' for (k, v), path in sorted(clips.items())), common(99), common(100)]
    bgm = src.encounter['setup']['bgm']
    audio = [f'RADIATA_SCENE_AUDIO_V1 1 {len(effects)}', f'0 {bgm} "Audio/Music/Combat/track-{bgm:03d}.wav"', *effects]
    return {'speech': lines, 'speech-rules': triggers, 'speech-conditions': conditions, 'audio': audio}
