"""Install the Native package's Original profile from a clean US disc image."""
import argparse
from contextlib import contextmanager, nullcontext
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import traceback

from iso_source import digest
from native_disc_input import verified_image
import asset_upgrade

FROZEN = getattr(sys, 'frozen', False)
DEFAULT = Path(sys.executable).parent if FROZEN else Path(__file__).resolve().parents[1] / 'Native'
PREFIX = 'data/Original/'


def validate_name(name):
    """Reject ambiguous Windows names and junction/symlink escapes."""
    for part in name.split('/'):
        if (not part or part.endswith((' ', '.')) or re.search(r'[<>:"\\|?*\x00-\x1f]', part)
                or re.match(r'^(?:con|prn|aux|nul|com\d|lpt\d)(?:\.|$)', part, re.I)):
            raise ValueError(f'Unsafe package path: {name}')


def checked_path(root, name, scanned=None):
    validate_name(name)
    path = root
    for part in name.split('/'):
        path /= part
        if scanned is not None and path in scanned:
            if not scanned[path]:
                return root / name
            continue
        try:
            info = path.lstat()
        except FileNotFoundError:
            if scanned is not None:
                scanned[path] = False
            return root / name
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError(f'Redirected package path: {path}')
        if scanned is not None:
            scanned[path] = True
    return path


def manifest(package, *, absent=None):
    data = json.loads(checked_path(package, 'package.json').read_text(encoding='utf-8-sig'))
    if data['format'] != 'radiata-native-frontend-v2':
        raise ValueError('Not a supported Native package')
    seen = set()
    scanned = {}
    for row in data['files']:
        path = row['path']
        actual = checked_path(package, path, scanned)
        if absent is not None and path.startswith(PREFIX) and not scanned.get(actual, False):
            absent.add(path[len(PREFIX):])
        if (path.casefold() in seen or not re.fullmatch('[0-9a-f]{64}', row['sha256'])
                or type(row['bytes']) is not int or row['bytes'] < 0):
            raise ValueError(f'Invalid or duplicate file in package.json: {path}')
        seen.add(path.casefold())
    return data['files']


def plan(rows):
    import iso_party_forms
    import iso_party_visual, iso_party_summons, iso_item_effects, iso_formation, iso_field_gear, iso_orders
    import iso_field_geometry, iso_conditions, iso_resale, iso_weapon_styles
    import iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges, iso_field_transports
    import iso_scenes, iso_media, iso_dialogue, iso_motions, iso_textures, iso_battle
    import iso_scripts, iso_inventory, iso_bindings, iso_field_routes, iso_story_tables, iso_special
    import iso_meeting_visual, iso_mission_visual, iso_road_fighters, iso_training_visual, iso_training_tasks, iso_training_text
    owners = {}
    for module in (iso_formation, iso_item_effects, iso_field_gear, iso_weapon_styles, iso_orders, iso_conditions, iso_resale, iso_field_geometry, iso_scenes, iso_dialogue, iso_battle, iso_scripts, iso_inventory, iso_bindings,
                   iso_field_routes, iso_textures, iso_story_tables, iso_special, iso_meeting_visual, iso_mission_visual, iso_road_fighters,
                   iso_training_visual, iso_training_tasks, iso_training_text, iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges, iso_field_transports):
        keys = (json.loads(iso_textures.CATALOG.read_text(encoding='utf8'))
                if module is iso_textures else module.recipes())
        for key in keys:
            if key in owners:
                raise ValueError(f'Duplicate recipe: {key} in {module.__name__} and {owners[key].__name__}')
            owners[key] = module
    jobs = {m: set() for m in (iso_formation, iso_party_visual, iso_party_summons, iso_item_effects, iso_field_gear, iso_orders, iso_field_geometry, iso_bindings, iso_field_routes, iso_inventory, iso_dialogue, iso_scripts,
                               iso_battle, iso_special, iso_story_tables, iso_meeting_visual, iso_conditions, iso_resale, iso_weapon_styles,
                               iso_mission_visual, iso_road_fighters, iso_training_visual, iso_training_tasks, iso_training_text,
                               iso_scenes, iso_textures, iso_motions, iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges, iso_field_transports, iso_media)}
    missing = []
    jobs[iso_party_forms] = set()
    for key in sorted(rows):
        if key.startswith(('Audio/', 'Movies/')):
            iso_media.recipe(key)
            module = iso_media
        elif iso_field_gear.recipe(key):
            module = iso_field_gear
        elif iso_party_visual.recipe(key):
            module = iso_party_visual
        elif iso_party_summons.recipe(key):
            module = iso_party_summons
        elif iso_party_forms.recipe(key):
            module = iso_party_forms
        elif iso_motions.recipe(key):
            module = iso_motions
        else:
            module = None
        if module and key in owners:
            raise ValueError(f'Duplicate file converter for {key}')
        module = module or owners.get(key)
        # Always assign the same worker, including partial repairs. Its scene
        # import can produce both geometry and this matching material index.
        if module is iso_mission_visual and key.endswith('-scene-textures.txt'):
            module = iso_scenes
        if not module:
            missing.append(key)
        else:
            jobs[module].add(key)
    if missing:
        raise ValueError(f'{len(missing)} assets without a converter:\n' + '\n'.join(missing))
    return jobs


