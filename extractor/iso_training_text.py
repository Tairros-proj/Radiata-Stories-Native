"""Extract the illustrated lesson RMFs and their original inline glyphs."""
from __future__ import annotations

import json
from pathlib import Path
import struct
from io import BytesIO

from PIL import Image

from extract_native_pregame import elf_bytes
from training_reader import inspect
from iso_battle import Battle
from iso_battle_speech import catalogs as combat_catalogs
from native_asset_layout import EFFECT_NAMES
from native_dialogue_assets import alphabet
from native_dialogue_windows import roster_names
from native_scene_assets import require
from radiata_archive import member, unpack_asset


TEXT = 'Config/training-text.txt'
AUDIO = 'Config/training-audio.txt'
ICONS = 'Config/training-icons.txt'
BARKS = 'Config/training-barks.txt'
NAMES = 'Config/training-names.txt'
LAYOUT = 'Config/training-layout.txt'
TASKS = (1, 2, 3, 4, 5, 10)
BUTTONS = (0, 1, 2, 3, 4, 6)
GLYPHS = {key: f'Textures/UI/Dialogue/inline-{key}.png' for key in (*BUTTONS, 'dash')}


def recipes():
    # The actual WAVs have existing disc recipes in iso_media.
    return {TEXT, AUDIO, ICONS, BARKS, NAMES, LAYOUT, *GLYPHS.values()}


def lesson_rmf(bank, task):
    return member(unpack_asset(member(bank, task)), 1)


