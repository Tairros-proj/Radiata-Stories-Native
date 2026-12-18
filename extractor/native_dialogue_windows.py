"""Offline speaker-window assets. No console texture formats at runtime.

The common UI image is uploaded as P8H, but the speaker strip selects its
low four-bit plane with CLUT bank 1 (2f6180, 311370, 30b950). Decode that
explicit view, not the unrelated full eight-bit UI image or a screenshot.
"""
import struct
from extract_radiata_assets import fis, palette_index
from native_scene_assets import require
from radiata_archive import unpack_asset


def roster_names(resource, letters):
    # Physical resource 18: 305 fixed 0x23c-byte records. Name words at +0x2c
    # are copied into the runtime character's data block (+0x0c -> +0x38).
    data = unpack_asset(resource)
    require(len(data) == 305*0x23c, 'Unexpected character roster layout')
    result = {}
    for actor in range(1,305):
        words = struct.unpack_from('<16H', data, actor*0x23c+0x2c)
        chars = []
        for word in words:
            if word == 0: break
            if word == 1: chars.append(' '); continue
            lo,hi = word & 255,word >> 8
            index = lo-16+hi*240
            require(lo >= 16 and hi < 64 and 0 <= index < len(letters), 'Invalid character name glyph')
            chars.append(letters[index])
        if chars: result[actor] = ''.join(chars)
    require(result, 'Empty character roster')
    return result


def indexed_plane(data, plane, bank):
    info, _ = fis(data, metadata_only=True)
    require(info['psm'] == 19 and not info['swizzled'], 'Plane requires linear P8 source')
    require(type(plane) is int and plane in (0, 1), 'Invalid indexed plane')
    require(type(bank) is int and 0 <= bank < 16, 'Invalid indexed plane palette')
    offset, count = info['image_offset'], info['image_bytes']
    palette = [data[info['palette_offset']+4*palette_index(i, bank, info['palette_bytes']):
                    info['palette_offset']+4*palette_index(i, bank, info['palette_bytes'])+4] for i in range(16)]
    require(all(len(c) == 4 and c[3] <= 128 for c in palette), 'Invalid authored plane color')
    return dict(info, plane=plane, palette_bank=bank), b''.join(palette[(c >> (plane*4)) & 15] for c in data[offset:offset+count])


def name_glyphs(text, advances):
    """2f6030/2f58c0: positioned name glyphs, separate from body typewriter."""
    require(isinstance(text, str) and 0 < len(text) <= 64 and '\n' not in text, 'Invalid speaker name')
    x = 0
    glyphs = []
    end = 0
    for char in text:
        require(ord(char) in advances and 0 < advances[ord(char)] <= 32, 'Missing speaker glyph')
        end += len(char.encode('utf8'))
        glyphs.append(dict(code=ord(char), end=end, bounds=[x, 0, 22, 44]))
        x += (2867 * (12 if char == ' ' else advances[ord(char)])) >> 12
    return glyphs


def compile_names(names, advances):
    """Native names are keyed by stable strings (actor/6 or event/500/0)."""
    require(0 < len(names) <= 65536, 'Invalid name count')
    out = bytearray(b'RNDNAME1'+struct.pack('<I', len(names)))
    for key, text in sorted(names.items()):
        require(isinstance(key, str) and 0 < len(key) <= 128 and key.isascii() and
                all(c.isalnum() or c in '/-_' for c in key), 'Invalid speaker key')
        glyphs = name_glyphs(text, advances)
        encoded = text.encode('utf8')
        out += struct.pack('<3I', len(key), len(encoded), len(glyphs))+key.encode('ascii')+encoded
        for g in glyphs:
            out += struct.pack('<2I4f', g['code'], g['end'], *g['bounds'])
    require(len(out) <= 16*1024*1024, 'Speaker catalog exceeds budget')
    return bytes(out)
