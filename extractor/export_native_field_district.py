"""Expand an existing native field from the background resource graph.

Original archives live only in the work directory. Ship stage/manifest.json's
file list, not the conversion inputs, scene JSON, or archive dumps.
"""
from pathlib import Path
import argparse
import hashlib
import json
import math
import struct
import shlex
import subprocess

from export_native_field_mesh import export as compile_mesh
from export_native_field_scene import TASK, ROOT, compose, read
from export_native_field_cast import extract_actors
from extract_native_pregame import render, elf_bytes
from extract_radiata_assets import extract
from extract_radiata_resources import background_resource_id, character_resource_id, extract as resources
from story_event_reader import inventory
from native_scene_assets import extract as convert, require
from native_actor_assets import bind_clip, character_component
from native_dialogue_assets import alphabet, decode
from radiata_archive import member, unpack_asset

BASE_MAPS = (163, 165, 203, 219, 164)
BASEMENT = (166, 172, 205, 206, 170, 171, 385, 180, 387, 384, 207, 210,
            382, 181, 386, 208, 209, 211, 212, 213, 214, 215, 216, 217, 135)
WORK = ROOT/'work/native-save-20261213/maps'
STUBS = {214, 215, 216}  # Door scripts, no scenery. Never enter a blank map.
ADDED = tuple(n for n in BASEMENT if n not in STUBS)


def prepare(directory, maps):
    files = directory/'resources'
    if not files.exists():
        resources(ROOT/'work/disc-image/radiata-stories.iso', files,
                  [background_resource_id(i) for i in maps])
    checked = {r['file']: r['sha256'] for r in read(files/'manifest.json')['resources']}
    resolved = []
    for bg in maps:
        source = files / f'file-{background_resource_id(bg):04d}.bin'
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        require(checked[source.name] == digest, f'Changed field background {bg}')
        resolved.append(dict(identity=f'map-{bg:04d}', file=source.name, sha256=digest,
                             lineage=[dict(map=bg)]))
    extracted = directory/'background-extracted'
    if not extracted.exists():
        extract(files, extracted, ROOT/'work/native-assets-20261030/tools-build/Release/radiata_fis_decode.exe',
                resolved=resolved)
    native = directory/'native-backgrounds'
    native.mkdir(exist_ok=True)
    for bg in maps:
        path = native / f'map-{bg:04d}.json'
        if path.exists():
            continue
        folder = extracted/f'resources/map-{bg:04d}'
        geometry, = (folder/'member-0003').glob('decoded-0000/source.*')
        motion, = (folder/'member-0004').rglob('source.fas')
        base = bind_clip(convert(geometry, geometry_only=True),
                         motion.read_bytes(), allow_incomplete=True)
        path.write_text(json.dumps(base, separators=(',', ':')) + '\n', encoding='utf-8')
        cameras = [n['name'] for n in base['nodes'] if n['kind']=='camera']
        print(bg, len(base['nodes']), len(base['meshes']), cameras, flush=True)


def district(directory, output):
    """Resolve supplementary room and resident resources, keeping prior IDs stable."""
    scripts = unpack_asset(member((directory/'resources/file-0592.bin').read_bytes(), 2))
    guard, = [r for r in inventory(member(scripts, 99))['instructions']
              if r['opcode']==0x20 and r['flags']==1 and r['operands'][0]==6685736]
    # The merchant comes from a character schedule, not a room-local actor spawn.
    merchant = dict(opcode=0x20, flags=1, operands=[299, 1, 0x10101])
    cast = directory/'cast02'
    extract_actors([guard, merchant], ROOT/'work/disc-image/radiata-stories.iso',
                   ROOT/'work/native-newgame-20261101/system-resources/file-0005.bin',
                   ROOT/'work/native-assets-20261030/tools-build/Release/radiata_fis_decode.exe', cast)
    packs = []
    for pack in [*(TASK/'actors'/name for name in ('all', 'flag', 'hall')), cast]:
        native = next(p for p in sorted(pack.glob('cast-cyclic*')) if (p/'manifest.json').is_file())
        packs.append((pack,native))
    prior = TASK/'actors/scene-05/Config/trainee-scene-textures.txt'
    identities = [r.split()[0] for r in prior.read_text().splitlines()[2:]]
    compose(output, 'trainee', TASK/'map', [*BASE_MAPS,*ADDED], packs,
            TASK/'event4/linked.json', {6555726,6554664,6685736,299},
            extra_sources=(directory,), schedules={(299,1):(2,0x170,0x0801,0x02000033)},
            texture_order=identities)