def matches(path, row):
    try:
        info = path.stat()
    except FileNotFoundError:
        return False
    # Most motion/metadata files are a few KiB. Avoid two 4 MiB allocations
    # and two stat calls per small asset while still hashing to EOF.
    return (stat.S_ISREG(info.st_mode) and info.st_size == row['bytes']
            and digest(path, block_size=min(4*1024*1024, info.st_size+1)) == row['sha256'])


def verify(base, rows, keys):
    bad = [key for key in sorted(keys) if not matches(base / key, rows[key])]
    if bad:
        raise ValueError(f'{len(bad)} missing or incorrect files in {base}:\n' + '\n'.join(bad[:20]))


def select_disc():
    """Unicode Windows common dialog; no dependency on Tk or PowerShell."""
    if os.name != 'nt':
        raise ValueError('Provide the CHD or ISO path on the command line.')
    import ctypes as c
    from ctypes.wintypes import DWORD, WORD, BOOL
    pointer, string = c.c_void_p, c.c_wchar_p

    class OpenFile(c.Structure):
        _fields_ = [('size', DWORD), ('owner', pointer), ('instance', pointer),
                    ('filters', string), ('custom', pointer), ('customSize', DWORD),
                    ('index', DWORD), ('file', pointer), ('capacity', DWORD),
                    ('shortName', pointer), ('shortSize', DWORD), ('initialDir', string),
                    ('title', string), ('flags', DWORD), ('offset', WORD),
                    ('extensionOffset', WORD), ('extension', string), ('user', pointer),
                    ('hook', pointer), ('template', string), ('reserved', pointer),
                    ('reservedSize', DWORD), ('flagsEx', DWORD)]

    paths = c.create_unicode_buffer(32768)
    params = OpenFile(size=c.sizeof(OpenFile), file=c.addressof(paths), capacity=len(paths),
                      title='Select your Radiata Stories US disc image', index=1,
                      filters='Disc images (*.chd;*.iso)\0*.chd;*.iso\0CHD files\0*.chd\0ISO files\0*.iso\0\0',
                      flags=0x80000 | 0x1000 | 0x800 | 0x8 | 0x4)
    api = c.WinDLL('comdlg32')
    pick = api.GetOpenFileNameW
    pick.argtypes, pick.restype = [c.POINTER(OpenFile)], BOOL
    if pick(c.byref(params)):
        return paths.value
    error = api.CommDlgExtendedError()
    if error:
        raise OSError(f'Windows file picker error {error}. Drag a CHD or ISO onto Extract Native Assets.cmd.')
    return ''

def publish(package, stage, pending, updates=None, rows=None):
    base = checked_path(package, 'data/Original')
    base.parent.mkdir(exist_ok=True)
    if not base.exists():
        stage.rename(base)
        return
    for key in sorted(pending):
        if updates and key in updates:
            asset_upgrade.replace_verified(sys.modules[__name__], package, stage / key,
                                            key, updates[key], rows[key])
            continue
        dst = checked_path(package, PREFIX + key)
        dst.parent.mkdir(parents=True, exist_ok=True)
        # No overwrite even if a second installer ran while we were converting.
        if os.name == 'nt':
            (stage / key).rename(dst)
        else:
            os.link(stage / key, dst)


