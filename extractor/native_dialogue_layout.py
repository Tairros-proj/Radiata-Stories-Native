"""Offline authored dialogue -> positioned native glyphs and speaker metadata.

No RMF instructions survive at runtime. Layout is independently tied to the
exact UTF-8 page, so edited text cannot silently use another line's geometry.
The name-bar artwork/transition is deliberately not synthesized here.
"""
import struct
from native_scene_assets import require


def layout_pages(bank, advances):
    require(not bank['unresolved'], 'Unresolved dialogue controls')
    result=[]
    for page in bank['messages']:
        # Dictionary-only packets have no speaker/window and are not event pages.
        if not any(t['op']=='speaker' for t in page['tokens']):continue
        actor=None;window=None;position=None;dims=None;color=None;style=None
        text='';glyphs=[];line_x=0
        for token in page['tokens']:
            op=token['op']
            if op=='speaker':
                require(actor is None and not text,'Mid-page speaker requires a window sequence');actor=token['actor']
            elif op=='dimensions':
                dims=(token['width_q12'],token['height_q12'])
                require(all(type(n) is int and 128<=n<=65535 for n in dims),'Invalid Q12 glyph dimensions')
            elif op=='anchor':
                position=list(token['position']);line_x=position[0]
                require(all(type(n) is int and -32768<=n<=32767 for n in position),'Invalid text anchor')
            elif op=='color':
                require(token['layer'] in (0,1) and len(token['rgba'])==4 and all(type(n) is int and 0<=n<=255 for n in token['rgba']),'Invalid text color')
                if token['layer']==0:color=token['rgba']
                else:require(token['rgba']==[0,0,0,0],'Dialogue shadow palette needs an explicit native layer')
            elif op=='text_style':style=token['value'];require(style==1,'Unconverted dialogue font family')
            elif op=='name_window':
                require(window is None and not text and token['actor']==actor,'Mid-page/different speaker window')
                require(token['style'] in (1,2),'Unsupported name-window style')
                require(type(token['y']) is int and -32768<=token['y']<=32767 and 0<=token['name_id']<=65535,'Invalid name window')
                window=token
            elif op=='text':
                require(actor and window and dims and position and color is not None and style==1,'Text lacks authored window/font/layout state')
                w,h=(n*32>>12 for n in dims)
                for c in token['text']:
                    require(c in (' ','\n') or ord(c) in advances,'Missing source glyph advance')
                    text+=c
                    glyphs.append(dict(code=ord(c),end=len(text.encode('utf8')),
                        bounds=[320+position[0],224+position[1]-h,w,h],color=[min(1,n/128) for n in color]))
                    if c=='\n':position=[line_x,position[1]+h]
                    else:position[0]+=(dims[0]*(12 if c==' ' else advances[ord(c)]))>>12
            else:require(op in ('end','text_speed','wait','glyph_run','voice','expression','progress'),'Unknown dialogue layout control')
        require(actor and window and text and len(glyphs)<=65536,'Incomplete dialogue layout')
        result.append(dict(id=page['id'],actor=actor,window=window,text=text,glyphs=glyphs))
    require(0<len(result)<=65536 and len({p['id'] for p in result})==len(result),'Invalid layout pages')
    return result


def compile_layout(pages):
    out=bytearray(b'RNDLAY01'+struct.pack('<I',len(pages)))
    for p in pages:
        text=p['text'].encode('utf8');win=p['window'];actor=p['actor']
        out+=struct.pack('<4Ii3I',p['id'],actor['character'],actor['variant'],win['style'],win['y'],win['name_id'],len(text),len(p['glyphs']))+text
        for g in p['glyphs']:out+=struct.pack('<2I8f',g['code'],g['end'],*g['bounds'],*g['color'])
    require(len(out)<=16*1024*1024,'Native dialogue layout exceeds budget')
    return bytes(out)
