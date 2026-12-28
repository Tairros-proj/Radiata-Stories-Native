"""Linearize a packed FIS texture straight from the authored upload descriptor.

The native offline converter (src/asset_tools/fis_decode.cpp) uploads a 32-bit
plane and reads it with a different pixel layout. Here both address permutations
are calculated in bulk with NumPy, without any graphics/runtime executable.
"""
from functools import lru_cache
import struct

import numpy as np
from PIL import Image

from extract_radiata_assets import fis, palette_index

_ALPHA_AUTHORED = [min(255, (a*255+64)//128) for a in range(256)]
_ALPHA_PREVIEW = [min(255, 2*a) for a in range(256)]
_CLUT8 = np.array([(i & ~24) | ((i & 8) << 1) | ((i & 16) >> 1)
                   for i in range(256)], dtype=np.uint8)


@lru_cache(maxsize=64)
def _clut4(bank, size):
    return np.array([palette_index(i, bank, size) for i in range(16)], dtype=np.uint8)


def _colors(data, info, indices):
    size = info['palette_bytes']
    palette = np.frombuffer(data, dtype='<u4', offset=info['palette_offset'], count=size//4)
    lut = _clut4(info['palette_bank'], size) if info['psm'] == 20 else _CLUT8
    return palette[lut][indices].tobytes()


def _linear(data, info):
    """Use the same validated CLUT for linear icons and swizzled materials."""
    start, size = info['image_offset'], info['image_bytes']
    if info['psm'] == 0:
        return data[start:start+size]
    indices = np.frombuffer(data, dtype=np.uint8, count=size, offset=start)
    if info['psm'] == 20:
        pairs = np.empty((size, 2), dtype=np.uint8)
        np.bitwise_and(indices, 15, out=pairs[:, 0])
        np.right_shift(indices, 4, out=pairs[:, 1])
        indices = pairs
    return _colors(data, info, indices)


def _address(bits, x, y, pitch):
    """Pixel addresses within 8 KiB pages (byte/nibble/word units)."""
    if bits == 32:
        page_w, page_h, tile_x, tile_y = 64, 32, x >> 3, y >> 3
        item = (x & 1) | ((y & 1) << 1) | ((x & 6) << 1) | ((y & 6) << 3)
    elif bits in (4, 8):
        page_w, page_h = 128, 128 if bits == 4 else 64
        b = 3 if bits == 4 else 2
        tile_x, tile_y = x >> (b + 2), y >> 4
        if bits == 4:
            tile_x, tile_y = tile_y, tile_x
        # Four rows form a column; in its later two rows the two
        # 4-pixel spans exchange places. Adjacent columns alternate.
        item = ((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) |
                (((x ^ (y << 1) ^ y) & 4) << 1) | ((y & 12) << 2))
        item = (item << b) | ((x >> 2) & ((1 << b) - 2)) | ((y >> 1) & 1)
    else:
        raise ValueError('Unsupported FIS layout')
    tile = ((tile_x & 1) | ((tile_y & 1) << 1) |
            ((tile_x & 2) << 1) | ((tile_y & 2) << 2) | ((tile_x & 4) << 2))
    page = (y // page_h) * (pitch * 64 // page_w) + x // page_w
    return (page * 32 + tile) * (2048 // bits) + item


@lru_cache(maxsize=8)
def _permutation(width, height, bits, pitch, uw, uh):
    yy, xx = np.ogrid[:uh, :uw]
    upload = _address(32, xx.astype(np.int32), yy.astype(np.int32), pitch)
    yy, xx = np.ogrid[:height, :width]
    target = _address(bits, xx.astype(np.int32), yy.astype(np.int32), max(width // 64, 1))
    per_word = 32 // bits
    span = max(int(upload.max()), int(target.max()) // per_word) + 1
    if span > 1024 * 1024:
        raise ValueError('Oversized FIS transfer')
    # Padding untouched by the upload reads as zero.
    inverse = np.full(span, uw * uh, dtype=np.int32)
    inverse[upload.ravel()] = np.arange(uw * uh, dtype=np.int32)
    return inverse[target // per_word], ((target % per_word) * bits).astype(np.uint32)


def _packed(data, info):
    setup = info['image_offset'] - 0x90
    if setup < 0:
        raise ValueError('Invalid FIS setup')
    blt, a, pos, b, rect, c, direction, d = struct.unpack_from('<8Q', data, setup+0x30)
    pitch = blt >> 48 & 63
    uw, uh = rect & 4095, rect >> 32 & 4095
    size = info['image_bytes']
    if ((a, b, c, d) != (80, 81, 82, 83) or blt >> 56 & 63 or pos or direction
            or not pitch or not uw or not uh or uw * uh * 4 != size or size > 4*1024*1024):
        raise ValueError('Unknown FIS upload setup')
    bits = {0:32, 19:8, 20:4}[info['psm']]
    words, shifts = _permutation(info['width'], info['height'], bits, pitch, uw, uh)
    values = np.empty(uw*uh+1, dtype='<u4')
    values[:-1] = np.frombuffer(data, dtype='<u4', count=uw*uh, offset=info['image_offset'])
    values[-1] = 0
    if bits == 32:
        return values[words].tobytes()
    indices = (values[words] >> shifts) & ((1 << bits)-1)
    return _colors(data, info, indices)


def texture(data, palette=0, *, authored=True):
    info, _ = fis(data, metadata_only=True, palette_bank=palette)
    if info['swizzled']:
        pixels = _packed(data, info)
    else:
        pixels = _linear(data, info)
    image = Image.frombytes('RGBA', (info['width'], info['height']), pixels)
    alpha = image.getchannel('A')
    if authored:
        # Some opaque CLUTs mark every entry 0xff (e.g. dwarf model 170).
        # Full coverage is unambiguous; still reject mixed high-alpha art
        # rather than silently clipping unknown blend encodings.
        lo, hi = alpha.getextrema()
        if lo == 255:
            return image
        if hi > 128:
            raise ValueError('Out-of-range authored alpha')
        image.putalpha(alpha.point(_ALPHA_AUTHORED))
    else:
        image.putalpha(alpha.point(_ALPHA_PREVIEW))
    return image