# The smaller table converters used to start a complete embedded Python
# process and parse a 19k-entry manifest for each single settings file.
# These groups have disjoint outputs. Keep heavy converters isolated.
TABLE_BATCHES = {
    'iso_boot': frozenset(('iso_scripts','iso_bindings','iso_inventory','iso_media','iso_textures')),
    'iso_party_tables': frozenset(('iso_formation','iso_party_summons','iso_item_effects',
                                  'iso_orders','iso_conditions','iso_resale','iso_weapon_styles','iso_party_forms')),
    'iso_field_tables': frozenset(('iso_earth_story','iso_field_ladders','iso_field_cameras',
                                  'iso_challenges','iso_field_transports','iso_bindings','iso_training_tasks')),
}


def worker(package, iso, group, directory):
    """Child processes only see a job name and the missing logical paths."""
    work = Path(directory)
    requested = set(json.loads(checked_path(work, 'todo.json').read_text(encoding='utf8')))
    for name in requested:
        validate_name(name)
    # A worker writes only to its fresh sandbox. Check the requested subset,
    # not the live installation tree or all other converters' outputs.
    data = json.loads(checked_path(Path(package), 'package.json').read_text(encoding='utf-8-sig'))
    allowed = {r['path'] for r in data['files']}
    if any(PREFIX + name not in allowed for name in requested):
        raise ValueError('Requested asset outside package')
    permitted = TABLE_BATCHES.get(group, (group,))
    planned = [(m,k) for m,k in plan(requested).items() if k and m.__name__ in permitted]
    if not requested or requested != set().union(*(k for m,k in planned)):
        raise ValueError(f'Unexpected conversion request for {group}')
    # Do not accept arbitrary paths or overwrite files through the internal CLI.
    dest = checked_path(work, 'files')
    scratch = checked_path(work, 'scratch')
    if any(dest.iterdir()) or any(scratch.iterdir()):
        raise ValueError('Expected empty worker directories')
    from chd_reader import share_reader
    with share_reader(iso):
        for module,keys in planned:
            private = scratch / module.__name__ if group in TABLE_BATCHES else scratch
            if private != scratch:
                private.mkdir()
            module.generate(Path(iso), dest, private, keys)


def _safe_files(root):
    """Never adopt a junction, symlink, or unknown file into Original."""
    with os.scandir(root) as entries:
        items = list(entries)
    for item in items:
        info = item.stat(follow_symlinks=False)
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError(f'Redirected extraction path: {item.path}')
        if stat.S_ISDIR(info.st_mode):
            yield from _safe_files(item.path)
        elif stat.S_ISREG(info.st_mode) and (info.st_nlink or os.lstat(item.path).st_nlink) == 1:
            yield Path(item.path)
        else:
            raise ValueError(f'Unexpected extraction object: {item.path}')


def _collect(dest, rows, remaining, stage):
    bad = []
    folders = set()
    for path in _safe_files(dest):
        key = path.relative_to(dest).as_posix()
        if key not in remaining:
            raise ValueError(f'Unexpected converter output: {key}')
        if not matches(path, rows[key]):
            bad.append(f'{key}: expected {rows[key]["bytes"]} bytes / {rows[key]["sha256"]}, '
                       f'got {path.stat().st_size} / {digest(path)}')
            continue
        dst = stage / key
        if dst.parent not in folders:
            checked_path(stage, key)
            dst.parent.mkdir(parents=True, exist_ok=True)
            folders.add(dst.parent)
        if os.name == 'nt':
            path.rename(dst)
        else:
            os.link(path, dst)
            path.unlink()
        remaining.remove(key)
    return bad


def convert(package, iso, stage, module, needed, rows):
    command = [sys.executable] if FROZEN else [sys.executable, '-B', str(Path(__file__).resolve())]
    remaining = set(needed)
    for attempt in range(2):
        with tempfile.TemporaryDirectory(prefix='job-', dir=stage.parent) as temp:
            folder = Path(temp)
            (folder / 'scratch').mkdir()
            (folder / 'todo.json').write_text(json.dumps(sorted(remaining)), encoding='utf8')
            dest = folder / 'files'
            dest.mkdir()
            try:
                status = subprocess.run([*command, '--convert', str(package), str(iso), module.__name__, temp],
                                        cwd=folder).returncode
            finally:
                diagnostic = folder / 'failure.txt'
                if diagnostic.is_file():
                    print(diagnostic.read_text(encoding='utf8'), file=sys.stderr, flush=True)
                bad = _collect(dest, rows, remaining, stage)
            if not status and remaining:
                detail = bad or sorted(remaining)
                raise ValueError(f'{module.__name__}: {len(remaining)} missing or incorrect outputs:\n'
                                 + '\n'.join(detail[:20]))
            if not remaining:
                return
            if attempt:
                raise RuntimeError(f'{module.__name__} failed (exit {status}); {len(remaining)} left, '
                                   f'including {min(remaining)}. No files installed.')
            print(f'{module.__name__} exited with {status}. Retrying {len(remaining)} unfinished files...', flush=True)


