"""Inventory command/effect programs and pristine attribute bases.

Keep the raw operands even for actions not implemented yet. Resource 23
contains a 32-bit union: a powder has float bits, not a large healing value.
These are disc data; native action dispatch belongs in the runtime.
"""
import struct
from pathlib import Path

from iso_source import Disc
from radiata_archive import unpack_asset


TARGET = "Config/field-item-effects.txt"


def recipes():
    return {TARGET}


def effects(disc):
    items = unpack_asset(disc.resource(23))
    personal = unpack_asset(disc.resource(18))
    if len(items) != 1024 * 28 or len(personal) != 305 * 572:
        raise ValueError("Changed item or personal record layout")
    rows = []
    for item in range(1, 1024):
        at = 28 * item
        category = items[at + 20] >> 4
        if category not in (6, 7):
            continue
        effect, operand = struct.unpack_from("<HI", items, at + 6)
        flags, extra = struct.unpack_from("<II", items, at + 20)
        # 30:40b1a4 checks the learned bit using +24; the effect at
        # 2e27e0 writes it using +8. Verify both refer to the same command.
        if category == 6 and (effect != 0x9056 or not 0 < operand < 50 or operand != extra):
            raise ValueError(f"Changed command book {item}")
        rows.append(f"{item} {effect} {operand} {flags}")
    actors = []
    for actor in range(1, 305):
        at = 572 * actor
        if not personal[at + 0x55]:
            continue
        # 30:40ae14 compares unmodified base stats, *not* equipment or
        # skill totals. The cap for Life Berry is individual record +0x0c.
        ceiling, = struct.unpack_from("<i", personal, at + 12)
        stats = struct.unpack_from("<8h", personal, at + 20)[::2]
        if not 0 < ceiling <= 9999 or not all(0 <= s <= 999 for s in stats):
            raise ValueError(f"Invalid personal growth limits for {actor}")
        actors.append(" ".join(map(str, (actor, ceiling, *stats))))
    header = f"RADIATA_FIELD_ITEM_EFFECTS_V1 {len(rows)} {len(actors)}"
    return ("\n".join((header, *rows, *actors)) + "\n").encode("ascii")


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    if not wanted:
        return
    if wanted != recipes():
        raise ValueError("Unknown item effect output")
    result = effects(Disc(iso))
    target = output / TARGET
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("xb") as stream:
        stream.write(result)
