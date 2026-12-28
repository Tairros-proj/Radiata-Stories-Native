"""Build the menu, friends, merchant and inventory catalogs from the US disc.

The authoring exporters bind their workspace and open specific resources at
import time. Run those exporters together in a fresh process and a disposable
workspace. Only the requested native configuration files leave that workspace;
neither extracted source archives nor the intermediary PNGs are installed.
"""
from __future__ import annotations

from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from iso_source import Disc


NEWGAME = {"Config/newgame-menu.txt": "menus.txt", "Config/menu-font.txt": "font.txt"}
PANELS = {
    "root2": ("menu", "menu-textures"),
    "items": ("item-data", "item-sort", "item-labels", "items", "items-textures"),
    "friends": ("friend-data", "friends", "friends-textures"),
    "status": ("status", "status-roster", "status-textures"),
    "status-right2": ("status-right", "status-gear", "status-right-textures", "status-attacks"),
    "itemfix": ("item-extra", "item-order", "item-extra-textures"),
    "dialogue": ("store", "merchants"),
    "notices": ("notice", "notice-textures"),
    "store4": ("choices", "store-ui", "store-textures"),
    "item-detail": ("item-pictures", "item-detail-textures"),
}


def recipes():
    yield from NEWGAME
    for group in PANELS.values():
        for key in group:
            yield f"Config/field-{key}.txt"


def _stage(disc, folder, *resources):
    folder.mkdir(parents=True, exist_ok=True)
    paths = []
    for number in resources:
        file = folder / f"file-{number:04d}.bin"
        with file.open("xb") as stream:
            stream.write(disc.resource(number))
        paths.append(file)
    return paths


def _pictures(disc, directory, store):
    """Every named item, not just the initial bag, first shops and chest rewards."""
    from inventory_reader import items, name
    from iso_dialogue import text
    from radiata_archive import member, members

    # Preserve deleted/unlocalized rows as metadata. The grant browser is
    # responsible for hiding these, not the lookup used by authored events.
    pictures = members(range(disc.size(191)), member(disc.resource(5), 13))
    # Reuse the merchant's artwork for any picture already covered there.
    aliases = {}
    for line in (store / "Config/field-store-textures.txt").read_text().splitlines()[2:]:
        key, path = line.split(" ", 1)
        if key.startswith("store/product-"):
            aliases[key] = path
    rows, textures = [], {}
    for item in range(1024):
        if not items[28*item + 20] >> 4 or not name(item).strip():
            continue
        picture, = struct.unpack_from("<H", items, 28 * item + 2)
        if picture not in pictures:
            raise ValueError(f"Missing illustration for item {item}: {picture}")
        key = f"items/picture-{picture}"
        rows.append(f"{item} {key}")
        textures[key] = aliases.get(f"store/product-{picture}",
                                    f'"Textures/UI/Inventory/Details/{picture:04d}.png" straight')
    if len(rows) != 760 or len(textures) != 484:
        raise ValueError("Changed US item/illustration table")
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "field-item-pictures.txt").write_bytes(text(
        [f"RADIATA_FIELD_PICTURES_V1 {len(rows)}", *rows], crlf=True))
    (directory / "field-item-detail-textures.txt").write_bytes(text(
        ["RADIATA_TEXTURES_V2", str(len(textures)),
         *(f"{k} {v}" for k, v in textures.items())], crlf=True))