def verify_routes(directory, *, commands=None, resource=None, has_meshes=None):
    """Resolve the first-control resource graph, including the story boundary.

    RBAD rows are ordered alternatives for one trigger. A local task that
    matches the current progress flags wins over a later normal connection.
    This is deliberately not a free unlock of every neighboring map: unknown
    conditional encodings must first be resolved by the owning event.
    """
    flags = {}
    if commands is None:
        commands = read(TASK/'event4/linked.json')['instructions']
    for row in commands:
        if row['opcode']==0x10 and row['flags']==0:
            packed, = row['operands']
            flags[packed & 65535] = packed >> 16
    require(flags.get(4705)==flags.get(107)==1, 'Missing post-selection gate state')
    reached, pending, stops = set(), [163], []
    selected = {}
    while pending:
        n = pending.pop()
        if n in reached:
            continue
        reached.add(n)
        if resource is None:
            path = f'resources/file-{background_resource_id(n):04d}.bin'
            raw, = [(root/path).read_bytes() for root in (directory,TASK/'map',TASK/'map/adjacent')
                    if (root/path).is_file()]
        else:
            raw = resource(n)
        data = unpack_asset(member(raw,1))
        count, start = struct.unpack_from('<II',data,8)
        require(data[:4]==b'RBAD' and start+40*count<=len(data), 'Invalid district route table')
        handled = set()
        for offset in range(start,start+count*40,40):
            flag, value, *fields, mode, target, trigger, event = struct.unpack_from('<9IHBB',data,offset)
            if not trigger or trigger in handled:
                continue
            require(not any(fields) and mode in (0,1,0x81), 'Unsupported district gate predicate')
            if mode==1 and flags.get(flag,0)!=value:
                continue
            if mode==0x81 and flags.get(flag,0)==value:
                continue
            handled.add(trigger)
            selected[n,trigger] = (target & 1023,event)
            if target:
                dest = target & 1023
                if dest in STUBS:
                    scenery = (has_meshes(dest) if has_meshes is not None else
                               read(directory/f'native-backgrounds/map-{dest:04d}.json')['meshes'])
                    require(not scenery, 'A scripted door now has enterable scenery')
                    stops.append((n,trigger,event))
                else:
                    pending.append(dest)
            elif mode:
                stops.append((n,trigger,event))
    require(reached==set(BASE_MAPS+ADDED), f'Field graph has changed: {reached ^ set(BASE_MAPS+ADDED)}')
    require(set(stops)=={(166,3,103),(203,3,101),(385,3,100),(387,3,100),
                          (386,5,109),(386,2,108),(210,4,7),(210,5,9),(210,6,11)},
            'Changed district story boundary or knock task')
    print(f'First-control graph: {len(reached)} rooms, {len(stops)} script gates')
    return flags, selected


def room_name(data, letters):
    """The first message of the local map RMF is the room label."""
    bank = unpack_asset(member(data,6))
    require(bank[:4]==b'RMF1', 'Missing field message bank')
    _,_,end,count = struct.unpack_from('<4I',bank,4)
    start, = struct.unpack_from('<I',bank,24)
    stop = struct.unpack_from('<I',bank,28)[0] if count>1 else end
    require(count and 24+4*count<=start<stop<=end<=len(bank),'Invalid field label extent')
    size = 28+stop-start
    packet = b'RMF1' + struct.pack('<6I',206,0,size,1,size,28) + bank[start:stop]
    page = decode(packet,letters)
    text = ''.join(t.get('text','') for t in page['messages'][0]['tokens'])
    text = text.strip().replace('\u2019',"'")
    require(text and text.isascii() and not page['unresolved'], 'Unconverted field name')
    return text


def residents(directory):
    """Resolve the active local actor loads and all-day schedule placements."""
    index = (ROOT/'work/native-newgame-20261101/system-resources/file-0005.bin').read_bytes()
    def program(actor,slot):
        archive = directory/'cast02/resources'/f'file-{character_resource_id(actor):04d}.bin'
        component = character_component(archive.read_bytes(),index,actor,7,slot)
        return member(unpack_asset(member(component,2)),1)
    def room(n):
        return (directory/f'resources/file-{n+206:04d}.bin').read_bytes()
    yield from resident_rows(program, room)


