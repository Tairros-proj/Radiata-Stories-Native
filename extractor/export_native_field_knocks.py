"""Extract character-driven door gestures without changing any destination."""
import argparse
import io
import json
from pathlib import Path
import struct
import tempfile
import wave

from export_native_field_doors import JACK, ROOT, WORK, events, f32, mesh, motion, read, write_clips
import export_native_field_effects as fx
from extract_native_pregame import elf_bytes, render
from field_event_reader import commands, source
from native_actor_assets import character_component, event_bank
from native_scene_assets import compile_scene, extract, require
from radiata_archive import member, unpack_asset


def phases(maps, bindings, *, doors=None, positions=None):
    for room in sorted(int(k) for k in bindings if k.isdigit()):
        entries = events(room, bindings[str(room)], maps) if doors is None else doors[room]
        for door in entries:
            script = source(f'm/{room}/{door["slot"]}')
            rows = [(op, f, w) for _, op, f, _, w in commands(script)]
            calls = [i for i, (op, f, w) in enumerate(rows)
                     if (op, f) == (0x23, 2) and w[0] == 1]
            # The standard script contains the same gesture even on a
            # silent door. Its flag write and conditional decide playback.
            i = calls[-1]
            op, f, (write,) = rows[i-6]
            branch, flag, value = rows[i-5][2]
            jump = branch & 0xffffff
            require((op, f) == (16, 0) and rows[i-5][:2] == (2, 0)
                    and branch >> 24 == 1 and jump >= 26 and value == 0
                    and write & 65535 == flag and write >> 16 in (0, 1), 'Unknown knock predicate')
            if not write >> 16:
                require(len(calls) == 1, 'Unhandled alternate knock')
                continue
            require(rows[i-4] == (0x23, 0, [4, 1]) and rows[i-3][:2] == (0x2d, 0)
                    and rows[i-3][2][:2] == [0x1009b, 0]
                    and rows[i-2] == (3, 0, [0xc0006, 0])
                    and rows[i-1] == rows[i+1] == (3, 0, [0x10006, 0]), 'Changed knock waits')
            points = mesh(maps/f'stage/Config/field-{room}-mesh.txt')[0] if positions is None else positions[room]
            yaw = float(points[rows[i-3][2][2]][3])
            require(yaw == float(door['stand'][3]), 'Independent knock direction')
            _, request, blend = rows[i][2]
            require(request >> 24 == 2 and f32(blend) < 0, 'Changed door bank')
            response = any(op == 4 and f == 0x83 for op, f, _ in rows[i+2:i+15])
            # Some locked-door tasks are wholly separate and end before
            # the regular entry program. Preserve their explicit rotation.
            for j in calls[:-1]:
                require(rows[j] == rows[i] and rows[j+1] == rows[i+1]
                        and rows[j-3][:2] == (0x2d, 1) and rows[j-3][2][:3] == [9900,0x10098,0]
                        and rows[j+2][:2] == (4, 0x81), 'Unknown direct reply')
                yaw = f32(rows[j-3][2][3])
                response = True
            yield (request & 0xffffff, -f32(blend)), (room, door['trigger'], int(response), yaw)


def contacts(number, bank=None):
    if bank is None:
        from field_event_reader import INDEX
        bank = event_bank((JACK/'resources/file-1207.bin').read_bytes(), INDEX, 1, 0x803)
    rows = [(op, f, w) for _, op, f, _, w in commands(member(bank, 2*number+1))]
    for i, (op, f, words) in enumerate(rows):
        if (op, f) != (0xf0, 11):
            continue
        # HFAS event frames dispatch the hand socket, contact effect and
        # common sound together. No wall-clock or room-specific timers.
        require(rows[i+2] == (0x20, 1, [0x90fad,0x21,0x10001,0x11401])
                and rows[i+4][:2] == (0x30, 0x33)
                and rows[i+4][2][:3] == [0x90fad,0,9900]
                and rows[i+6] == (0x23, 1, [0x90fad,7,0x4000003])
                and rows[i+8][:2] == (0x75, 0x41)
                and rows[i+11] == (0xf0, 3, words), 'Changed knock contact dispatch')
        mount = rows[i+4][2]
        name = struct.pack('<4I', *mount[3:7]).rstrip(b'\0').decode('ascii')
        bank_id, cue, volume, who = rows[i+8][2]
        require((bank_id, who) == (0x600000, 9900), 'Unresolved door sound')
        yield words[0], cue, volume, name, tuple(map(f32, mount[7:]))


