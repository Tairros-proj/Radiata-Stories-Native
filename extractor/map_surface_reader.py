"""RBAD map exits and walkable surfaces."""
from collections import Counter
import struct

def _rbad(table, area):
    # Preserve order and every task byte, including those on destinations.
    # The normal mesh converter deliberately exports only fall-through links.
    if len(table) < 16 or table[:4] != b'RBAD':
        raise ValueError('invalid RBAD header')
    count, start = struct.unpack_from('<II', table, 8)
    if not 16 <= start <= len(table) or count > (len(table)-start)//40:
        raise ValueError('invalid RBAD extent')
    for ordinal in range(count):
        *words, dest, trigger, task = struct.unpack_from('<9IHBB', table, start+40*ordinal)
        if not trigger or (not dest and not task) or (dest and (not dest >> 10 or not dest & 1023)):
            raise ValueError(f'invalid RBAD row {ordinal}')
        yield dict(area=area, ordinal=ordinal, trigger=trigger, destination=dest & 1023,
                   point=dest >> 10, task=task, condition=words if any(words) else [])


def _surfaces(mesh):
    lines = mesh.decode('ascii').splitlines()
    _, _, points, exits, _ = lines[0].split()
    floor, events = Counter(), set()
    for line in lines[1+int(points)+int(exits):]:
        kind, contact, _ = line.split(maxsplit=2)
        if int(kind):
            events.add(int(contact))
        else:
            floor[int(contact)] += 1
    return floor, events


