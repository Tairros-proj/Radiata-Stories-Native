"""Extract the field camera selector surfaces, distinct from floor and event contact."""
import math
import struct

from iso_source import Disc
from iso_scenes import WALKABLE_MAPS
from native_combat_boundary import boundary
from native_scene_assets import require
from radiata_archive import member, unpack_asset

PATH = 'Config/field-cameras.txt'


def recipes():
    yield PATH


def selectors(data):
    """Member 5, active RLF2 type 2: selector, duration, and world triangle.

    The high byte of q is the group index, not part of the duration. Preserve
    the low byte (0=default and 255=hard switch) without policy in the asset.
    """
    groups = boundary(data)['groups']
    n, start = struct.unpack_from('<HI', data, 6)
    for group in groups:
        if group['flags'] & 0x8007 != 2:
            continue
        offset = group['source_offset']
        count, = struct.unpack_from('<H', data, offset+4)
        for i in range(count):
            a,b,c,_,p,q = struct.unpack_from('<6H', data, offset+48+12*i)
            require(0 < p < 256 and q >> 8 == group['source_index'], 'Invalid camera selector')
            points = []
            for index in (a,b,c):
                require(index < n, 'Invalid camera vertex')
                local = struct.unpack_from('<3f', data, start+index*16)
                point = tuple(v+u for v,u in zip(local,group['origin']))
                require(all(math.isfinite(v) and abs(v)<1e7 for v in point), 'Invalid camera extent')
                points.extend(point)
            yield p,q&255,points


def table(disc):
    rows = []
    for area in WALKABLE_MAPS:
        data = unpack_asset(member(disc.resource(206+area),5))
        for selector,duration,points in selectors(data):
            rows.append(f'{area} {selector} {duration} '+' '.join(format(v,'.9g') for v in points))
    return (f'RADIATA_FIELD_CAMERAS_V1 {len(rows)}\n'+'\n'.join(rows)+'\n').encode('ascii')


def generate(iso,output,scratch,wanted):
    require(not wanted.difference(recipes()), 'Unknown camera selector output')
    if PATH in wanted:
        dst = output/PATH
        dst.parent.mkdir(parents=True,exist_ok=True)
        dst.write_bytes(table(Disc(iso)))
