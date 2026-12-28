"""Build a clean Windows x64 application and first-play installer. Never launch the game."""
import argparse
import hashlib
import importlib.metadata
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
EXTRACT = ROOT / 'extractor'


def run(*args, env=None):
    subprocess.run([str(x) for x in args], cwd=ROOT, env=env, check=True)


def package(cmake, build, dest, env):
    catalog = json.loads((EXTRACT/'assets.json').read_text(encoding='utf8'))
    if not catalog['files'] or not all(r['path'].startswith('data/Original/') for r in catalog['files']):
        raise ValueError('Invalid Original asset catalog')
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix='.package-') as scratch:
        stage = Path(scratch) / 'payload'
        run(cmake, '--install', build, '--config', 'Release', '--prefix', stage)
        rows = []
        for p in sorted(stage.rglob('*')):
            if p.is_file():
                rows.append(dict(path=p.relative_to(stage).as_posix(), bytes=p.stat().st_size,
                                 sha256=hashlib.sha256(p.read_bytes()).hexdigest()))
        runner, = (r for r in rows if r['path'] == 'bin/RadiataStories.exe')
        catalog.update(files=rows + catalog['files'], runner_sha256=runner['sha256'])
        (stage/'package.json').write_text(json.dumps(catalog, indent=2)+'\n', encoding='utf8')
        env['RADIATA_SLZ_DLL'] = str(build/'Release/radiata_slz.dll')
        env['RADIATA_MEDIA_TOOL'] = str(build/'Release/radiata_export_media.exe')
        run(sys.executable, '-B', EXTRACT/'package_asset_free.py',
            '--package', stage, '--output', dest, env=env)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('disc', type=Path, help='US SLUS-21262 ISO or CHD v5 for the two generated codec files')
    cli.add_argument('--build-dir', type=Path, default=ROOT.parent/'build'/'cmake')
    cli.add_argument('--output', type=Path, default=ROOT.parent/'Native', help='New folder only')
    cli.add_argument('--cmake', default='cmake')
    cli.add_argument('--jobs', type=int, default=1)
    cli.add_argument('--sdl3', type=Path, required=True, help='SDL3 CMake directory')
    cli.add_argument('--ffmpeg', type=Path, required=True, help='Shared SDK with bin and include')
    cli.add_argument('--raylib', type=Path, required=True, help='Folder containing raylib.h')
    cli.add_argument('--raylib-lib', type=Path, required=True, help='Static raylib.lib')
    cli.add_argument('--libchdr', type=Path, default=ROOT/'deps/libchdr')
    cli.add_argument('--vc-redist', type=Path, help='Override the VS x64 Microsoft.VC*.CRT folder')
    args = cli.parse_args()
    if os.name != 'nt' or sys.maxsize < 2**32 or args.jobs < 1:
        cli.error('Requires Windows, x64 Python and at least one job')
    if args.output.exists() or args.output.is_symlink():
        cli.error('Choose a fresh --output folder; existing installations are never replaced.')
    build = args.build_dir.resolve()
    dest = args.output.resolve()
    if dest == build or build in dest.parents or dest in build.parents or dest == ROOT or build == ROOT:
        cli.error('Keep --output and --build-dir separate from each other and the project root.')
    disc = args.disc.resolve(strict=True)
    if not disc.is_file() or disc.suffix.lower() not in ('.iso', '.chd'):
        cli.error('Expected an ISO or CHD')
    cmake = shutil.which(args.cmake)
    if not cmake:
        cli.error('Use --cmake with the path to cmake.exe')
    for requirement in (ROOT/'requirements.txt').read_text().splitlines():
        name, version = requirement.split('==')
        try:
            installed = importlib.metadata.version(name)
        except importlib.metadata.PackageNotFoundError:
            installed = None
        if installed != version:
            cli.error(f'Required {requirement}. Run python -m pip install -r requirements.txt.')
    sdk = dict(SDL3_DIR=args.sdl3, FFMPEG=args.ffmpeg, RAYLIB=args.raylib,
               RAYLIB_LIBRARY=args.raylib_lib, LIBCHDR_SOURCE=args.libchdr)
    defs = ['-D'+k+'='+v.resolve(strict=True).as_posix() for k,v in sdk.items()]
    defs.append('-DVC_REDIST_DIR:PATH=' + (args.vc_redist.resolve(strict=True).as_posix() if args.vc_redist else ''))
    dest.parent.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env['PYTHONDONTWRITEBYTECODE'] = '1'
    env.pop('PYTHONPATH', None)
    run(cmake, '-S', ROOT, '-B', build, '-A', 'x64', *defs)
    compile_cmd = [cmake, '--build', build, '--config', 'Release', '--parallel', args.jobs, '--target']
    run(*compile_cmd, 'radiata_chd')
    helpers = build/'extractor/chd/Release'
    env['RADIATA_CHD_DIST'] = str(helpers)
    shutil.copyfile(ROOT/'notices/libchdr-NOTICES.txt', helpers/'libchdr-NOTICES.txt')
    run(sys.executable, '-B', EXTRACT/'prepare_audio_sources.py', disc, '--output', build/'generated', env=env)
    run(*compile_cmd, 'RadiataStories', 'radiata_export_media', 'radiata_slz')
    package(cmake, build, dest, env)
    print('Built:', dest)


if __name__ == '__main__':
    main()
