"""Link the normal story chain leading to the first explorable map."""
from pathlib import Path
import json,hashlib,struct
from native_scene_assets import require
from radiata_archive import member,unpack_asset
from story_event_reader import inventory,reference_notes
from export_native_postcombat_dialogue import EXTRACTED,ROOT,decode,alphabet,voice_bases,export

TASK=ROOT/'work/native-field-20261213/event4'
EVENTS=(4,5,18)
FIELD_MAPS=(163,164,165,203,219)
def map_sources(map_id):
    directory=TASK.parent/'map'
    if map_id not in (163,165):directory=directory/'adjacent'
    raw=(directory/f'resources/file-{map_id+206:04d}.bin').read_bytes()
    return map_payload(raw)

def map_payload(raw):
    events=unpack_asset(member(raw,2))
    def event(i): return inventory(member(events,i))['instructions']
    ambient=event(298)
    require(ambient[-1]['opcode']==0 and all(c['opcode']==0x75 and c['flags'] in (0,130) and
            c['operands'][0]==0x880000 and c['operands'][2]>>16==12 for c in ambient[:-1]),
            'Unexpected map audio task')
    # FSS tag 4 carries the installed environment colour at +0x10.
    # It remains the camera's clear colour even without distance fog.
    from native_scene_assets import records, scene_graph_layout
    data=unpack_asset(member(raw,3))
    start,_,end=next(r for r in records(data) if r[1]==b'FSS\0')
    _,blocks=scene_graph_layout(data,start,end)
    env,=(b['words'] for b in blocks if b['tag']==4)
    return dict(ambient=ambient[:-1],audio=unpack_asset(member(raw,9)),startup=event(0),
                environment_colour=env[4]&0xffffff)
def sources():
    index=(EXTRACTED/'system-resources/file-0005.bin').read_bytes()
    g=unpack_asset(member((EXTRACTED/'resources/file-0186.bin').read_bytes(),500,member(index,0)))
    notes=reference_notes(ROOT/'tools/RadiataModdingTool-reference/core/handlers/evd_leaf.py')
    for ix in EVENTS:
        raw=unpack_asset(member(g,ix))
        src=member(raw,0)
        # bit24 is set on the extended camera parameter commands only.
        data=bytearray(src)
        i=12
        while i<len(src):
            if data[i+3]&1:
                require(data[i]==0x59 and data[i+2] in (0xe0,0x38),'Unknown extended command')
                data[i+3]^=1
            i+=4*(data[i+1]+1)
        full=inventory(data,notes)['instructions']
        branch=next(c for c in full if c['opcode']==2)
        at=branch['byte_offset']
        require(branch['operands'][1:]==[1009,0] and branch['operands'][0]>>24==2,'Changed debug check')
        start=at+4*(4+(branch['operands'][0]&0xffffff))
        rows=[c for c in full if c['byte_offset']<=at or c['byte_offset']>=start]
        for c in rows:
            c['source_event']=ix
            c['byte_offset']+=ix*100000
        yield ix,rows,member(raw,1),hashlib.sha256(src).hexdigest()

def prepare():
    TASK.mkdir(exist_ok=True,parents=True)
    source=list(sources())
    combined=dict(instructions=[c for ix,rows,*_ in source for c in rows],source_sha256={ix:h for ix,rows,page,h in source})
    (TASK/'linked.json').write_text(json.dumps(combined,indent=2))
    for ix,rows,*_ in source: print(ix,len(rows))

def dialogue():
    letters=alphabet((EXTRACTED/'resources/file-0026.bin').read_bytes())
    frames=[];pages=[];voices={};hashes=[];notices={}
    for ix,rows,raw,h in sources():
        hashes.append(h)
        if ix==18:
            # Special glyph 0xc014 belongs to the second field-help panel,
            # not to a spoken page. Keep a sentinel until text extraction.
            require(raw.count(b'\x14\xc0')==1,'Changed controller glyph')
            raw=raw.replace(b'\x14\xc0',b'\x01\x00')
        bank=decode(raw,letters)
        require(not bank['unresolved'],'Unconnected trainee text controls')
        first=len(pages)
        for msg in bank['messages']:
            if ix==18 and msg['id']>=2:
                body=''.join(t.get('text','') for t in msg['tokens'])
                if msg['id']==3:
                    require(body.startswith('By pressing  ,'),'Changed map help glyph')
                    body=body.replace('By pressing  ,','By pressing R1,')
                notices[msg['id']]=body.splitlines()
                continue
            msg['id']+=first
            for token in msg['tokens']:
                if token['op']=='name_window' and token['style']!=1: token['name_id']+=first
            pages.append(msg)
        for c in rows:
            if c['opcode']==0x89:
                c['operands'][0]+=first
                if ix==18:voices[c['operands'][0]]=0 # unvoiced pages
        if ix!=18: voices.update(voice_bases(rows))
        frames.extend(rows)
    (TASK/'notices.json').write_text(json.dumps(notices,indent=2))
    stream=''.join(hashes).encode()
    bank=dict(format='radiata.native-dialogue.v1',messages=pages,unresolved=[],source_sha256=hashlib.sha256(stream).hexdigest())
    return (stream,frames,bank,voices)
