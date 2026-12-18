"""Link field greeting/kick requests to their original short spoken cues."""
import hashlib,json,shlex,wave
from export_native_field_audio import WORK,SAMPLES,OUT as BASE
from extract_native_pregame import render
from extract_radiata_resources import extract
from field_event_reader import ROOT,INDEX,commands,source
from export_native_field_talk import rows
from native_scene_assets import require
from radiata_archive import keyed_slot,member

OUT=WORK/'field-vocals'

def requests():
    # Op 75: 0x3D & 31 = 29 (-3). 2de478 selects stream class 2,
    # 2a90d0 maps it to file 176 and cache entry 31 (member 29).
    # 2d8fd8 takes absolute keys. 2d9150 folds the speaker identity into
    # a local key for the :40 (current actor) and :41 (explicit actor) forms.
    def cue(path,entry,actor=0):
        op,f,w,=[(op,f,w) for pc,op,f,b,w in commands(source(path)) if pc==entry][0]
        require(op==0x75 and w[0]==0x3d0000 and w[2]==127,'Unrecognized field vocal command')
        if f==0:
            require(not actor and w[3:]==[64],'Unbound absolute vocal')
            return w[1]
        require(f in (0x40,0x41) and actor and (w[3:]==[] if f==0x40 else w[3:] in ([actor],[9900])),
                'Unbound actor vocal')
        return 10000*w[1]+actor
    for slot,talk,kick in [(8,0x28,0x28),(15,0x28,0x2c),(17,0x28,0x2c),(34,0xc,0xc)]:
        yield 106400+slot,cue(f'a/1064/{slot}/4',talk)
        yield 107400+slot,cue(f'a/1064/{slot}/5',kick)
    yield 10640,cue('a/1064/13/4',0x38)
    for step,at in enumerate((0x54,0x154,0x238)):
        yield 10641+step,cue('a/1064/13/5',at)
    yield 9602,cue('a/96/2/4',0x134,96)
    yield 29902,cue('a/299/2/4',0x118,299)
    yield 29918,cue('a/299/2/4',0x220,299)
    for notice in range(29903,29907):
        yield notice,cue('a/299/2/5',0x20,299)
    for group,slot in ((809,78),(809,12),(810,7)):
        yield 100*group+slot,cue(f'e/{group}/{slot}/0',0x78,1)
    # The room guard is a 1064 instance. This branch is not the Jack line.
    require(rows('e/809/10/0')[0x150]==(2,[0x82000005,1009,1064]),'Changed guard identity')
    yield 80910,cue('e/809/10/0',0x160)

def export():
    source_dir=WORK/'field-vocals-source'
    if not source_dir.exists():extract(ROOT/'work/disc-image/radiata-stories.iso',source_dir,[176])
    data=(source_dir/'file-0176.bin').read_bytes()
    index=member(INDEX,29)
    csm=(SAMPLES/'file-0001/decoded-0005/source.opaque').read_bytes()
    config='Config/trainee-audio.txt'
    lines=(BASE/config).read_text().splitlines()
    magic,music,effects=lines[0].split()
    require(magic=='RADIATA_SCENE_AUDIO_V1' and len(lines)==1+int(music)+int(effects),'Missing base catalog')
    require(all(int(shlex.split(row)[0])!=176 for row in lines[int(music)+1:]),'Field vocal bank already linked')
    notes=[];cache={}
    for notice,key in requests():
        if key not in cache:
            slot=keyed_slot(index,key)
            clip=member(data,slot,index)
            pcm,info=render(clip,csm,0,direct=True,banked=True)
            require('loop_start' not in info and info['peak']>0 and 0<len(pcm)<=480000,'Invalid field vocal')
            path=f'Audio/Voice/Field/cue-{key:06d}.wav'
            cache[key]=path
            dest=OUT/path
            require(not dest.exists() or dest.stat().st_nlink==1,'Field vocal shared with deployment')
            dest.parent.mkdir(parents=True,exist_ok=True)
            with wave.open(str(dest),'wb') as stream:
                stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(48000)
                stream.writeframes(pcm.tobytes())
            print(key,len(pcm),info['peak'])
        notes.append(dict(notice=notice,key=key))
        lines.append(f'176 {notice} "{cache[key]}"')
    require(len({r['notice'] for r in notes})==len(notes),'Duplicate field vocal')
    lines[0]=f'{magic} {music} {int(effects)+len(notes)}'
    (OUT/'Config').mkdir(exist_ok=True)
    require(not (OUT/config).exists() or (OUT/config).stat().st_nlink==1,'Audio catalog shared with deployment')
    (OUT/config).write_text('\n'.join(lines)+'\n')
    # Prior field catalog had the same locked event in the barracks only.
    # This door uses a different physical trigger, not a new text page.
    talk='Config/field-talk.txt'
    old=(ROOT/'work/native-save-20261213/dialogue'/talk).read_text().splitlines()
    tag,n,g=old[0].split()
    require(tag=='RADIATA_FIELD_TALK_V1' and len(old)==1+int(n)+int(g),'Invalid field talk')
    script=list(rows('m/384/100').values())
    require((6,[810]) in script and (4,[7]) in script and '210 4 81007' in old
            and not any(s.startswith('384 3 ') for s in old),'Unbound locked gate')
    old[0]=f'{tag} {n} {int(g)+1}'
    old.append('384 3 81007')
    require(not (OUT/talk).exists() or (OUT/talk).stat().st_nlink==1,'Talk catalog shared with deployment')
    (OUT/talk).write_text('\n'.join(old)+'\n')
    (OUT/'manifest.json').write_text(json.dumps(dict(files=[*cache.values(),config,talk],
        source=hashlib.sha256(data).hexdigest(),reports=notes),indent=2)+'\n')
