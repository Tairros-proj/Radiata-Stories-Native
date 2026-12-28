"""Rebuild the native PNG tree from the retail disc, without a prior extraction.

Developer refresh: python scripts/iso_textures.py --catalog Native
The authoring step reads the build's texture bindings, not the pixels.
Runtime generate() reads only the ISO, scripts and recipe selectors.
"""
from __future__ import annotations

import argparse
from collections import defaultdict, OrderedDict
import hashlib
from io import BytesIO
import json
from pathlib import Path
import re
import shlex
import struct

from extract_radiata_resources import character_resource_id, background_resource_id
from iso_source import Disc
from radiata_archive import member, unpack_asset
from native_actor_assets import character_component
from iso_texture_fis import texture


CATALOG = Path(__file__).with_suffix('.json')
SOURCE_ID = re.compile(
    r'(?:(?:trainee|postcombat)/)?(?:(actor|file|map)-(\d+)(?:-model-(\d+))?|fragment-00000000e1d18000)'
    r'(?:/member-(\d+))?/decoded-0000(?:/embedded-fis-([0-9a-f]{8}))?(?:/palette-(\d+))?'
)
# Each frame/particle lives under an effect actor's mesh, not its event clip.
SPECIAL = {
    'Combat/HUD/Target': 'file-2161/member-0001/decoded-0000/embedded-fis-00000380',
    'Combat/Effects/Slash': 'file-2128/member-0001/decoded-0000/embedded-fis-00000500',
    'Combat/Effects/Hits/Glow': 'actor-04001-model-01/member-0001/decoded-0000/embedded-fis-00000580',
    'Combat/Effects/Hits/Streak': 'actor-04001-model-01/member-0001/decoded-0000/embedded-fis-00005500',
    'Combat/Effects/Hits/Embers': 'actor-04001-model-01/member-0001/decoded-0000/embedded-fis-00009e80',
    'Trainee/Effects/Flash': 'actor-04013-model-01/member-0001/decoded-0000/embedded-fis-00000300',
    'Trainee/Effects/Stars': 'actor-04013-model-01/member-0001/decoded-0000/embedded-fis-00003780',
}


def source_block(disc, index, resource, model, slot):
    data = disc.resource(resource)
    if model is not None:
        actor, variant = model
        data = character_component(data, index, actor, 0, variant)
    if slot is not None:
        data = member(data, slot)
    return unpack_asset(data)


def selector(identity):
    match = SOURCE_ID.fullmatch(identity)
    if not match:
        raise ValueError(f'Unknown texture source: {identity!r}')
    kind, number, model, slot, offset, palette = match.groups()
    if bool(model) != (kind == 'actor'):
        raise ValueError('Unexpected model selector')
    if kind == 'actor':
        actor = int(number) & 65535
        model = (actor, int(model))
        number = character_resource_id(actor)
    elif kind == 'map':
        number = background_resource_id(int(number))
    elif kind == 'file':
        number = int(number)
    else:
        number = 2140  # Fragment 0xe1d18000 in the original title trace.
    return (number, model, int(slot) if slot else None), int(offset or '0', 16), int(palette or '0')


def _path(name):
    if not re.fullmatch(r'Textures/(?:[\w -]+/)*[\w -]+\.png', name) or any(
            Path(part).is_reserved() or part.endswith(' ') for part in name.split('/')):
        raise ValueError(f'Invalid texture path {name!r}')
    return name


def _png(image):
    out = BytesIO()
    image.save(out, format='PNG')
    return out.getvalue()


class _MaterialEncoder:
    """Map archives share artwork at different offsets, with different headers.

    Still decode and validate each selector. Avoid repeating PNG compression
    for equal RGBA pixels within this job; never read previously written files.
    """
    def __init__(self, budget=48*1024*1024):
        self.remaining = budget
        self.cache = OrderedDict()

    def __call__(self, image):
        key = image.size, hashlib.sha256(image.tobytes()).digest()
        if key in self.cache:
            self.cache.move_to_end(key)
            return self.cache[key]
        data = _png(image)
        if len(data) <= 4*1024*1024:
            while self.cache and (self.remaining < len(data) or len(self.cache) >= 2048):
                self.remaining += len(self.cache.popitem(last=False)[1])
            if len(data) <= self.remaining:
                self.cache[key] = data
                self.remaining -= len(data)
        return data


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]):
    recipes = json.loads(CATALOG.read_text(encoding='utf-8'))
    missing = wanted - recipes.keys()
    if missing:
        raise ValueError(f'No texture recipe for {min(missing)}')
    direct = defaultdict(lambda: defaultdict(list))
    composed = {}
    for name in sorted(wanted):
        identity = recipes[_path(name)]
        if identity.startswith('ui:'):
            composed[name] = identity[3:]
        else:
            source, offset, palette = selector(identity)
            direct[source][offset, palette].append(name)

    def emit(name, data):
        target = output / name
        target.resolve().relative_to(output.resolve())
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open('xb') as stream:
            stream.write(data)

    disc = Disc(iso)
    index = disc.resource(5)
    encode = _MaterialEncoder() if len(direct) > 1 else _png
    for source, entries in direct.items():
        block = source_block(disc, index, *source)
        for (offset, palette), names in entries.items():
            size, = struct.unpack_from('<I', block, offset + 4)
            if offset + size + 16 > len(block):
                raise ValueError(f'Truncated FIS record for {names[0]}')
            image = texture(block[offset:offset+size+16], palette)
            data = encode(image)
            for name in names:
                emit(name, data)
    if composed:
        del encode
        from iso_texture_ui import Art
        art = Art(disc, index)
        for name, instruction in composed.items():
            emit(name, _png(art.render(instruction)))
