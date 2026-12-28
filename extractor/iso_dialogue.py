"""Rebuild native dialogue, layouts, speaker records and voice cues from disc.

An event group is linked in the same order as the native scene compiler.
No workspace issue manifests, captured memory, English transcript or old
output files are required. The voice lookup also checks the WAV recipes.
"""
from __future__ import annotations

import json
from pathlib import Path
import struct

from export_native_postcombat_dialogue import compile_runs, extended_timing, voice_bases
from extract_native_pregame import sequence
from story_event_reader import inventory
from iso_media import SoundSource, recipe as media_recipe
from iso_source import Disc
from native_dialogue_assets import alphabet, decode, compile_pages
from native_dialogue_layout import layout_pages, compile_layout
from native_dialogue_timing import compile_timing
from native_dialogue_windows import compile_names, roster_names
from native_lip_assets import decode_voice_markers, compile_markers
from native_scene_assets import require
from radiata_archive import member, members, unpack_asset

EVENTS = {
    "opening": (13, 14, 15, 16, 17, 1),
    "precombat": (2,),
    "postcombat": (3,),
    "trainee": (4, 5, 18),
    "meeting": (7,),
    "departure": (8, 10, 9),
    "escort": (1,),
    "arrival": (2,),
    "gate": (3,),
    "summons": (1, 2),
    "helencia": (3, 4),
    "elfborder": (5,),
}
MISSION_FILES = {"departure": 500, "escort": 501, "arrival": 501, "gate": 501,
                 "summons": 502, "helencia": 502, "elfborder": 502}
FONT = "Config/dialogue-font.txt"
FIELD_PORTRAITS = "Config/field-portraits.txt"
SYMBOL_ATLAS = "Textures/UI/Dialogue/field-symbols.png"
FIELD = ("Config/trainee-notices.txt", "Config/field-lines.txt", "Config/field-pages.txt",
         "Config/field-pages.rdialogue", "Config/field-pages.rlayout", "Config/field-pages.rtiming")


def scene_folder(component):
    return "ElfBorder" if component.casefold()=="elfborder" else component.capitalize()


def story_paths(component):
    for ext in ("rdialogue", "rtiming", "rlayout"):
        yield f"Dialogue/{component}.{ext}"
    yield "Dialogue/speakers.rnames" if component == "opening" else f"Dialogue/{component}-speakers.rnames"
    for stem in ("speakers", "voices", "speech-markers"):
        yield f"Config/{component}-{stem}.txt"


def recipes():
    yield FONT
    yield FIELD_PORTRAITS
    yield SYMBOL_ATLAS
    yield from FIELD
    for component in EVENTS:
        yield from story_paths(component)


def metrics(font):
    letters = alphabet(font)
    widths = unpack_asset(member(font, 22))
    require(len(letters) == len(widths) == 304, "Unexpected dialogue font")
    glyphs = {32: (0, 12)}
    for i, c in enumerate(letters):
        if len(c) == 1 and ord(c) >= 32 and widths[i] > 0:
            glyphs.setdefault(ord(c), (i, widths[i]))
    lines = ["RADIATA_BITMAP_FONT_V1", f'"newgame/font" {len(glyphs)}']
    for cp, (i, w) in sorted(glyphs.items()):
        lines.append(f"{cp} {w} {i%16/16} {i//16/19} {(i%16+1)/16} {(i//16+1)/19}")
    return letters, {cp: pair[1] for cp, pair in glyphs.items()}, text(lines, crlf=True)


def text(lines, crlf=False):
    newline = "\r\n" if crlf else "\n"
    return (newline.join(lines) + newline).encode("utf8")


