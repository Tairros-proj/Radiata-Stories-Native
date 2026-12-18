"""Export source settings text/font and native menu definitions offline.

No archive, PS2 code, address or memory snapshot reaches the shipped content.
Kods/RMF/font format research: THIRD_PARTY_ASSETS.txt (pinned MIT reference).
"""
import argparse, hashlib, json, struct, unicodedata
from pathlib import Path
from PIL import Image
from radiata_archive import member, unpack_asset
from story_event_reader import inventory


def settings_text(data, alphabet):
    if len(data)<24 or data[:4]!=b'RMF1':raise ValueError('Invalid source message file')
    version,glyph_bytes,end,count,glyph_end=struct.unpack_from('<5I',data,4)
    if version!=206 or glyph_bytes or glyph_end!=end or not 24+4*count<=end<=len(data) or count!=35:
        raise ValueError('Unexpected settings message layout')
    result=[]
    # Message 34 is a PS2 progressive-scan button prompt, not a PC menu row.
    for i in range(count-1):
        at=struct.unpack_from('<I',data,24+4*i)[0]
        if not 24+4*count<=at<=end-8:raise ValueError('Invalid message offset')
        budget,speakers=struct.unpack_from('<II',data,at)
        if speakers:raise ValueError('Settings message has speakers')
        p=at+8;words=[];counted=0;terminated=False
        while p<=end-2:
            word=struct.unpack_from('<H',data,p)[0];p+=2
            if not word:terminated=True;break
            lo,hi=word&255,word>>8
            if lo>=16:
                index=lo-16+(hi&63)*240
                if hi&0xc0 or index>=len(alphabet):raise ValueError('Unsupported message glyph')
                words.append(alphabet[index]);counted+=1
            elif word==1:words.append(' ')
            elif word==10:words.append('\n')
            else:raise ValueError(f'Unsupported settings message {i} command {word:#x}')
        if not terminated or counted>budget:raise ValueError('Unterminated message or glyph budget exceeded')
        result.append(''.join(words))
    return result


def opening_entry(event,index):
    group=unpack_asset(member(event,500,member(index,0)))
    evd=member(unpack_asset(member(group,1)),0)
    movies=[row for row in inventory(evd)['instructions'] if row['opcode']==0x7c]
    if len(movies)!=1 or movies[0]['flags']!=0 or movies[0]['operands']!=[7,0,9]:
        raise ValueError('Opening event movie command changed; audit the event before export')
    return dict(movie=7,source_event='186.500.1.0',command_byte=movies[0]['byte_offset'],arguments=[7,0,9])