def resident_rows(program, room):
    def placement(data,offset):
        header,mode,x,y,z,turn,mask,a,b,c,d,yaw,e = struct.unpack_from('<II3fII6f',data,offset)
        require((header,mode,turn,mask)==(0x80800430,0x10000,0x8000072d,0x101c8)
                and not any([a,b,c,d,e]), 'Unsupported field placement')
        orientation = '3.14159265' if abs(yaw-math.pi)<1e-6 else f'{yaw:.6f}'.rstrip('0').rstrip('.')
        return f'{x:g} {y:g} {z:g} {orientation}'
    # Entry task 99 selects the resident actor by instance. Some instances
    # use the map task's transform, others use character task 2/1.
    for n,instance,offset,idle in [(172,100,0x18,0x58),(206,100,0x28,0x70),
                                   (386,100,0x18,0x58),(386,102,0x2ac,0x10)]:
        raw = room(n)
        local = member(unpack_asset(member(raw,2)),99)
        owner = (instance<<16)|1064
        load, = [r['operands'] for r in inventory(local)['instructions']
                 if r['opcode']==0x20 and r['flags']==1 and r['operands'][0]==owner]
        require(load[1]&3==3 and load[2]&255==1 and load[3]>>16==1,
                'Expected a single room actor with a dialogue program')
        slot = load[3]&65535
        code = program(1064,slot)
        command,policy,motion = struct.unpack_from('<III',code,idle)
        require(command&0x7fffffff==0x223 and policy in (3,7) and motion==1,
                'Unexpected guard idle')
        pos = placement(local if instance==102 else code,offset)
        yield f'{n} "Actor/1064:{instance}" 1 "cast/{owner}/1/base/{motion}" {pos} 52 {106400+slot} -67 89 314'
    # Merchant task 2/1 repeats the counter position before its sustained idle.
    code = program(299,2)
    require(struct.unpack_from('<4I',code,0x170)==(0x80200323,6,0x02000033,0xffffffff),
            'Unexpected merchant loop')
    yield f'170 "Actor/299:0" 1 "cast/299/1/event-0801/51" {placement(code,0x114)} 58 29902 -67 83 314'


def panel(directory, output):
    """Append rooms to the original 05 data, using only compiled payloads in the stage."""
    manifest = read(output/'manifest.json')
    def write(name,data):
        dest = output/name
        dest.parent.mkdir(exist_ok=True,parents=True)
        if not dest.exists() or dest.read_bytes()!=data:
            require(not dest.exists() or dest.stat().st_nlink==1, f'Stage file shared with runtime: {name}')
            dest.write_bytes(data)
            print('Updated',name)
        if name not in manifest['files']:
            manifest['files'].append(name)
    def config(name, lines):
        write(f'Config/trainee-{name}.txt', ('\n'.join(lines)+'\n').encode())
    def source(n):
        return (directory/f'resources/file-{n+206:04d}.bin').read_bytes()
    letters = alphabet((ROOT/'work/native-newgame-20261101/resources/file-0026.bin').read_bytes())
    prior = (TASK/'field/Config/trainee-fields.txt').read_text().splitlines()
    heading = prior[0].split()
    old_count = int(heading[2])
    require(int(heading[1])==len(BASE_MAPS) and old_count>0, 'Stale core room roster')
    heading[1] = str(len(ADDED)+len(BASE_MAPS))
    actor_rows = list(residents(directory))
    heading[2] = str(old_count+len(actor_rows))
    fields = [' '.join(heading), *prior[1:-old_count]]
    for n in BASE_MAPS:
        old = TASK/'map' if n in (163,165) else TASK/'map/adjacent'
        raw = (old/f'resources/file-{n+206:04d}.bin').read_bytes()
        mesh = compile_mesh(raw,n)
        logical = f'Config/field-{n}-mesh.txt'
        require((ROOT/'Native/data/Original'/logical).read_bytes()==mesh,
                'Original 05 source mesh parity failed')
        write(logical,mesh)
    for n in ADDED:
        raw = source(n)
        write(f'Config/field-{n}-mesh.txt', compile_mesh(raw,n))
        data = read(directory/f'native-backgrounds/map-{n:04d}.json')
        camera, = [node['name'] for node in data['nodes']
                   if node['kind']=='camera' and node['name'].startswith('RailCam')]
        require(data['meshes'] and camera, 'Missing room geometry or camera')
        tasks = unpack_asset(member(raw,2))
        hides = []
        for command in inventory(member(tasks,0))['instructions']:
            if command['opcode']==0x47 and command['flags']==0x43:
                prefix = struct.pack('<4I', *command['operands']).split(b'\0')[0].decode('ascii')
                hides.extend(f'"Map/{n}/{node["name"]}"' for node in data['nodes']
                             if node['name'].startswith(prefix))
        label = json.dumps(room_name(raw,letters))
        fields.append(' '.join([f'{n} {label} "Map/{n}/{camera}" {len(hides)}', *hides]))
    config('fields', [*fields,*prior[-old_count:],*actor_rows])
    audio_catalog(directory, write, config)
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')


