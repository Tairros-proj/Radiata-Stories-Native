"""Bounded offline RMF -> editable native dialogue data.

Source format research: scripts/THIRD_PARTY_ASSETS.txt, rmf_leaf.py. Original
glyph tables are supplied, not approximated with an English character offset.
Unknown controls are retained in the audit and prevent runtime publication.
The first runtime consumer exposes text/speaker/voice requests; original wait,
name-window and actor-expression behavior still requires event integration.
"""
import hashlib
import struct
import unicodedata
from native_scene_assets import require
from radiata_archive import member, unpack_asset


def alphabet(font):
    data=unpack_asset(member(font,10))
    require(0<len(data)<=32768 and len(data)%2==0,'Invalid font alphabet')
    return [unicodedata.normalize('NFKC',data[i:i+2].decode('cp932')) for i in range(0,len(data),2)]


def decode(data, letters, *, local_glyphs=None, item_register=None, buttons=()):
    require(24<=len(data)<=16*1024*1024 and data[:4]==b'RMF1','Invalid dialogue file')
    version,glyph_bytes,end,count,glyph_end=struct.unpack_from('<5I',data,4)
    require(version==206 and glyph_bytes==0 and glyph_end==end==len(data),'Unsupported dialogue glyph/layout data')
    require(0<count<=65536 and 24+count*4<=end,'Invalid dialogue table size')
    offsets=list(struct.unpack_from(f'<{count}I',data,24))+[end]
    require(offsets[0]>=24+count*4 and all(a%4==0 and b-a>=8 for a,b in zip(offsets,offsets[1:])),
            'Invalid/overlapping dialogue packets')
    messages=[];gaps=[]
    for message,(at,last) in enumerate(zip(offsets,offsets[1:])):
        budget,speaker_count=struct.unpack_from('<II',data,at)
        require(budget<=65536 and speaker_count<=10 and at+8+speaker_count*4<=last,'Invalid dialogue speaker table')
        speakers=[dict(character=char,variant=variant) for char,variant in struct.iter_unpack('<HH',data[at+8:at+8+speaker_count*4])]
        p=at+8+speaker_count*4;tokens=[];text='';glyphs=0;terminated=False
        def flush():
            nonlocal text
            if text:tokens.append(dict(op='text',text=text));text=''
        while p<last:
            require(p+2<=last,'Truncated dialogue token')
            start=p;word=struct.unpack_from('<H',data,p)[0];lo,hi=word&255,word>>8;p+=2
            if lo>=16:
                index=lo-16+(hi&63)*240
                # RMF-local tiles are bank-relative, not characters in
                # resource 26 or global controller symbols (0xc000).
                if hi&0xc0==0x80 and local_glyphs is not None:
                    require(index in local_glyphs,'Unknown embedded dialogue glyph')
                    text+=local_glyphs[index];glyphs+=1;continue
                if hi&0xc0==0xc0 and index in buttons:
                    flush()
                    tokens.append(dict(op='button',index=index))
                    glyphs+=1;continue
                require(not hi&0xc0 and index<len(letters),'Unsupported dialogue glyph')
                text+=letters[index];glyphs+=1;continue
            if word in (1,10):text+=' ' if word==1 else '\n';continue
            if item_register is not None and word==0x260f:
                require(p+4<=last and struct.unpack_from('<HH',data,p)==(0x102,item_register),
                        'Unbound item-name register')
                text+='{item}';p+=4;continue
            flush()
            size=hi if lo==15 and hi&15==6 else hi>>4
            require(p+size*2<=last,'Truncated dialogue control')
            words=list(struct.unpack_from(f'<{size}H',data,p));p+=size*2
            if word==0:
                require(not any(data[p:last]),'Nonzero data after dialogue terminator')
                tokens.append(dict(op='end'));terminated=True;break
            kind=(16+(hi&15)) if lo==14 else (32+(hi&15)) if lo==15 else lo
            row=dict(op='unresolved',source_offset=start,source_word=word,source_operands=words)
            if kind==2 and size==2:row=dict(op='color',layer=hi&15,rgba=list(data[start+2:p]))
            elif kind==3 and size==2 and hi&15==0:row=dict(op='dimensions',width_q12=words[0],height_q12=words[1])
            elif kind==4 and size==2 and hi&15==0:row=dict(op='anchor',position=list(struct.unpack('<2h',data[start+2:p])))
            elif kind==5 and size==0:row=dict(op='text_style',value=hi&15)
            # CTalk token6 (2f3100) writes its U16 progress field. This is a
            # reveal-position marker, not text, a delay, or a voice request.
            elif kind==6 and size==1 and hi&15==0:row=dict(op='progress',value=words[0])
            elif kind==7 and size==1 and hi&15==0:row=dict(op='text_speed',value=words[0]/256)
            elif kind==16 and size==2:
                require(1<=words[0]<=len(speakers),'Dialogue speaker index outside table')
                row=dict(op='speaker',actor=speakers[words[0]-1],mode=words[1])
            elif kind==20 and size==2:
                require(1<=words[0]<=len(speakers),'Expression speaker outside table')
                row=dict(op='expression',actor=speakers[words[0]-1],value=words[1])
            elif kind==30 and size==4:
                require(1<=words[0]<=len(speakers),'Name-window speaker outside table')
                row=dict(op='name_window',actor=speakers[words[0]-1],style=words[1],y=struct.unpack('<h',data[start+6:start+8])[0],name_id=words[3])
            elif kind==32 and size==2:
                row=dict(op='wait',source_duration=words[0],policy=words[1],timing_verified=False)
            elif kind==37 and size==2:row=dict(op='glyph_run',flags=words[0],count=words[1])
            elif kind==40 and size==2:row=dict(op='voice',channel=words[0],clip=words[1])
            if row['op']=='unresolved':gaps.append(dict(message=message,**row))
            tokens.append(row)
        require(terminated and glyphs<=budget,'Unterminated dialogue or exceeded glyph budget')
        messages.append(dict(id=message,speakers=speakers,glyph_count=glyphs,tokens=tokens))
    return dict(format='radiata.native-dialogue.v1',source_sha256=hashlib.sha256(data).hexdigest(),messages=messages,
                unresolved=gaps,scope='Native text/speaker/voice data; source wait timing and event synchronization not yet certified')