def field_portraits(disc):
    """Tuple zero is the dialogue lens. Tuple one belongs to combat.

    The player's and event-only speakers' lenses are not necessarily
    represented by a resident slot in the active map's schedule.
    """
    from extract_radiata_resources import character_resource_id
    from iso_scenes import EARTH_CAST, EARTH_SPEAKERS, REPORT_SPEAKERS, ROAD_RESIDENTS, ROAD_ROSTER, SUMMONS_SPEAKERS
    from native_actor_assets import character_component
    index = disc.resource(5)
    cast = sorted(set(ROAD_ROSTER + ROAD_RESIDENTS + EARTH_CAST + EARTH_SPEAKERS + REPORT_SPEAKERS +
                      SUMMONS_SPEAKERS + [(93,3),(96,3),(270,1),(271,1)]))
    rows = [f"RADIATA_FIELD_PORTRAITS_V1 {len(cast)}"]
    for actor, model in cast:
        # The EVD instance owns its animated rig. All instances of one
        # character read the same underlying RCAD for a given model.
        identity = actor & 65535
        component = character_component(disc.resource(character_resource_id(identity)), index, identity, 0, model)
        rcad = unpack_asset(member(component, 0))
        require(rcad[:4] == b"RCAD" and len(rcad) >= 0x24, "Missing portrait RCAD")
        x, y, z = struct.unpack_from("<3f", rcad, 0x18)
        require(-320 < x < 320 and 0 < y < 240 and 0 < z < 1024, "Invalid dialogue portrait lens")
        rows.append(f"{actor} {model} {x:.9g} {y:.9g} {z:.9g}")
    return text(rows)


def field_symbols(disc):
    """Read each distinct RMF-local symbol once from a source bank.

    Shared BitmapFont layout: one column per character; face over ink.
    Keep the original 304-character atlas and its Custom UVs untouched.
    """
    import field_event_reader as field
    previous = field._disc
    try:
        field.set_disc(disc)
        for actor, label in ((16, '\u2014'), (174, '\u266a')):
            bank = field.source(f'a/{actor}/1/1')
            (_, actual, raw, width), = field.symbols(bank)
            require(actual == label and 0 < width <= 32, 'Unexpected RMF-local symbol')
            yield ord(label), raw, width
    finally:
        field.set_disc(previous)


