"""Verified Original ownership, independent of the game or installer version."""
import hashlib
import os
from pathlib import Path
import stat
import json
import re
import tempfile

RECEIPT = '.radiata.assets'
HEADER = b'Radiata assets v1 '
HISTORY = Path(__file__).with_name('asset_history.json')


def receipt(rows):
    # Launch.ps1 uses this same spelling, manifest order and UTF-8 (no BOM).
    body = ''.join(f"{row['sha256']} {row['bytes']} {key}\n"
                   for key, row in rows.items()).encode('utf8')
    return HEADER + hashlib.sha256(body).hexdigest().encode('ascii') + b'\n' + body


def previous(api, package):
    path = api.checked_path(package, RECEIPT)
    if not path.exists():
        return {}
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or info.st_size > 64*1024**2:
        raise ValueError('Unsafe installation receipt: ' + str(path))
    line, _, body = path.read_bytes().partition(b'\n')
    if line != HEADER + hashlib.sha256(body).hexdigest().encode('ascii'):
        raise ValueError('Invalid installation receipt. Move it aside and retry: ' + str(path))
    old = {}
    for item in body.decode('utf8').splitlines():
        digest, length, key = item.split(' ', 2)
        api.validate_name(key)
        if key in old or not re.fullmatch('[0-9a-f]{64}', digest) or not length.isdecimal():
            raise ValueError('Invalid installation receipt: ' + str(path))
        old[key] = digest
    return old


def record(api, package, rows):
    """Call only after verifying every target, before clearing unfinished."""
    dest = api.checked_path(package, RECEIPT)
    payload = receipt(rows)
    if dest.exists():
        previous(api, package)
        if dest.read_bytes() == payload:
            return
    with tempfile.TemporaryDirectory(dir=package) as folder:
        temp = Path(folder) / 'verified'
        temp.write_bytes(payload)
        os.replace(temp, dest)


def inventory(api, package, rows):
    """An old file is replaceable only at its verified, original path."""
    old = previous(api, package)
    history = json.loads(HISTORY.read_bytes())
    base = api.checked_path(package, 'data/Original')
    missing, updates, conflicts = set(), {}, []
    if not base.exists():
        return set(rows), updates
    for key, row in rows.items():
        path = base / key  # manifest() already rejected redirected parents
        try:
            info = path.lstat()
        except FileNotFoundError:
            missing.add(key)
            continue
        if not stat.S_ISREG(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError('Unsafe Original file: ' + str(path))
        actual = api.digest(path, block_size=min(4*1024*1024, info.st_size+1))
        if actual == row['sha256'] and info.st_size == row['bytes']:
            continue
        if (info.st_nlink == 1 and actual != row['sha256'] and
                (old.get(key) == actual or actual in history.get(key, ()))):
            updates[key] = actual
        else:
            conflicts.append(key)
    if conflicts:
        raise ValueError('Package file changed or missing. Unrecognized edits will NOT be overwritten. '
                         'Back up and move these files out of data/Original before retrying:\n' +
                         '\n'.join(sorted(conflicts)[:20]))
    print(f'Current: {len(rows)-len(missing)-len(updates):,}; missing: {len(missing):,}; '
          f'outdated: {len(updates):,}.', flush=True)
    return missing | updates.keys(), updates


def replace_verified(api, package, staged, key, old_hash, row):
    # Keep an independent copy before publishing. A crash leaves either
    # the previous file or the complete new file at the game path.
    import shutil
    import uuid
    dest = api.checked_path(package, api.PREFIX + key)
    if dest.stat().st_nlink != 1 or api.digest(dest) != old_hash:
        raise ValueError('Original changed during installation: ' + key)
    if not api.matches(staged, row):
        raise ValueError('Unverified replacement: ' + key)
    backup = api.checked_path(package, '.radiata-backups/' + old_hash + '/' + key)
    backup.parent.mkdir(parents=True, exist_ok=True)
    if not backup.exists() or not backup.is_file() or api.digest(backup) != old_hash:
        if backup.exists():
            backup = backup.with_name(backup.name + '.' + uuid.uuid4().hex)
        with dest.open('rb') as source, backup.open('xb') as target:
            shutil.copyfileobj(source, target)
    if (api.digest(backup) != old_hash or api.checked_path(package, api.PREFIX + key).stat().st_nlink != 1
            or api.digest(dest) != old_hash):
        raise ValueError('Original changed during backup: ' + key)
    os.replace(staged, dest)
