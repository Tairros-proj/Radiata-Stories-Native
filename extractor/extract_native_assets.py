"""Install the Native package's Original profile from a clean US disc image."""
import argparse
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
import time

from iso_source import digest
from native_disc_input import verified_image

FROZEN = getattr(sys, 'frozen', False)
DEFAULT = Path(sys.executable).parent if FROZEN else Path(__file__).resolve().parents[1] / 'Native'
PREFIX = 'data/Original/'


def checked_path(root, name):
    """Reject ambiguous Windows names and junction/symlink escapes."""
    path = root
    for part in name.split('/'):
        if (not part or part.endswith((' ', '.')) or re.search(r'[<>:"\\|?*\x00-\x1f]', part)
                or re.match(r'^(?:con|prn|aux|nul|com\d|lpt\d)(?:\.|$)', part, re.I)):
            raise ValueError(f'Unsafe package path: {name}')
        path /= part
        try:
            info = path.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError(f'Redirected package path: {path}')
    return path


def manifest(package):
    data = json.loads((package / 'package.json').read_text(encoding='utf-8-sig'))
    if data['format'] != 'radiata-native-frontend-v2':
        raise ValueError('Not a supported Native package')
    seen = set()
    for row in data['files']:
        path = row['path']
        checked_path(package, path)
        if (path.casefold() in seen or not re.fullmatch('[0-9a-f]{64}', row['sha256'])
                or type(row['bytes']) is not int or row['bytes'] < 0):
            raise ValueError(f'Invalid or duplicate file in package.json: {path}')
        seen.add(path.casefold())
    return data['files']


def plan(rows):
    import iso_party_forms
    import iso_party_visual, iso_party_summons, iso_item_effects, iso_formation, iso_field_gear, iso_orders
    import iso_field_geometry, iso_conditions, iso_resale, iso_weapon_styles
    import iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges
    import iso_scenes, iso_media, iso_dialogue, iso_motions, iso_textures, iso_battle
    import iso_scripts, iso_inventory, iso_bindings, iso_field_routes, iso_story_tables, iso_special
    import iso_meeting_visual, iso_mission_visual, iso_road_fighters, iso_training_visual, iso_training_tasks, iso_training_text
    owners = {}
    for module in (iso_formation, iso_item_effects, iso_field_gear, iso_weapon_styles, iso_orders, iso_conditions, iso_resale, iso_field_geometry, iso_scenes, iso_dialogue, iso_battle, iso_scripts, iso_inventory, iso_bindings,
                   iso_field_routes, iso_textures, iso_story_tables, iso_special, iso_meeting_visual, iso_mission_visual, iso_road_fighters,
                   iso_training_visual, iso_training_tasks, iso_training_text, iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges):
        keys = (json.loads(iso_textures.CATALOG.read_text(encoding='utf8'))
                if module is iso_textures else module.recipes())
        for key in keys:
            if key in owners:
                raise ValueError(f'Duplicate recipe: {key} in {module.__name__} and {owners[key].__name__}')
            owners[key] = module
    jobs = {m: set() for m in (iso_formation, iso_party_visual, iso_party_summons, iso_item_effects, iso_field_gear, iso_orders, iso_field_geometry, iso_bindings, iso_field_routes, iso_inventory, iso_dialogue, iso_scripts,
                               iso_battle, iso_special, iso_story_tables, iso_meeting_visual, iso_conditions, iso_resale, iso_weapon_styles,
                               iso_mission_visual, iso_road_fighters, iso_training_visual, iso_training_tasks, iso_training_text,
                               iso_scenes, iso_textures, iso_motions, iso_attack_audio, iso_earth_story, iso_field_ladders, iso_field_cameras, iso_challenges, iso_media)}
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
        if not module:
            missing.append(key)
        else:
            jobs[module].add(key)
    if missing:
        raise ValueError(f'{len(missing)} assets without a converter:\n' + '\n'.join(missing))
    return jobs


def matches(path, row):
    return path.is_file() and path.stat().st_size == row['bytes'] and digest(path) == row['sha256']


def verify(base, rows, keys):
    bad = [key for key in sorted(keys) if not matches(base / key, rows[key])]
    if bad:
        raise ValueError(f'{len(bad)} missing or incorrect files in {base}:\n' + '\n'.join(bad[:20]))


def select_disc():
    import tkinter as tk
    from tkinter.filedialog import askopenfilename
    root = tk.Tk()
    root.withdraw()
    try:
        return askopenfilename(parent=root, title='Select your Radiata Stories US disc image',
                               filetypes=[('Disc images', ('*.chd', '*.iso')),
                                          ('Compressed disc image', '*.chd'),
                                          ('ISO disc image', '*.iso')])
    finally:
        root.destroy()

def publish(package, stage, pending):
    base = checked_path(package, 'data/Original')
    base.parent.mkdir(exist_ok=True)
    if not base.exists():
        stage.rename(base)
        return
    for key in sorted(pending):
        dst = checked_path(package, PREFIX + key)
        dst.parent.mkdir(parents=True, exist_ok=True)
        # No overwrite even if a second installer ran while we were converting.
        if os.name == 'nt':
            (stage / key).rename(dst)
        else:
            os.link(stage / key, dst)


def worker(package, iso, group, directory):
    """Child processes only see a job name and the missing logical paths."""
    work = Path(directory)
    rows = {r['path'][len(PREFIX):]: r for r in manifest(Path(package)) if r['path'].startswith(PREFIX)}
    module, keys = next((m, k) for m, k in plan(rows).items() if m.__name__ == group)
    requested = set(json.loads((work / 'todo.json').read_text(encoding='utf8')))
    if not requested or requested - keys:
        raise ValueError(f'Unexpected conversion request for {group}')
    # Do not accept arbitrary paths or overwrite files through the internal CLI.
    dest = checked_path(work, 'files')
    scratch = checked_path(work, 'scratch')
    if any(dest.iterdir()) or any(scratch.iterdir()):
        raise ValueError('Expected empty worker directories')
    module.generate(Path(iso), dest, scratch, requested)


