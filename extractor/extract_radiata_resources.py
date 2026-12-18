"""Bounded offline extraction of physical resources from the owned US disc.

This tool is never linked to/shipped with the game. Exporters consume its
provenance-checked files and publish typed native assets, not opaque archives.
"""
import argparse
import hashlib
import json
from pathlib import Path

from extract_radiata_assets import parse_toc

TOC_OFFSET = 0x3c6c1800
TOC_BYTES = 0x1200 * 12
DISC_BYTES = 4600791040


def background_resource_id(background):
    # Original background resolver 0x2a9000 validates <1000, then adds 0xce
    # at 0x2a9028 before resource lookup. Offline extraction only.
    if type(background) is not int or not 0 <= background < 1000:
        raise ValueError('Background ID must be 0..999')
    return background + 206


def character_resource_id(character):
    # Original 0x2a9b90: bounded character classes, base+class-local ID.
    # This selects the physical resource, not a model variant/member.
    if type(character) is int:
        for first,last,base in ((1,304,1206),(1001,1176,1511),(2001,2250,1688),
                                (3001,3186,1939),(4001,4299,2126)):
            if first<=character<=last:return base+character-(first-1)
    raise ValueError('Character ID outside verified source classes')


def extract(image, output, ids):
    image, output = Path(image), Path(output)
    ids = sorted(set(ids))
    if output.exists() or not ids or any(not 0 < i < 4608 for i in ids):
        raise ValueError('Require new output directory and resource IDs 1..4607')
    if image.stat().st_size != DISC_BYTES:
        raise ValueError('This extractor profile requires the original SLUS-21262 disc size')
    with image.open('rb') as disc:
        disc.seek(16 * 2048)
        pvd = disc.read(2048)
        if pvd[1:6] != b'CD001' or pvd[40:72].rstrip(b' ') != b'RADIATA':
            raise ValueError('Wrong source volume')
        disc.seek(TOC_OFFSET)
        table = disc.read(TOC_BYTES)
        toc = parse_toc(table, TOC_OFFSET, DISC_BYTES)
        selected = [toc[i] for i in ids]
        if any(not e['valid'] or e['bytes'] > 256 * 1024**2 for e in selected):
            raise ValueError('Invalid/oversized source extent')
        if sum(e['bytes'] for e in selected) > 512 * 1024**2:
            raise ValueError('Extraction budget exceeded')
        output.mkdir(parents=True, exist_ok=False)
        (output / 'toc.bin').write_bytes(table)
        result = dict(format='radiata.offline-resources.v1', disc_bytes=DISC_BYTES,
                      toc_offset=TOC_OFFSET, toc_sha256=hashlib.sha256(table).hexdigest(), resources=[])
        for entry in selected:
            name = f"file-{entry['file_id']:04d}.bin"
            disc.seek(entry['offset'])
            remaining, digest = entry['bytes'], hashlib.sha256()
            with (output / name).open('xb') as out:
                while remaining:
                    block = disc.read(min(remaining, 1024**2))
                    if not block:
                        raise EOFError('Source resource truncated')
                    out.write(block); digest.update(block); remaining -= len(block)
            result['resources'].append(dict(**entry, file=name, sha256=digest.hexdigest()))
        (output / 'manifest.json').write_text(json.dumps(result, indent=2)+'\n', encoding='utf8')
    return result
