"""Convert field contact flashes and item discovery into native effect clips."""
import argparse
from copy import deepcopy
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from export_native_field_kick import ROOT, SAVE, TASK, NEWGAME, map_events, read
from extract_radiata_assets import fis
from extract_radiata_resources import character_resource_id, extract as extract_files
from story_event_reader import inventory
from native_actor_assets import bind_clip, character_component, event_bank
from native_asset_layout import original_rgba, rgba_to_png
from native_motion_requests import transition_policies
from native_scene_assets import bind_particle_space, bind_world_particles, compile_scene, extract, require
from radiata_archive import member, unpack_asset


WORK=ROOT/'work/native-fixes-20261213'
DECODER=ROOT/'work/native-assets-20261030/tools-build/Release/radiata_fis_decode.exe'
ACTOR=4013
PREFIX='field/kick'


def carry_tints(initial,clip):
    """Keep fixed prop colors across activation clips that key only transforms."""
    current={t['node']:t for t in clip['tracks']}
    available={n['name'] for n in clip['nodes']}
    count=0
    for track in initial['tracks']:
        for channel in track['channels']:
            if channel['property']!='color':continue
            node=track['node']
            require(node in available,'Unmatched field prop tint')
            if node in current and any(c['property']=='color' for c in current[node]['channels']):continue
            keys=channel['keys']
            require(keys and all(k['value']==keys[0]['value'] for k in keys)
                    and all(not any(k['outgoing']) for k in keys[:-1])
                    and all(not any(k['incoming']) for k in keys[1:]),'Changing prop tint is not a bind color')
            if node not in current:
                current[node]=dict(node=node,channels=[])
                clip['tracks'].append(current[node])
            tint=deepcopy(channel)
            tint.update(keys=tint['keys'][:1],transition=0)
            current[node]['channels'].append(tint)
            count+=1
    return count


def flag_tints(maps,out):
    # Map 163, event 101: idle (1) sets material colors before ignition
    # (2) and its looping follow-up (3). A fresh native clip starts with
    # the mesh defaults, so compile the persistent colors into those clips.
    pack=TASK/'actors/flag'
    cast=pack/'cast-cyclic'
    manifest=read(cast/'manifest.json')
    rows={m['clip']:m for m in manifest['motions']}
    require(set(rows)=={1,2,3},'Unexpected save flag animation set')
    actor,model,bank_id=(rows[1][key] for key in ('actor','model','bank_code'))
    require(all((r['actor'],r['model'],r['bank_code'])==(actor,model,bank_id) for r in rows.values()),
            'Inconsistent save flag bindings')
    tasks=unpack_asset(member((TASK/'map/resources/file-0369.bin').read_bytes(),2))
    sequence=[r['operands'][2] for r in inventory(member(tasks,101))['instructions']
              if r['opcode']==0x23 and r['operands'][0]==actor]
    require(sequence==[0x4000001,0x4000002,0x4000003,0x4000001],'Changed prop activation order')
    key=f'actor-{actor:05d}-model-{model:02d}'
    base=read(cast/f'{key}.json')
    source=unpack_asset(member((pack/f'cast-extracted/resolved/{key}.bin').read_bytes(),1))
    index=(NEWGAME/'system-resources/file-0005.bin').read_bytes()
    resource=character_resource_id(actor&65535)
    raw=(pack/f'resources/file-{resource:04d}.bin').read_bytes()
    bank=event_bank(raw,index,actor&65535,bank_id)
    def decode(i):
        c=bind_clip(base,unpack_asset(member(bank,2*i)),allow_incomplete=True,source_model=source)
        c.update(meshes=[],emitters=[],motion_only=True)
        for n in c['nodes']:n['mesh']=''
        transition_policies(c)
        require(compile_scene(c)==(cast/rows[i]['path']).read_bytes(),'Save flag clip parity failed')
        return c
    initial=decode(1)
    files=[]
    for i in [2,3]:
        logical=f'Scenes/Trainee/Motions/actor-{actor:04d}/model-{model:02d}/event-{bank_id:04x}-{i:03d}.rmotion'
        clip=decode(i)
        require(compile_scene(clip)==(maps/'stage'/logical).read_bytes(),'Stale field prop motion')
        require(carry_tints(initial,clip)==3,'Missing prop material bindings')
        data=compile_scene(clip)
        require(carry_tints(initial,clip)==0 and compile_scene(clip)==data,'Unstable prop material inheritance')
        dest=out/logical
        dest.parent.mkdir(parents=True,exist_ok=True)
        require(not dest.exists() or dest.stat().st_nlink==1,'Shared staged motion')
        dest.write_bytes(data)
        files.append(logical)
    (out/'manifest.json').write_text(json.dumps(dict(files=files),indent=2)+'\n')
    return files


