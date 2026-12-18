"""Export the inventory leaf of the field menu. See also export_native_field_menu.py.

The common and important pages share a 52-part rig. The ninth line is the
scroll buffer. The small paper and digit atlas are shared with the status
and shop decks, so a texture replacement continues to affect all three.
"""
import json
import struct

from export_native_field_menu import Export, WORK, ATLAS, PANELS, decode_plane, wallet_plane
from export_native_field_notices import icons
from export_native_field_store_ui import elements
from inventory_reader import items, name
from field_event_reader import source, pages, raw_page
from native_scene_assets import require
from radiata_archive import member
from radiata_paf import frames


LAYOUT = ((2,1,None),(70,52,72),(86,6,88),(104,2,112),(106,2,112),
          (108,2,112),(110,2,112),(132,3,100),(134,4,128),(136,8,92))


def labels(data):
    result = {}
    for i,runs in pages(data):
        if not runs:
            # English bios and Iron Edge use a long dash extension the
            # generic text decoder rejects. Keep the fallback page-local
            # so neither neighboring strings nor RMF offsets can change.
            packet = raw_page(data,i)
            if b'\x10\x80' in packet:
                packet = packet[:8]+packet[8:].replace(b'\x10\x80',b'\x10\x00')
                page = b'RMF1'+struct.pack('<6I',206,0,len(packet)+28,1,len(packet)+28,28)+packet
                _,runs = next(pages(page))
        result[i] = ''.join(t.get('text','') for t in runs).strip().replace('\n','|').replace('、','—')
    return result


def catalogue(out):
    def quote(s):
        return json.dumps(s,ensure_ascii=False)

    def write(file,kind,rows):
        out.path(f'Config/field-item-{file}.txt').write_text(
            f'RADIATA_FIELD_{kind}_V1 {len(rows)}\n'+'\n'.join(rows)+'\n', encoding='utf8')

    short = labels(source('r/204/3'))
    group = (WORK/'module/file-0206.bin').read_bytes()
    long = labels(member(group,10))
    require('price—but you' in long[81],'Missing Iron Edge description')
    # 405ae0 enters the inventory sorter 3f6fa0, which orders by this
    # table, not localized name, price, acquisition order or record ID.
    keys = struct.unpack('<1024H',member(group,9))
    require(keys[823]==1 and keys[81]==325 and keys[8]==2056,'Unexpected item order')
    out.path('Config/field-item-sort.txt').write_text('\n'.join(map(str,keys))+'\n')
    ui = labels(source('r/204/5'))
    require(len(short)==len(long)==1024 and ui[44]=='Common Items' and ui[46]=='Total',
            'Unexpected inventory resource order')
    write('labels','ITEM_LABELS',[f'{i} {quote(s)}' for i,s in ui.items() if s])
    rows = []
    for i,(tile,palette) in enumerate(icons()):
        title = name(i).strip()
        flags, = struct.unpack_from('<I',items,28*i+20)
        category = flags>>4&15
        if not title or not category:
            continue
        effect,value = struct.unpack_from('<HI',items,28*i+6)
        hp = value if effect==0x9016 else 0
        rows.append(f'{i} {category} {tile} {palette} {hp} {flags} '
                    f'{quote(title)} {quote(short[i])} {quote(long[i])}')
    require(len(rows)==760, 'Incomplete item table')
    write('data','ITEMS',rows)


def track(slide,count):
    xy = [(0,0)]
    alpha = 0
    if slide is not None:
        for t,n,packet in frames(member(PANELS,slide)):
            require(n==count and len(packet)==12*n,'Changed inventory track width')
            changes = set()
            for slot,(i,mode,dx,dy) in enumerate(struct.iter_unpack('<IIhh',packet)):
                require(i==slot,'Unknown inventory slot')
                changes.add((mode,dx,dy))
            (mode,dx,dy), = changes
            if slide==128:
                require(mode==0x8000 and dx==0 and not dy&255,'Unknown inventory fade')
                alpha += dy>>8
            else:
                require(mode==32 and t==len(xy),'Unknown inventory movement')
                xy.append((xy[-1][0]+dx,xy[-1][1]+dy))
    return [(x-xy[-1][0],y-xy[-1][1]) for x,y in xy], alpha


def export():
    out = Export('items')
    catalogue(out)
    for i in range(5):
        out.texture(f'notice/items-{i}',path=f'Textures/UI/Inventory/items-{i}.png')
    aliases = {'cursor':'Store/panel-2-0','line':'Menu/Panel-252-1',
               'paper-0':'Inventory/wallet-paper','paper-2':'Inventory/wallet-shadow',
               'paper-4':'Menu/Panel-4','paper-6':'Store/panel-106-1',
               'paper-12':'Store/panel-82-1','shadow':'Inventory/shadow',
               'confirm':'Store/panel-94-1','emblem':'Store/panel-94-2'}
    for key,path in aliases.items():
        out.texture('items/'+key,path=f'Textures/UI/{path}.png')
    out.texture('status/digits',path='Textures/UI/Menu/Numbers.png')
    out.texture('items/paper-10',wallet_plane(ATLAS[10],4,10))

    def texture(index,slot,u,v,w,h,image,plane,palette):
        if image==1:
            return 'items/'+{(2,0):'cursor',(136,0):'shadow',(136,1):'confirm',(136,2):'emblem'}[index,slot]
        if image==10:
            return f'items/paper-{palette}'
        if image==255:
            return 'items/line' if (u,v,w,h)==(256,210,256,15) else '-'
        if index==134 and slot<2:
            return '-'
        require(image==11 and plane in (36,44), 'Unexpected inventory plane')
        key = f'items/art-{plane}-{palette}-{u}-{v}-{w}-{h}'
        if key not in out.art:
            sheet = decode_plane(ATLAS[image],(plane-36)//2,palette)
            require(u+w<=sheet.width and v+h<=sheet.height,'Inventory crop out of bounds')
            out.texture(key,sheet.crop((u,v,u+w,v+h)))
        return key

    rows = [f'RADIATA_FIELD_MENU_HUD_V1 {len(LAYOUT)}']
    for index,count,slide in LAYOUT:
        offsets,da = track(slide,count)
        rows.append(f'{index} {count} {len(offsets)}')
        rows.extend(f'{dx} {dy}' for dx,dy in offsets)
        # The help paper at 132 has no slot 1. It still receives the same
        # 3-part animation as the double-layered paper at 98.
        order = (0,2) if index==132 else range(count)
        data = dict(zip(order,elements(PANELS,index,len(order),order),strict=True))
        for i in range(count):
            if i not in data:
                rows.append('- 0 0 1 1 1 1 0 0 0 0')
                continue
            x,y,w,h,sx,sy,(r,g,b,a),u,v,image,plane,palette,turn = data[i]
            require(not turn,'Rotated inventory layer')
            key = texture(index,i,u,v,w,h,image,plane,palette)
            require(key=='-' or key in out.art,'Unresolved inventory texture')
            args = x-offsets[0][0], y-offsets[0][1], w,h,sx,sy,r,g,b,a+da
            rows.append(' '.join([key,*(f'{v:.7g}' for v in args)]))
    out.finish('field-items',rows)
