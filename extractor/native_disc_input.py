"""Normalize supported retail disc images for the existing random-access readers."""
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from extract_radiata_resources import DISC_BYTES
from iso_source import Disc


def converter() -> Path:
    """Only use the packaged decoder or the project's local build."""
    if getattr(sys, 'frozen', False):
        tool = Path(sys.executable).parent / 'bin/radiata_chd.exe'
    else:
        default = Path(__file__).resolve().parents[1] / 'work/chd-portable/dist'
        tool = Path(os.environ.get('RADIATA_CHD_DIST', default)) / 'radiata_chd.exe'
    if not tool.is_file():
        raise FileNotFoundError(f'Missing CHD decoder: {tool}. Restore the complete package or use an ISO.')
    return tool.resolve(strict=True)


def _check_chd(source):
    """Preflight the v5 size. The decoder also checks the metadata and sector layout."""
    with source.open('rb') as stream:
        header = stream.read(124)
        if len(header) != 124 or header[:8] != b'MComprHD' or struct.unpack_from('>II', header, 8) != (124, 5):
            raise ValueError('Expected a complete CHD v5 file or a clean US SLUS-21262 ISO.')
        logical, map_at, meta, hunk, unit = struct.unpack_from('>QQQII', header, 32)
        size = source.stat().st_size
        if any(header[104:124]):
            raise ValueError('A parent-dependent CHD is not a complete disc. Use a standalone CHD or ISO.')
        if (not 124 <= map_at < size or not 124 <= meta <= size - 16
                or unit not in (2048, 2448) or logical != (DISC_BYTES // 2048) * unit
                or not 0 < hunk <= 1024 * 1024 or hunk % unit):
            raise ValueError('CHD disc size or layout does not match US Radiata Stories (SLUS-21262).')


@contextmanager
def verified_image(path, scratch_parent=None, *, background=False):
    """Yield a verified ISO, using one decoder when overlapping the game."""
    source = Path(path).resolve(strict=True)
    if not source.is_file():
        raise ValueError('Choose a CHD or ISO file.')
    if source.suffix.lower() != '.chd':
        yield Disc(source, verify=True).path
        return
    _check_chd(source)
    tool = converter()
    with tempfile.TemporaryDirectory(prefix='.disc-', dir=scratch_parent) as tmp:
        folder = Path(tmp).resolve()
        if shutil.disk_usage(folder).free < DISC_BYTES:
            raise OSError('Not enough free space to unpack the CHD. Allow 8 GB for a full installation.')
        image = folder / 'disc.iso'
        print('Unpacking CHD to temporary storage. Your original file will not change.', flush=True)
        args = [str(tool)]
        if background:
            args.append('--single')
        result = subprocess.run([*args, str(source), str(image)], cwd=folder,
                                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if result.returncode or not image.is_file() or image.stat().st_size != DISC_BYTES:
            raise ValueError(f'CHD conversion failed (exit {result.returncode}). Check your disc and free space.')
        print('Verifying the unpacked US disc image and SHA-256...', flush=True)
        yield Disc(image, verify=True).path