def source_bindings(maps):
    bindings=read(maps/'stage/bindings.json')
    contacts=set();finds=set()
    for n in sorted(int(s) for s in bindings if s.isdigit()):
        name=f'resources/file-{n+206:04d}.bin'
        src=next(folder/name for folder in [TASK/'map',TASK/'map/adjacent',maps] if (folder/name).is_file())
        data=src.read_bytes()
        bank=unpack_asset(member(data,2))
        for event in map_events(data,n,bindings[str(n)],str):
            rows=inventory(member(bank,event['event']))['instructions']
            poses=[r['operands'] for r in rows if r['opcode']==0x30 and r['flags']==0x33]
            require(len(poses)==1+bool(event['closing']),'Missing contact position')
            for pose in poses:
                require(pose[:3]==[0x90fad,0,9900] and len(pose)==10,'Unsupported foot mount')
                socket=struct.pack('<4I',*pose[3:7]).split(b'\0')[0].decode('ascii')
                contacts.add((bindings['1:3'][socket],struct.unpack('<3f',struct.pack('<3I',*pose[7:]))))
            motions=[r['operands'] for r in rows if r['opcode']==0x23 and r['flags']==1]
            require(motions.count([0x90fad,7,0x4000001])==len(poses),'Changed contact motion')
            if not event['flag']:continue
            mount,=[r['operands'] for r in rows if r['opcode']==0x30 and r['flags']==0x31]
            require(mount[:3]==[9953,0,9900] and len(mount)==6,'Unsupported item mount')
            finds.add(('Actor/1:0',struct.unpack('<3f',struct.pack('<3I',*mount[3:]))))
            play,=[i for i,r in enumerate(rows) if r['opcode']==0x23 and r['operands']==[9953,1,0x4000004]]
            require(rows[play+1]['opcode']==3 and rows[play+1]['operands']==[0x10006,9953],
                    'Missing wait for item effect')
    contact,=contacts
    find,=finds
    return contact,find


def birth_tracks(clip):
    # Reserved effect-local control lanes 0:2 = birth XYZ, 3 = radial
    # velocity. Preserve the source Hermite even between integer ticks.
    rows=clip['unresolved']['actor_animation']
    require(len(rows)==2 and all(r.get('node')=='P_lstar' for r in rows),'Unexpected field effect controls')
    track,=[t for t in clip['tracks'] if t['node']=='P_lstar@7']
    require(not any(c['property']=='control' for c in track['channels']),'Occupied field effect controls')
    controls={r['channel']['source_type']:r['channel'] for r in rows}
    require(set(controls)=={0x60,0x74},'Unknown particle birth property')
    for kind,c in controls.items():
        require(not c['source_flags']&65535 and not c['source_binding_flags'],'Unknown birth policy')
        data=bytes.fromhex(c['source_payload'])
        values=list(struct.iter_unpack('<12f' if kind==0x60 else '<4f',data))
        require(len(values)==c['source_key_count'],'Unexpected particle birth stride')
        for axis in (range(3) if kind==0x60 else [3]):
            keys=[]
            for r in values:
                time,value,incoming,outgoing=(r[3],r[axis],r[4+axis],r[8+axis]) if axis<3 else r
                keys.append(dict(time=time,value=[value],incoming=[incoming],outgoing=[outgoing]))
            require(keys[0]['time']==0 and keys[-1]['time']==clip['motion_duration'],
                    'Incomplete particle birth animation')
            track['channels'].append(dict(property='control',axis=axis,interpolation='hermite',
                                           before='clamp',after='clamp',keys=keys))


