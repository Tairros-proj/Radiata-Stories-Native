"""Build a portable Native shell from verified application files, never the assets."""
import argparse
import json
import os
import re
import zipfile
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from extract_native_assets import DEFAULT, PREFIX, checked_path, digest, manifest, matches, plan

SCRIPTS = Path(__file__).resolve().parent
TOOL = 'Extract Native Assets'
HELPER = 'radiata_export_media.exe'
CHD_FILES = {'bin/radiata_chd.exe': 'radiata_chd.exe',
             'ThirdPartyLicenses/libchdr-NOTICES.txt': 'libchdr-NOTICES.txt'}
CHD_DIST = Path(os.environ.get('RADIATA_CHD_DIST', SCRIPTS.parent / 'work/chd-portable/dist')).resolve()


def freeze(dest, work):
    cmd = [sys.executable, '-I', '-m', 'PyInstaller', '--onefile', '--console', '--noupx',
           '--name', TOOL, '--log-level', 'WARN', '--distpath', str(dest),
           '--workpath', str(work), '--specpath', str(work),
           '--hidden-import', 'encodings.cp932', '--hidden-import', 'encodings.shift_jis']
    # Optional native acceleration. No dependency on the developer machine at runtime.
    local = SCRIPTS.parent / 'work/slz-release/radiata_slz.dll'
    if dll := os.environ.get('RADIATA_SLZ_DLL', str(local) if local.is_file() else ''):
        path = Path(dll).resolve(strict=True)
        if path.name != 'radiata_slz.dll':
            raise ValueError('Expected radiata_slz.dll')
        cmd.extend(('--add-binary', str(path) + ';.'))
    for name in ('iso_bindings.json', 'iso_textures.json', 'asset_history.json'):
        cmd.extend(('--add-data', str(SCRIPTS / name) + ';.'))
    subprocess.run(cmd + [str(SCRIPTS / 'extract_native_assets.py')], check=True, cwd=work)


def clean_index(shell):
    """Remove workstation paths from the editor index, never from source content."""
    package_path = shell / 'package.json'
    package = json.loads(package_path.read_text(encoding='utf8'))
    row, = [r for r in package['files'] if r['path'] == 'asset-index.json']
    index = shell / row['path']
    if not matches(index, row):
        raise ValueError('Unverified asset index')
    data = json.loads(index.read_text(encoding='utf8'))
    for item in data['textures']:
        src = item.get('source', '').replace('\\', '/')
        if '/resources/' in src:
            item['source'] = 'resources/' + src.rsplit('/resources/', 1)[1]
    body = json.dumps(data, indent=2, ensure_ascii=False) + '\n'
    if re.search(r'[A-Za-z]:[\\/]|\\\\Users\\\\', body):
        raise ValueError('Unexpected absolute path in the texture index')
    if body != index.read_text(encoding='utf8'):
        index.write_text(body, encoding='utf8')
        row.update(bytes=index.stat().st_size, sha256=digest(index))
        package_path.write_text(json.dumps(package, indent=2, ensure_ascii=False) + '\n', encoding='utf8')


def archive(shell, dest):
    """Package only a clean application folder, using Native/ as the ZIP root."""
    rows = manifest(shell)
    plan({r['path'][len(PREFIX):]: r for r in rows if r['path'].startswith(PREFIX)})
    allowed = {'package.json', TOOL + '.exe', TOOL + '.cmd', 'SETUP.txt', 'bin/' + HELPER, *CHD_FILES}
    for key, filename in CHD_FILES.items():
        if digest(checked_path(shell, key)) != digest(CHD_DIST / filename):
            raise ValueError(f'Unexpected CHD component: {key}')
    for row in rows:
        key = row['path']
        if key.startswith(PREFIX):
            continue
        if not (key.startswith(('bin/', 'ThirdPartyLicenses/')) or key in
                ('Launch.ps1', 'Launch Radiata Stories.cmd', 'ASSET GUIDE.txt', 'asset-index.json', 'README.txt')):
            raise ValueError(f'Unexpected application file: {key}')
        if not matches(shell / key, row):
            raise ValueError(f'Changed package file: {key}')
        allowed.add(key)
    if (shell / 'data/Original').exists() or {
            p.relative_to(shell).as_posix() for p in shell.rglob('*') if p.is_file()} != allowed:
        raise ValueError('Only a clean installer folder can be archived')
    if (shell / (TOOL + '.cmd')).read_bytes() != (SCRIPTS / 'asset_setup.cmd').read_bytes():
        raise ValueError('Use the current Native launcher template')
    for key in allowed:
        path = checked_path(shell, key)
        if path.suffix.lower() in ('.txt', '.json', '.ps1', '.cmd'):
            if re.search(r'(?<![A-Za-z0-9])[A-Za-z]:[\\/]', path.read_text(encoding='utf8')):
                raise ValueError(f'Local path in {key}')
    dest.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(dest, 'x', compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr('Native/data/Custom/', b'')
        z.writestr('Native/Mods/', b'')
        for key in sorted(allowed):
            z.write(shell / key, 'Native/' + key)
    with zipfile.ZipFile(dest) as z:
        if z.testzip() is not None or any(z.read('Native/' + key) != (shell / key).read_bytes() for key in allowed):
            raise ValueError('Archive verification failed')
    print(f'{dest} | {len(allowed)} files | {dest.stat().st_size} bytes | SHA-256 {digest(dest)}')


def build(package, target):
    from iso_media import converter
    rows = manifest(package)
    plan({r['path'][len(PREFIX):]: r for r in rows if r['path'].startswith(PREFIX)})
    if target.exists() or package in target.parents:
        raise ValueError('Choose a new output folder outside the source package.')
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent, prefix='.pack-') as tmp:
        shell = Path(tmp) / 'app'
        shell.mkdir()
        for row in rows:
            key = row['path']
            if key.startswith(PREFIX):
                continue
            if not (key.startswith(('bin/', 'ThirdPartyLicenses/')) or key in
                    ('Launch.ps1', 'Launch Radiata Stories.cmd', 'ASSET GUIDE.txt',
                     'asset-index.json', 'README.txt')):
                raise ValueError(f'Unexpected application file: {key}')
            dest = shell / key
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(package / key, dest)
            if not matches(dest, row):
                raise ValueError(f'Application checksum mismatch: {key}')
        shutil.copyfile(package / 'package.json', shell / 'package.json')
        clean_index(shell)
        shutil.copyfile(converter(), shell / 'bin' / HELPER)
        for key, filename in CHD_FILES.items():
            (shell / key).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(CHD_DIST / filename, shell / key)
        shutil.copyfile(SCRIPTS / 'asset_setup.cmd', shell / (TOOL + '.cmd'))
        shutil.copyfile(SCRIPTS / 'asset_setup.txt', shell / 'SETUP.txt')
        (shell / 'data/Custom').mkdir(parents=True)
        (shell / 'Mods').mkdir()
        freeze(shell, Path(tmp))
        subprocess.run([str(shell / (TOOL + '.exe')), '--check-recipes'], check=True, cwd=shell)
        shell.rename(target)
    print(f'Asset-free game package: {target}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, default=DEFAULT)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--archive-only', action='store_true', help='Archive an existing clean Native shell')
    args = parser.parse_args()
    if args.archive_only:
        archive(args.package.resolve(strict=True), args.output.resolve())
    else:
        build(args.package.resolve(strict=True), args.output.resolve())
