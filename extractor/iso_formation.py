"""Party formation: US party overlay 28, menu PAFs, localized RMF and painted atlases.

The right list's material is *rebound* at runtime: slots 13..23 specify
image FF even though their underline UV, CLUT and plane match the left list.
Keep the spare eleventh row in the panel, not in its visible-row count.
"""
import json
from pathlib import Path
from PIL import Image

from iso_source import Disc
from iso_texture_ui import Art
from iso_textures import _png
from native_dialogue_assets import alphabet, decode
from radiata_archive import member, unpack_asset
from radiata_paf import apply_frame, frames

LAYOUT = 'Config/formation.txt'
CATALOG = 'Config/formation-textures.txt'
# Mirrored aliases point to existing, byte-equivalent Original files, not copies.
SHARED = {
    'paper': 'Inventory/wallet-paper', 'shadow': 'Inventory/wallet-shadow',
    'friends-title': 'Store/panel-70-65', 'card': 'Store/panel-82-1',
    'frame': 'Store/panel-70-1', 'cursor': 'Store/panel-2-0',
    'digits': 'Inventory/digits', 'focus': 'Menu/Panel-4',
}
SPRITES = {
    (228, 2): 'party-title', (228, 8): 'line', (254, 1): 'name',
    (254, 5): 'level', (254, 7): 'health', (254, 11): 'star',
    (254, 16): 'experience', (388, 1): 'previous',
    (388, 2): 'next', (234, 0): 'arrow',
}
BINDINGS = {
    **SPRITES, (2, 0): 'cursor', (210, 0): 'shadow', (210, 1): 'paper',
    (210, 24): 'friends-title', (228, 0): 'shadow', (228, 1): 'paper',
    (254, 0): 'card', (254, 3): 'frame', (254, 8): 'health', (254, 27): 'shadow',
    **{(254, k): 'star' for k in range(12, 16)},
    **{(210, k): 'line' for k in range(13, 24)},
    **{(228, k): 'line' for k in (9, 10, 11, 13)},
}
PANELS = {210: 26, 228: 14, 254: 28, 388: 3, 234: 1, 2: 1}
LABELS = (17, 18, 19, 20, 27, 31, *range(47, 55), 56, 57)
FILES = {**{k: f'Textures/UI/{v}.png' for k, v in SHARED.items()},
         **{k: f'Textures/UI/Formation/{k}.png' for k in (*SPRITES.values(), 'slash')}}


def recipes():
    return {LAYOUT, CATALOG, *(FILES[k] for k in FILES if k not in SHARED)}


def _motion(art):
    """Cursor bob (244), then the two eleven-row edge scrolls (218,220)."""
    bank = art.loaded(203, 10, 8)
    rows = [{}]
    _, n, data = next(frames(member(bank, 234)))
    apply_frame(data, n, rows, None, menu=True)
    origin = rows[0]['xy'][0]
    bob = []
    for _, n, data in frames(member(bank, 244)):
        apply_frame(data, n, rows, None, menu=True)
        bob.append(rows[0]['xy'][0] - origin)
    lines = [' '.join(map(str, [len(bob), *bob]))]
    for track in (218, 220):
        _, n, data = next(frames(member(bank, 216)))
        rows = [{} for _ in range(n)]
        apply_frame(data, n, rows, None, menu=True)
        origin = rows[2]['xy'][1]
        leaving = 2 if track == 218 else 11
        for tick, count, data in frames(member(bank, track)):
            apply_frame(data, count, rows, None, menu=True)
            if tick:
                lines.append(' '.join(map(str, (rows[2]['xy'][1]-origin,
                                                rows[leaving]['left'][3], rows[12]['left'][3]))))
    return lines


def _panels(art):
    bank = art.loaded(203, 10, 8)
    for k, expected in PANELS.items():
        (tick, n, data), = frames(member(bank, k))
        if tick or n != expected:
            raise ValueError(f'Unknown formation panel {k}')
        rows = [{} for _ in range(n)]
        apply_frame(data, n, rows, None, menu=True)
        positions = [[r['xy'] for r in rows]]
        if k != 2:
            for tick, count, data in frames(member(bank, k + 2)):
                if tick != len(positions):
                    raise ValueError('Non-contiguous formation slide')
                apply_frame(data, count, rows, None, menu=True)
                positions.append([r['xy'] for r in rows])
        offsets = []
        for frame in positions:
            (offset,) = {(x - r['xy'][0], y - r['xy'][1]) for (x, y), r in zip(frame, rows)}
            offsets.append(offset)
        yield k, rows, offsets


