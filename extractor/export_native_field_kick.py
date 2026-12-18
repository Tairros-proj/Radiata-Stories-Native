"""Compile kick contacts, object responses, loot and related field motions.

Only the native files listed in the stage manifest ship. No map IDs, actor
addresses, EVD words or disc offsets are interpreted by the game as code.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import struct
import unicodedata
import wave

from export_native_field_mesh import export as mesh_data
from export_native_field_scene import ROOT, TASK, read
from extract_radiata_resources import extract
from story_event_reader import inventory
from native_actor_assets import bind_clip, event_bank
from native_motion_graphs import source_tables
from native_motion_requests import transition_policies
from native_scene_assets import animation, compile_scene, require
from radiata_archive import member, unpack_asset

SAVE=ROOT/'work/native-save-20261213'
NEWGAME=ROOT/'work/native-newgame-20261101'
JACK=TASK/'actors/all'
q=json.dumps


def label(data, alphabet):
    result=[]
    for word, in struct.iter_unpack('<H',data):
        if not word:
            return ''.join(result).replace('\u2019',"'")
        if word==1:
            result.append(' ')
            continue
        index=(word&255)-16+(word>>8)*240
        require(word&255>=16 and index<len(alphabet),'Unsupported field message glyph')
        result.append(alphabet[index])
    raise ValueError('Unterminated field label')


def item_text(resources, index, *, disc=None):
    items=unpack_asset(disc.resource(24) if disc else (resources/'file-0024.bin').read_bytes())
    require(len(items)==1024*42,'Changed item-name table')
    codes=unpack_asset(member(disc.resource(26) if disc else (NEWGAME/'resources/file-0026.bin').read_bytes(),10))
    alphabet=[unicodedata.normalize('NFKC',codes[i:i+2].decode('cp932')) for i in range(0,len(codes),2)]
    common=unpack_asset(member(disc.resource(204) if disc else (NEWGAME/'text-resources/file-0204.bin').read_bytes(),7,member(index,1)))
    def text(row):
        start,end=struct.unpack_from('<II',common,24+4*row)
        require(common[:4]==b'RMF1' and not any(common[start+4:start+8]),'Expected simple prompt')
        return label(common[start+8:end],alphabet)
    def name(item):
        if not item:return 'Dagol'
        require(0<item<1024,'Unknown item')
        return label(items[item*42:item*42+42],alphabet)
    return name,text(23),text(42)


def reward(rows):
    grants=[r['operands'] for r in rows if r['opcode']==0x1b and r['flags']==1]
    require(not any(r['opcode']==0x19 for r in rows),'Unsupported direct inventory change')
    if not grants:return (0,0,0)
    grant,=grants
    if grant[0]==0x70018:
        _,spec=grant
        item,amount=spec&65535,spec>>16
        require(item>0,'Invalid item grant')
    else:
        require(grant[:2]==[0x7000a,1],'Unsupported currency grant')
        _,_,amount=grant
        item=0
    flags={r['operands'][0] for r in rows if r['opcode']==0x10 and r['flags']==1}
    flag,={v&65535 for v in flags}
    # Treasury chest clears the acquisition bit only when the transfer
    # failed (1009 == -1) before playing its close clip. The native award
    # commits after the capacity check, so no explicit rollback is needed.
    if flag in flags:
        i,=[n for n,r in enumerate(rows) if r['opcode']==0x10 and r['flags']==1 and r['operands']==[flag]]
        require(rows[i-1]['opcode']==5 and rows[i-1]['operands']==[1009,0xffffffff]
                and rows[i+1]['opcode']==0x45 and rows[i+1]['operands'][-2:]==[0x42200000,0x42480000],
                'Unknown acquisition rollback')
        flags.remove(flag)
    require(amount>0 and flag and flags=={0x20000|flag,0x30000|flag},'Unresolved acquisition flags')
    require(any(r['opcode']==2 and r['operands'][1:]==[0x60010000|flag,1] for r in rows),
            'Missing source already-looted predicate')
    # These rooms use the guaranteed 100/100 family only. Never promote
    # a chance, a conditional award, or an unknown grant to certain loot.
    require([r['operands'] for r in rows if r['opcode']==0x14 and r['operands'][0]==0xf15]
            ==[[0xf15,1000,100]],'Unresolved random bound')
    require(any(r['opcode']==2 and r['operands']==[0x82000004,0x600003e8,100] for r in rows),
            'Unresolved chance threshold')
    return flag,item,amount


def reactions(rows, bindings):
    phases=[]
    for row in rows:
        op,w=row['opcode'],row['operands']
        if op==0x83:
            require(w==[0xa00c8],'Unknown kick response')
            phases.append([])
        if op==0x45:
            require(len(w)==7 and row['flags']==11 and w[0]==16 and phases,'Unknown object animation')
            name=struct.pack('<4I',*w[1:5]).split(b'\0',1)[0].decode('ascii')
            first,last=struct.unpack('<ff',struct.pack('<II',*w[-2:]))
            require((first,last) in [(1,2),(2,3)],'Unresolved object animation markers')
            phases[-1].append((bindings[name],int(first),int(last)))
    require(len(phases) in (1,2) and all(phases),'Unknown kick phase count')
    if len(phases)==2:
        require(any(r['opcode']==2 and r['operands']==[0x02fffffb,1102,0] for r in rows),
                'Unknown follow-up condition')
    return phases[0],phases[1] if len(phases)>1 else []


def map_events(data, map_id, bindings, name):
    bank=unpack_asset(member(data,2))
    faces=defaultdict(list)
    for line in mesh_data(data,map_id).decode().splitlines():
        fields=line.split()
        if len(fields)==11 and fields[0]=='1' and 200<=int(fields[1])<298:
            faces[int(fields[1])].append(' '.join(fields[2:]))
    # Source event order is significant where two footprints share an edge.
    for event,triangles in faces.items():
        rows=inventory(member(bank,event))['instructions']
        require(any(r['opcode']==0x30 and r['flags']==0x33 and
                    struct.pack('<4I',*r['operands'][3:7]).rstrip(b'\0')==b'FootBox_R1'
                    for r in rows),'Not a verified kick event')
        opening,closing=reactions(rows,bindings)
        flag,item,quantity=reward(rows)
        title=name(item) if flag else ''
        yield dict(map=map_id,event=event,faces=triangles,opening=opening,closing=closing,
                   flag=flag,item=item,quantity=quantity,title=title)


def position_axes(axes, rest):
    """Pack independently keyed scalar translations as exact vector cubics."""
    times=sorted({row[0] for rows in axes.values() for row in rows})
    keys=[dict(time=t,value=list(rest),incoming=[0.]*3,outgoing=[0.]*3) for t in times]
    for axis,rows in axes.items():
        # Split each source Hermite at the union of the three time grids.
        # Tangents measure displacement per segment, not per second.
        for left,right in zip(keys,keys[1:]):
            lo,hi=left['time'],right['time']
            if lo>=rows[-1][0] or hi<=rows[0][0]:
                left['value'][axis]=right['value'][axis]=rows[-1 if lo>=rows[-1][0] else 0][1]
                continue
            a,b=next((a,b) for a,b in zip(rows,rows[1:]) if a[0]<=lo and b[0]>=hi)
            span=b[0]-a[0]
            delta=b[1]-a[1]
            c1=a[3]
            c2=3*delta-2*c1-b[2]
            c3=c1+b[2]-2*delta
            for key,side in ((left,'outgoing'),(right,'incoming')):
                u=(key['time']-a[0])/span
                key['value'][axis]=a[1]+u*(c1+u*(c2+u*c3))
                key[side][axis]=(c1+u*(2*c2+3*c3*u))*(hi-lo)/span
    return keys


def reaction_curves(track,node):
    """Recover only omitted local transforms of a forward, marked prop clip."""
    result=[]
    axes={}
    def curve(prop,keys):
        require(len(keys)>1 and all(a['time']<b['time'] for a,b in zip(keys,keys[1:])),
                'Invalid field reaction times')
        result.append(dict(property=prop,keys=keys,axis=0,before='clamp',after='clamp',
                           interpolation='slerp-hermite' if prop=='quaternion' else 'hermite'))
    for c in track['channels']:
        if 'source_payload' not in c:continue
        kind=c['source_type']
        flags=c['source_flags']
        require(kind in (1,2,5,11) and not c['source_binding_flags'] and not flags&65535,
                'Unknown reaction curve family')
        rows=[list(r) for r in struct.iter_unpack({1:'<4f',2:'<12f',5:'<8f',11:'<4f'}[kind],
                                                   bytes.fromhex(c['source_payload']))]
        require(len(rows)==c['source_key_count'] and len(rows)>1,'Unexpected field track size')
        if kind==11:
            axis=(flags>>16)&255
            require(flags>>24==3 and axis<3 and axis not in axes and
                    all(a[0]<b[0] for a,b in zip(rows,rows[1:])),'Invalid translation axis')
            axes[axis]=rows
        elif kind==1:
            # 0x1d4d00, 0x1d3370..3484: XYZ + time; two-point linear
            # interpolation. Matching segment displacements preserve that
            # line exactly in the native cubic representation.
            require(flags==0,'Unexpected linear position flags')
            keys=[dict(time=r[3],value=r[:3],incoming=[0.]*3,outgoing=[0.]*3) for r in rows]
            for a,b in zip(keys,keys[1:]):
                a['outgoing']=b['incoming']=[y-x for x,y in zip(a['value'],b['value'])]
            curve('position',keys)
        else:
            # Cached forward search (quaternion 0x21e308..3c4) consumes
            # the first run until its end time, then scans later runs at
            # the same time. Never sort or average alternate interior keys.
            # Keep the first interpolation and only a verified extension
            # from the final run, excluding unused NaN endpoint tangents.
            time=0 if kind==5 else 3
            cuts=[0]+[i for i in range(1,len(rows)) if rows[i][time]<=rows[i-1][time]]+[len(rows)]
            require(len(cuts)==4 and all(rows[i][time]==0 for i in cuts[:-1]),
                    'Unknown segmented field reaction')
            first=rows[:cuts[1]]
            last=rows[cuts[-2]:]
            require(len(last)>=len(first)>1 and rows[cuts[2]-1][time]==last[-1][time],
                    'Unexpected tail in segmented field reaction')
            if kind==5:
                require(flags==0x1000000 and first[0][2:]==last[0][2:] and
                        first[1:-1]==last[1:len(first)-1] and first[-1][:2]==last[len(first)-1][:2]
                        and first[-1][3:]==last[len(first)-1][3:],'Ambiguous field quaternion')
                require(all(r[3]==0 and abs(sum(x*x for x in r[4:])-1)<.001 for r in last),
                        'Invalid field orientation')
                curve('quaternion',[dict(time=r[0],value=r[4:],incoming=r[1] if i else 0.,
                                         outgoing=r[2] if i+1<len(last) else 0.) for i,r in enumerate(last)])
            else:
                require(flags==0 and len(first)==len(last) and first[:-1]==last[:-1] and
                        first[-1][:8]==last[-1][:8],'Ambiguous segmented position')
                curve('position',[dict(time=r[3],value=r[:3],incoming=r[4:7],outgoing=r[8:11]) for r in first])
    if axes:curve('position',position_axes(axes,node['position']))
    for channel in result:
        prop='rotation' if channel['property']=='quaternion' else 'position'
        require(max(abs(a-b) for a,b in zip(channel['keys'][0]['value'],node[prop]))<.001,
                'Kick would displace a resting prop: '+node['name'])
    return result


def map_reactions(data,directory,map_id,bindings,events):
    targets={node for e in events for node,_,_ in e['opening']+e['closing']}
    if not targets:return
    tracks=animation(unpack_asset(member(data,4)),retain_unsupported=True)
    base=read(directory/f'native-backgrounds/map-{map_id:04d}.json')
    for target in sorted(targets):
        name,=[name for name,path in bindings.items() if path==target]
        node,=[n for n in base['nodes'] if n.get('source_name',n['name'])==name]
        source,=[t for t in tracks if t['node']==name]
        current,=[t for t in base['tracks'] if t['node']==node['name']]
        existing={c['property'] for c in current['channels']}
        curves=[c for c in reaction_curves(source,node) if c['property'] not in existing]
        require('control' in existing and (existing|{c['property'] for c in curves})&
                {'position','rotation','quaternion'},'Marker without prop motion: '+target)
        if curves:
            yield dict(node,name=target,parent=-1,mesh=''),dict(node=target,channels=curves)


def write_reactions(reactions,write):
    nodes,tracks=zip(*reactions)
    scene=dict(format='radiata-native-scene-v1',ticks_per_second=60,motion_only=True,
               nodes=nodes,tracks=tracks,meshes=[],emitters=[])
    write('Scenes/Trainee/Motions/field-reactions.rmotion',compile_scene(scene))


def kick_motion(resources, index, jack, *, disc=None):
    # The field handler requests state 4; source tables select base clip 8.
    # Its paired motion events gate contacts at authored ticks 3 and 7.
    overlay=unpack_asset(disc.resource(28) if disc else (resources/'file-0028.bin').read_bytes())
    base,=struct.unpack_from('<I',overlay,8)
    word=lambda addr:struct.unpack_from('<I',overlay,addr-base)[0]
    require(word(0x388a70)==0x24050004 and word(0x388a80)==0x24080006
            and word(0x388190)==0x24040008,'Unexpected kick motion dispatch')
    require(word(0x386934)==0x3c02425c,'Unexpected forward probe distance')
    reach,=struct.unpack('<f',struct.pack('<I',(word(0x386934)&65535)<<16))
    tables=source_tables(disc.elf() if disc else (ROOT/'analysis/transition-loaded-memory.elf').read_bytes())
    clip,flags,blend=tables['rows'][1]['actions'][3]
    require((clip,flags,blend)==(8,1,6),'Unexpected field kick transition')
    evd=member(event_bank(jack,index,1,0x403),2*clip+1)
    cues=struct.unpack_from('<6I',evd,12)
    require(evd[:4]==b'EVD\x01' and cues==(0xb00003f0,0x808700a0,0x300003f0,
            0xb00007f0,0x800700a0,0x300007f0),'Unknown kick contact events')
    # Miss and hit use distinct, game-authored common effects. For the
    # starting chapter the alternate equipment selector (flags 888:889)
    # is clear; both actor contacts and object scripts use cue 50.
    require(word(0x3882d4)==0x24060033 and word(0x3882e0)==0x240a0030 and
            word(0x388f58)==0x24060032 and word(0x388f8c)==0x240a0030,
            'Changed field kick sound dispatcher')
    swing=word(0x3882d4)&65535
    contact=word(0x388f58)&65535
    return f'cast/1/3/base/{clip}',blend,(cues[0]>>8)&65535,(cues[3]>>8)&65535,reach,swing,contact


def kick_audio(maps, output, effects):
    from extract_native_pregame import render
    root=ROOT/'work/native-assets-20261030/extracted-v6/resources'
    bank=(root/'file-0003/source.opaque').read_bytes()
    csm=(root/'file-0001/decoded-0005/source.opaque').read_bytes()
    catalog='Config/trainee-audio.txt'
    lines=(maps/'stage'/catalog).read_text().splitlines()
    tag,music,n=lines[0].split()
    require(tag=='RADIATA_SCENE_AUDIO_V1' and len(lines)==1+int(music)+int(n),'Invalid field audio catalog')
    files=[];reports=[]
    for cue in effects:
        require(not any(row.startswith(f'0 {cue} ') for row in lines[1+int(music):]),'Duplicate common effect')
        pcm,report=render(bank,csm,cue,banked=True,controlled=True)
        require('loop_start' not in report and len(pcm)<48000,'Expected one-shot kick cue')
        reports.append(report)
        logical=f'Audio/Effects/Trainee/bank-000/cue-{cue:03d}.wav'
        destination=output/logical
        destination.parent.mkdir(exist_ok=True,parents=True)
        with wave.open(str(destination),'wb') as stream:
            stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(48000)
            stream.writeframes(pcm.tobytes())
        files.append(logical)
        lines.append(f'0 {cue} {q(logical)}')
    for cue,label in enumerate(('move','confirm','invalid')):
        lines.append(f'0 {cue} "Audio/Effects/menu-{label}.wav"')
    lines[0]=f'{tag} {music} {int(n)+len(files)+3}'
    (output/'Config').mkdir(exist_ok=True)
    (output/catalog).write_text('\n'.join(lines)+'\n')
    (output/'manifest.json').write_text(q(dict(files=files+[catalog],clips=reports),indent=2)+'\n')


def rest_motions(index, jack, write):
    script=unpack_asset(member((NEWGAME/'resources/file-0186.bin').read_bytes(),800,member(index,0)))
    rows=inventory(member(unpack_asset(member(script,5)),0))['instructions']
    expected={2016:[1,0x21,0x10103,0x11449],2192:[1,7,0x4000001,0x41400000],
              2212:[1,6,0x4000002,0xffffffff],5796:[1,7,0x4000003,0x41400000]}
    require({r['byte_offset']:r['operands'] for r in rows if r['byte_offset'] in expected}==expected,
            'Changed field sleep branch')
    bank=event_bank(jack,index,1,0x1449)
    actor=read(JACK/'cast-cyclic2/actor-00001-model-03.json')
    model=unpack_asset(member((JACK/'cast-extracted/resolved/actor-00001-model-03.bin').read_bytes(),1))
    lines=['RADIATA_MOTIONS_V3','3']
    report=[]
    for i in [1,2,3]:
        clip=bind_clip(actor,unpack_asset(member(bank,2*i)),allow_incomplete=True,source_model=model)
        unresolved=clip['unresolved']['actor_animation']
        require(not any('track' in gap for gap in unresolved),'Unresolved field sleep bone')
        report.append(dict(clip=i,duration=clip['motion_duration'],unresolved=[
            [x['reason'],x.get('channel',{}).get('property')] for x in unresolved]))
        clip.update(meshes=[],emitters=[],motion_only=True)
        for node in clip['nodes']:node['mesh']=''
        transition_policies(clip)
        logical=f'Scenes/Trainee/Motions/actor-0001/model-03/event-1449-{i:03d}.rmotion'
        write(logical,compile_scene(clip))
        lines.append(f'"cast/1/3/event-1449/{i}" "Actor/1:0" "{logical}" "MoveBox@1" "Actor/1:0/Model/3"')
    write('Config/field-extra-motions.txt',('\n'.join(lines)+'\n').encode())
    return report


def kick_catalog(events, motion_data, obtained, full):
    motion,blend,first,last,reach,swing,contact=motion_data
    lines=[f'RADIATA_FIELD_KICKS_V2 {len(events)} {q(motion)} {blend} {first} {last} {reach} {q(obtained)} {q(full)} {swing} {contact}']
    for e in events:
        a,b,faces=e['opening'],e['closing'],e['faces']
        lines.append(f"{e['map']} {e['event']} {e['flag']} {e['item']} {e['quantity']} {q(e['title'])} {len(faces)} {len(a)} {len(b)}")
        lines.extend(f'{q(node)} {start} {end}' for node,start,end in a+b)
        lines.extend(faces)
    return ('\n'.join(lines)+'\n').encode('ascii')


def export(maps,work,reactions_only=None):
    source=work/'source'
    if not source.exists():extract(ROOT/'work/disc-image/radiata-stories.iso',source,[24,28])
    index=(NEWGAME/'system-resources/file-0005.bin').read_bytes()
    jack=(JACK/'resources/file-1207.bin').read_bytes()
    name,obtained,full=item_text(source,index)
    bindings=read(maps/'stage/bindings.json')
    events=[];curves=[]
    for map_id in sorted(int(k) for k in bindings if k.isdigit()):
        filename=f'resources/file-{map_id+206:04d}.bin'
        directory=next(d for d in [TASK/'map',TASK/'map/adjacent',maps] if (d/filename).is_file())
        data=(directory/filename).read_bytes()
        local=list(map_events(data,map_id,bindings[str(map_id)],name))
        events.extend(local)
        curves.extend(map_reactions(data,directory,map_id,bindings[str(map_id)],local))
    files=[]
    stage=reactions_only or work/'stage'
    def write(path,content):
        dest=stage/path
        dest.parent.mkdir(parents=True,exist_ok=True)
        dest.write_bytes(content)
        files.append(path)
    write_reactions(curves,write)
    if reactions_only:
        (stage/'manifest.json').write_text(q(dict(files=files),indent=2)+'\n')
        print(len(curves),'prop nodes;',sum(len(t['channels']) for _,t in curves),'restored curves')
        return events
    motion_data=kick_motion(source,index,jack)
    kick_audio(maps,work/'audio',list(motion_data[-2:]))
    rest=rest_motions(index,jack,write)
    write('Config/field-kicks.txt',kick_catalog(events,motion_data,obtained,full))
    (work/'stage/manifest.json').write_text(q(dict(files=files),indent=2)+'\n')
    (work/'audit.json').write_text(q(dict(events=events,rest=rest),indent=2)+'\n')
    return events