@contextmanager
def session(package, rows):
    """Progress is keyed to the target outputs, never to a user's disc filename."""
    signature = hashlib.sha256(json.dumps(rows, sort_keys=True).encode()).hexdigest()
    root = checked_path(package, '.radiata-' + signature[:16])
    token = 'Radiata verified extraction v1 ' + signature
    marker = root / 'owner'
    if not root.exists():
        root.mkdir()
        with marker.open('x', encoding='ascii') as f:
            f.write(token)
    if not checked_path(root, 'owner').is_file() or marker.stat().st_nlink != 1:
        raise ValueError(f'Unrecognized work folder; move it aside: {root}')
    with marker.open('r+b') as f:
        try:
            if os.name == 'nt':
                import msvcrt
                f.seek(len(token))
                msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            raise RuntimeError('Another installer is using this folder. Close it first.') from exc
        f.seek(0)
        if f.read() != token.encode('ascii'):
            raise ValueError(f'Unrecognized work folder; move it aside: {root}')
        stage = checked_path(root, 'out')
        stage.mkdir(exist_ok=True)
        yield stage
    # Only empty, installer-owned paths are removed. Leave unrelated files alone.
    if stage.exists():
        for folder, _, _ in os.walk(stage, topdown=False):
            try:
                Path(folder).rmdir()
            except OSError:
                pass
    if list(root.iterdir()) == [marker]:
        marker.unlink()
        root.rmdir()


def recover(stage, pending, rows, *, subset=None):
    resumed = set()
    for path in _safe_files(stage):
        key = path.relative_to(stage).as_posix()
        if key not in rows:
            raise ValueError(f'Unexpected file in extraction cache: {key}. Move it aside first.')
        if subset is not None and key not in subset:
            continue
        if key in pending and matches(path, rows[key]):
            resumed.add(key)
        else:
            # Private checkpoint, never an existing Original file.
            path.unlink()
    if resumed:
        print(f'Resuming: verified {len(resumed):,} saved files; '
              f'{len(pending)-len(resumed):,} still to convert.', flush=True)
    return pending - resumed


def actor_batches(group, needed, workers):
    """Keep each actor's shared model/bank reads inside one isolated converter."""
    if group not in ('iso_motions', 'iso_party_visual') or len(needed)<1000 or workers<=1:
        return [needed]
    batches = [set() for _ in range(min(workers,4))]
    for key in needed:
        actor = re.search(r'(?:/actor-|^Combat/Party/)([0-9]+)',key)
        batches[int(actor[1])%len(batches) if actor else 0].add(key)
    return [batch for batch in batches if batch]