def _layout(art, panels):
    bank = decode(art.loaded(204, 1, 7), alphabet(art.read(26)))['messages']
    lines = [f'RADIATA_FORMATION_V1 {len(PANELS)} {len(LABELS)}']
    for i in LABELS:
        tokens = bank[i]['tokens']
        if [t['op'] for t in tokens] != ['text', 'end']:
            raise ValueError(f'Unknown formation label {i}')
        lines.append(f"{i} {json.dumps(tokens[0]['text'], ensure_ascii=False)}")
    colors = []
    for panel, rows, offsets in panels:
        lines.append(f'{panel} {len(rows)} {len(offsets)}')
        lines.extend(f'{x} {y}' for x, y in offsets)
        for i, row in enumerate(rows):
            x, y = (v + o - p for v, o, p in zip(row['xy'], (320, 240), row['pivot']))
            token = BINDINGS.get((panel, i), '-')
            if panel != 234 and abs(row['turn']) > 1e-5:
                raise ValueError('Unexpected rotation in formation panel')
            lines.append(' '.join([token, str(x), str(y), *map(str, row['wh']),
                                   *(f'{s:.8g}' for s in row['scale']), *map(str, row['left'])]))
            if 'corners' in row or row['left'] != row['right']:
                corners = row.get('corners', (row['left'], row['right']) * 2)
                colors.append(' '.join(map(str, [panel, i, *(c for rgba in corners[1:] for c in rgba)])))
    return ('\n'.join([*lines, str(len(colors)), *colors, *_motion(art)]) + '\n').encode('utf-8')


def _tile(art, panel, row):
    image, plane, clut, _ = row['selector']
    if image != 14 or plane not in (36, 44) or clut & 15 != 1:
        raise ValueError('Unexpected formation texture binding')
    u, v = row['uv']
    w, h = row['wh']
    sheet = art.sheet(image, (plane - 36) // 2, clut >> 4)
    if not (w and h and u + w <= sheet.width and v + h <= sheet.height):
        raise ValueError('Unexpected formation texture bounds')
    tile = sheet.crop((u, v, u + w, v + h))
    if panel != 234:
        return tile
    # 234 has a half turn around its pivot; 240/242 reverse the X
    # scale. Keep both orientations in one positive-UV native texture.
    rotated = tile.transpose(Image.Transpose.ROTATE_180)
    pair = Image.new('RGBA', (2 * w, h))
    pair.paste(rotated, (0, 0))
    pair.paste(rotated.transpose(Image.Transpose.FLIP_LEFT_RIGHT), (w, 0))
    return pair


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    if wanted - recipes():
        raise ValueError('Unknown party formation output')
    if not wanted:
        return
    disc = Disc(iso)
    art = Art(disc, disc.resource(5))
    panels = list(_panels(art))

    def emit(name, data):
        target = output / name
        target.resolve().relative_to(output.resolve())
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open('xb') as stream:
            stream.write(data)

    if LAYOUT in wanted:
        emit(LAYOUT, _layout(art, panels))
    if CATALOG in wanted:
        lines = ['RADIATA_TEXTURES_V2', str(len(FILES))]
        lines.extend(f'{key} "{path}" straight' for key, path in FILES.items())
        emit(CATALOG, ('\n'.join(lines) + '\n').encode('ascii'))
    if FILES['slash'] in wanted:
        # Same 20x32 numeral strip as store/wallet, followed by the HP separator.
        emit(FILES['slash'], _png(art.sheet(14, 0, 7).crop((200, 224, 220, 256))))
    for panel, rows, _ in panels:
        for i, row in enumerate(rows):
            key = SPRITES.get((panel, i))
            if key and FILES[key] in wanted:
                emit(FILES[key], _png(_tile(art, panel, row)))