def native_clip(base,model,bank,number,textures):
    clip=bind_clip(base,unpack_asset(member(bank,2*number)),allow_incomplete=True,source_model=model)
    if number==4:
        birth_tracks(clip)
        selected=(0,5,6,7,8,9,10)
        clip['emitters']=[e for e in clip['emitters'] if e['node']=='P_lstar@7']
        require(len(clip['emitters'])==1,'Missing discovery particle system')
        bind_particle_space(clip['emitters'][0])
        # As in combat, the hidden draw plane is a transform parent only.
        clip['nodes'][6].update(mesh='',visible=True)
    else:
        require(number in (1,3) and not clip['unresolved']['actor_animation'],'Unsupported contact animation')
        selected=(0,2,3)
        clip['emitters']=[]
    rebase={index:i for i,index in enumerate(selected)}
    clip['nodes']=[clip['nodes'][i] for i in selected]
    for node in clip['nodes']:
        if node['parent']>=0:node['parent']=rebase[node['parent']]
    keep={node['name'] for node in clip['nodes']}
    mesh_ids={node['mesh'] for node in clip['nodes']}
    clip['meshes']=[m for m in clip['meshes'] if m['id'] in mesh_ids]
    clip['tracks']=[t for t in clip['tracks'] if t['node'] in keep]
    for entry in clip['emitters']+clip['meshes']:entry['texture']=textures[entry['texture']]
    for t in clip['tracks']:
        for c in t['channels']:
            if c['property'] in ('opacity','emission_rate'):
                require(c['keys'][-1]['value']==[0.],'Non-fading one-shot')
    return clip


def export(maps,resources,decoder,out):
    index=(NEWGAME/'system-resources/file-0005.bin').read_bytes()
    physical=character_resource_id(ACTOR)
    path=resources/f'file-{physical:04d}.bin'
    if not path.exists():extract_files(ROOT/'work/disc-image/radiata-stories.iso',resources,[physical])
    raw=path.read_bytes()
    bank=event_bank(raw,index,ACTOR,0x1401)
    model=unpack_asset(member(character_component(raw,index,ACTOR,0,1),1))
    contact,find=source_bindings(maps)
    files=[];bindings=[];textures={}
    def write(logical,content):
        target=out/logical
        target.parent.mkdir(parents=True,exist_ok=True)
        target.write_bytes(content)
        files.append(logical)
    catalog='Config/trainee-scene-textures.txt'
    rows=(maps/'stage'/catalog).read_text().splitlines()
    require(rows[0]=='RADIATA_TEXTURES_V2' and len(rows)==int(rows[1])+2,'Invalid field texture catalog')
    with tempfile.TemporaryDirectory(prefix='radiata-field-fx-') as tmp:
        directory=Path(tmp)
        source=directory/'model.fps'
        source.write_bytes(model)
        base=extract(source,asset_id=PREFIX,geometry_only=True)
        base['emitters'],gaps=bind_world_particles(model,base,PREFIX)
        require(all(g['node']=='P_hitl01@4' for g in gaps),'Unsupported pickup particle binding')
        for offset,label in ((0x300,'Flash'),(0x3780,'Stars')):
            packed,rgba,png=[directory/(label+ext) for ext in ('.fis','.rgba','.png')]
            size,=struct.unpack_from('<I',model,offset+4)
            data=model[offset:offset+size+16]
            info,_=fis(data,metadata_only=True)
            packed.write_bytes(data)
            subprocess.run([str(decoder),str(packed),str(rgba)],check=True,timeout=30)
            rgba_to_png(rgba,png,info['width'],info['height'])
            require(original_rgba(png)==rgba.read_bytes(),'Lossy field texture conversion')
            key=PREFIX+'/'+label.lower()
            textures[f'{PREFIX}/embedded-fis-{offset:08x}']=key
            logical=f'Textures/Trainee/Effects/{label}.png'
            write(logical,png.read_bytes())
            rows.append(f'{key} "{logical}" authored128')
    for number,label,binding in ((1,'Contact',contact),(4,'Find',find)):
        clip=native_clip(base,model,bank,number,textures)
        logical=f'Scenes/Trainee/Effects/{label}.rscene'
        write(logical,compile_scene(clip))
        facing=clip['nodes'][1]['name']
        require(facing.startswith('BillDummy'),'Missing camera-facing transform')
        mount,offset=binding
        binding=f'{label.lower()} "{logical}" "{mount}" "{facing}" {clip["motion_duration"]:g} '
        bindings.append(binding+' '.join(f'{v:.9g}' for v in offset))
    rows[1]=str(len(rows)-2)
    write(catalog,('\n'.join(rows)+'\n').encode())
    write('Config/field-effects.txt',('\n'.join([f'RADIATA_FIELD_EFFECTS_V1 {len(bindings)}',*bindings])+'\n').encode())
    (out/'manifest.json').write_text(json.dumps(dict(files=files,bindings=bindings,gaps=gaps),indent=2)+'\n')
    return bindings
