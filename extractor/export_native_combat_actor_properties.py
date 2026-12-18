"""Extract explicitly numbered RCAD properties for the loaded native models.

Source selector 0x3a dispatches through 37f718 to 286fc0. It reads/writes
RCAD+0x0a bits6..9, not current HP. See VOLTY_SELECTOR_3A.txt for loader proof.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path
from native_actor_assets import character_component
from extract_radiata_resources import character_resource_id
from radiata_archive import member, unpack_asset


def require(ok, message):
    if not ok:
        raise ValueError(message)


def rcad_property_3a(data):
    require(len(data) >= 12 and data[:4] == b'RCAD', 'Expected RCAD parameter record')
    version, words, packed = struct.unpack_from('<HHxxH', data, 4)
    require(version == 4, 'Unsupported RCAD parameter version')
    require(words * 4 == len(data), 'RCAD parameter length differs from header')
    return (packed >> 6) & 15


def loadout_models(text):
    lines = text.splitlines()
    require(len(lines) >= 2 and lines[0] == 'RADIATA_COMBAT_LOADOUTS_V1', 'Unknown loadout catalog')
    require(lines[1].isdigit(), 'Invalid loadout count')
    count = int(lines[1])
    require(0 < count <= 4096 and len(lines) == count + 2, 'Loadout count mismatch')
    result = []
    for line in lines[2:]:
        fields = line.split()
        require(len(fields) >= 4 and all(x.isdigit() for x in fields), 'Invalid loadout row')
        values = list(map(int, fields))
        actor, model = values[:2]
        require(0 < actor < 9900 and 0 <= model < 255 and all(x <= 0xffffffff for x in values), 'Invalid loadout model')
        require((actor, model) not in result, 'Duplicate loadout model')
        result.append((actor, model))
    return result


def export(resources, index, loadouts, output):
    require(not output.exists(), 'Require a fresh actor-property component')
    models = loadout_models(loadouts.read_text())
    descriptor = index.read_bytes()
    rows = []
    for actor, model in models:
        source = resources / f'file-{character_resource_id(actor):04d}.bin'
        resource = source.read_bytes()
        component = character_component(resource, descriptor, actor, 0, model)
        parameters = unpack_asset(member(component, 0))
        rows.append(dict(actor=actor, model=model, property_3a=rcad_property_3a(parameters),
            source_resource=source.name, resource_sha256=hashlib.sha256(resource).hexdigest(),
            component_group=0, component_slot=model, parameter_member=0,
            parameter_sha256=hashlib.sha256(parameters).hexdigest(), parameter_bytes=len(parameters),
            source_field_offset=10, source_field_mask=0x3c0,
            source_packed_word=struct.unpack_from('<H', parameters, 10)[0]))
    logical = 'Config/combat-actor-properties.txt'
    target = output / logical
    target.parent.mkdir(parents=True)
    target.write_text('RADIATA_COMBAT_ACTOR_PROPERTIES_V1\n' + str(len(rows)) + '\n' +
        ''.join(f"{r['actor']} {r['model']} {r['property_3a']}\n" for r in rows))
    report = dict(format='radiata.native-combat-actor-properties.v1', files=[logical], actors=rows,
        index_sha256=hashlib.sha256(descriptor).hexdigest(),
        loadouts_sha256=hashlib.sha256(loadouts.read_bytes()).hexdigest(),
        source_getter=0x286fc0, source_descriptor=0x37f718,
        source_semantics='Authored mutable four-bit property 0x3a; never derived from current HP',
        source_evidence='work/native-combat-20261211/VOLTY_SELECTOR_3A.txt')
    (output / 'manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    return report