def export(font_file,index_file,text_file,event_file,output):
    if output.exists():raise ValueError('Native UI output must be new')
    font=font_file.read_bytes();index=index_file.read_bytes();text=text_file.read_bytes()
    codes=unpack_asset(member(font,10));pixels=unpack_asset(member(font,2));widths=unpack_asset(member(font,22))
    count=len(codes)//2
    if len(codes)%2 or count!=304 or len(pixels)!=count*512 or len(widths)!=count:raise ValueError('Unknown font storage')
    alphabet=[unicodedata.normalize('NFKC',codes[i*2:i*2+2].decode('cp932')) for i in range(count)]
    # Source font uses indices 0..8 for the outline and 8..15 for the face.
    # A separate face mask lets native text use its actual menu tint without
    # baking black outlines into every letter or relying on installed fonts.
    atlas=Image.new('RGBA',(512,608));glyphs={}
    for i,char in enumerate(alphabet):
        raw=pixels[i*512:(i+1)*512]
        alpha=bytes(max(0,(b>>s&15)-8)*255//7 for b in raw for s in (0,4))
        image=Image.new('RGBA',(32,32),'white');image.putalpha(Image.frombytes('L',(32,32),alpha));atlas.paste(image,(i%16*32,i//16*32))
        if len(char)==1 and 32<=ord(char)<127:glyphs.setdefault(ord(char),(i,widths[i]))
    # The game emits spaces as a command, not a glyph.
    glyphs[32]=(0,12)
    messages=settings_text(unpack_asset(member(text,9,member(index,1))),alphabet)
    entry=opening_entry(event_file.read_bytes(),index)
    output.mkdir(parents=True,exist_ok=False);atlas.save(output/'font.png')
    lines=['RADIATA_BITMAP_FONT_V1','"newgame/font" '+str(len(glyphs))]
    for cp,(i,width) in sorted(glyphs.items()):
        lines.append(f'{cp} {width} {i%16/16} {i//16/19} {(i%16+1)/16} {(i//16+1)/19}')
    (output/'font.txt').write_text('\n'.join(lines)+'\n',encoding='utf8')
    quote=lambda s:json.dumps(s.replace('\n',' '),ensure_ascii=True)
    pages=[]
    def item(label,description,x,y,width,action,target='',value=0):
        return dict(label=label,description=description,bounds=[x,y,x+width,y+38],action=action,target=target,value=value)
    names=['screen','vibration','sound','voices','camera']
    rows=[item(messages[i+1],'',305,105+42*i,280,'page',name) for i,name in enumerate(names)]
    rows.append(item('Textures','',305,315,280,'page','textures'))
    rows.append(item(messages[7],'Begin the opening story.',170,365,130,'start'))
    pages.append(dict(id='settings',title=messages[0],items=rows))
    for name,title,labels in zip(names,range(1,6),((8,10),(12,14),(16,18,20),(24,26,28),(30,32))):
        rows=[item(messages[n].strip(),messages[n+1],305,120+48*i,290,'set',name,i) for i,n in enumerate(labels)]
        rows.append(item(messages[7],'Return to Settings Menu.',170,365,130,'back'))
        pages.append(dict(id=name,title=messages[title],items=rows))
    pages.append(dict(id='textures',title='Textures',items=[
        item('Original','Use the original game artwork.',305,120,290,'set','textures',0),
        item('Custom','Use files from data/Custom. Missing files use the originals.',305,168,290,'set','textures',1),
        item(messages[7],'Return to Settings Menu.',170,365,130,'back')]))
    pages.append(dict(id='story-boundary',title='End of preview',items=[item('Return to title','The next story event is not connected yet.',290,280,310,'title')]))
    lines=['RADIATA_MENU_V1',str(len(pages))]
    for page in pages:
        lines.append(f'{quote(page["id"])} {quote(page["title"])} {len(page["items"])}')
        for row in page['items']:
            lines.append(' '.join([quote(row['label']),quote(row['description']),*map(str,row['bounds']),quote(row['action']),quote(row['target']),str(row['value'])]))
    (output/'menus.txt').write_text('\n'.join(lines)+'\n',encoding='utf8')
    (output/'textures.txt').write_text('RADIATA_TEXTURES_V2\n3\nnewgame/font "Textures/UI/Fonts/menu.png" straight\nnewgame/paper "Textures/Intro/parchment.png" authored128\nnewgame/feather "Textures/Intro/feathers.png" authored128\n')
    (output/'flow.txt').write_text('RADIATA_STORY_ENTRY_V1\n7 "story-boundary"\n')
    (output/'provenance.json').write_text(json.dumps(dict(format='radiata.native-newgame-ui.v1',
        source_files={str(p.name):hashlib.sha256(p.read_bytes()).hexdigest() for p in (font_file,index_file,text_file,event_file)},
        opening_entry=entry,
        message_source='physical resource 204, external descriptor resource 5 slot 1, group 9',
        font_source='physical resource 26 slots 2/10/22: 32x32 4-bit glyphs, encoding, advance widths',
        menus=pages,source_messages=messages,
        limits='Native layout using original glyphs/text/art. Not yet pixel-matched to every original submenu. No battle/voice scene is implemented yet.'),indent=2)+'\n')
    return dict(glyphs=len(glyphs),messages=len(messages),pages=len(pages))