def _field(disc, root, wanted):
    import field_event_reader as field
    from iso_dialogue import metrics, text
    from native_dialogue_windows import roster_names

    field.set_disc(disc, workspace=root)
    menu = root / "work/native-menu-20261213"
    fixes = root / "work/native-fixes-20261213"
    dirs = {key: menu / key for key in PANELS}
    dirs.update(dialogue=field.TASK / "dialogue", notices=fixes / "notices", store4=fixes / "store4",
                itemfix=root / "work/field-check-20261214/itemfix")
    files = {f"Config/field-{key}.txt": group for group, keys in PANELS.items() for key in keys}
    groups = {files[file] for file in wanted}
    if "item-detail" in groups:
        groups.add("store4")
    if "store4" in groups:
        groups.update(("notices", "dialogue"))
    if "status-right2" in groups:
        groups.add("status")

    # This small subset of the physical archives is needed by the original
    # panel exporters. Everything lives below the worker's fresh scratch root.
    _stage(disc, fixes / "notice-source", 189, 190)
    if groups.intersection({"friends", "items", "status"}):
        _stage(disc, menu / "module", 206)
    if "friends" in groups:
        _stage(disc, menu / "friends-source", 192)
    if "status" in groups:
        _stage(disc, menu / "status-source", 18, 205)
    if "store4" in groups:
        _stage(disc, fixes / "store-inspect-source", 191)

    letters, widths, _ = metrics(disc.resource(26))
    names = {str(k): v for k, v in roster_names(disc.resource(18), letters).items()}
    if "dialogue" in groups:
        from export_native_field_store import store_rows, merchant_rows
        store = dirs["dialogue"] / "Config/field-store.txt"
        store.parent.mkdir(parents=True, exist_ok=True)
        store.write_bytes(text(store_rows(widths), crlf=True))
        store.with_name('field-merchants.txt').write_bytes(text(merchant_rows(), crlf=True))
    if "notices" in groups:
        import export_native_field_notices
        export_native_field_notices.export(include_gates=False)
    if "store4" in groups:
        import export_native_field_store_ui
        export_native_field_store_ui.export()
    if "root2" in groups:
        import export_native_field_menu
        export_native_field_menu.root()
    if "items" in groups:
        import export_native_field_items
        export_native_field_items.export()
    if "friends" in groups:
        import export_native_field_friends
        export_native_field_friends.export(names=names, render_portraits=False)
    if "itemfix" in groups:
        import export_native_field_item_extra
        export_native_field_item_extra.export()
    if "status" in groups:
        import export_native_field_status
        export_native_field_status.export(names=names, render_portraits=False)
    if "status-right2" in groups:
        import export_native_field_equipment
        export_native_field_equipment.export()
    if "item-detail" in groups:
        _pictures(disc, dirs["item-detail"] / "Config", dirs["store4"])
    return {name: dirs[files[name]] / name for name in wanted}


def worker(args):
    """Internal entry point shared by the Python and bundled launchers."""
    iso, directory, *names = args
    wanted = set(names)
    if not wanted or wanted.difference(recipes()):
        raise ValueError("Unknown inventory request")
    disc = Disc(iso)
    root = Path(directory).resolve() / "inventory"
    root.mkdir()
    sources = {}
    if wanted.intersection(NEWGAME):
        from export_native_newgame import export
        menu = root / "newgame"
        export(*_stage(disc, root / "resources", 26, 5, 204, 186), menu)
        sources.update({key: menu / filename for key, filename in NEWGAME.items()})
    if other := wanted.difference(NEWGAME):
        sources.update(_field(disc, root, other))
    (root / "Config").mkdir()
    for name in wanted:
        # Legacy exporters used Windows text mode. Recreate those exact
        # bytes even if the unpacker runs on a non-Windows build host.
        payload = sources[name].read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        (root / name).write_bytes(payload)
    return 0


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    if not wanted:
        return
    if wanted.difference(recipes()):
        raise ValueError("Unknown inventory output requested")
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ui-", dir=scratch) as tmp:
        command = ([sys.executable, "--inventory-worker"] if getattr(sys, "frozen", False)
                   else [sys.executable, "-B", str(Path(__file__).resolve())])
        args=[str(iso.resolve()), str(Path(tmp).resolve()), *sorted(wanted)]
        if wanted.issubset(NEWGAME):
            # Unlike the field exporters these two do not bind a workspace
            # at import. Share the boot worker's direct disc reader.
            worker(args)
        else:
            result = subprocess.run([*command,*args], stdout=subprocess.DEVNULL, cwd=tmp,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if result.returncode:
                raise RuntimeError(f"Menu and inventory conversion failed (exit code {result.returncode})")
        for name in sorted(wanted):
            target = output / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open("xb") as file:
                file.write((Path(tmp) / "inventory" / name).read_bytes())


if __name__ == "__main__":
    raise SystemExit(worker(sys.argv[1:]))
