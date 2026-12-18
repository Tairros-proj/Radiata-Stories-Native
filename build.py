"""Build the Windows game and convert a verified US disc into a fresh local installation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
EXTRACT = ROOT / 'extractor'
CACHE = ROOT / 'build'


def run(*args, env=None):
    subprocess.run([str(x) for x in args], cwd=ROOT, env=env, check=True)


def check_labels():
    """Verify the actual profile PNGs in memory before doing any disc work."""
    from PIL import features

    if not features.check('raqm') or not features.check('fribidi'):
        raise RuntimeError(
            'Pillow cannot use FriBidi/RAQM. Add the folder containing the Windows '
            'x64 libfribidi-0.dll to PATH before starting Python. See README.md.')

    from iso_texture_ui import _label
    from iso_textures import _png

    catalog = json.loads((EXTRACT / 'assets.json').read_text(encoding='utf-8'))
    labels = [row for row in catalog['files']
              if row['path'].startswith('data/Original/Textures/UI/Profiles/')]
    if not labels:
        raise ValueError('No profile labels in extractor/assets.json.')
    for row in labels:
        path = Path(row['path'])
        data = _png(_label(path.stem.capitalize()))
        if len(data) != row['bytes'] or hashlib.sha256(data).hexdigest() != row['sha256']:
            raise RuntimeError(
                f'{path.name} does not match the asset catalog. Check Gabriola.ttf, '
                'Pillow 10.4.0 and x64 FriBidi (tested with 1.0.14). See README.md.')
    print(f'FriBidi {features.version("fribidi")}: verified {len(labels)} profile labels.', flush=True)


def install(cmake, build, dest, image):
    # Build the app manifest from the compiled files. A release binary's hashes
    # are not valid for locally compiled code. Disc-output hashes never change.
    catalog = json.loads((EXTRACT / 'assets.json').read_text(encoding='utf-8'))
    if not catalog['files'] or not all(row['path'].startswith('data/Original/') for row in catalog['files']):
        raise ValueError('Invalid asset catalog')
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix='.install-') as scratch:
        stage = Path(scratch) / 'Native'
        run(cmake, '--install', build, '--config', 'Release', '--prefix', stage)
        rows = []
        for path in sorted(stage.rglob('*')):
            if path.is_file():
                rows.append(dict(path=path.relative_to(stage).as_posix(), bytes=path.stat().st_size,
                                 sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
        runner, = (r for r in rows if r['path'] == 'bin/RadiataStories.exe')
        catalog.update(files=rows + catalog['files'], runner_sha256=runner['sha256'],
                       iso_required=False, guest_execution=False)
        (stage / 'package.json').write_text(json.dumps(catalog, indent=2), encoding='utf-8')
        (stage / 'Mods').mkdir()
        (stage / 'data/Custom').mkdir(parents=True)
        env = os.environ.copy()
        env['RADIATA_MEDIA_TOOL'] = str(build / 'Release/radiata_export_media.exe')
        env['PATH'] = str(stage / 'bin') + os.pathsep + env.get('PATH', '')
        run(sys.executable, '-B', EXTRACT / 'extract_native_assets.py', image,
            '--package', stage, env=env)
        run('powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
            stage / 'Launch.ps1', '-CheckOnly')
        if dest.exists() or dest.is_symlink():
            raise FileExistsError(dest)
        stage.rename(dest)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
        epilog='Run python -B build.py --check-labels alone to test font dependencies without a disc or SDKs.')
    labels_only = sys.argv[1:] == ['--check-labels']
    parser.add_argument('disc', type=Path, help='US SLUS-21262 ISO or standalone CHD')
    parser.add_argument('--output', type=Path, default=ROOT / 'Native', help='New folder only')
    parser.add_argument('--cmake', default='cmake')
    parser.add_argument('--sdl3', type=Path, required=True, help='SDL3 cmake directory')
    parser.add_argument('--ffmpeg', type=Path, required=True, help='FFmpeg SDK with bin and include')
    parser.add_argument('--raylib', type=Path, required=True, help='Directory containing raylib.h')
    parser.add_argument('--raylib-lib', type=Path, required=True, help='Static raylib.lib')
    parser.add_argument('--miniz', type=Path, default=ROOT/'deps/libchdr/deps/miniz-3.1.2')
    if not labels_only:
        args = parser.parse_args()
    if os.name != 'nt':
        parser.error('Requires Windows x64')
    sys.path.insert(0, str(EXTRACT))
    try:
        check_labels()
    except (ImportError, OSError, RuntimeError, ValueError, KeyError) as exc:
        parser.error(f'Profile label preflight failed before compilation or disc extraction: {exc}')
    if labels_only:
        return
    if args.output.exists() or args.output.is_symlink():
        parser.error('Choose a new --output folder. Existing installations are never replaced.')
    dest = args.output.resolve()
    dest.parent.mkdir(parents=True, exist_ok=True)
    disc = args.disc.resolve(strict=True)
    cmake = shutil.which(args.cmake)
    if not cmake:
        parser.error('Use --cmake with the path to cmake.exe')
    sdk = dict(SDL3_DIR=args.sdl3, FFMPEG=args.ffmpeg, RAYLIB=args.raylib,
               RAYLIB_LIBRARY=args.raylib_lib, MOD_MINIZ=args.miniz)
    defs = ['-D' + name + '=' + path.resolve(strict=True).as_posix() for name,path in sdk.items()]
    def compile_targets(src, build, targets, flags=()):
        run(cmake, '-S', src, '-B', build, '-A', 'x64', *flags)
        run(cmake, '--build', build, '--config', 'Release', '--parallel', '4', '--target', *targets)
    if disc.suffix.lower() == '.chd':
        compile_targets(EXTRACT/'chd', CACHE/'chd', ['radiata_chd'])
    from native_disc_input import verified_image
    # Expand a CHD once, then share the temporary ISO with both generators.
    with verified_image(disc) as image:
        run(sys.executable, '-B', EXTRACT / 'prepare_audio_sources.py', image)
        compile_targets(ROOT, CACHE/'game', ['RadiataStories','radiata_export_media'], defs)
        install(cmake, CACHE/'game', dest, image)
    print('Launch:', dest / 'Launch Radiata Stories.cmd')


if __name__ == '__main__':
    main()