def audio_catalog(directory, write, config):
    original = TASK/'event4/dialogue-05'
    audio = (original/'Config/trainee-audio.txt').read_text().splitlines()
    _, music, effects = audio[0].split()
    score = {int(r.split()[1]):r for r in audio[1:1+int(music)]}
    fx = {(int(r.split()[0]),int(r.split()[1])):r for r in audio[1+int(music):]}
    require(len(fx)==int(effects), 'Unexpected core sound bank')
    ambience = (original/'Config/trainee-ambient.txt').read_text().splitlines()[2:]
    ambience = [row for row in ambience if int(row.split()[0]) in BASE_MAPS]
    # Preserve the per-trigger volume/pan, but never duplicate a PCM loop in memory.
    binding = {}
    for (owner,key),row in list(fx.items()):
        if owner in BASE_MAPS:
            wav = (original/shlex.split(row)[2]).read_bytes()
            binding[hashlib.sha256(wav).digest()] = (owner,key)
    csm = (ROOT/'work/native-assets-20261030/extracted-v6/resources/file-0001/decoded-0005/source.opaque').read_bytes()
    music_rows = []
    for n in ADDED:
        raw = (directory/f'resources/file-{206+n:04d}.bin').read_bytes()
        scripts = unpack_asset(member(raw,2))
        cue, = [row['operands'][0] & 65535 for row in inventory(member(scripts,0))['instructions']
                if row['opcode']==0x70]
        if cue!=6:
            music_rows.append(f'{n} {cue}')
        if cue not in score:
            elf = (ROOT/'analysis/transition-loaded-memory.elf').read_bytes()
            physical, = struct.unpack('<H', elf_bytes(elf, 0x14673e+4*cue,2))
            bank = directory/f'music-{cue:03d}'
            if not bank.exists():
                resources(ROOT/'work/disc-image/radiata-stories.iso', bank, [physical])
            converter = ROOT/'work/native-host-20261101/build/Release/radiata_export_media.exe'
            track = bank/f'track-{cue:03d}.wav'
            if not track.exists():
                subprocess.run([str(converter),'story-music',str(bank/f'file-{physical:04d}.bin'),str(track)],
                               check=True,creationflags=subprocess.CREATE_NO_WINDOW)
            logical = f'Audio/Music/Trainee/{track.name}'
            score[cue] = f'0 {cue} "{logical}"'
            write(logical,track.read_bytes())
        events = inventory(member(scripts,298))['instructions']
        require(events[-1]['opcode']==0,'No map ambience terminator')
        loops = {}
        for event in events[:-1]:
            mode, key, volume, pan, *_ = event['operands']
            require(event['opcode']==0x75 and event['flags'] in (0,130)
                    and mode>>16==0x88 and volume>>16 in (0,12), 'Unsupported ambient sound')
            # Map audio supports fixed pan. Use center for moving positional
            # anchors until the mixer accepts a node and a local-space offset.
            if event['flags']==130:
                pan = 64
            if key not in loops:
                pcm, info = render(unpack_asset(member(raw,9)), csm, key, banked=True, controlled=True)
                payload = pcm.tobytes()
                fmt = b'fmt '+struct.pack('<IHHIIHH',16,1,2,48000,192000,4,16)
                loop = b'smpl'+struct.pack('<16I',60,0,0,20833,60,0,0,0,1,0,0,0,info['loop_start'],len(pcm)-1,0,0)
                body = b'WAVE'+fmt+loop+b'data'+struct.pack('<I',len(payload))+payload
                wav = b'RIFF'+struct.pack('<I',len(body))+body
                digest = hashlib.sha256(wav).digest()
                if digest not in binding:
                    logical = f'Audio/Effects/Trainee/bank-{n}/cue-{key:03d}.wav'
                    write(logical,wav)
                    fx[n,key] = f'{n} {key} "{logical}"'
                    binding[digest] = (n,key)
                loops[key] = binding[digest]
            owner, sample = loops[key]
            ambience.append(f'{n} {owner} {sample} {volume&65535} {pan}')
    config('ambient', ['RADIATA_FIELD_AMBIENT_V1',str(len(ambience)),*ambience])
    config('audio', [f'RADIATA_SCENE_AUDIO_V1 {len(score)} {len(fx)}',*score.values(),*fx.values()])
    config('field-music', [f'RADIATA_FIELD_MUSIC_V1 {len(music_rows)}',*music_rows])
