"""Resolve resident parent commands against the mounted map nodes.

Only the flat map/actor/support bindings ship. The native scene controller
retains the resident's world placement on attachment, just as the command
appears after world placement and before the idle clip in the schedule.
"""
import argparse
import json
from pathlib import Path
import shlex
import struct

from field_event_reader import ROOT, TASK, commands, source
from native_scene_assets import require


def assignments(path):
    # Last assignment wins: the event clears earlier schedules during setup.
    return {w[0]: w[1] for _, op, f, _, w in commands(source(path))
            if (op, f) == (0xc0, 1) and len(w) == 2}


def as_float(word):
    return struct.unpack('<f', struct.pack('<I', word))[0]


def supports(stage):
    rooms = json.loads((stage/'bindings.json').read_text())
    rows = (stage/'Config/trainee-fields.txt').read_text().splitlines()
    yield from resolve_supports(rooms, rows)


def resolve_supports(rooms, rows):
    count = int(rows[0].split()[2])
    event, schedule = assignments('e/500/5/0'), assignments('s/184/0')
    for row in rows[len(rows)-count:]:
        room, actor, _, clip, x, y, z, yaw, *_ = shlex.split(row)
        identity, instance = map(int, actor.removeprefix('Actor/').split(':'))
        # Instance actors are assigned by local room scripts, not the
        # all-day schedule. Only use its verified persistent assignments.
        if instance or identity not in event or event[identity] >> 16 != 5:
            continue
        require(event[identity] == schedule.get(identity), 'Unstable resident schedule')
        slot = schedule[identity] & 65535
        day = list(commands(source(f's/185/{identity}/{slot}')))
        locations = [w[0] for _, op, f, _, w in day if (op, f) == (0xc1, 2)]
        tasks = [w[0] & 65535 for _, op, f, _, w in day if (op, f) == (4, 2)]
        require(locations == [int(room)] and len(tasks) == 1, 'Ambiguous resident schedule')
        path = f'a/{identity}/{slot}/2/{tasks[0]}'
        point = angle = None
        parents = set()
        for offset, op, flags, _, words in commands(source(path)):
            if (op, flags) == (0x30, 0x80):
                point = [as_float(v) for v in words[1:]]
            elif (op, flags) == (0x2d, 0):
                angle = as_float(words[5])
            elif (op, flags) == (0x26, 0x34):
                require(point == list(map(float, [x, y, z])) and angle is not None
                        and abs(angle-float(yaw)) < .00001, 'Resident placement mismatch')
                name = struct.pack('<4I', *words).split(b'\0', 1)[0].decode('ascii')
                parents.add(rooms[room][name])
            elif (op, flags) == (0x23, 0x20) and parents:
                require((words[1] & 0xffffff) == int(clip.split('/')[-1]),
                        'Resident support idle clip mismatch')
        require(len(parents) == 1, 'Missing or conflicting resident supports')
        yield f'{room} "{actor}" "{parents.pop()}"'


def export(stage, output):
    rows = list(supports(stage))
    require(rows and len(set(rows)) == len(rows), 'Empty or duplicate field supports')
    logical = 'Config/field-supports.txt'
    files = {logical: '\n'.join([f'RADIATA_FIELD_SUPPORTS_V1 {len(rows)}', *rows]) + '\n',
             'manifest.json': json.dumps(dict(files=[logical]), indent=2) + '\n'}
    for relative, data in files.items():
        dest = output/relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        require(not dest.exists() or dest.stat().st_nlink == 1, 'Stage file shared with runtime')
        dest.write_bytes(data.encode('ascii'))