def transcript(bank):
    """Readable audit only; command boundaries remain in the structured data."""
    return '\n'.join(f"{m['id']}: "+''.join(t.get('text','') for t in m['tokens']) for m in bank['messages'])+'\n'


def compile_pages(bank):
    """Simple native request pages for the shared dialogue service.

    Not a timed source-event replacement: fail if a packet changes speaker,
    contains multiple voice cues or has unknown controls. Timing/name-window
    controls stay in the editable source audit, not silently executed as no-ops.
    The runtime owner explicitly decides when to release a requested page.
    """
    require(bank['format']=='radiata.native-dialogue.v1' and not bank['unresolved'],'Unresolved dialogue controls')
    require(0<len(bank['messages'])<=65536,'Invalid dialogue page count')
    out=bytearray(b'RNDIALG1'+struct.pack('<I',len(bank['messages'])))
    ids=set()
    def bounded(value,maximum):return type(value) is int and 0<=value<=maximum
    for message in bank['messages']:
        require(bounded(message['id'],65535) and message['id'] not in ids,'Invalid/duplicate dialogue ID');ids.add(message['id'])
        tokens=message['tokens'];speakers=[t for t in tokens if t['op']=='speaker']
        require(all(t['op'] in ('text','end','speaker','expression','voice','color','dimensions','anchor','text_style',
                               'text_speed','name_window','wait','glyph_run','progress') for t in tokens),'Unknown dialogue token')
        require(len(speakers)<=1,'Multi-speaker page requires a dialogue sequence')
        require(sum(t['op']=='voice' for t in tokens)<=1,'Multiple voices require a dialogue sequence')
        text=''.join(t.get('text','') for t in tokens).encode('utf8')
        require(len(text)<=65536 and b'\0' not in text,'Invalid native dialogue text')
        actor=speakers[0]['actor'] if speakers else dict(character=0,variant=0)
        require(bounded(actor['character'],65535) and bounded(actor['variant'],255),'Invalid dialogue actor')
        cues=[];seen_text=False
        for t in tokens:
            if t['op']=='text':seen_text=True
            if t['op'] in ('voice','expression'):
                require(not seen_text,'Mid-page cue requires a timed dialogue sequence')
                cues.append([0,t['channel'],t['clip'],0] if t['op']=='voice' else [1,t['actor']['character'],t['actor']['variant'],t['value']])
        require(len(cues)<=32,'Dialogue cue budget exceeded')
        for kind,a,b,c in cues:
            limits=(255,65535,0) if kind==0 else (65535,255,65535)
            require(all(bounded(v,m) for v,m in zip((a,b,c),limits)),'Invalid dialogue cue')
        out+=struct.pack('<5I',message['id'],actor['character'],actor['variant'],len(text),len(cues))+text
        for cue in cues:out+=struct.pack('<4I',*cue)
    return bytes(out)
