"""Compile per-motion particle birth parameters for native combat emitters.

LCTP velocity mode 7 takes Y from the vector controller (0x70) but its
horizontal speed from a separate scalar (0x74). 0x60 changes birth extents.
These controls are sampled when spawning, not applied to live particles.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shlex
import struct

from extract_radiata_resources import character_resource_id
from native_actor_assets import bind_clip, event_bank
from native_scene_assets import bind_particle_space, bind_world_particles, extract, require, source_id
from radiata_archive import member


POLICIES = {0x60: ('box', (0, 1, 2), 0x1f000000),
            0x70: ('velocity_y', (1,), 0x27000000),
            0x74: ('radial', (0,), 0x29000000)}
CATALOG = 'Config/combat-particle-controls.txt'


def curves(channel, emitter, duration):
    kind, axes, flags = POLICIES[channel['source_type']]
    require(channel['source_binding_flags'] == 0 and channel['source_flags'] == flags,
            'Unsupported particle control binding or curve policy')
    if emitter['velocity']['mode']==2 and emitter['source_modes']['shape']==0 and channel['source_type']==0x70:
        kind,axes='cone',(0,1,2)
    else:
        require(emitter['velocity']['mode'] == 7 and emitter['source_modes']['shape'] == 8,
                'Unverified animated particle distribution')
    raw = bytes.fromhex(channel['source_payload'])
    fmt = '<4f' if kind == 'radial' else '<12f'
    count = channel['source_key_count']
    require(2 <= count <= 4096 and len(raw) == count * struct.calcsize(fmt),
            'Invalid particle control key extent')
    result = {axis: [] for axis in axes}
    previous = -1
    for data in struct.iter_unpack(fmt, raw):
        scalar = kind == 'radial'
        time = data[0 if scalar else 3]
        require(previous < time <= duration and all(math.isfinite(x) for x in data),
                'Invalid particle control key')
        if not scalar:
            require(data[7] == 1 and data[11] == 1, 'Unsupported control vector padding')
        for axis in axes:
            key = data if scalar else (time, data[axis], data[axis + 4], data[axis + 8])
            require(kind != 'box' or key[1] >= 0, 'Negative particle extent')
            result[axis].append(key)
        previous = time
    require(time == duration and all(rows[0][0] == 0 for rows in result.values()),
            'Particle curve does not span the selected motion')
    return [(kind, axis, keys) for axis, keys in result.items()]


def export(resources, index, extracted, visuals, output):
    require(not output.exists(), 'Use a fresh particle controls component directory')
    entries = [shlex.split(line) for line in visuals.read_text(encoding='utf8').splitlines()
               if line.startswith('"combat-effect/')]
    require(entries, 'No combat effect motion bindings')
    toc = index.read_bytes()
    channels, audits, spaces = {}, [], {}
    for key, identity, model, path, mount in entries:
        actor = int(identity)
        clip_id = int(key.rsplit('/', 1)[-1])
        require(key == f'combat-effect/{actor}/{clip_id}' and model == '1' and not mount and
                path == f'Combat/Effects/actor-{actor:04d}/event-1401-{clip_id:03d}.rmotion',
                'Unverified combat effect selection')
        source = extracted / f'resources/actor-{actor:05d}-model-01/member-0001/decoded-0000/source.fps'
        scene = extract(source, geometry_only=True)
        emitters, gaps = bind_world_particles(source.read_bytes(), scene, source_id(source), mesh_births=True)
        archive = (resources / f'file-{character_resource_id(actor):04d}.bin').read_bytes()
        motion = member(event_bank(archive, toc, actor, 0x1401), clip_id * 2)
        clip = bind_clip(scene, motion, allow_incomplete=True)
        owners = {n['source_name']: n['name'] for n in scene['nodes'] if n['kind'] == 'emitter'}
        require(len(owners) == sum(n['kind'] == 'emitter' for n in scene['nodes']),
                'Ambiguous emitter name')
        active = {e['node']: e for e in emitters}
        for node, emitter in active.items():
            # Keep the resident world byte-stable. Only emit corrections
            # where the original factory differs from the legacy import.
            fields = ('world_velocity', 'world_acceleration')
            old = tuple(emitter['source_modes'][k] for k in fields)
            bind_particle_space(emitter)
            new = tuple(emitter['source_modes'][k] for k in fields)
            if old != new:
                owner = f'Actor/{actor}:0/Model/{model}/{node}'
                require(spaces.setdefault(owner, new) == new, 'Conflicting emitter spaces')
        controls = []
        for item in clip['unresolved']['actor_animation']:
            if item.get('node') not in owners:
                continue
            node = owners[item['node']]
            channel = item['channel']
            require(node in active and channel['source_type'] in POLICIES,
                    'Unbound emitter or unsupported animation parameter')
            for kind, axis, keys in curves(channel, active[node], clip['motion_duration']):
                binding = (key, f'Actor/{actor}:0/Model/{model}/{node}', kind, axis)
                require(binding not in channels, 'Duplicate particle controller')
                channels[binding] = keys
                controls.append([node, kind, axis, len(keys)])
        audits.append(dict(motion=key, model_sha256=scene['source_sha256'],
                           motion_sha256=hashlib.sha256(motion).hexdigest(),
                           controls=controls, unadmitted_emitters=gaps))
    require(channels, 'No particle controls selected')
    lines = ['RADIATA_COMBAT_PARTICLE_CONTROLS_V1', str(len(channels))]
    for (motion, node, kind, axis), keys in sorted(channels.items()):
        lines.append(f'{json.dumps(motion)} {json.dumps(node)} {kind} {axis} {len(keys)}')
        lines.extend(' '.join(format(value, '.9g') for value in key) for key in keys)
    if spaces:
        lines.append(f'spaces {len(spaces)}')
        lines.extend(f'{json.dumps(node)} {v} {a}' for node, (v, a) in sorted(spaces.items()))
    (output/'Config').mkdir(parents=True)
    (output/CATALOG).write_text('\n'.join(lines)+'\n', encoding='utf8')
    report = dict(format='radiata.combat-particle-controls.v1', files=[CATALOG],
                  channels=len(channels), spaces=spaces, motions=audits)
    (output/'manifest.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf8')
    return report
