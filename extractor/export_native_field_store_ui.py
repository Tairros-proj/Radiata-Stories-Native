"""Compile 203:8 merchant panels, original RMF labels and painted UI elements.

Run after export_native_field_store.py and export_native_field_notices.py.
Also extract physical resource 191 to WORK/store-inspect-source using
extract_radiata_resources.py, and retain the source transition ELF.
The native UI consumes named PNGs and logical-canvas rectangles, never a
console-format texture, game script or baked screen capture.
"""
import hashlib
import json
import math
import struct

from PIL import Image
from export_native_combat_hud import decode_plane
from export_native_field_notices import INDEX, SOURCE, WORK, bank, icons, wallet_plane, items, fis
from field_audio_reader import images
from field_event_reader import TASK, pages, raw_page, source
from native_scene_assets import require
from radiata_archive import member, unpack_asset
from radiata_paf import frames


OUT = WORK/'store4'
# Shop list constructor 2f9800, detail/amount helpers 2f6c70..2f8180.
# Buy and Sell enter with the same slide, but the row colors differ.
PANELS = ((70, 69), (106, 69), (82, 3), (130, 4), (150, 8),
          (110, 5), (88, 3), (2, 1), (94, 8), (364, 7))


def choice_layout():
    # CTalk 240f -> 2f1cd0 -> 2eda20. These are not shop-specific panels.
    # The 3 pointer tables at 2ed940 locate each choice's speech balloon,
    # then the starting/ending anchors for the two rising thought bubbles.
    _, base, data = next(images())
    packet = raw_page(source('a/299/2/1'), 17)
    require(b'\x0f\x24\x00\x00\x83\x00' in packet, 'Changed merchant choice count')
    lines = ['RADIATA_FIELD_CHOICES_V1']
    for count in (2, 3, 4):
        for layer in range(3):
            offset = 0x3510dc+4*(count+4*layer)-base
            p, = struct.unpack_from('<I', data, offset)
            pairs = struct.unpack_from('<'+str(2*count)+'h', data, p-base)
            require(all(0 < x < 640 and 0 < y < 480 for x, y in zip(pairs[::2], pairs[1::2])),
                    'Changed choice coordinates')
            lines.append(' '.join(str(v) for v in pairs))
    # The dialogue service's resident slot 3 is physical 203:2.
    for index in (3, 4):
        raw = member(bank(2), index)
        duration, = struct.unpack_from('<H', raw, 8)
        poses = list(frames(raw))
        require(len(poses) == 4 and poses[0][:2] == (0, 1), 'Changed balloon timing')
        first = poses[0][2]
        require(struct.unpack_from('<II', first) == (0, 0x51551 if index == 3 else 0x50551)
                and first[-8:] == bytes([0, 44, 1, 0, 0, 0, 0, 0]), 'Changed balloon plane')
        u, v, px, py, w, h = struct.unpack_from('<6H', first, 20)
        lines.append(f'{duration} {px} {py} {w} {h}')
        lines.append(f'0 {u} {v}')
        for t, count, rest in poses[1:]:
            i, mode, u, v = struct.unpack('<IIHH', rest)
            require(i == 0 and mode == 64 and count == 1 and u+w <= 512 and v+h <= 256, 'Changed balloon key')
            lines.append(f'{t} {u} {v}')
    return lines