def convert(package, iso, stage, module, needed, rows):
    # Isolate converters with process-global state. A crashing converter cannot
    # leave unverified files in Original, or invalidate another completed step.
    command = [sys.executable] if FROZEN else [sys.executable, '-B', str(Path(__file__).resolve())]
    remaining = set(needed)
    for attempt in range(2):
        with tempfile.TemporaryDirectory(prefix=module.__name__ + '-', dir=stage.parent) as temp:
            folder = Path(temp)
            (folder / 'scratch').mkdir()
            (folder / 'todo.json').write_text(json.dumps(sorted(remaining)), encoding='utf8')
            dest = folder / 'files'
            dest.mkdir()
            status = subprocess.run([*command, '--convert', str(package), str(iso), module.__name__, temp],
                                    cwd=folder).returncode
            produced = {p.relative_to(dest).as_posix() for p in dest.rglob('*') if p.is_file()}
            if produced - remaining:
                raise ValueError(f'Unexpected converter outputs: {sorted(produced - remaining)[:5]}')
            if not status:
                verify(dest, rows, remaining)
            for key in produced:
                if status and not matches(dest / key, rows[key]):
                    continue
                dst = stage / key
                dst.parent.mkdir(parents=True, exist_ok=True)
                (dest / key).rename(dst)
                remaining.remove(key)
            if not remaining:
                return
            if attempt:
                raise RuntimeError(f'{module.__name__} failed (exit {status}); no files installed.')
            print(f'Converter exited with {status}. Retrying {len(remaining)} remaining files...', flush=True)


def actor_batches(group, needed, workers):
    """Keep each actor's shared model/bank reads inside one isolated converter."""
    if group not in ('iso_motions', 'iso_party_visual') or len(needed)<1000 or workers<=1:
        return [needed]
    batches = [set() for _ in range(min(workers,4))]
    for key in needed:
        actor = re.search(r'(?:/actor-|^Combat/Party/)([0-9]+)',key)
        batches[int(actor[1])%len(batches) if actor else 0].add(key)
    return [batch for batch in batches if batch]


def rebuild(package, rows, jobs, iso, stage, pending):
    count = 0
    for module, keys in jobs.items():
        needed = pending & keys
        if not needed:
            continue
        print(f'[{count}/{len(pending)}] {module.__name__[4:]}: {len(needed)} files...', flush=True)
        batches = actor_batches(module.__name__,needed,(os.cpu_count() or 2)//2)
        if len(batches)==1:
            convert(package, iso, stage, module, needed, rows)
        else:
            # Separate scratch areas, disjoint outputs. Still verify every
            # file in the worker's parent and the complete stage below.
            from concurrent.futures import ThreadPoolExecutor
            with ThreadPoolExecutor(max_workers=len(batches)) as pool:
                futures=[pool.submit(convert,package,iso,stage,module,batch,rows) for batch in batches]
                for future in futures:
                    future.result()
        count += len(needed)
    verify(stage, rows, pending)

def run(args):
    package = args.package.resolve(strict=True)
    rows = {r['path'][len(PREFIX):]: r for r in manifest(package) if r['path'].startswith(PREFIX)}
    if not rows:
        raise ValueError('No Original files declared in package.json')
    base = package / PREFIX
    print(f'{len(rows):,} Original files, {sum(r["bytes"] for r in rows.values()) / 1048576:.1f} MiB -> {base}',
          flush=True)
    if args.verify:
        verify(base, rows, rows)
        print('All Original files verified.')
        return
    jobs = plan(rows)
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
    pending = {key for key in rows if not (base / key).exists()}
    try:
        verify(base, rows, rows.keys() - pending)
    except ValueError as err:
        raise ValueError(f'{err}\nExisting files will NOT be overwritten. Back up the listed files '
                         'and move them out of Original, then run again.') from err
    if not pending:
        print('All Original files are present and verified. No changes needed.')
        return
    selected = args.iso or select_disc()
    if not selected:
        print('Cancelled.')
        return
    print('Checking disc identity and SHA-256...', flush=True)
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='.assets-', dir=package) as name:
        work = Path(name)
        stage = work / 'out'
        stage.mkdir()
        # Normalize once per installation and reuse the verified image in every
        # worker. Release the temporary disc before publishing any game files.
        with verified_image(selected, work) as iso:
            rebuild(package, rows, jobs, iso, stage, pending)
        print('All conversions verified. Installing...', flush=True)
        publish(package, stage, pending)
    verify(base, rows, rows)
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


def main():
    prefer_efficiency_cores()
    if sys.argv[1:2] == ['--convert']:
        return worker(*sys.argv[2:])
    if sys.argv[1:2] == ['--inventory-worker']:
        import iso_inventory
        return iso_inventory.worker(sys.argv[2:])
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('iso', metavar='DISC', nargs='?', type=Path,
                        help='US SLUS-21262 .chd or .iso (opens a picker if omitted)')
    parser.add_argument('--package', type=Path, default=DEFAULT, help='game folder containing package.json')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--verify', action='store_true', help='only verify installed assets')
    modes.add_argument('--check-recipes', action='store_true', help='check converter coverage without an ISO')
    modes.add_argument('--check-changes', type=Path, metavar='PREVIOUS',
                       help='rebuild and verify only changed assets in a temporary directory')
    args = parser.parse_args()
    try:
        run(args)
    except (OSError, ValueError, RuntimeError, ImportError, KeyError) as error:
        print(f'Extraction error: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
