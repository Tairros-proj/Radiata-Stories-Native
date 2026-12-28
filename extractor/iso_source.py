"""Read-only source for the US SLUS-21262 converters. No mounted disc required."""
from pathlib import Path
import hashlib
import struct

from extract_radiata_assets import decompress, parse_toc
from extract_radiata_resources import DISC_BYTES, TOC_BYTES, TOC_OFFSET

ISO_SHA256 = '298cf105b98cd2d159bb5aacbe926cafe11477c13ae6d527fc6b2dfeeb406cca'
# Both supported US images have the same layout. The original development
# image and the current MODE1 CHD differ in one sector of resource
# 1315. Never skip the full-disc check or the per-output manifest checks.
CHD_PAYLOAD_SHA256 = '082e5c22fd89a3ac0bec578bd9f5738fc03a3e7e363213d94cf56ef0464d5dd0'
SUPPORTED_IMAGES = frozenset((ISO_SHA256, CHD_PAYLOAD_SHA256))
# US Redump identity: https://titlescreen.org/release/r6sbhwr2/radiata-stories
# For that image the published identity is SHA-1 + CRC32. Always enforce
# the same SHA-256 TOC and per-asset SHA-256 checks as for our local dumps.
RETAIL_ID = ('a2fad0c752c51ac693c32852d6d2223c09bd2456', 0x76870ee5)
TOC_SHA256 = '7a8456de98f14b5bdffe0c165a7f003c1cc72c0263c4777565715c3c711aeb12'


def digest(path, *, block_size=4*1024*1024):
    sha = hashlib.sha256()
    with Path(path).open('rb') as f:
        for block in iter(lambda: f.read(block_size), b''):
            sha.update(block)
    return sha.hexdigest()


def retail_identity(path):
    import zlib
    sha = hashlib.sha1(usedforsecurity=False)
    crc = 0
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(4*1024*1024), b''):
            sha.update(block)
            crc = zlib.crc32(block, crc)
    return sha.hexdigest(), crc


class Disc:
    def __init__(self, iso, *, verify=False):
        self.path = Path(iso).resolve(strict=True)
        self._chd = None
        self._owns_reader = False
        if self.path.is_file() and self.path.suffix.lower()=='.chd':
            from chd_reader import ChdReader, borrowed_reader
            self._chd = borrowed_reader(self.path)
            if self._chd is None:
                self._chd = ChdReader(self.path)
                self._owns_reader = True
        elif not self.path.is_file() or self.path.stat().st_size != DISC_BYTES:
            raise ValueError(f'Expected uncompressed US SLUS-21262 ISO ({DISC_BYTES:,} bytes)')
        try:
            self._validate(verify)
        except BaseException:
            self.close()
            raise

    def close(self):
        if self._owns_reader:
            self._chd.close()

    def _validate(self, verify):
        pvd = self._read(16*2048, 2048)
        toc = self._read(TOC_OFFSET, TOC_BYTES)
        if (pvd[1:6] != b'CD001' or pvd[40:72].rstrip(b' ') != b'RADIATA'
                or hashlib.sha256(toc).hexdigest() != TOC_SHA256):
            raise ValueError('Not the supported RADIATA US disc: volume or resource table mismatch')
        if verify:
            if self._chd is None:
                accepted = digest(self.path) in SUPPORTED_IMAGES or retail_identity(self.path)==RETAIL_ID
            else:
                # Hash the normalized image, never the compressed container
                # or its self-reported header hash. No temporary ISO needed.
                import zlib
                sha = hashlib.sha256()
                retail = hashlib.sha1(usedforsecurity=False)
                crc = 0
                chunk = 4*1024*1024
                for offset in range(0,DISC_BYTES,chunk):
                    block = self._read(offset,min(chunk,DISC_BYTES-offset))
                    sha.update(block)
                    retail.update(block)
                    crc = zlib.crc32(block,crc)
                accepted = sha.hexdigest() in SUPPORTED_IMAGES or (retail.hexdigest(),crc)==RETAIL_ID
            if not accepted:
                raise ValueError('Unexpected disc checksum. Use a supported US SLUS-21262 CHD or ISO.')
        self.entries = parse_toc(toc, TOC_OFFSET, DISC_BYTES)

    def _read(self, at, count):
        if self._chd is not None:
            return self._chd.read(at, count)
        with self.path.open('rb') as f:
            f.seek(at)
            data = f.read(count)
            if len(data) != count:
                raise EOFError('Truncated disc image')
            return data

    def size(self, index):
        if type(index) is not int or not 0 < index < len(self.entries) or not self.entries[index]['valid']:
            raise ValueError(f'No resource {index}')
        return self.entries[index]['bytes']

    def resource(self, index, offset=0, size=None):
        limit = self.size(index)
        if size is None:
            size = limit-offset
        if not 0 <= offset <= limit or not 0 <= size <= min(limit-offset, 256*1024**2):
            raise ValueError(f'Resource {index}: invalid byte range')
        return self._read(self.entries[index]['offset']+offset, size)

    def elf(self):
        # Present both static data segments to existing table readers. Only
        # in memory, never executed or written to the game package.
        boot = bytearray(self._read(270*2048, 518576))
        main, more = decompress(self.resource(2))
        if (boot[:6] != b'\x7fELF\x01\x01' or more or len(main) != 0x1d7b00
                or struct.unpack_from('<I', main, 8)[0] != 0x1a2380):
            raise ValueError('Wrong US data layout')
        struct.pack_into('<H', boot, 44, 2)
        struct.pack_into('<8I', boot, 52+32, 1, len(boot), 0x1a2380, 0x1a2380,
                         len(main), len(main), 4, 1)
        return bytes(boot)+main
