"""Offline event dialogue adapter: typed runs, linked speakers, authored cues.

Builds native dialogue/speaker/layout/voice tables, PCM and an audio catalog.
A run owns one voice and one window. Multiple runs share one event request;
the native timing service chains them without changing source command IDs.
Only a finished component's manifest is shipped. No source data is loaded
by the runtime.
"""
import argparse
import copy
import hashlib
import json
import shlex
import struct
import subprocess
import wave
from pathlib import Path

from extract_native_pregame import render, sequence, elf_bytes
from extract_radiata_resources import extract
from story_event_reader import inventory
from native_dialogue_assets import compile_pages, decode, alphabet
from native_dialogue_layout import layout_pages, compile_layout
from native_dialogue_timing import compile_timing
from native_dialogue_windows import compile_names
from native_lip_assets import decode_voice_markers, compile_markers
from native_scene_assets import require
from radiata_archive import member, keyed_slot, unpack_asset

ROOT = Path(__file__).resolve().parents[1]
TASK = ROOT/'work/native-postcombat-20261213'
EXTRACTED = ROOT/'work/native-newgame-20261101'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def voice_bases(commands):
    """Resolve a source voice namespace per request, not one per archive."""
    bases, current = {}, 0
    for row in commands:
        if row['opcode'] == 0x74 and row['flags'] == 31:
            current = row['operands'][0]*1000
        if row['opcode'] == 0x89:
            page = row['operands'][0]
            require(current and bases.setdefault(page, current) == current,
                    'Voice base must be unambiguous on every invocation')
    return bases


def compile_runs(bank, bases):
    """Keep UTF-8 byte boundaries for mid-page controls, including same-offset order."""
    require(not bank['unresolved'], 'Unresolved dialogue source')
    native = dict(bank, messages=[])
    extension, voices = {}, {}
    extra = max(m['id'] for m in bank['messages']) + 1
    for message in bank['messages']:
        tokens = message['tokens']
        starts = [i for i,t in enumerate(tokens) if t['op'] == 'glyph_run']
        if not starts:
            require(all(t['op'] in ('text','end') for t in tokens), 'Non-dictionary untimed packet')
            native['messages'].append(message)
            continue
        require(starts[0] == 0 and tokens[-1]['op']=='end' and message['id'] in bases,
                'Expected a complete, referenced dialogue packet')
        ids = [message['id'], *range(extra, extra+len(starts)-1)]
        extra += len(starts)-1
        require(extra <= 65536, 'Linked dialogue ID overflow')
        for j, start in enumerate(starts):
            run = copy.deepcopy(tokens[start:starts[j+1] if j+1<len(starts) else -1])
            keep, actions, offset = [], [], 0
            terminal = max((k for k,t in enumerate(run) if t['op']=='wait'),default=-1)
            require(terminal >= 0, 'Missing terminal dialogue wait')
            for i, t in enumerate(run):
                op = t['op']
                require(i<=terminal or op=='expression','Unsupported post-wait control')
                if op=='voice':
                    # Repeated local clip IDs in different voice banks must
                    # never alias in the resident native voice or lip table.
                    channel=t['channel']
                    key=bases[message['id']]+t['clip']
                    require(channel==31 and 0<t['clip']<1000,'Unexpected channel/clip')
                    t['clip']=voices.setdefault((channel,key),len(voices)+1)
                elif op=='text':
                    offset+=len(t['text'].encode('utf8'))
                elif op=='progress':
                    actions.append([offset,0,t['value'],0,0])
                    continue
                elif op=='expression' and offset:
                    a=t['actor']
                    actions.append([offset,4 if i>terminal else 1,a['character'],a['variant'],t['value']])
                    continue
                elif op=='wait' and i!=terminal:
                    require(offset and t['policy'] in (0,1) and 0<t['source_duration']<=65535,
                            'Unsupported in-page dialogue wait')
                    actions.append([offset,2,t['source_duration'],t['policy'],0])
                    continue
                elif op=='text_speed' and offset:
                    q8=t['value']*256
                    require(q8==int(q8) and 0<=q8<=65535,'Invalid timed interval')
                    actions.append([offset,3,int(q8),0,0])
                    continue
                keep.append(t)
            page=ids[j]
            native['messages'].append(dict(message,id=page,glyph_count=run[0]['count'],
                                          tokens=keep+[dict(op='end')]))
            extension[page]=dict(source=message['id'],actions=actions,
                                 follow=ids[j+1] if j+1<len(ids) else None)
    return native, extension, voices


def extended_timing(native, extension):
    """RNDIALT3 = unchanged V1 text-bound page + link + typed actions."""
    data=compile_timing(native)
    require(data[:8]==b'RNDIALT1','Unexpected base timing version')
    n,=struct.unpack_from('<I',data,8)
    require(n==len(extension),'Inconsistent timed run count')
    result=bytearray(b'RNDIALT3'+data[8:12])
    at=12
    for _ in range(n):
        page,size=struct.unpack_from('<II',data,at)
        end=at+24+size
        row=extension[page]
        result+=data[at:end]
        result+=struct.pack('<2I',row['follow'] if row['follow'] is not None else 0xffffffff,len(row['actions']))
        for action in row['actions']:
            result+=struct.pack('<5I',*action)
        at=end
    require(at==len(data),'Trailing timing data')
    return bytes(result)


