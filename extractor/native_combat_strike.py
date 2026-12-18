"""Compile a bounded, control-flow-proven strike projection of motion sidecars.

This is not a general EVD interpreter. Visual commands remain outside this
catalog. A branch may omit visual work, but may not omit/reorder a strike or
cross a frame marker. Unsupported waits, actor aliases and Volty fail closed.
"""
import json
import math
from native_scene_assets import require
from native_combat_motion_events import motion_combat_commands


def strike_schedule(data, motion):
    source = motion_combat_commands(data)
    rows = source['commands']
    offsets = {r['source_offset']: i for i, r in enumerate(rows)}
    require(rows and rows[-1]['opcode'] == 0, 'Strike sidecar must terminate')
    events, cleanup, ignored = [], [], []
    last_frame = -524288
    # These commands in the bounded normal-attack sidecars perform visual,
    # audio or immediate local-value work. They do not yield waiting on time.
    immediate = {0x0f, 0x14, 0x20, 0x22, 0x23, 0x2a, 0x2d, 0x30,
                 0x32, 0x34, 0x35, 0x75}
    for i, row in enumerate(rows):
        op, words = row['opcode'], row['operands']
        if op == 240:
            require(row['phase'] in ('frame', 'end_marker'), 'Unsupported strike marker')
            if row['phase'] == 'frame':
                require(row['frame_marker'] >= last_frame, 'Nonmonotonic strike markers')
                last_frame = row['frame_marker']
            continue
        if op == 2:
            require(len(words) in (1, 3) and (row['header'] >> 16)&255 == 0,
                    'Unsupported strike branch encoding')
            condition = words[0] >> 24
            require((condition == 0 and len(words) == 1) or
                    (condition != 0 and len(words) == 3), 'Invalid strike branch')
            delta = words[0]&0xffffff
            if delta & 0x800000:
                delta -= 0x1000000
            target = row['source_offset']+4*(1+len(words)+delta)
            require(target in offsets and offsets[target] > i, 'Backward/outside strike branch')
            skipped = rows[i+1:offsets[target]]
            require(not any(r['opcode'] in (0xa0, 240) for r in skipped),
                    'Conditional strike timing requires native script execution')
            ignored.append(row['source_offset'])
            continue
        if op == 0:
            require(i == len(rows)-1, 'Early termination in strike projection')
            continue
        if op == 0xa0:
            command = row.get('combat')
            if command is None:
                require((row['header']>>16)&255 == 3 and len(words) == 1 and 0 <= words[0] <= 255,
                        'Unsupported non-strike combat command')
                require(row['phase'] == 'frame', 'Unsupported mode3 cleanup')
                events.append(dict(kind='control3', parameter=words[0], frame=row['frame_marker'],
                                   source_offset=row['source_offset']))
                continue
            require(command['actor'] == {'default': True} and
                    (row['header']>>16)&255 == 11 and
                    command['control_word'] in range(256) and
                    command['kind'] != 'volty_damage', 'Unresolved strike actor/Volty policy')
            event = dict(kind='clear' if command['kind'] == 'attack_parameter_clear' else 'set',
                         parameter=command['parameter_index'], source_offset=row['source_offset'])
            if row['phase'] == 'end_marker':
                require(event['kind'] == 'clear', 'Unsupported strike cleanup action')
                cleanup.append(event)
            else:
                require(row['phase'] == 'frame', 'Strike lacks authored frame marker')
                event['frame'] = row['frame_marker']
                events.append(event)
            continue
        require(op in immediate, f'Unsupported strike-sidecar command {op:#x}')
        if op in (0x22,0x23,0x2a,0x2d,0x30,0x32,0x35):
            # This projection only omits the existing effect-local alias9962
            # work. A fighter/default/different alias can replace its motion
            # or placement and invalidate subsequent marker reachability.
            require((row['header']>>16)&1 and words and words[0] == 9962,
                    'Owning/other actor mutation requires full sidecar execution')
        if op == 0x20:
            require((row['header']>>16)&255 == 0x41 and len(words) == 4 and words[0] == 4002,
                    'Untranslated sidecar spawn outside the certified effect projection')
        if op == 0x34:
            require((row['header']>>16)&255 == 0 and len(words) == 2,
                    'Unsupported sidecar facial policy')
        ignored.append(row['source_offset'])
    require(events and cleanup, 'Missing authored strike or cleanup')
    require(all(e['kind'] != 'set' or e['parameter'] < 255 for e in events), 'Invalid strike parameter')
    return dict(motion=motion, events=events, cleanup=cleanup,
                source_sha256=source['source_sha256'], ignored_source_offsets=ignored,
                scope='Unconditional default-actor strike projection; mode3 control is explicit, visual/audio commands are not executed')


def compile_strikes(rows):
    require(0 < len(rows) <= 4096, 'Invalid strike catalog size')
    lines = ['RADIATA_COMBAT_STRIKES_V1', str(len(rows))]
    names = set()
    for row in rows:
        motion = row['motion']
        require(type(motion) is str and 0 < len(motion) <= 512 and
                all(32 <= ord(c) < 127 and c not in '\\"' for c in motion) and
                motion not in names, 'Invalid/duplicate strike motion')
        names.add(motion)
        require(0 < len(row['events']) <= 4096 and 0 < len(row['cleanup']) <= 64,
                'Invalid strike event count')
        lines.append(f'{json.dumps(motion)} {len(row["events"])} {len(row["cleanup"])}')
        previous = -math.inf
        for cleanup, events in ((False, row['events']), (True, row['cleanup'])):
            for event in events:
                kind = event['kind']
                parameter = event['parameter']
                offset = event['source_offset']
                frame = 0 if cleanup else event['frame']
                require(kind in ('set','clear','control3') and type(parameter) is int and
                        ((kind == 'set' and 0 <= parameter < 255) or
                         (kind == 'clear' and parameter == 255) or
                         (kind == 'control3' and 0 <= parameter <= 255)), 'Invalid strike operation')
                require(type(frame) is int and -524288 <= frame <= 524287 and
                        (cleanup or frame >= previous), 'Invalid strike frame')
                require(type(offset) is int and 12 <= offset <= 0x1000000 and offset%4 == 0,
                        'Invalid strike provenance offset')
                require(not cleanup or kind == 'clear', 'Invalid strike cleanup')
                if not cleanup:
                    previous = frame
                lines.append(f'{frame} {kind} {parameter} {offset}')
    return ('\n'.join(lines)+'\n').encode('ascii')