def elements(group, index, count, slots=None):
    # Merchant sprites can have a nonzero turn in the material word, unlike
    # combat/title tracks. Preserve the strict decoder used by those tracks.
    (time, n, raw), = frames(member(group, index))
    require((time, n) == (0, count), 'Changed shop PAF layout')
    offset = 0

    def take(fmt):
        nonlocal offset
        row = struct.unpack_from('<'+fmt, raw, offset)
        offset += struct.calcsize('<'+fmt)
        return row

    for slot in range(n) if slots is None else slots:
        i, mask = take('II')
        require(i == slot and mask in (0x55555, 0x151555, 0x5415, 0x415), 'Changed shop property set')
        take('III')  # state, draw order
        x, y = take('hh')
        u, v = take('HH') if mask & 0x40 else (0, 0)
        if mask & 0x100:
            px, py = take('hh')
            x -= px
            y -= py
        w, h = take('HH')
        sx, sy = take('ff') if mask & 0x1000 else (1, 1)
        color = take('4B') if mask & 0x4000 else (128,)*4
        image, plane, clut, draw, turn = take('4Bf') if mask & 0x40000 else (255, 0, 1, 0, 0)
        if mask & 0x100000:
            colors = take('16B')
            color = tuple(round(sum(colors[j::4])/4) for j in range(4))
        require((clut & 15) == 1 and draw <= 1 and w and h, 'Changed shop material')
        yield (x+320, y+240, w, h, sx, sy, color, u, v, image, plane, clut >> 4, turn)
    require(offset == len(raw), 'Trailing PAF shop bytes')


def motion(group, index, count):
    track = [(0, 0)]
    if index == 2:
        return track
    slide = {106: 72, 364: 6}.get(index,index+2)
    for t, n, data in frames(member(group, slide)):
        require(t == len(track) and n == count and len(data) == n*12, 'Changed shop slide')
        offsets = set()
        for row, (slot, mode, dx, dy) in enumerate(struct.iter_unpack('<IIhh', data)):
            require(slot == row and mode == 32, 'Changed shop translation')
            offsets.add((dx, dy))
        (dx, dy), = offsets
        track.append((track[-1][0]+dx, track[-1][1]+dy))
    return [(x-track[-1][0], y-track[-1][1]) for x, y in track]


def strings(resource):
    return {i: ''.join(tok.get('text', '') for tok in tokens).strip().replace('\n', '|')
            for i, tokens in pages(source('r/204/'+str(resource)))}


