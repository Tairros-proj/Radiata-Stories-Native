"""Export ordinary story and map actors into source-independent native packs.

Reuses the story actor importer and the validated cyclic skeleton resolver;
different map instances keep independent model and animation owners.
"""
from pathlib import Path
import argparse
import json

from export_native_postcombat_cast import export, rebind
from extract_radiata_resources import extract, character_resource_id
from story_event_reader import inventory
from native_scene_assets import require
from radiata_archive import member, unpack_asset

ROOT=Path(__file__).resolve().parents[1]
TASK=ROOT/'work/native-field-20261213'

def extract_actors(loads,image,index,decoder,out):
    resources=out/'resources'
    ids={character_resource_id(row['operands'][0]&65535) for row in loads}
    if not resources.exists():extract(image,resources,ids)
    require(all((resources/f'file-{id:04d}.bin').is_file() for id in ids),'Unresolved field resources')
    if not (out/'native-cast/manifest.json').is_file():
        export(resources,index.read_bytes(),loads,decoder,out/'cast-extracted',out/'native-cast')
    manifest=json.loads((out/'native-cast/manifest.json').read_text())
    require(not manifest['failed_clips'],'Unresolved field motions')
    # Preserve partial extraction runs for investigation. Only complete
    # manifests are valid inputs to the scene composer.
    for suffix in ('',*range(2,32)):
        destination=out/f'cast-cyclic{suffix}'
        if (destination/'manifest.json').is_file():return
        if not destination.exists():
            rebind(out,index,destination)
            return
    raise ValueError('No fresh field cast staging path')

def map_loads(source,map_id,script,identities):
    data=unpack_asset(member((source/f'resources/file-{map_id+206:04d}.bin').read_bytes(),2))
    rows=inventory(member(data,script))['instructions']
    loads=[r for r in rows if r['opcode']==0x20 and r['flags']==1 and r['operands'][0] in identities]
    require(len(loads)==len(identities) and {r['operands'][0] for r in loads}==identities,
            'Unexpected field actor loads')
    return loads