def layout(raw):
    require(len(raw) >= 24 and raw[:4] == b'RMF1', 'Missing lesson dialogue')
    version, size, end, count, tail = struct.unpack_from('<5I', raw, 4)
    require(version == 206 and 0 < count <= 65536 and 24 + 4*count <= end and
            size % 512 == 0 and end + size == tail and tail + 4*(size//512) == len(raw),
            'Unexpected lesson text layout')
    offsets = (*struct.unpack_from(f'<{count}I', raw, 24), end)
    require(offsets[0] >= 24 + 4*count and
            all(a % 4 == 0 and b-a >= 8 for a, b in zip(offsets, offsets[1:])),
            'Invalid lesson packet offsets')
    return offsets, raw[end:tail]


def pages(raw, letters, markers=None, layouts=None):
    """Resolve local speakers and split page waits without flattening choice lists."""
    offsets, tiles = layout(raw)
    for message, (start, stop) in enumerate(zip(offsets, offsets[1:])):
        budget, count = struct.unpack_from('<II', raw, start)
        pos = start + 8 + count*4
        require(count <= 10 and pos < stop and budget <= 65536, 'Invalid speaker table')
        actors = [0] + [char for char, _ in struct.iter_unpack('<HH', raw[start+8:pos])]
        text = []
        actor = 0
        page = 0
        mode = name_y = None
        xy, faces = [], []

        def emit(ticks, policy):
            lines = ''.join(text).split('\n')
            if layouts is not None and actor:
                require(mode in (0, 1) and name_y is not None and len(xy) == 2*len(lines),
                        'Incomplete lesson portrait or line layout')
                layouts.append([message, page, mode, name_y, len(lines), *xy, len(faces)//2, *faces])
            return message, actor, ticks, policy, lines

        while pos < stop:
            word, = struct.unpack_from('<H', raw, pos)
            pos += 2
            low, high = word & 255, word >> 8
            if word == 0:
                require(not any(raw[pos:stop]), 'Trailing lesson data')
                if text:
                    yield emit(65535, 3)
                break
            if word in (1, 10):
                text.append(' ' if word == 1 else '\n')
                continue
            if low >= 16:
                index = low - 16 + (high & 63)*240
                if word == 0x8010 and len(tiles) == 512:
                    text.append('[dash]')
                elif word - 0xc010 in BUTTONS:
                    text.append(f'[{word - 0xc010}]')
                else:
                    require(high < 64 and index < len(letters), 'Unknown lesson glyph')
                    text.append(letters[index])
                budget -= 1
                require(budget >= 0, 'Lesson glyph budget exceeded')
                continue
            size = high >> 4
            require(pos + 2*size <= stop, 'Truncated lesson control')
            args = struct.unpack_from(f'<{size}H', raw, pos)
            pos += 2*size
            if word == 0x200e:
                require(not text and args[0] < len(actors), 'Unexpected lesson speaker')
                actor = actors[args[0]]
                mode = args[1]
            elif word == 0x4e0e:
                require(args[0] < len(actors) and actors[args[0]] == actor and
                        args[1] == int(bool(actor)) and not args[3], 'Unexpected name window')
                name_y = args[2]
            elif word == 0x2004:
                xy.extend(struct.unpack_from('<2h', raw, pos-4))
            elif word == 0x240e:
                require(0 < args[0] < len(actors), 'Unexpected expression target')
                faces.extend((actors[args[0]], args[1]))
            elif word == 0x200f:
                require(text and actor and args in ((65535, 3), (60, 2), (120, 2)),
                        'Unexpected lesson wait')
                yield emit(*args)
                text.clear()
                xy.clear()
                faces.clear()
                mode = name_y = None
                actor = 0
                page += 1
            elif word == 0x1006:
                require(not text and actor, 'Unexpected lesson progress marker')
                if markers is not None:
                    markers.append((message, page, actor, args[0]))
            elif word not in (0x250f, 0x2002, 0x2102, 0x2003, 0x0105, 0x1007):
                raise ValueError(f'Unsupported lesson control {word:#x}')
        else:
            raise ValueError('Unterminated lesson packet')


def text_table(bank, font, layouts=None):
    letters = alphabet(font)
    rows = []
    for task in TASKS:
        per_task = [] if layouts is not None else None
        for message, actor, ticks, policy, lines in pages(lesson_rmf(bank, task), letters, layouts=per_task):
            labels = ' '.join(json.dumps(line, ensure_ascii=False) for line in lines)
            rows.append(f'{task} {message} {actor} {ticks} {policy} {len(lines)} {labels}')
        if layouts is not None:
            layouts.extend([[task, *entry] for entry in per_task])
    return ('\n'.join([f'RADIATA_TRAINING_TEXT_V1 {len(rows)}', *rows]) + '\n').encode()


def layout_table(src, programs, layouts):
    # 2f2fd0: speaker mode 0 opens the ordinary two-sided character
    # inset, mode 1 only changes speaker. 2eb5a0 -> 2eedd0 selects lens 0
    # (RCAD +0x18 via 2ef590), not the spontaneous combat-bark lens.
    models = {w[0]: w[2] & 1023 for op, flags, w in programs[1].values()
              if (op, flags) == (0x20, 1) and w[1] == 64}
    require(set(models) == {1, 2}, 'Unexpected lesson portrait cast')
    lines = [f'RADIATA_TRAINING_LAYOUT_V1 {len(models)} {len(layouts)}']
    for actor, model in sorted(models.items()):
        rcad = unpack_asset(member(src.component(actor, 0, model), 0))
        x, y, z = struct.unpack_from('<3f', rcad, 0x18)
        require(-320 < x < 320 and 0 < y < 240 and 0 < z < 1024, 'Invalid portrait lens')
        lines.append(f'{actor} {model} {x:.9g} {y:.9g} {z:.9g}')
    lines.extend(' '.join(map(str, row)) for row in layouts)
    return ('\n'.join(lines) + '\n').encode()


def shouts(bank, letters, programs):
    """Match each EVD voice request to the page that released its progress wait."""
    rows = []
    for task in TASKS:
        markers = []
        list(pages(lesson_rmf(bank, task), letters, markers))
        for pc, (op, flags, args) in programs[task].items():
            if op != 0x75:
                continue
            require(markers and not flags and len(args) == 4 and args[0] == 0x3e0000
                    and args[2:] == [127, 64], 'Unknown lesson sound command')
            message, page, actor, marker = markers.pop(0)
            require(programs[task].get(pc-16) == (0x89, 4, [message]) and
                    programs[task].get(pc-8) == (3, 0, [(marker << 16) | 4]) and
                    args[1] % 10000 == actor, 'Mismatched lesson sound trigger')
            rows.append((task, message, page, args[0] >> 16, args[1]))
        require(not markers, 'Missing lesson sound command')
    return rows


def bark_path(cue):
    line, actor = divmod(cue, 10000)
    return f'Audio/Voice/Combat/actor-{actor:04d}/cue-{line:03d}.wav'


def track_path(bgm):
    return f'Audio/Music/Training/track-{bgm:03d}.wav'


def audio_table(src, bgm, barks, programs):
    # Share the combat cue IDs, rather than inventing new variants of the
    # existing Jack, impact and UI sounds.
    effects = [f'0 {i} "Audio/Effects/{name}.wav"' for i, name in enumerate(EFFECT_NAMES)]
    # The grant notification is a window, not a free-standing EVD sound.
    # 2cab34..40 -> 2fdc04..10 -> 2ffb10..44 passes the two halves of
    # operand 5 as bank and sound. 0xffff suppresses the selection windows.
    unpacked = {w[5] for program in programs.values() for op, flags, w in program.values()
                if (op, flags) == (0x1b, 1) and len(w) == 9 and w[0] == 0x70009
                and w[5] & 65535 != 65535}
    require(unpacked == {0x60000}, 'Unexpected lesson window sound')
    cue = unpacked.pop() >> 16
    effects.append(f'0 {cue} "Audio/Effects/Trainee/bank-000/cue-{cue:03d}.wav"')
    from iso_attack_audio import attacks, common, vocal_clips
    effects.extend(f'{bank} {cue} "{name}"' for (bank, cue), name in sorted(vocal_clips(src, 'training').items()))
    effects.extend(line for line in combat_catalogs(src)['audio'][2:] if line.startswith('0 '))
    bound = {int(line.split()[1]) for line in effects}
    for actor, _, hit, cues in attacks(src):
        if actor in (1, 2, 1139):
            for sound in [hit, *(cue for _, cue, _, _ in cues)]:
                if sound != 65535 and sound not in bound:
                    effects.append(f'0 {sound} "{common(sound)}"')
                    bound.add(sound)
    effects.extend(f'{bank} {cue} "{bark_path(cue)}"' for _, _, _, bank, cue in barks)
    return ('\n'.join([f'RADIATA_SCENE_AUDIO_V1 1 {len(effects)}',
                       f'0 {bgm} "{track_path(bgm)}"', *effects]) + '\n').encode()


def glyph(src, font, bank, key):
    # 26:0 contains the indexed controller tiles. An RMF-local glyph
    # instead uses the normal text ramp. GS 4-bit CLUTs interleave
    # their upper eight entries with the neighboring table's first eight.
    if key == 'dash':
        rmf = lesson_rmf(bank, 1)
        _, data = layout(rmf)
        require(len(data) == 512, 'Missing embedded lesson glyph')
        address = 0x34faf0
    else:
        raw = unpack_asset(member(font, 0))
        require(len(raw) == 32*512, 'Unexpected controller symbol sheet')
        data = raw[key*512:(key+1)*512]
        address = 0x34fad0
    palette = elf_bytes(src.elf, address, 32) + elf_bytes(src.elf, address+64, 32)
    require(max(palette[3::4]) == 128, 'Unexpected controller symbol alpha')
    pixels = [(r, g, b, (a*255+64)//128) for r, g, b, a in struct.iter_unpack('4B', palette)]
    image = Image.new('RGBA', (32, 32))
    image.putdata([pixels[index] for byte in data for index in (byte & 15, byte >> 4)])
    buffer = BytesIO()
    image.save(buffer, format='PNG')
    return buffer.getvalue()


def catalog(header, rows):
    return (f'{header} {len(rows)}\n' + '\n'.join(rows) + '\n').encode()


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    unknown = wanted - recipes()
    if unknown:
        raise ValueError(f'Unknown lesson outputs: {sorted(unknown)}')
    if not wanted:
        return
    src = Battle(iso, scratch)
    font = src.read(26)
    info = inspect(src.disc)
    bank = src.external(187, 9, info['setup']['battle_script'])
    results = {}
    if {TEXT, LAYOUT} & wanted:
        layouts = []
        text = text_table(bank, font, layouts)
        if TEXT in wanted:
            results[TEXT] = text
        if LAYOUT in wanted:
            results[LAYOUT] = layout_table(src, info['tasks'], layouts)
    if NAMES in wanted:
        actors = roster_names(src.read(18), alphabet(font))
        results[NAMES] = catalog('RADIATA_COMBAT_NAMES_V1', [
            f'{actor} "{actors[actor]}"' for actor in (1, 2)])
    if {AUDIO, BARKS} & wanted:
        rows = shouts(bank, alphabet(font), info['tasks'])
        if BARKS in wanted:
            results[BARKS] = catalog('RADIATA_TRAINING_BARKS_V1',
                                     [' '.join(map(str, row)) for row in rows])
        if AUDIO in wanted:
            results[AUDIO] = audio_table(src, info['setup']['bgm'], rows, info['tasks'])
    if ICONS in wanted:
        entries = [f'icon/[{key}] "{path}" straight' for key, path in GLYPHS.items()]
        results[ICONS] = ('RADIATA_TEXTURES_V2\n' + str(len(entries)) + '\n'
                          + '\n'.join(entries) + '\n').encode()
    for key, name in GLYPHS.items():
        if name in wanted:
            results[name] = glyph(src, font, bank, key)
    for name, data in results.items():
        dest = output / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('xb') as file:
            file.write(data)