def export():
    files = []

    def path(file):
        target = OUT/file
        require(not target.exists() or target.stat().st_nlink == 1, 'Do not modify a shared deployment')
        target.parent.mkdir(parents=True, exist_ok=True)
        files.append(file)
        return target

    def write(key, lines):
        path(f'Config/{key}.txt').write_text('\n'.join(lines)+'\n', encoding='utf8')

    group = bank(8)
    raw = (SOURCE/'file-0189.bin').read_bytes()
    # 2fbbb4 binds 189:35 in slot 41 (paper brush + separator).
    sources = {14: unpack_asset(member(raw, 31, member(INDEX, 11))),
               41: unpack_asset(member(raw, 35, member(INDEX, 11))),
               1: unpack_asset((SOURCE/'file-0190.bin').read_bytes())}
    # Keep icon/number resources shared with field notices, including overrides.
    catalog = (WORK/'notices/Config/field-notice-textures.txt').read_text().splitlines()[2:]
    catalog.append('newgame/font "Textures/UI/Fonts/menu.png" straight')
    file = 'Textures/UI/Store/choice-balloons.png'
    decode_plane(unpack_asset(raw), 4, 0).save(path(file))
    catalog.append(f'store/choice-balloons "{file}" straight')
    write('field-choices', choice_layout())
    names = {(14, 4, 0, 0, 0, 256, 256): 'notice/wallet-paper',
             (14, 4, 2, 0, 0, 256, 256): 'notice/wallet-shadow',
             (14, 0, 1, 38, 0, 26, 26): 'notice/coin',
             (1, 4, 4, 0, 0, 256, 256): 'notice/shadow'}
    descriptions = strings(3)
    labels = strings(7)
    # 2f7d90..2f7e20 confirms quantity through pages 3, 4 and 5.
    ids = [58, 61, 59, 60, 21, 22, 42, 43, 3, 4, 5]
    require([labels[i] for i in ids[:4]] == ['Product Name', 'Inventory', 'Rate', 'Own'], 'Changed merchant strings')
    products = (TASK/'dialogue/Config/field-store.txt').read_text(encoding='utf8').splitlines()
    _, grants, count, _ = products[0].split()
    start = 2+int(grants)
    goods = [int(row.split()[0]) for row in products[start:start+int(count)]]
    mapping = list(icons())
    lines = [f'RADIATA_FIELD_STORE_UI_V3 {len(goods)} {len(PANELS)}',
             ' '.join(json.dumps(labels[k], ensure_ascii=False) for k in ids)]
    # Square in the list (2f8b48) opens 364. 31b790 reads the *picture*
    # index at record+2 instead of the common item icon at record+4.
    raw_art = (WORK/'store-inspect-source/file-0191.bin').read_bytes()
    seen = set()
    from iso_textures import CATALOG
    paths=json.loads(CATALOG.read_text())
    for item in goods:
        tile, tint = mapping[item]
        pic, = struct.unpack_from('<H', items, item*28+2)
        if pic and pic not in seen:
            info, pixels = fis(unpack_asset(member(raw_art, pic, member(INDEX,13))))
            require((info['width'],info['height'])==(256,256),'Unexpected item picture')
            art = Image.frombytes('RGBA',(256,256),pixels)
            art.putalpha(art.getchannel('A').point(lambda a:min(255,a*2)))
            detail = f'Textures/UI/Inventory/Details/{pic:04d}.png'
            file = detail if detail in paths else f'Textures/UI/Store/Products/{pic:04d}.png'
            art.save(path(file))
            catalog.append(f'store/product-{pic} "{file}" straight')
            seen.add(pic)
        lines.append(f'{item} {tile} {tint} {pic} '+json.dumps(descriptions[item], ensure_ascii=False))

    for index, count in PANELS:
        track = motion(group, index, count)
        lines.append(f'{index} {count} {len(track)}')
        lines.extend(f'{x} {y}' for x, y in track)
        for slot, element in enumerate(elements(group, index, count)):
            x, y, w, h, sx, sy, rgba, u, v, image, plane, clut, turn = element
            x -= track[0][0]
            y -= track[0][1]
            art = '-'
            if image != 255:
                require(plane in (36, 44), 'Unknown shop plane')
                key = (image, (plane-36)//2, clut, u, v, w, h)
                # Prices are dynamic digit slots, not static atlas views.
                if key[:5] == (14, 0, 0, 0, 128):
                    art = 'notice/digits'
                else:
                    if key not in names:
                        decode = wallet_plane if image == 14 else decode_plane
                        picture = decode(sources[image], key[1], clut)
                        require(w+u <= picture.width and h+v <= picture.height, 'Invalid shop crop')
                        picture = picture.crop((u, v, u+w, v+h))
                        if abs(turn) > .02:
                            require(abs(abs(turn)-math.pi/2) < .001 and index == 110, 'Unknown shop rotation')
                            picture = picture.transpose(Image.Transpose.ROTATE_90 if turn > 0 else Image.Transpose.ROTATE_270)
                        file = f'Textures/UI/Store/panel-{index}-{slot}.png'
                        names[key] = f'store/panel-{index}-{slot}'
                        picture.save(path(file))
                        catalog.append(f'{names[key]} "{file}" straight')
                    art = names[key]
                    if turn > .02:
                        y -= w
                        w, h = h, w
                    if turn < -.02:
                        x -= h
                        w, h = h, w
            values = (x, y, w, h, sx, sy, *rgba)
            lines.append(art+' '+' '.join(f'{v:.7g}' for v in values))
    write('field-store-ui', lines)
    write('field-store-textures', ['RADIATA_TEXTURES_V2', str(len(catalog)), *catalog])
    digest = hashlib.sha256(group).hexdigest()
    manifest = OUT/'manifest.json'
    require(not manifest.exists() or manifest.stat().st_nlink == 1, 'Do not modify a shared manifest')
    manifest.write_text(json.dumps(dict(files=files, paf_sha256=digest), indent=2)+'\n')
    print(len(files), 'files;', len(goods), 'item details;', sum(n for _, n in PANELS), 'shop slots')