def worker_limit():
    """Respect the process allowance; never add another pool inside a worker."""
    cpu = os.cpu_count() or 2
    if os.name == 'nt':
        import ctypes as c
        allowed, system = c.c_size_t(), c.c_size_t()
        if c.windll.kernel32.GetProcessAffinityMask(c.c_void_p(-1), c.byref(allowed), c.byref(system)):
            cpu = min(cpu, allowed.value.bit_count())
        # Leave room for the OS, especially on small-memory machines. A
        # scene import can be much larger in memory than its output on disk.
        mem = c.create_string_buffer(64)
        c.c_uint32.from_buffer(mem).value = 64
        if c.windll.kernel32.GlobalMemoryStatusEx(mem):
            free = c.c_uint64.from_buffer(mem,16).value
            cpu = min(cpu, max(1,free//(2*1024**3)))
    return max(1,min(4,cpu))


def media_batches(needed, rows, workers):
    """Partition by source recipe, not destination, so aliases always stay together."""
    import iso_media
    if workers<=1 or len(needed)<32:
        return [needed]
    groups={}
    for name in sorted(needed):
        groups.setdefault(iso_media.recipe(name),set()).add(name)
    # Balance long tracks by decoded length. Keep the small sounds in
    # their own batch so they can reuse the common sample index.
    music=[]
    other=set()
    for recipe,names in groups.items():
        if recipe[0] in ('story-music','music'):
            music.append((rows[min(names)]['bytes'],names))
        else:
            other.update(names)
    if not music:
        return [other]
    buckets=[set() for _ in range(min(len(music),workers))]
    weights=[0]*len(buckets)
    for size,aliases in sorted(music,key=lambda item:-item[0]):
        i=min(range(len(buckets)),key=weights.__getitem__)
        weights[i]+=size
        buckets[i].update(aliases)
    return buckets+([other] if other else [])


def tasks_for(jobs,rows,pending,workers):
    from types import SimpleNamespace
    tasks=[]
    merged={}
    for module,keys in jobs.items():
        needed=pending & keys
        if not needed:
            continue
        if workers>1:
            group=next((g for g,names in TABLE_BATCHES.items() if g!='iso_boot' and module.__name__ in names),None)
            if group:
                merged.setdefault(group,set()).update(needed)
                continue
        if module.__name__=='iso_media':
            batches=media_batches(needed,rows,workers)
        else:
            batches=actor_batches(module.__name__,needed,workers)
        for batch in batches:
            tasks.append((module,batch))
    tasks.extend((SimpleNamespace(__name__=group),keys) for group,keys in merged.items())
    return tasks


def rebuild(package, rows, jobs, iso, stage, pending, *, pause_after=None):
    from concurrent.futures import ThreadPoolExecutor, wait, FIRST_COMPLETED
    count = 0
    started = time.monotonic()
    # Short repairs and the deterministic diagnostic pause run serially.
    workers = 1 if pause_after or len(pending)<128 else worker_limit()
    if workers>1:
        # Avoid nested numerical thread pools in an already parallel install.
        for name in ('OPENBLAS_NUM_THREADS','OMP_NUM_THREADS','MKL_NUM_THREADS'):
            os.environ[name]='1'
    todo = tasks_for(jobs,rows,pending,workers)
    if workers>1:
        # Start the few big jobs early so a single long tail can't stall
        # the whole install. Each converter still has isolated scratch I/O.
        priority={'iso_scenes':0,'iso_motions':1,'iso_textures':2,'iso_party_visual':3,
                  'iso_media':4,'iso_battle':5,'iso_mission_visual':6,'iso_attack_audio':7}
        todo.sort(key=lambda job:priority.get(job[0].__name__,8))
    def begin(module,batch):
        group = module.__name__[4:]
        print(f'[{count}/{len(pending)}] {group}: {len(batch)} files...', flush=True)
        return group,len(batch),time.monotonic()
    def complete(group,n,before):
        nonlocal count
        count+=n
        print(f'[{count}/{len(pending)}] Verified {group} in {time.monotonic()-before:.1f}s.'
              f' Elapsed {time.monotonic()-started:.1f}s.', flush=True)
        if pause_after and count>=pause_after and count<len(pending):
            raise KeyboardInterrupt
    if workers==1:
        for module,batch in todo:
            timing=begin(module,batch)
            convert(package,iso,stage,module,batch,rows)
            complete(*timing)
        return
    print(f'Using up to {workers} isolated converters.',flush=True)
    running={}
    # Submit only active slots. No queued jobs may start after Ctrl+C
    # or a failed converter. Active jobs retain their verified checkpoints.
    with ThreadPoolExecutor(max_workers=workers) as pool:
        while todo or running:
            while todo and len(running)<workers:
                module,batch=todo.pop(0)
                timing=begin(module,batch)
                running[pool.submit(convert,package,iso,stage,module,batch,rows)]=timing
            finished,_=wait(running,return_when=FIRST_COMPLETED)
            for future in finished:
                future.result()
                complete(*running.pop(future))


def run(args):
    package = args.package.resolve(strict=True)
    absent = set() if getattr(args, 'assess', False) else None
    rows = {r['path'][len(PREFIX):]: r for r in manifest(package, absent=absent)
            if r['path'].startswith(PREFIX)}
    if not rows:
        raise ValueError('No Original files declared in package.json')
    base = package / PREFIX
    print(f'{len(rows):,} Original files, {sum(r["bytes"] for r in rows.values()) / 1048576:.1f} MiB -> {base}',
          flush=True)
    if args.verify:
        verify(base, rows, rows)
        print('All Original files verified.')
        return
    api = sys.modules[__name__]
    if getattr(args, 'assess', False):
        from progressive_install import marker
        # Exit 10 means the launcher needs a disc. Failures are not installs.
        # manifest() has already inspected the paths. The progressive worker
        # owns the full hash pass whenever any requested file is missing.
        if absent or marker(api, package).exists():
            return 10
        with session(package, rows):
            pending, _ = asset_upgrade.inventory(api, package, rows)
            if pending or marker(api, package).exists():
                return 10
            asset_upgrade.record(api, package, rows)
        return 0
    if FROZEN and not (args.check_recipes or args.check_changes):
        import iso_media
        iso_media.converter()
    jobs = plan(rows)
    if getattr(args,'progressive',None):
        from progressive_install import install
        if not args.iso or args.pause_after:
            raise ValueError('First play requires the selected disc and cannot use diagnostic pauses.')
        install(sys.modules[__name__],package,rows,jobs,args.iso,args.progressive)
        return
    if args.check_recipes:
        for mod, keys in jobs.items():
            print(f'{mod.__name__}: {len(keys)}')
        print('Every Original file has an extraction recipe.')
        return
    if args.check_changes:
        old = {r['path']: r['sha256'] for r in manifest(args.check_changes.resolve(strict=True))}
        changed = {k for k in rows if old.get(PREFIX + k) != rows[k]['sha256']}
        if changed:
            if not args.iso:
                raise ValueError('Changed Original assets require a CHD or ISO for the reconstruction check.')
            with tempfile.TemporaryDirectory(prefix='asset-check-') as tmp:
                stage = Path(tmp) / 'out'
                stage.mkdir()
                with verified_image(args.iso, tmp) as iso:
                    rebuild(package, rows, jobs, iso, stage, changed)
        print(f'All recipes accounted for; {len(changed)} new/changed assets rebuilt and verified.')
        return
    pending, updates = asset_upgrade.inventory(api, package, rows)
    from progressive_install import marker,finish
    incomplete=marker(sys.modules[__name__],package).exists()
    if not pending and not incomplete:
        asset_upgrade.record(api, package, rows)
        print('All Original files are present and verified. No changes needed.')
        return
    selected = args.iso or select_disc()
    if not selected:
        print('Cancelled.')
        return
    started = time.monotonic()
    with session(package, rows) as stage:
        todo = recover(stage, pending, rows)
        print(f'Existing files verified: {len(rows)-len(pending):,}; to convert: {len(todo):,}.',flush=True)
        if todo or incomplete:
            from extract_radiata_resources import DISC_BYTES
            image_size = DISC_BYTES if Path(selected).suffix.lower()=='.chd' else 0
            need = image_size + sum(rows[k]['bytes'] for k in todo) + 768 * 1024**2
            if shutil.disk_usage(package).free < need:
                raise OSError(f'Not enough free space in {package}. Allow {need/1024**3:.1f} GiB for this run.')
            print('Checking disc identity and SHA-256...', flush=True)
            with verified_image(selected, stage.parent) as iso:
                print(f'Disc verified in {time.monotonic()-started:.1f}s.', flush=True)
                if todo:
                    rebuild(package, rows, jobs, iso, stage, todo, pause_after=getattr(args,'pause_after',None))
        print('All conversions verified. Installing...', flush=True)
        publish(package, stage, pending, updates, rows)
        verify(base, rows, rows)
        asset_upgrade.record(api, package, rows)
        if incomplete:
            finish(api, package)
    print(f'Installed {len(pending):,} files in {time.monotonic() - started:.1f}s. '
          f'All {len(rows):,} verified. You can launch the game now.')


def prefer_efficiency_cores():
    """Keep this long, background conversion off foreground cores on hybrid PCs.

    Restrict only our process, only within its existing CPU allowance, and only
    for single-group systems reporting multiple efficiency classes. Explicitly
    configured machine settings and the game launcher are never changed.
    """
    if os.name != 'nt' or os.environ.get('RADIATA_ALL_CORES') == '1':
        return
    import ctypes as c
    import struct
    try:
        win = c.WinDLL('kernel32')
        handle = c.c_void_p(-1)
        if win.GetActiveProcessorGroupCount() != 1:
            return
        size = c.c_ulong()
        query = win.GetSystemCpuSetInformation
        query(None, 0, c.byref(size), handle, 0)
        if not 0 < size.value <= 1024 * 1024:
            return
        data = c.create_string_buffer(size.value)
        if not query(data, size, c.byref(size), handle, 0):
            return
        tiers = {}
        at = 0
        while at < size.value:
            length, kind = struct.unpack_from('<II', data, at)
            if length < 20 or at + length > size.value:
                return
            if kind == 0:
                index, efficiency = struct.unpack_from('<B3xB', data, at+14)
                tiers[efficiency] = tiers.get(efficiency, 0) | (1 << index)
            at += length
        allowed, system = c.c_size_t(), c.c_size_t()
        if len(tiers) > 1 and win.GetProcessAffinityMask(handle, c.byref(allowed), c.byref(system)):
            mask = allowed.value & tiers[min(tiers)]
            if mask.bit_count() >= 2:
                win.SetProcessAffinityMask(handle, c.c_size_t(mask))
    except (AttributeError, OSError, struct.error):
        pass  # Older Windows or a restricted host: leave scheduling unchanged.


class _Tee:
    def __init__(self, stream, log):
        self.stream, self.log = stream, log

    def write(self, message):
        self.log.write(message)
        self.log.flush()
        return self.stream.write(message)

    def flush(self):
        self.stream.flush()
        self.log.flush()


@contextmanager
def install_log(package):
    from contextlib import redirect_stdout, redirect_stderr
    directory = checked_path(package, 'Extraction Logs')
    directory.mkdir(exist_ok=True)
    path = directory / (time.strftime('Install-%Y%m%d-%H%M%S-') + str(time.time_ns()) + '.txt')
    with path.open('x', encoding='utf8') as log:
        with redirect_stdout(_Tee(sys.stdout, log)), redirect_stderr(_Tee(sys.stderr, log)):
            from extract_radiata_assets import _native_slz
            from extract_native_pregame import _native_audio
            print('Extraction log:', path, flush=True)
            print('SLZ decoder:', 'native' if _native_slz else 'Python', flush=True)
            print('Sample decoder:', 'native' if _native_audio else 'Python', flush=True)
            print('Package manifest SHA-256:', digest(checked_path(package, 'package.json')), flush=True)
            try:
                yield
            except Exception:
                traceback.print_exc(file=log)
                print('Installation stopped. Run the installer again to resume. See:', path, file=sys.stderr)
                raise


def main():
    prefer_efficiency_cores()
    if sys.argv[1:2] == ['--convert']:
        try:
            return worker(*sys.argv[2:])
        except Exception:
            with (Path.cwd() / 'failure.txt').open('x',encoding='utf8') as log:
                traceback.print_exc(file=log)
            return 1
    if sys.argv[1:2] == ['--inventory-worker']:
        import iso_inventory
        return iso_inventory.worker(sys.argv[2:])
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('iso', metavar='DISC', nargs='?', type=Path,
                        help='US SLUS-21262 .chd or .iso (opens a picker if omitted)')
    parser.add_argument('--package', type=Path, default=DEFAULT, help='game folder containing package.json')
    parser.add_argument('--pause-after', type=int, metavar='FILES',
                        help='pause at the first completed group after this many new files')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--assess', action='store_true', help=argparse.SUPPRESS)
    modes.add_argument('--progressive',metavar='TOKEN',help=argparse.SUPPRESS)
    modes.add_argument('--verify', action='store_true', help='only verify installed assets')
    modes.add_argument('--check-recipes', action='store_true', help='check converter coverage without an ISO')
    modes.add_argument('--check-changes', type=Path, metavar='PREVIOUS',
                       help='rebuild and verify only changed assets in a temporary directory')
    args = parser.parse_args()
    try:
        audit = args.verify or args.check_changes or args.check_recipes or args.assess
        with nullcontext() if audit else install_log(args.package.resolve(strict=True)):
            try:
                return run(args)
            except KeyboardInterrupt:
                print('Paused. Run again with the same disc to resume verified work.', flush=True)
                return 130
    except Exception as error:
        print(f'Extraction error: {error}', file=sys.stdout if args.assess else sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
