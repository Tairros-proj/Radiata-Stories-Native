"""Compile verified RMF page timing to a native, text-bound sidecar.

This does not execute RMF or replace its still-unconnected window/face renderer.
Proof and supported policies: src/native_scene/DIALOGUE_TIMING.txt.
Unknown/mid-page timing controls are rejected, not flattened into delays.
"""
import math
import struct
from native_dialogue_assets import compile_pages
from native_scene_assets import require


def compile_timing(bank):
    compile_pages(bank)  # Same speaker/cue/text bounds as the request catalog.
    pages=[];version2=any(t['op']=='progress' for m in bank['messages'] for t in m['tokens'])
    for message in bank['messages']:
        tokens=message['tokens']
        if not any(t['op']=='glyph_run' for t in tokens):
            # Names are string resources, not timed dialogue requests.
            require(all(t['op'] in ('text','end') for t in tokens), 'Unframed timed dialogue')
            continue
        require(tokens[0]['op']=='glyph_run' and tokens[0]['flags']==0 and
                sum(t['op']=='glyph_run' for t in tokens)==1, 'Unsupported dialogue run policy')
        require(len(tokens)>=4 and tokens[-2]['op']=='wait' and tokens[-1]['op']=='end' and
                sum(t['op']=='wait' for t in tokens)==1, 'Only terminal page waits are certified')
        speeds=[(i,t['value']) for i,t in enumerate(tokens) if t['op']=='text_speed']
        first_text=next(i for i,t in enumerate(tokens) if t['op']=='text')
        require(len(speeds)==1 and speeds[0][0]<first_text, 'Mid-page/absent text speed requires a timed sequence')
        speed=speeds[0][1]
        require(type(speed) in (int,float) and math.isfinite(speed) and 0<=speed<=65535/256 and
                speed*256==int(speed*256), 'Invalid fixed-point text interval')
        require(all(t['op'] in ('text','anchor','color','dimensions','end','wait','progress') for t in tokens[first_text:]),
                'Mid-page behavior requires a timed sequence')
        text=''.join(t.get('text','') for t in tokens)
        require(tokens[0]['count']==len(text.replace(' ','').replace('\n',''))==message['glyph_count'],
                'Normalized glyph expansion needs explicit reveal boundaries')
        wait=tokens[-2];duration,policy=wait['source_duration'],wait['policy']
        require(type(duration) is int and 0<=duration<=65535 and type(policy) is int and 0<=policy<=3,
                'Unsupported dialogue wait policy')
        encoded=text.encode('utf8')
        row=struct.pack('<6I',message['id'],len(encoded),int(speed*256),2048,duration,policy)+encoded
        if version2:
            markers=[];position=0
            for token in tokens:
                if token['op']=='text':position+=len(token['text'].encode('utf8'))
                elif token['op']=='progress':
                    require(type(token['value']) is int and 0<=token['value']<=65535,'Invalid dialogue progress')
                    markers.append((position,token['value']))
            require(len(markers)<=1024,'Too many dialogue progress markers')
            row+=struct.pack('<I',len(markers))+b''.join(struct.pack('<II',*m) for m in markers)
        pages.append(row)
    require(0<len(pages)<=65536, 'No timed dialogue pages')
    return (b'RNDIALT2' if version2 else b'RNDIALT1')+struct.pack('<I',len(pages))+b''.join(pages)