def symbol_atlas(symbols):
    from io import BytesIO
    from PIL import Image
    atlas = Image.new('RGBA', (32*len(symbols), 64), 'white')
    for column, (_, raw, _) in enumerate(symbols):
        levels = [(value >> shift) & 15 for value in raw for shift in (0, 4)]
        alpha = bytes(max(0, n-8)*255//7 for n in levels) + bytes((min(8, n)*255+4)//8 for n in levels)
        image = Image.new('RGBA', (32, 64), 'white')
        image.putalpha(Image.frombytes('L', image.size, alpha))
        atlas.paste(image, (column*32, 0))
    output = BytesIO()
    atlas.save(output, format='PNG')
    return output.getvalue()


def events(disc, index, file=500):
    spans = members(range(disc.size(186)), member(index, 0))
    begin, end = spans[file]
    return unpack_asset(disc.resource(186, begin, end - begin))


def event_commands(component, event, commands):
    if component in MISSION_FILES:
        from iso_mission_script import mission_commands
        return mission_commands(commands, event, MISSION_FILES[component])
    return trainee_commands(commands) if component == "trainee" else inventory(commands)["instructions"]


def trainee_commands(data):
    # The story linker (export_native_trainee.sources) clears the extended
    # camera bit before reading 500/4, 5 and 18 and omits a debug-only branch.
    command_data = bytearray(data)
    pos = 12
    while pos < len(command_data):
        if command_data[pos+3] & 1:
            require(command_data[pos] == 0x59 and command_data[pos+2] in (0xe0, 0x38),
                    "Unexpected camera command")
            command_data[pos+3] ^= 1
        pos += 4 * (command_data[pos+1] + 1)
    rows = inventory(command_data)["instructions"]
    branch = next(c for c in rows if c["opcode"] == 2)
    operand, flag, value = branch["operands"]
    require(operand >> 24 == 2 and (flag, value) == (1009, 0), "Unknown trainee branch")
    start = branch["byte_offset"]
    end = start + 4 * (4 + (operand & 0xffffff))
    return [c for c in rows if not start < c["byte_offset"] < end]


def packet(group, event, letters):
    raw = unpack_asset(member(group, event))
    rmf = member(raw, 1)
    local = None
    if len(rmf)>=24 and struct.unpack_from('<I',rmf,8)[0]:
        # Recognize the original tile and its advance with the same
        # byte-exact symbol registry used by field dialogue. Keep the
        # packet table intact and bound decoding to the RMF message end.
        from field_event_reader import symbols
        glyph_bytes,end=struct.unpack_from('<II',rmf,8)
        local={i:label for i,label,_,_ in symbols(rmf)}
        require(glyph_bytes==len(local)*512 and all(ch in ('\u2014','\u266a') for ch in local.values()),
                'Unknown event-local glyph')
        payload=bytearray(rmf[:end])
        struct.pack_into('<I',payload,8,0)
        struct.pack_into('<I',payload,20,end)
        rmf=bytes(payload)
    source = decode(rmf, letters, local_glyphs=local, buttons=(4,) if event == 18 else ())
    require(not source["unresolved"], "Unresolved event dialogue controls")
    return member(raw, 0), source["messages"]


def complete_voice_banks(messages, offset, local):
    """Link dormant packets without adding playback requests.

    A run of consecutive clip indices within an RMF bank can include
    unrequested alternatives. Resolve only unambiguous continuations;
    a reset to clip 1 must have an explicit namespace from the EVD.
    """
    keys = set(local.values())
    prior = None
    for m in messages:
        page = m['id'] - offset
        clips = [t['clip'] for t in m['tokens'] if t['op']=='voice']
        if len(keys)==1:
            local.setdefault(page,next(iter(keys)))
        elif page not in local and len(clips)==1 and prior:
            prev,clip=prior
            require(prev+1==page and clips[0]==clip+1 and prev in local,
                    'Unresolved dormant voice group')
            local[page]=local[prev]
        prior=(page,clips[0]) if len(clips)==1 else None


def link(component, group, letters):
    opening = component == "opening"
    pages, bases, voiced = [], {}, {}
    for event in EVENTS[component]:
        commands, messages = packet(group, event, letters)
        offset = event * 100 if opening else len(pages)
        rows = event_commands(component, event, commands)
        if event == 18:
            # Only the first two pages belong to dialogue. The numbered help
            # notices have a separate presenter in the native game.
            messages = messages[:2]
        for msg in messages:
            msg["id"] += offset
            if component in MISSION_FILES:
                # The field leader alias in the script is resolved before
                # native playback. The same identity drives face animation,
                # layout, lip cues and the roster-derived name window.
                for actor in [*msg["speakers"], *(t["actor"] for t in msg["tokens"] if "actor" in t)]:
                    if actor["character"] == 9900:
                        actor["character"] = 1
            for token in msg["tokens"]:
                if token["op"] == "name_window" and (opening or token["style"] != 1):
                    token["name_id"] += offset
            pages.append(msg)
        if component in ("opening", "precombat"):
            keys = {r["operands"][0]*1000 for r in rows
                    if r["opcode"] == 0x74 and r["flags"] == 31 and r["operands"][0]}
            for page in messages:
                for token in page["tokens"]:
                    if token["op"] != "voice":
                        continue
                    require(len(keys) == 1, "Ambiguous event voice base")
                    key = next(iter(keys)) + token["clip"]
                    token["clip"] += offset
                    voiced[token["channel"], key] = token["clip"]
        else:
            local = ({m["id"] - offset: 0 for m in messages} if event == 18 else voice_bases(rows))
            if component in MISSION_FILES:
                # Some packets are never requested on the non-debug path
                # (e.g. 500/8 page 24). Retain their IDs without scheduling
                # them, including unused alternatives in a multi-bank event.
                complete_voice_banks(messages, offset, local)
            bases.update({k + offset: base for k, base in local.items()})
    bank = dict(format="radiata.native-dialogue.v1", messages=pages, unresolved=[])
    if component in ("opening", "precombat"):
        return bank, compile_timing(bank), voiced
    native, actions, voiced = compile_runs(bank, bases)
    return native, extended_timing(native, actions), voiced


def speaker_records(component, bank, roster, advances):
    names, bindings = {}, []
    pages = {page["id"]: page for page in bank["messages"]}
    for page in pages.values():
        for token in page["tokens"]:
            if token["op"] != "name_window":
                continue
            actor = token["actor"]
            who = actor["character"]
            if token["style"] == 1:
                key = f"actor/{who}"
                name = roster[who]
            else:
                identity = token["name_id"]
                entry = pages[identity]["tokens"]
                require(all(t["op"] in ("text", "end") for t in entry), "Invalid dictionary speaker")
                event, number = (divmod(identity, 100) if component == "opening"
                                 else (EVENTS[component][0], identity))
                key = f"event/{MISSION_FILES.get(component, 500)}/{event}/{number}"
                name = "".join(t.get("text", "") for t in entry)
            names[key] = name
            bindings.append(f'{page["id"]} "{key}" {who} {actor["variant"]}')
    return compile_names(names, advances), text(["RADIATA_SPEAKER_BINDINGS_V1", str(len(bindings)), *bindings])


def voice_records(component, sound, voiced):
    from iso_earth_story import voice_keys, voice_path
    field = voice_keys(sound.disc) if component == "escort" else {}
    require(not (field.keys() & voiced.keys() or set(field.values()) & set(voiced.values())),
            "Overlapping field and event voice IDs")
    markers, lines = [], []
    for (channel, key), clip in (voiced | field).items():
        if component == "opening":
            event, local = divmod(clip, 100)
            folder = "opening" if event == 1 else f"Opening/event-{event:03d}"
        else:
            folder, local = scene_folder(component), clip
        logical = voice_path(key) if (channel, key) in field else f"Audio/Voice/{folder}/line-{local:03d}.wav"
        require(media_recipe(logical) == ("keyed", 180, key, 0, True), "Voice path and sound key disagree")
        chunk = sound.keyed(180, key)
        notes, rate = sequence(chunk, 0, direct=True)
        require(len(notes) == 1 and rate == 60, "Unknown speech sequence")
        markers.append(dict(channel=channel, clip=clip, **decode_voice_markers(chunk, notes[0]["program"])))
        lines.append(f'{channel} {clip} "{logical}"')
    return text(["RADIATA_VOICE_BANK_V1", str(len(lines)), *lines]), compile_markers(markers)


def story(component, group, letters, roster, advances, sound):
    bank, timing, voiced = link(component, group, letters)
    names, bindings = speaker_records(component, bank, roster, advances)
    voices, markers = voice_records(component, sound, voiced)
    return dict(zip(story_paths(component), (
        compile_pages(bank), timing, compile_layout(layout_pages(bank, advances)),
        names, bindings, voices, markers), strict=True))


def help_lines(message):
    # Preserve the RMF run boundaries, including spaces around inline art.
    # Color controls can end a page without any subsequent glyphs.
    color = [0, 0, 0, 128]
    rows = [[]]
    for token in message["tokens"]:
        op = token["op"]
        if op == "color":
            require(token["layer"] == 0 and max(token["rgba"]) <= 128, "Unsupported notice color")
            color = token["rgba"]
        elif op == "text":
            for i, part in enumerate(token["text"].split("\n")):
                if i:
                    rows.append([])
                if part:
                    rows[-1].append((*color, -1, part))
        elif op == "button":
            rows[-1].append((*color, token["index"], ""))
        else:
            require(op == "end", "Unresolved help control")
    require(all(rows) and len(rows) <= 32, "Invalid help lines")
    return rows


def notice_table(records, *, crlf=False, help_pages=None):
    version = 2 if help_pages else 1
    lines = [f"RADIATA_NOTICES_V{version} {len(records)}"]
    for cue, body in records.items():
        if help_pages and cue in help_pages:
            rows = help_pages[cue]
            fields = [str(cue), "2", str(len(rows))]
            for row in rows:
                fields.append(str(len(row)))
                for *args, label in row:
                    fields.extend(map(str, args))
                    fields.append(json.dumps(label, ensure_ascii=False))
            lines.append(" ".join(fields))
            continue
        mode = int(cue not in (339, 8))
        rows = " ".join(json.dumps(t, ensure_ascii=False) for t in body)
        lines.append(f"{cue} {mode} {len(body)} {rows}")
    return text(lines, crlf)


def trainee_notices(disc, group, letters, roster, field_source):
    records = {}
    item_names = unpack_asset(disc.resource(24))
    for item in (339, 8):
        words = struct.unpack_from("<21H", item_names, item * 42)
        chars = []
        for w in words:
            if not w:
                break
            chars.append(" " if w == 1 else letters[(w & 255) - 16 + (w >> 8) * 240])
        # This older notification catalog uses an ASCII apostrophe.
        records[item] = ["Obtained " + "".join(chars).replace("’", "'")]
    _, messages = packet(group, 18, letters)
    help_pages = {msg["id"]: help_lines(msg) for msg in messages[2:]}
    require(set(help_pages) == {2, 3}, "Changed trainee help pages")
    records.update(help_pages)

    def lines(path, ids):
        entries = dict(field_source.pages(field_source.source(path)))
        for i in ids:
            tokens = entries[i]
            require(tokens and all(t["op"] != "unresolved" for t in tokens), "Unknown notice token")
            yield [line for token in tokens if token["op"] == "text"
                   for line in token["text"].splitlines()]

    for i, body in enumerate(lines("a/96/2/1", (0, 1, 31))):
        records[9600+i] = [roster[96], *body]
    name, body = lines("a/1064/13/1", (0, 1))
    records[10640] = name + body
    return records, help_pages


def field(disc, group, letters, roster, advances):
    import field_event_reader as source
    from export_native_field_pages import packets, compile_bank, field_page_table
    from export_native_field_talk import compile_dialogue

    previous = source._disc
    try:
        source.set_disc(disc)
        packets.cache_clear()
        notices, help_pages = trainee_notices(disc, group, letters, roster, source)
        _, _, lines = compile_dialogue()
        bank, actions, cues, names = compile_bank({cue: notices[cue][0] for cue in (9602, 10640)})
    finally:
        packets.cache_clear()
        source.set_disc(previous)
    table = field_page_table(bank, cues, names)
    return {
        "Config/trainee-notices.txt": notice_table(notices, help_pages=help_pages),
        "Config/field-lines.txt": notice_table(dict(sorted(lines.items())), crlf=True),
        "Config/field-pages.txt": text(table),
        "Config/field-pages.rdialogue": compile_pages(bank),
        "Config/field-pages.rtiming": extended_timing(bank, actions),
        "Config/field-pages.rlayout": compile_layout(layout_pages(bank, advances)),
    }


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    if not wanted:
        return
    require(not wanted.difference(recipes()), "Unknown dialogue output requested")
    disc = Disc(iso)
    letters, advances, font = metrics(disc.resource(26))
    result = {FONT: font}
    if FIELD_PORTRAITS in wanted:
        result[FIELD_PORTRAITS] = field_portraits(disc)
    if SYMBOL_ATLAS in wanted or wanted.intersection(FIELD) or wanted.intersection(story_paths("elfborder")):
        symbols = tuple(field_symbols(disc))
        advances.update({cp: width for cp, _, width in symbols})
        if SYMBOL_ATLAS in wanted:
            result[SYMBOL_ATLAS] = symbol_atlas(symbols)
    if wanted - {FONT, SYMBOL_ATLAS, FIELD_PORTRAITS}:
        sound = SoundSource(disc)
        groups = {}
        def load(file):
            if file not in groups:
                groups[file] = events(disc, sound.index, file)
            return groups[file]
        roster = roster_names(disc.resource(18), letters)
        for name in EVENTS:
            if wanted.intersection(story_paths(name)):
                group = load(MISSION_FILES.get(name, 500))
                result.update(story(name, group, letters, roster, advances, sound))
        if wanted.intersection(FIELD):
            result.update(field(disc, load(500), letters, roster, advances))
    for name in sorted(wanted):
        path = output / name
        path.parent.mkdir(exist_ok=True, parents=True)
        with path.open("xb") as dst:
            dst.write(result[name])
