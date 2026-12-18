"""Offline battle actor event -> anchored RMF lines and resolved PCM voices.

The actor label directory resolves an already selected event, never its
eligibility. The damage/low-health owners decide whether to emit the event.
Only certified context-speaker pages and direct or actor-resident sound
blocks are exportable. Unsupported or missing blocks fail before publication.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import struct
import wave

from extract_native_pregame import render
from extract_radiata_resources import character_resource_id
from native_actor_assets import character_component
from native_dialogue_assets import alphabet,decode
from native_scene_assets import require
from radiata_archive import keyed_slot,member


def word(data,pos):
    require(0<=pos<=len(data)-4,'Truncated battle event')
    return struct.unpack_from('<I',data,pos)[0]


def labels(evd):
    """EVD word 2 points at the label count. Each entry is a word index."""
    require(evd[:4]==b'EVD\1' and word(evd,4)==0,'Unsupported battle event header')
    end=word(evd,8)*4
    count=word(evd,end)
    require(0<count<=4096 and end+4+count*4<=len(evd),'Malformed battle label directory')
    result={}
    last=8
    for i in range(count):
        pos=4*word(evd,end+4+i*4)
        require(last<pos<end,'Unordered or out-of-range battle label')
        control=word(evd,pos)
        require(control&0xff0000ff in (0x800000f0,0xf00000f0),'Invalid battle label')
        event=(control>>8)&65535
        require(event not in result,'Duplicate battle label')
        result[event]=pos
        last=pos
    return result,end


def resolve_event(evd,event):
    table,end=labels(evd)
    require(event in table and event>0,'Unbound battle event')
    pos=table[event]
    next_label=min([p for p in table.values() if p>pos]+[end])
    require(next_label>=pos+40 and not any(evd[pos+40:next_label]),'Unsupported battle event extent')
    label,say,page,play,selector,sound,volume,wait,ticks,stop=struct.unpack_from('<10I',evd,pos)
    require(label==0x800000f0+(event<<8) and say==0x80020189 and play==0x80400375 and
            selector in (0x003e0000,0x002f0000) and volume<=127 and sound<=65535 and wait==0x00000103 and
            ticks==4 and stop==0,'Unsupported battle speech event block')
    return dict(event=event,page=page,sound=sound,volume=volume,selector=selector>>16,
                label_offset=pos,script_wait=ticks)


def context_page(rmf,letters,actor,page,*,item_register=None):
    """Bind the context actor to speaker zero before calling the RMF decoder.

    No fabricated text. Its ordinary RMF decoder requires 1-based explicit
    references. Battle pages have no actor table and reference slot zero in
    their speaker/window tokens. Reject unfamiliar headers rather than
    accepting implicit speakers in unrelated pages.
    """
    require(len(rmf)>=24 and rmf[:4]==b'RMF1','Invalid battle message bank')
    version,glyph_bytes,end,count,glyph_end=struct.unpack_from('<5I',rmf,4)
    # A bank may carry local glyphs for other pages. Only the selected
    # page is decoded; decode() still rejects any local glyph on it.
    require(version==206 and glyph_end==end+glyph_bytes and glyph_end<=len(rmf) and
            (item_register is not None or glyph_bytes==0 and glyph_end==len(rmf)) and
            0<=page<count<=65536 and 24+count*4<=end,'Unsupported battle message bank')
    offsets=struct.unpack_from(f'<{count}I',rmf,24)+(end,)
    require(offsets[0]>=24+4*count and all(a%4==0 and b-a>=8 for a,b in zip(offsets,offsets[1:])),
            'Invalid battle message directory')
    a,b=offsets[page:page+2]
    part=bytearray(rmf[a:b])
    require(len(part)>=72 and word(part,4)==0 and word(part,14)==0x200e and word(part,50)==0x4e0e,
            'Expected unbound battle actor')
    struct.pack_into('<I',part,4,1)
    for at in (16,52):struct.pack_into('<H',part,at,1)
    part[8:8]=struct.pack('<HH',actor,0)
    size=28+len(part)
    single=b'RMF1'+struct.pack('<6I',206,0,size,1,size,28)+part
    tokens=decode(single,letters,item_register=item_register)['messages'][0]['tokens']
    ops=[t['op'] for t in tokens]
    require(13<=len(ops)<=19 and ops[:11]==['glyph_run','speaker','color','color','dimensions','text_style',
            'text_speed','anchor','name_window','text_speed','text'] and ops[11:-2]==['anchor','text']*((len(ops)-13)//2)
            and ops[-2:]==['wait','end'],'Unsupported battle typography')
    run,speaker,ink,shadow,dims,style,speed,anchor,window,reveal=tokens[:10]
    wait=tokens[-2]
    require(run['flags']==(2 if item_register is not None else 0) and
            speaker['mode']==ink['layer']==window['style']==window['name_id']==0 and
            shadow['layer']==style['value']==1 and shadow['rgba']==[0]*4 and speed['value']==3 and
            reveal['value']==0 and wait['policy']==2 and wait['source_duration']==65535,
            'Unsupported battle dialogue controls')
    lines=[]
    for pos in range(10,len(tokens)-2,2):
        text=tokens[pos]['text']
        if pos<len(tokens)-3:
            require(text.endswith('\n'),'Unexpected inline battle anchor')
            text=text[:-1]
        require(text and not any(ord(c)<32 for c in text),'Unsupported battle text control')
        lines.append(dict(text=text,xy=(anchor if pos==10 else tokens[pos-1])['position']))
    if item_register is not None:
        require(sum(run['text'].count('{item}') for run in lines)==1,'Missing or duplicate item name')
    return dict(lines=lines,q12=[dims['width_q12'],dims['height_q12']],
                rgba=ink['rgba'],wait=[wait['source_duration'],wait['policy']],window_y=window['y'])


def voice(data,tables,csm,bank,cue):
    # 2d8f50/2d8f78: selector 0x3e -> 30. 2d9018/2d9150: actor (not
    # variant) plus 10000*sound; clears the positional attachment. At
    # 2d92c4/2de464 signed -2 selects category 1. 2a90bc uses physical
    # 177 and cache slot 30 = resource 5 member 28. No program guessing.
    # Selector 0x2f instead uses 2d9118 -> 2de590 actor+10000;
    # 2de7cc category 0 maps to resource 178 / member 27 at 2a90a8.
    # Preserve this as a separate, actor-attached identity. Never resolve
    # a resident cue as the unrelated same-numbered direct voice.
    direct=bank==1
    key=cue if direct else bank
    descriptor=member(tables,28 if direct else 27)
    slot=keyed_slot(descriptor,key)
    seq=member(data,slot,descriptor)
    require(seq[:4]==b'SEQW' and (word(seq,32)!=0xffffffff)==direct,'Unexpected battle voice bank type')
    pcm,meta=render(seq,csm,0 if direct else cue,direct=direct,banked=True)
    require('loop_start' not in meta and 0<meta['frames']<=480000 and meta['peak']>0,'Invalid battle speech PCM')
    return pcm,dict(key=key,bank=bank,cue=cue,slot=slot,frames=meta['frames'],resource=177 if direct else 178,
                    sha256=hashlib.sha256(seq).hexdigest())


def export(resources,index,font,speech,csm,audio,output,actors,events,resident=None):
    require(not output.exists(),'Require a fresh export directory')
    require(actors and len(set(actors))==len(actors) and events and len(set(events))==len(events),
            'Duplicate/empty battle selector')
    tables=index.read_bytes();letters=alphabet(font.read_bytes())
    direct_data=speech.read_bytes();resident_data=resident.read_bytes() if resident else None
    csm_data=csm.read_bytes()
    base=audio.read_text(encoding='utf8').splitlines()
    name,m,n=base[0].split();music,effects=int(m),int(n)
    require(name=='RADIATA_SCENE_AUDIO_V1' and len(base)==1+music+effects,'Invalid battle audio catalog')
    keys={tuple(map(int,shlex.split(row)[:2])) for row in base[music+1:]}
    require(len(keys)==effects,'Duplicate battle effect')
    rows=[];clips={};audit=[]
    for actor in sorted(actors):
        raw=(resources/f'file-{character_resource_id(actor):04}.bin').read_bytes()
        bundle=character_component(raw,tables,actor,7,20)
        rmf=member(bundle,1);evd=member(bundle,4)
        for event in sorted(events):
            block=resolve_event(evd,event)
            line=context_page(rmf,letters,actor,block['page'])
            direct=block['selector']==0x3e
            bank,cue=key=(1,block['sound']*10000+actor) if direct else (10000+actor,block['sound'])
            require(key not in keys,'Speech effect collision')
            if key not in clips:
                data=direct_data if direct else resident_data
                require(data,'Actor sound bank 178 required for resident speech')
                clips[key]=voice(data,tables,csm_data,bank,cue)
            kind='cue' if direct else 'resident'
            logical=f'Audio/Voice/Combat/actor-{actor:04}/{kind}-{block["sound"]:03}.wav'
            clips[key][1]['path']=logical
            args=[actor,event,block['page'],*line['q12'],*line['rgba'],*line['wait'],bank,cue,
                  block['volume'],line['window_y'],len(line['lines'])]
            for run in line['lines']:
                args.extend([*run['xy'],json.dumps(run['text'],ensure_ascii=False)])
            rows.append(' '.join(map(str,args))+' '+json.dumps(logical))
            audit.append(dict(actor=actor,bank=bank,cue=cue,**block,**line))
    output.mkdir(parents=True)
    files=[]
    for (bank,cue),(pcm,meta) in sorted(clips.items()):
        logical=meta['path'];dest=output/logical;dest.parent.mkdir(parents=True,exist_ok=True)
        with wave.open(str(dest),'wb') as w:
            w.setnchannels(2);w.setsampwidth(2);w.setframerate(48000);w.writeframes(pcm.tobytes())
        files.append(logical)
        base.append(f'{bank} {cue} "{logical}"')
    base[0]=f'{name} {music} {effects+len(clips)}'
    (output/'Config').mkdir()
    for logical,lines in [('Config/combat-audio.txt',base),('Config/combat-speech.txt',[f'RADIATA_COMBAT_SPEECH_V2 {len(rows)}']+rows)]:
        (output/logical).write_text('\n'.join(lines)+'\n',encoding='utf8')
        files.append(logical)
    report=dict(format='radiata.native-combat-speech.v2',files=files,bindings=audit,
                clips=[meta for _,meta in clips.values()],scope='Actor-selected response blocks only, no trigger simulation')
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    return report
