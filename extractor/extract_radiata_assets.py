"""Bounded, offline SLZ/SLE/Kods extraction from the owned preview ranges.

Format research / FIS layout adapted from Martinity's RadiataModdingTool (MIT),
commit 1ad64ecce38ecd8f390f6e6e8b35941ded076575. See THIRD_PARTY_ASSETS.txt.
Raw alpha is preserved for rendering; PNG previews scale alpha for viewing.
Unknown leaves are retained and explicitly NOT claimed to be decoded assets.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import shutil
import sys
from PIL import Image, ImageDraw

MAX_BYTES = 64 * 1024 * 1024
KEY = bytes.fromhex('66665442b379f0c7e7d51e4b7ba41c7d')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def parse_toc(data, offset, logical_size):
    count, seed = 0x1200, 0x13578642
    if len(data) < count * 12:
        raise ValueError('Truncated TOC')
    words = list(struct.unpack_from(f'<{count * 3}I', data))
    key = seed
    for i in range(count):
        words[i] ^= key
        key ^= (key << 1) & 0xffffffff
        words[count + i] ^= key
        key ^= (~seed) & 0xffffffff
        words[2 * count + i] ^= key
        key ^= ((key << 2) ^ seed) & 0xffffffff
    entries = [dict(file_id=i, offset=words[i] * 2048, bytes=words[count + i] * 2048, logical_id=words[2 * count + i]) for i in range(count)]
    # Slot zero's first plane is a format identifier, not its own LBA.
    if words[0] != 0x34829314 or entries[0]['bytes'] != count * 12 or entries[1]['offset'] != offset + count * 12:
        raise ValueError('TOC identity does not match source range')
    for entry in entries:
        entry['valid'] = entry['bytes'] not in (0, 0xffffffff) and entry['offset'] < logical_size and entry['bytes'] <= logical_size - entry['offset']
    return entries


def _slz_reader(path):
    import ctypes as c
    decode = c.CDLL(str(path)).radiata_slz_v1
    decode.argtypes = [c.c_uint, c.c_char_p, c.c_size_t, c.c_void_p, c.c_size_t]
    decode.restype = c.c_int

    def read(mode, source, size):
        out = c.create_string_buffer(size)
        status = decode(mode, source, len(source), out, size)
        if status == 1:
            raise ValueError('Truncated SLZ token')
        if status == 2:
            raise ValueError('SLZ ended before declared output length')
        if status:
            raise ValueError('Invalid SLZ sizes/mode')
        return out.raw
    return read


def _bundled_slz():
    # Never load a DLL from PATH, the CHD directory, or the project tree.
    if getattr(sys, 'frozen', False) and getattr(sys, '_MEIPASS', None):
        path = Path(sys._MEIPASS) / 'radiata_slz.dll'
        if path.is_absolute() and path.is_file():
            try:
                return _slz_reader(path)
            except (AttributeError, OSError):
                pass  # A source build or older standalone installer needs no DLL.
    return None


_native_slz = _bundled_slz()


def _sle_payload(source):
    # Both byte transforms repeat every 256 positions. Broadcast that
    # small pattern over a writable copy; never alter the input archive.
    if len(source) >= 256:
        try:
            import numpy as np
        except ImportError:
            pass  # The standalone inspection script only requires Pillow.
        else:
            payload = bytearray(source)
            ramp = np.frombuffer(_SLE_RAMP, dtype=np.uint8)
            mask = np.frombuffer(KEY * 16, dtype=np.uint8)
            total = len(payload) & ~255
            rows = np.frombuffer(payload, dtype=np.uint8, count=total).reshape(-1, 256)
            rows -= ramp
            rows ^= mask
            tail = np.frombuffer(payload, dtype=np.uint8, offset=total)
            tail -= ramp[:len(tail)]
            tail ^= mask[:len(tail)]
            return bytes(payload)
    return bytes(((v - 3 * (i + 1)) & 255) ^ KEY[i & 15] for i, v in enumerate(source))


_SLE_RAMP = bytes((3 * (i + 1)) & 255 for i in range(256))


def decompress(data):
    if len(data) < 16 or data[:3] not in (b'SLZ', b'SLE'):
        raise ValueError('Invalid SLZ header')
    mode = data[3]
    packed, size, following = struct.unpack_from('<III', data, 4)
    if not 0 <= mode <= 3 or size > MAX_BYTES or packed > len(data) - 16:
        raise ValueError('Invalid SLZ sizes/mode')
    source = data[16:16 + packed]
    if data[:3] == b'SLE':
        source = _sle_payload(source)
    if mode == 0:
        if len(source) != size:
            raise ValueError('Invalid STORE length')
        return source, following
    if _native_slz is not None and type(source) is bytes:
        return _native_slz(mode, source, size), following
    out = bytearray()
    pos = 0
    unit = 2 if mode == 3 else 1
    def take(n):
        nonlocal pos
        if pos + n > len(source):
            raise ValueError('Truncated SLZ token')
        value = source[pos:pos + n]
        pos += n
        return value
    while len(out) < size:
        flags = int.from_bytes(take(unit), 'little')
        for bit in range(unit * 8):
            if len(out) == size:
                break
            if flags & (1 << bit):
                out.extend(take(min(unit, size - len(out))))
            else:
                lo, hi = take(2)
                if mode == 2 and hi >= 0xf0:
                    length, value = ((hi & 15) + 3, lo) if hi > 0xf0 else (lo + 19, take(1)[0])
                    out.extend(bytes([value]) * min(length, size - len(out)))
                else:
                    distance = (((hi & 15) << 8) | lo) * unit
                    length = ((hi >> 4) + (2 if mode == 3 else 3)) * unit
                    if distance == 0:
                        raise ValueError('SLZ ended before declared output length')
                    for _ in range(min(length, size - len(out))):
                        out.append(out[-distance] if distance <= len(out) else 0)
    return bytes(out), following


def kods(data):
    if len(data) < 8 or data[:4] != b'Kods':
        raise ValueError('Invalid Kods header')
    control, = struct.unpack_from('<I', data, 4)
    count, shift, stride = control & 65535, (control >> 16) & 15, (control >> 20) & 3
    if stride > 1 or control & 0xc0000000:
        raise ValueError('External/runtime Kods layout not supported')
    unit = 2 if stride else 4
    header = 8 + count * unit * (2 if control & 0x20000000 else 1)
    if not count or header > len(data):
        raise ValueError('Truncated Kods table')
    offsets = [int.from_bytes(data[8 + i * unit:8 + (i + 1) * unit], 'little') for i in range(count)]
    starts = [None if v == (1 << (unit * 8)) - 1 else header + (v << shift) for v in offsets]
    if any(p is not None and p > len(data) for p in starts):
        raise ValueError('Kods offset outside container')
    boundaries = sorted(set(p for p in starts if p is not None) | {len(data)})
    ends = dict(zip(boundaries, boundaries[1:]))
    aliases = {}
    result = []
    for slot, start in enumerate(starts):
        if start is None or start == len(data):
            result.append(dict(slot=slot, empty=True))
        elif start in aliases:
            result.append(dict(slot=slot, alias_of=aliases[start]))
        else:
            aliases[start] = slot
            result.append(dict(slot=slot, offset=start, size=ends[start] - start))
    return result


def palette_index(index, bank, palette_bytes):
    """Offline CSM1 color-table layout; bank is a 16-color material selection.

    A 4-bit image can share several palettes. The padding after the first eight
    colors in a 96-byte palette belongs to the next bank in a 128-byte table.
    """
    if not 0 <= index < 16 or not 0 <= bank < 16:
        raise ValueError('Invalid 4-bit palette selection')
    logical = bank * 16 + index
    result = ((logical & ~24) | ((logical & 8) << 1) | ((logical & 16) >> 1)) if palette_bytes >= 96 else logical
    if (result + 1) * 4 > palette_bytes:
        raise ValueError('Palette selection outside color table')
    return result


def palette_banks(palette_bytes):
    banks = []
    for bank in range(16):
        try:
            for index in range(16): palette_index(index, bank, palette_bytes)
        except ValueError:
            continue
        banks.append(bank)
    return banks


def fis(data, metadata_only=False, palette_bank=0):
    if len(data) < 48 or data[:4] != b'FIS\0':
        raise ValueError('Invalid FIS')
    flags, = struct.unpack_from('<H', data, 16)
    pre, palette_size = struct.unpack_from('<II', data, 28)
    header = pre + 16
    if header + 16 > len(data):
        raise ValueError('Truncated FIS header')
    rw, rh, size, setup, psm, tw, th = struct.unpack_from('<HHIIHBB', data, header)
    if psm not in (0x13, 0x14, 0):
        raise ValueError(f'Unsupported FIS PSM {psm}')
    bpp = {0x13: 8, 0x14: 4, 0: 32}[psm]
    if palette_bank and bpp != 4:
        raise ValueError('Palette selection requires a 4-bit image')
    w, h = rw, rh
    special = bool(flags & 0x2000)
    if special and bpp in (4, 8):
        w, h = rw * 2, rh * (4 if bpp == 4 else 2)
    if w * h * bpp // 8 != size and tw <= 11 and th <= 11:
        w, h = 1 << tw, 1 << th
    if not w or not h or w > 2048 or h > 2048 or w * h * bpp // 8 != size:
        raise ValueError('Invalid FIS dimensions/size')
    offset = setup + 0x90
    if offset + size > len(data):
        raise ValueError('Truncated FIS image')
    pixels = data[offset:offset + size]
    palette_offset = header - palette_size
    padded = False
    info = dict(name=data[20:24].decode('ascii', errors='replace').rstrip('\0'), width=w, height=h,
                psm=psm, flags=flags, image_offset=offset, image_bytes=size, palette_offset=palette_offset,
                palette_bytes=palette_size, swizzled=special)
    # Retail UI atlases can store fewer than 256 CLUT colors. Validate every
    # referenced (permuted) index instead of requiring unused palette entries.
    if bpp in (4, 8) and (palette_offset < 48 or palette_size < (1024 if bpp == 8 else 64)):
        raise ValueError('Invalid FIS palette')
    if bpp == 4:
        for index in range(16): palette_index(index, palette_bank, palette_size)
    info['palette_bank'] = palette_bank
    info['palette_banks'] = palette_banks(palette_size) if bpp == 4 else [0]
    if metadata_only:
        return info, None
    if special:
        raise ValueError('Packed FIS requires the verified offline upload-layout decoder')
    if bpp in (4, 8):
        count = 16 if bpp == 4 else 256
        if palette_offset < 48 or palette_size < count * 4 or palette_offset + palette_size > header:
            raise ValueError('Invalid FIS palette')
        padded = bpp == 4 and palette_size >= 96
        palette = []
        for i in range(count):
            source_index = ((i & ~24) | ((i & 8) << 1) | ((i & 16) >> 1)) if bpp == 8 else palette_index(i, palette_bank, palette_size)
            p = palette_offset + source_index * 4
            palette.append(data[p:p + 4])
        indices = pixels if bpp == 8 else bytes(n for value in pixels for n in (value & 15, value >> 4))
        rgba = b''.join(palette[index] for index in indices)
    else:
        if special:
            raise ValueError('Unverified special direct-color FIS')
        rgba = pixels
    return dict(info, padded_palette=padded), rgba


def extract(root, output, decoder=None, *, resolved=None):
    if output.exists():
        raise ValueError('Output must be new; existing extracted/modded assets are never overwritten')
    lines = (root / 'ranges.txt').read_text().splitlines() if resolved is None else None
    if lines is not None and (lines[0] != 'RADIATA_ASSET_RANGES_V1' or len(lines) - 2 != int(lines[1].split()[1])):
        raise ValueError('Invalid source manifest')
    if resolved is not None:
        if not resolved or len(resolved)>4096:raise ValueError('Invalid resolved component count')
        identities=set()
        for item in resolved:
            identity=item['identity']
            if not identity or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_' for c in identity) or identity in identities:
                raise ValueError('Invalid/duplicate resolved component identity')
            identities.add(identity)
    output.mkdir(parents=True)
    nodes, textures, errors = [], [], []
    total = 0
    def walk(data, identity, lineage, depth=0):
        nonlocal total
        total += len(data)
        if depth > 16 or len(nodes) >= 20000 or total > 512 * 1024 * 1024:
            raise ValueError('Extraction budget exceeded')
        node = dict(id=identity, bytes=len(data), sha256=sha(data), lineage=lineage)
        nodes.append(node)
        folder = output / 'resources' / identity
        folder.mkdir(parents=True)
        try:
            if data[:3] in (b'SLZ', b'SLE'):
                node['kind'] = data[:3].decode()
                position, part = 0, 0
                while True:
                    decoded, following = decompress(data[position:])
                    walk(decoded, f'{identity}/decoded-{part:04d}', lineage + [dict(transform=node['kind'], offset=position)], depth + 1)
                    if not following:
                        break
                    if following < 16 or position + following >= len(data):
                        raise ValueError('Invalid SLZ chain')
                    position += following
                    part += 1
            elif data[:4] == b'Kods' and struct.unpack_from('<I', data, 4)[0] & 0x40000000:
                node['kind'] = 'external-kods-descriptor'
                node['file'] = (folder / 'source.kods-descriptor').relative_to(output).as_posix()
                (folder / 'source.kods-descriptor').write_bytes(data)
            elif data[:4] == b'Kods':
                node['kind'] = 'Kods'
                node['members'] = kods(data)
                for member in node['members']:
                    if 'size' in member:
                        start, size = member['offset'], member['size']
                        walk(data[start:start + size], f'{identity}/member-{member["slot"]:04d}',
                             lineage + [dict(container='Kods', **member)], depth + 1)
            else:
                magic = data[:4].rstrip(b'\0')
                known = {b'FIS': 'fis', b'FAS': 'fas', b'FSS': 'fss', b'FPS': 'fps', b'PAF1': 'paf', b'PAF': 'paf',
                         b'EVD': 'evd', b'RMF': 'rmf', b'RMAC': 'rmac', b'RLF': 'rlf'}
                kind = known.get(magic, 'opaque')
                node['kind'] = kind
                raw_path = folder / ('source.' + kind)
                raw_path.write_bytes(data)
                node['file'] = raw_path.relative_to(output).as_posix()
                if kind == 'fis':
                    info, _ = fis(data, metadata_only=True)
                    for bank in info['palette_banks']:
                        variant = folder / f'palette-{bank:04d}' if bank else folder
                        variant.mkdir(exist_ok=True)
                        runtime = variant / 'texture.rgba'
                        if decoder:
                            args = [str(decoder), str(raw_path), str(runtime)] + ([str(bank)] if bank else [])
                            run = subprocess.run(args, capture_output=True, text=True, timeout=30)
                            if run.returncode:
                                raise ValueError('Offline FIS decoder: ' + run.stderr.strip())
                            rgba = runtime.read_bytes()
                            if len(rgba) != info['width'] * info['height'] * 4:
                                raise ValueError('Offline FIS decoder size mismatch')
                        else:
                            _, rgba = fis(data, palette_bank=bank)
                            runtime.write_bytes(rgba)
                        asset_id = f'{identity}/palette-{bank:04d}' if bank else identity
                        texture = dict(info, asset_id=asset_id, palette_bank=bank, rgba_sha256=sha(rgba), source_sha256=sha(data))
                        texture['rgba_file'] = runtime.relative_to(output).as_posix()
                        preview = bytearray(rgba)
                        preview[3::4] = bytes(min(255, a * 2) for a in rgba[3::4])
                        Image.frombytes('RGBA', (info['width'], info['height']), bytes(preview)).save(variant / 'preview.png')
                        texture['preview_file'] = (variant / 'preview.png').relative_to(output).as_posix()
                        textures.append(texture)
                else:
                    # Some model/effect payloads embed self-describing FIS
                    # records. Require alignment and a fully valid bounded
                    # texture, retaining the unknown parent unchanged.
                    position = 0
                    while True:
                        position = data.find(b'FIS\0', position)
                        if position < 0:
                            break
                        if position % 16 == 0:
                            try:
                                embedded, _ = fis(data[position:], metadata_only=True)
                                end = embedded['image_offset'] + embedded['image_bytes']
                                walk(data[position:position + end], f'{identity}/embedded-fis-{position:08x}',
                                     lineage + [dict(discovery='validated-FIS-record', offset=position, bytes=end)], depth + 1)
                            except (ValueError, struct.error):
                                pass
                        position += 4
        except (ValueError, struct.error) as error:
            node['error'] = str(error)
            errors.append(dict(id=identity, error=str(error)))
            (folder / 'unparsed.opaque').write_bytes(data)
        (folder / 'metadata.json').write_text(json.dumps(node, indent=2) + '\n')
    ranges = []
    for line in (lines[2:] if lines is not None else []):
        offset, size, name = line.split()
        if Path(name).name != name:
            raise ValueError('Unsafe source filename')
        source = root / name
        data = source.read_bytes()
        if len(data) != int(size):
            raise ValueError('Source size mismatch')
        ranges.append((int(offset), data, name))
    toc = parse_toc(ranges[0][1], ranges[0][0], int(lines[1].split()[0])) if ranges else []
    for item in resolved or []:
        source=(root/item['file']).resolve()
        if not source.is_relative_to(root.resolve()) or not source.is_file():raise ValueError('Resolved component escapes its source folder')
        data=source.read_bytes()
        if sha(data)!=item['sha256']:raise ValueError('Resolved component hash mismatch')
        walk(data,item['identity'],item['lineage'])
    for entry in toc:
        if entry['valid'] and entry['file_id'] != 0:
            for start, data, name in ranges:
                relative = entry['offset'] - start
                if 0 <= relative and relative + entry['bytes'] <= len(data):
                    entry['available'] = True
                    walk(data[relative:relative + entry['bytes']], f'file-{entry["file_id"]:04d}',
                         [dict(source=name, source_offset=relative, **entry)])
                    break
    # A preview range can contain only part of a larger physical file. Preserve
    # and inspect those fragments as fragments, without inventing a file ID.
    for start, data, name in ranges:
        covered = [(max(0,e['offset']-start),min(len(data),e['offset']+e['bytes']-start))
                   for e in toc if e.get('available') and e['offset'] < start+len(data) and e['offset']+e['bytes'] > start]
        if start == ranges[0][0]:
            covered.append((0,0x1200*12))
        cursor = 0
        for begin, end in sorted(covered) + [(len(data),len(data))]:
            if begin > cursor:
                walk(data[cursor:begin], f'fragment-{start+cursor:016x}',
                     [dict(source=name, source_offset=cursor, bytes=begin-cursor, partial_physical_file=True)])
            cursor = max(cursor,end)
    (output / 'toc.json').write_text(json.dumps(toc, indent=2) + '\n')
    result = dict(format='radiata-extracted-assets-v1', source_root=str(root.resolve()), nodes=nodes, textures=textures,
                  errors=errors, scope='Resolved source components' if resolved is not None else 'Available preview ranges only; opaque/unparsed leaves are retained, not claimed decoded. FIS layouts require renderer validation.')
    (output / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n')
    # Native reader needs only dimensions, identity and ordinary RGBA assets.
    # No source containers, PS2 upload packets or console layouts at runtime.
    catalog = ['RADIATA_TEXTURES_V1', str(len(textures))]
    for texture in textures:
        catalog.append(f"{texture['asset_id']} {texture['width']} {texture['height']} {texture['rgba_file']}")
    (output / 'textures.txt').write_text('\n'.join(catalog) + '\n')
    if textures:
        sheet = Image.new('RGB', (800, ((len(textures)+3)//4)*160), '#333333')
        labels = ImageDraw.Draw(sheet)
        for i, texture in enumerate(textures):
            picture = Image.open(output / texture['preview_file']).convert('RGBA')
            picture.thumbnail((192,128))
            x,y=(i%4)*200,(i//4)*160
            sheet.paste(picture,(x,y),picture)
            labels.text((x,y+130),f"{i:02d} {texture['name']} {texture['width']}x{texture['height']}",fill='white')
        sheet.save(output/'texture-contact-sheet.png')
    print(f'nodes={len(nodes)} textures={len(textures)} errors={len(errors)}')
    for error in errors[:12]:
        print(error)
    return result


def export_textures(extracted, destination):
    """Publish only decoded textures/provenance, never opaque containers."""
    if destination.exists():
        raise ValueError('Texture destination already exists')
    manifest = json.loads((extracted / 'manifest.json').read_text())
    if manifest['errors']:
        raise ValueError('Resolve extraction errors before publishing textures')
    destination.mkdir(parents=True)
    for texture in manifest['textures']:
        for key in ('rgba_file', 'preview_file'):
            source = extracted / texture[key]
            target = destination / texture[key]
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
    ids = {t['asset_id'] for t in manifest['textures']}
    manifest['nodes'] = [n for n in manifest['nodes'] if n['id'] in ids]
    manifest['source_extraction_root'] = str(extracted.resolve())
    for node in manifest['nodes']:
        node['source_record_in_extraction'] = node.pop('file', None)
    manifest['scope'] = 'Decoded texture subset from owned preview resources. Models, animation and effect instructions are not yet decoded.'
    (destination / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    for name in ('textures.txt', 'texture-contact-sheet.png'):
        shutil.copyfile(extracted / name, destination / name)
