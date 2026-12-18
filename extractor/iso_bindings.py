"""Data-free native routing policy and ordered references to converted assets.

This is the port's linker map, not another source of graphics or game content.
The installer reads the shipped selector catalog.
"""
import argparse
import json
from pathlib import Path
import shlex

from iso_motions import parse_clip, parse_graph
from iso_textures import CATALOG as TEXTURE_IDS

CATALOG = Path(__file__).with_suffix('.json')
CONSTANTS = """
campaign-start field-effects media newgame-flow profile-menu startup-card story-routes title-menu
precombat-equipment postcombat-equipment
"""
TEXTURES = """
dialogue-window-textures field-flag-textures map-0388-textures newgame-textures
profile-textures story-actor-textures textures
"""
GROUPS = ('opening', 'precombat', 'postcombat', 'trainee')


def entries():
    for stem in CONSTANTS.split():
        yield stem, 'rules'
    for stem in TEXTURES.split():
        yield stem, 'textures'
    for group in GROUPS:
        for suffix, kind in [('cast-motions', 'clips'), ('motion-graphs', 'graphs'),
                             ('scene-textures', 'textures'), ('waypoints', 'routes'), ('world', 'rules')]:
            yield group + '-' + suffix, kind


def recipes():
    return json.loads(CATALOG.read_text(encoding='utf8')).keys()


def actor_name(number):
    return f'Actor/{number & 65535}:{number >> 16}'


def lines(kind, rows, textures):
    if kind == 'rules':
        yield from rows
        return
    yield {'clips': 'RADIATA_MOTIONS_V3', 'graphs': 'RADIATA_MOTION_GRAPHS_V1',
           'routes': 'RADIATA_WAYPOINT_CATALOG_V1', 'textures': 'RADIATA_TEXTURES_V2'}[kind]
    yield str(len(rows))
    for row in rows:
        if kind == 'clips':
            path, move, instance = row
            actor, model, bank, clip, _ = parse_clip(path)
            group = 'base' if bank is None else f'event-{bank:04x}'
            actor = (actor & 65535) | (instance << 16)
            node = actor_name(actor)
            key = f'cast/{actor}/{model}/{group}/{clip}'
            yield f'"{key}" "{node}" "{path}" "{move}" "{node}/Model/{model}"'
        elif kind == 'graphs':
            actor, model, _ = parse_graph(row)
            yield f'"cast/{actor}/{model}" "{actor_name(actor)}" "{row}"'
        elif kind == 'routes':
            yield ' '.join(json.dumps(x) for x in row)
        else:
            path, alias, alpha = row
            yield f'{alias or textures[path]} "{path}" {alpha}'


def payload(recipe, textures):
    sep = '\r\n' if recipe['crlf'] else '\n'
    return (sep.join(lines(recipe['type'], recipe['refs'], textures)) + sep).encode('ascii')


def generate(iso, output, scratch, wanted):
    catalog = json.loads(CATALOG.read_text(encoding='utf8'))
    textures = json.loads(TEXTURE_IDS.read_text(encoding='utf8'))
    for key in wanted:
        path = output / key
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('xb') as stream:
            stream.write(payload(catalog[key], textures))