def sound(cue):
    from export_native_field_audio import SAMPLES, bank_for
    # Track 3 starts with CC8=1 and never re-enables. The Csm control
    # table sets bit 8, which suppresses note-on before voice allocation.
    # End the muted track here; render both live tracks unchanged.
    csm = (SAMPLES/'file-0001/decoded-0005/source.opaque').read_bytes()
    def word(at):
        return struct.unpack('<I', elf_bytes(csm, at, 4))[0]
    require(word(0x5820+8*4) == 0x2084 and word(0x20a4) == 0x34420008
            and word(0x1cd8) == 0x30420008 and word(0x1cdc) == 0x14400442,
            'Unsupported CC8 control')
    bank = bytearray(bank_for(0))
    start = 32 + struct.unpack_from('<I', bank, 36+4*cue)[0]
    end = start + struct.unpack_from('<I', bank, start)[0]
    track = start + 12 + struct.unpack_from('<I', bank, start+20)[0]
    require(bank[start+9] == 3 and bank[track:track+4] == bytes([0xb0,0,8,1])
            and not any(bank[k:k+3] == bytes([0xb0,0,8]) for k in range(track+4,end,4)),
            'Changed mute controller')
    bank[track+2:track+4] = bytes([127,0])
    pcm, info = render(bytes(bank), csm, cue, banked=True, controlled=True)
    require('loop_start' not in info and 0 < len(pcm) < 48000
            and {n['track'] for n in info['notes']} == {0,1}, 'Invalid knock sound')
    stream = io.BytesIO()
    with wave.open(stream,'wb') as wav:
        wav.setnchannels(2)
        wav.setsampwidth(2)
        wav.setframerate(48000)
        wav.writeframes(pcm.tobytes())
    return stream.getvalue()


def flash():
    from field_event_reader import INDEX
    data = (fx.WORK/'kick-analysis/file-2139.bin').read_bytes()
    model = unpack_asset(member(character_component(data,INDEX,fx.ACTOR,0,1),1))
    bank = event_bank(data,INDEX,fx.ACTOR,0x1401)
    with tempfile.TemporaryDirectory(prefix='radiata-knock-') as tmp:
        path = Path(tmp)/'model.fps'
        path.write_bytes(model)
        base = extract(path,asset_id=fx.PREFIX,geometry_only=True)
    return fx.native_clip(base,model,bank,3,{fx.PREFIX+'/embedded-fis-00000300':fx.PREFIX+'/flash'})


def export(maps, original, out):
    bindings = read(maps/'stage/bindings.json')
    records = list(phases(maps,bindings))
    (number, blend), = {seq for seq, _ in records}
    beats = list(contacts(number))
    (cue, mount, offset), = {(key, name, xyz) for _, key, _, name, xyz in beats}
    files = []
    def write(path, payload):
        target = out/path
        target.parent.mkdir(exist_ok=True,parents=True)
        require(not target.exists() or target.stat().st_nlink == 1,'Shared staged asset')
        target.write_bytes(payload)
        files.append(path)
    def add(path, tag, key, row):
        lines = (original/path).read_text().splitlines()
        header = lines[0].split()
        require(header[0] == tag, 'Unknown asset catalog')
        prev = [i for i,r in enumerate(lines) if r.startswith(key+' ')]
        if prev:
            require(len(prev)==1 and lines[prev[0]]==row,'Conflicting asset')
        else:
            lines.append(row)
            if tag=='RADIATA_MOTIONS_V3':
                require(int(lines[1])==len(lines)-3, 'Stale motion count')
                lines[1] = str(len(lines)-2)
            else:
                header[-1] = str(int(header[-1])+1)
                lines[0] = ' '.join(header)
        write(path, ('\n'.join(lines)+'\n').encode())
    def motion_file(path, payload):
        if path.endswith('.txt'):
            row = payload.decode().splitlines()[-1]
            add(path,'RADIATA_MOTIONS_V3',row.split()[0],row)
        else:
            write(path,payload)
    write_clips([number], motion_file)
    wavefile = f'Audio/Effects/Trainee/bank-000/cue-{cue:03d}.wav'
    write(wavefile,sound(cue))
    add('Config/trainee-audio.txt','RADIATA_SCENE_AUDIO_V1',f'0 {cue}',f'0 {cue} "{wavefile}"')
    clip = flash()
    scene = 'Scenes/Trainee/Effects/Knock.rscene'
    write(scene,compile_scene(clip))
    socket = bindings['1:3'][mount]
    facing = clip['nodes'][1]['name']
    add('Config/field-effects.txt','RADIATA_FIELD_EFFECTS_V1','knock',
        f'knock "{scene}" "{socket}" "{facing}" {clip["motion_duration"]:g} '+' '.join(f'{v:g}' for v in offset))
    rows = knock_rows(records, beats)
    write('Config/field-knocks.txt', ('\n'.join(rows)+'\n').encode())
    write('manifest.json', (json.dumps(dict(files=files),indent=2)+'\n').encode())
    print(*rows,sep='\n')


def knock_rows(records, beats):
    (number, blend), = {seq for seq, _ in records}
    rows = [f'RADIATA_FIELD_KNOCKS_V1 {len(records)} "{motion(number)}" {blend:g} {len(beats)}']
    rows += [f'{tick} 0 {key} {volume} "knock"' for tick,key,volume,_,_ in beats]
    rows += [f'{room} {trigger} {reply} {yaw:.9g}' for _,(room,trigger,reply,yaw) in records]
    return rows