def export(output, event_file=500, event=3, component='postcombat', *, linked=None, music_defaults=(), map_banks=None):
    require(not output.exists() and component.isascii() and component.isalpha(), 'Use a fresh component directory')
    index=(EXTRACTED/'system-resources/file-0005.bin').read_bytes()
    if linked is None:
        group=unpack_asset(member((EXTRACTED/'resources/file-0186.bin').read_bytes(),event_file,member(index,0)))
        packet=unpack_asset(member(group,event))
        evd=member(packet,0)
        commands=inventory(evd)['instructions']
        source=decode(member(packet,1),alphabet((EXTRACTED/'resources/file-0026.bin').read_bytes()))
        bases=voice_bases(commands)
    else:
        evd,commands,source,bases=linked
    native,extension,voices=compile_runs(source,bases)
    font=ROOT/'assets/radiata-story-voice/Config/dialogue-font.txt'
    advances={int(row[0]):int(row[1]) for line in font.read_text().splitlines()[2:] if (row:=shlex.split(line))}
    roster=json.loads((ROOT/'assets/radiata-story-windows/roster-names.json').read_text(encoding='utf8'))
    names,bindings={},[]
    for page in native['messages']:
        for token in page['tokens']:
            if token['op']!='name_window':
                continue
            actor=token['actor']
            if token['style']==1:
                key=f'actor/{actor["character"]}'
                name=roster[str(actor['character'])]
            else:
                entry=next(m for m in source['messages'] if m['id']==token['name_id'])
                require(all(t['op'] in ('text','end') for t in entry['tokens']),'Invalid dictionary name')
                key=f'event/{event_file}/{event}/{entry["id"]}'
                name=''.join(t.get('text','') for t in entry['tokens'])
            names[key]=name
            bindings.append(f'{page["id"]} "{key}" {actor["character"]} {actor["variant"]}')
    output.mkdir(parents=True)
    files=[]
    def write(logical,payload):
        path=output/logical
        path.parent.mkdir(parents=True,exist_ok=True)
        require(logical not in files,'Duplicate dialogue asset')
        path.write_bytes(payload)
        files.append(logical)
    def audit(name,obj):
        (output/name).write_text(json.dumps(obj,indent=2)+'\n',encoding='utf8')
    def table(magic,rows):
        return ('\n'.join([magic,str(len(rows)),*rows])+'\n').encode()
    audit('dialogue-source.json',source)
    audit('source-event.json',dict(event_file=event_file,event=event,voice_bases=bases,
                                   source_event_sha256=digest(evd),instructions=commands))
    audit('dialogue-runs.json',dict(bank=native,timing=extension))
    write(f'Dialogue/{component}.rdialogue',compile_pages(native))
    write(f'Dialogue/{component}.rtiming',extended_timing(native,extension))
    write(f'Dialogue/{component}.rlayout',compile_layout(layout_pages(native,advances)))
    write(f'Dialogue/{component}-speakers.rnames',compile_names(names,advances))
    write(f'Config/{component}-speakers.txt',table('RADIATA_SPEAKER_BINDINGS_V1',bindings))
    print('Source pages and native layouts:',len(bases),len(extension),flush=True)
    csm=(ROOT/'work/native-assets-20261030/extracted-v6/resources/file-0001/decoded-0005/source.opaque').read_bytes()
    data=(ROOT/'work/native-dialogue-20261101/voice-resources/file-0180.bin').read_bytes()
    descriptor=member(index,30)
    markers,lines,sources=[],[],[]
    for (channel,key),clip in voices.items():
        chunk=member(data,keyed_slot(descriptor,key),descriptor)
        notes,rate=sequence(chunk,0,direct=True)
        require(len(notes)==1 and rate==60,'Unconnected speech sequence')
        markers.append(dict(channel=channel,clip=clip,**decode_voice_markers(chunk,notes[0]['program'])))
        pcm,info=render(chunk,csm,0,direct=True)
        require(info['peak']>0 and 'loop_start' not in info,'Expected non-silent, one-shot speech')
        logical=f'Audio/Voice/{component.capitalize()}/line-{clip:03d}.wav'
        path=output/logical
        path.parent.mkdir(parents=True,exist_ok=True)
        with wave.open(str(path),'wb') as wav:
            wav.setnchannels(2)
            wav.setsampwidth(2)
            wav.setframerate(48000)
            wav.writeframes(pcm.tobytes())
        files.append(logical)
        lines.append(f'{channel} {clip} "{logical}"')
        sources.append(dict(channel=channel,clip=clip,source_key=key,source_sha256=digest(chunk),
                            frames=len(pcm),seconds=len(pcm)/48000,render=info))
        if clip%8==0:
            print('Voices:',clip,'of',len(voices),flush=True)
    write(f'Config/{component}-voices.txt',table('RADIATA_VOICE_BANK_V1',lines))
    write(f'Config/{component}-speech-markers.txt',compile_markers(markers))
    music,effects,effect_bank=set(music_defaults),set(),0
    maps=map_banks or {};prepared=active=None
    ambience=[]
    for identity,bank in maps.items():
        effects.update((identity,e['operands'][1]) for e in bank['ambient'])
        for c in bank['ambient']:
            words=c['operands']
            require(c['opcode']==0x75 and words[0]==0x880000 and c['flags'] in (0,130),'Unbound map sound')
            pan=words[3] if not c['flags'] else 64
            ambience.append(f'{identity} {identity} {words[1]} {words[2]&65535} {pan}')
    if ambience:
        write(f'Config/{component}-ambient.txt',table('RADIATA_FIELD_AMBIENT_V1',ambience))
    for command in commands:
        op,flags,words=command['opcode'],command['flags'],command['operands']
        if op==0x70 and (cue:=words[0]&65535):
            music.add(cue)
        if op==0x74 and flags==9:
            effect_bank=words[0]
        if op==0x40:
            prepared=words[0]
        if op==0x44:
            active=prepared
        if op==0x75:
            require(flags==0 and (words[0]==0x280000 and active in maps or words[0]==0x290000 and effect_bank),'Unbound source effect')
            effects.add((effect_bank if words[0]==0x290000 else active,words[1]))
    source_elf=(ROOT/'analysis/transition-loaded-memory.elf').read_bytes()
    physical={cue:struct.unpack('<H',elf_bytes(source_elf,0x14673e+4*cue,2))[0] for cue in music}
    resource_dir=output/'source-resources'
    extract(ROOT/'work/disc-image/radiata-stories.iso',resource_dir,set(physical.values())|{188})
    converter=ROOT/'work/native-host-20261101/build/Release/radiata_export_media.exe'
    rows,audio_sources=[],[]
    for cue,resource in sorted(physical.items()):
        original=resource_dir/f'file-{resource:04d}.bin'
        logical=f'Audio/Music/{component.capitalize()}/track-{cue:03d}.wav'
        path=output/logical
        path.parent.mkdir(parents=True,exist_ok=True)
        subprocess.run([str(converter),'story-music',str(original),str(path)],
                       check=True,creationflags=subprocess.CREATE_NO_WINDOW)
        files.append(logical)
        rows.append(f'0 {cue} "{logical}"')
        audio_sources.append(dict(kind='music',cue=cue,physical_resource=resource,source_sha256=digest(original.read_bytes())))
    effect_data=(resource_dir/'file-0188.bin').read_bytes()
    descriptor=member(index,31)
    for bank,cue in sorted(effects):
        if bank not in maps:
            chunk=member(effect_data,keyed_slot(descriptor,bank),descriptor)
            pcm,info=render(chunk,csm,cue,banked=True)
        else:
            chunk=maps[bank]['audio']
            pcm,info=render(chunk,csm,cue,banked=True,controlled=True)
            require('loop_start' in info,'Map ambience must own a verified loop')
        payload=pcm.tobytes()
        fmt=b'fmt '+struct.pack('<IHHIIHH',16,1,2,48000,192000,4,16)
        smpl=b''
        if 'loop_start' in info:
            smpl=b'smpl'+struct.pack('<16I',60,0,0,20833,60,0,0,0,1,0,0,0,info['loop_start'],len(pcm)-1,0,0)
        body=b'WAVE'+fmt+smpl+b'data'+struct.pack('<I',len(payload))+payload
        logical=f'Audio/Effects/{component.capitalize()}/bank-{bank}/cue-{cue:03d}.wav'
        write(logical,b'RIFF'+struct.pack('<I',len(body))+body)
        rows.append(f'{bank} {cue} "{logical}"')
        audio_sources.append(dict(kind='effect',bank=bank,cue=cue,frames=len(pcm),render=info,source_sha256=digest(chunk)))
    write(f'Config/{component}-audio.txt',(f'RADIATA_SCENE_AUDIO_V1 {len(music)} {len(effects)}\n'+'\n'.join(rows)+'\n').encode())
    require(sum((output/name).stat().st_size for name in files if name.startswith(('Audio/Effects/','Audio/Music/')))<256*1024**2,
            'Resident audio budget exceeded')
    report=dict(format='radiata.native-event-dialogue-component.v1',event_file=event_file,event=event,voice_bases=bases,
                files=files,pages=len(extension),speaker_bindings=len(bindings),voices=len(voices),sources=sources,
                audio_sources=audio_sources,source_event_sha256=digest(evd),unresolved=[],
                hashes={logical:digest((output/logical).read_bytes()) for logical in files})
    audit('manifest.json',report)
    print('Complete',len(files),'files,',len(music),'music,',len(effects),'effects',flush=True)
    return report
