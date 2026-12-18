"""Link the first combat special from the live event, motion and camera banks."""
import json
from native_actor_assets import event_bank
from native_combat_motion_events import motion_combat_commands
from radiata_archive import member, unpack_asset
from story_event_reader import inventory
from iso_battle import Battle
from iso_battle_arena import arena
from export_native_combat_special import export
from export_native_special_faces import cues
from export_native_special_lens import decode as lens
from export_native_special_reactions import decode, decode_recoil_phases

KEY = 'Config/combat-specials.txt'


def recipes():
    yield KEY


def generate(iso, output, scratch, wanted):
    src = Battle(iso, scratch)
    scene, _, _ = arena(src, {1: 1, 3: 3})
    event = unpack_asset(member(unpack_asset(member(src.component(3, 7, 20), 2)), 15))
    document = inventory(event)
    commands = {c['byte_offset']: c for c in document['instructions']}
    raw = unpack_asset(member(src.component(3, 4, 2), 3))
    main, motion, world, body = [scratch / x for x in ('event.json', 'body.evd', 'world.json', 'body.txt')]
    main.write_text(json.dumps(document))
    motion.write_bytes(raw)
    world.write_text(json.dumps({'nodes': [n for n in scene['nodes']
                                           if n.get('source_name') in ('Weapon30', 'BttlCam01')]}))
    export(main, motion, body, actor=3, model=3, script=15, caster='combat/3/4/2/1',
           idle='combat/1/3/1/1', alive='combat/1/3/1/16', dead='combat/1/3/1/24', effect_world=world)
    rows = body.read_text().splitlines()
    sequence = rows.pop()
    if not sequence.startswith('preparation_sequence '):
        raise ValueError('Missing special preparation camera')
    bank, = commands[344]['operands']
    _, sound, volume, pan = commands[828]['operands']
    rows += ['audio 1', f'0 {4000000+bank} {sound} {volume} {pan} {0x30000000}']
    markers = cues(motion_combat_commands(raw))
    rows.append(f'faces "Config/combat-special-faces.txt" "Actor/3:0/Model/3" {len(markers)}')
    for c in markers:
        rows.append(' '.join(str(c[k]) for k in ('at', 'expression', 'blink', 'mouth', 'rate')))
    keys = lens(commands[0x5b4])
    rows += ['lens_keys 1', f'2 {len(keys)}']
    rows += [' '.join(format(v, '.9g') for v in key) for key in keys]
    carrier = commands[0x444]['operands'][0]
    selection, = [r['operands'][3] for r in commands.values()
                  if r['opcode'] == 0x20 and r['operands'][0] == carrier]
    bank = event_bank(src.archive(carrier), src.index, carrier, selection & 0xffff)
    branches = decode(motion_combat_commands(unpack_asset(member(bank, 3))))
    phases = decode_recoil_phases(motion_combat_commands(unpack_asset(member(src.component(1, 3, 1), 33))))
    rows.append('reaction_motions 2')
    for zero, r in enumerate(branches):
        vals = [zero, *(r[k] for k in ('first', 'last', 'speed', 'blend', 'repeats')),
                int(r['root_translation']), int(r['root_rotation']), int(r['blend_translation']), 0]
        rows.append(' '.join(format(v, '.9g') for v in vals))
    rows += ['reaction_selector 58', 'scripted_recoil 0 ' +
             ' '.join(format(v, '.9g') for v in branches[0]['pending_velocity'] + phases),
             'face_tracks 1', '"Config/combat-special-target-faces.txt" "Actor/1:0/Model/1" 1',
             '585 4 255 2 0', sequence, 'effect_lifetimes 1',
             '4054 1 0 24 2 140 ' + ' '.join(f'"combat-script-aura/4054/{i}"' for i in (1, 2, 3))
             + ' "Actor/3:0"', '0 0 0 0 0 0', 'preparation_hold 75']
    (output / KEY).parent.mkdir(exist_ok=True, parents=True)
    (output / KEY).write_bytes(('\n'.join(rows) + '\n').encode('ascii'))
