"""Inspect the source map and resident-character interaction programs offline."""
import hashlib,struct,sys
from export_native_postcombat_dialogue import EXTRACTED,ROOT,decode,alphabet
from radiata_archive import member,members,unpack_asset
from native_actor_assets import character_component
from extract_radiata_resources import character_resource_id
from story_event_reader import reference_notes
FIELD=ROOT/'work/native-field-20261213'
TASK=ROOT/'work/native-save-20261213'
_disc = None
_project = ROOT

def set_disc(disc, *, workspace=None):
    """Select a read-only ISO, optionally isolating legacy exporter paths.

    Pass a workspace only in a fresh process, before importing exporters
    that bind these paths at module load.
    """
    global _disc, INDEX, ROOT, TASK, FIELD, EXTRACTED
    ROOT = _project if workspace is None else workspace
    TASK = ROOT/'work/native-save-20261213'
    FIELD = ROOT/'work/native-field-20261213'
    EXTRACTED = ROOT/'work/native-newgame-20261101'
    _disc = disc
    if disc is None:
        globals().pop('INDEX',None)
    else:
        INDEX = disc.resource(5)

def __getattr__(name):
    if name=='INDEX':
        return (EXTRACTED/'system-resources/file-0005.bin').read_bytes()
    if name=='NOTES':
        return reference_notes(ROOT/'tools/RadiataModdingTool-reference/core/handlers/evd_leaf.py')
    raise AttributeError(name)

def _index():
    return INDEX if _disc is not None else __getattr__('INDEX')

def actor_data(a,s):
    INDEX = _index()
    if _disc:
        return character_component(_disc.resource(character_resource_id(a)),INDEX,a,7,s)
    for d in (FIELD/'actors/all/resources',FIELD/f'map/person-{a}', FIELD/'actors/cast/resources',ROOT/'work/native-save-20261213/dialogue/resources'):
        p=d/f'file-{character_resource_id(a):04d}.bin'
        if p.exists():return character_component(p.read_bytes(),INDEX,a,7,s)
    raise FileNotFoundError(str(p))

def source(key):
    kind,*m=key.split('/')
    a,s,*rest=map(int,m)
    INDEX = _index()
    if _disc:
        if kind=='e':
            group=unpack_asset(member(_disc.resource(186),a,member(INDEX,0)))
            data=unpack_asset(member(group,s))
        elif kind=='m':data=member(unpack_asset(member(_disc.resource(a+206),2)),s)
        elif kind=='a':data=actor_data(a,s)
        elif kind=='r':data=unpack_asset(member(_disc.resource(a),s,member(INDEX,1)))
        elif kind=='s':
            data=_disc.resource(a)
            if s>=0:data=unpack_asset(member(data,s,member(INDEX,7) if a==185 else None))
        else:raise ValueError('Unknown source '+key)
        for ix in rest:data=member(data,ix)
        return data
    if kind=='e':
        group=unpack_asset(member((EXTRACTED/'resources/file-0186.bin').read_bytes(),a,member(INDEX,0)))
        data=unpack_asset(member(group,s))
    elif kind=='m':
        d=FIELD/'map'
        if a not in (163,165):d=d/'adjacent'
        if a not in (163,164,165,203,219):d=TASK/'maps'
        data=member(unpack_asset(member((d/f'resources/file-{a+206:04d}.bin').read_bytes(),2)),s)
    elif kind=='a':data=actor_data(a,s)
    elif kind=='r':
        data=unpack_asset(member((EXTRACTED/f'text-resources/file-{a:04d}.bin').read_bytes(),s,member(INDEX,1)))
    elif kind=='s':
        data=(FIELD/f'map/setup/file-{a:04d}.bin').read_bytes()
        if s>=0:data=unpack_asset(member(data,s,member(INDEX,7) if a==185 else None))
    for ix in rest:data=member(data,ix)
    return data

def commands(data):
    i=12
    size=struct.unpack_from('<I',data,8)[0]*4
    while i<(size or len(data)):
        op,n,f,b=data[i:i+4]
        if op==0xf0:
            yield i,op,b>>4,b,[n+(f<<8)+((b&15)<<16)]
            i+=4
            continue
        yield i,op,f,b,list(struct.unpack_from('<'+str(n)+'I',data,i+4))
        if op==0 and not any(data[i+4:]):break
        i+=4*(n+1)

# The first byte after each bank's glyph block is its first advance.
# Identify symbols by the exact tile + advance, never by a page's prose
# or the local index (tile 0 means different things in different banks).
SYMBOLS = {
    '4610e5e2059e919778a20452dff8c747690c2d38516c2438985cde0298f9d5ab': '\u2014',
    'b3c9f393db4c94239a5eef77f61c0805be7f32b402ad70d9e3613bcdad20e367': '\u266a',
}

def symbols(bank):
    _,size,end,_,tail=struct.unpack_from('<5I',bank,4)
    if not size:return
    count=size//512
    # Widths are packed bytes. Members inside an actor bundle can have up
    # to three alignment bytes; standalone banks (e.g. 204/3) have none.
    padding = len(bank) - tail - count
    if size%512 or tail!=end+size or not 0<=padding<=3 or any(bank[tail+count:]):
        raise ValueError('Invalid embedded field glyph bank')
    for i in range(count):
        raw=bank[end+i*512:end+(i+1)*512]
        width=bank[tail+i]
        label=SYMBOLS.get(hashlib.sha256(raw+struct.pack('<I',width)).hexdigest())
        if label:yield i,label,raw,width

def pages(bank):
    letters=alphabet(_disc.resource(26) if _disc else (EXTRACTED/'resources/file-0026.bin').read_bytes())
    _,_,end,count=struct.unpack_from('<4I',bank,4)
    local={i:symbol for i,symbol,_,_ in symbols(bank)}
    offsets=list(struct.unpack_from('<'+str(count)+'I',bank,24))+[end]
    for i,(a,b) in enumerate(zip(offsets,offsets[1:])):
        packet=b'RMF1'+struct.pack('<6I',206,0,28+b-a,1,28+b-a,28)+bank[a:b]
        try:
            text=decode(packet,letters,local_glyphs=local)
            yield i,text['messages'][0]['tokens']
        except ValueError:yield i,[]

def raw_page(data,i):
    start=struct.unpack_from('<I',data,24+i*4)[0]
    n=struct.unpack_from('<I',data,16)[0]
    stop=struct.unpack_from('<I',data,24+(i+1)*4 if i+1<n else 12)[0]
    return data[start:stop]
