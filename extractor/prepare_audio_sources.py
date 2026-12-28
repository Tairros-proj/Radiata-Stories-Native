"""Regenerate only the two build-time synthesis sources from an owner's verified disc."""
from pathlib import Path
import argparse
import subprocess
import sys
import tempfile

from native_disc_input import verified_image

HERE = Path(__file__).resolve().parent

SOURCES = {
    'radiata_synthesis_kernel.cpp': 'generate_radiata_synthesis.py',
    'radiata_synthesis_tables.h': 'generate_radiata_synthesis_tables.py',
}


def generate(boot, name, generator):
    result = subprocess.check_output(
        [sys.executable, '-B', str(HERE / generator), str(boot), name], text=True)
    lines = result.splitlines()
    if (lines[:2] != ['*** Begin Patch', '*** Add File: ' + name]
            or len(lines) < 4 or lines[-1] != '*** End Patch'
            or not all(s.startswith('+') for s in lines[2:-1])):
        raise ValueError('Unexpected generator output: ' + generator)
    return ''.join(s[1:] + '\n' for s in lines[2:-1])


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('disc', type=Path, help='Supported US SLUS-21262 ISO or standalone CHD')
    cli.add_argument('--output', type=Path, required=True)
    args = cli.parse_args()
    DEST = args.output
    DEST.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory() as scratch, verified_image(args.disc) as iso:
        boot = Path(scratch) / 'boot'
        with iso.open('rb') as image:
            image.seek(270 * 2048)
            blob = image.read(518576)
        if len(blob) != 518576 or not blob.startswith(b'\x7fELF'):
            raise ValueError('Unexpected boot segment')
        boot.write_bytes(blob)
        files = {DEST / n: generate(boot, n, g) for n, g in SOURCES.items()}
    for path, source in files.items():
        if path.is_symlink() or (path.exists() and path.read_text(encoding='ascii') != source):
            raise FileExistsError('Refusing to replace a modified file: ' + path.name)
    for path, source in files.items():
        if not path.exists():
            with path.open('x', encoding='ascii', newline='\n') as output:
                output.write(source)
        print('Verified', path.name)


if __name__ == '__main__':
    main()
