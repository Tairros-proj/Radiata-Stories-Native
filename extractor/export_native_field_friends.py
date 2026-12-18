"""Compile the field Friends book and its initial unlock table.

Extract physical file 192 with extract_radiata_resources.py under
work/native-menu-20261213/friends-source before running. This exports all
portrait candidates. Status 0 names MUST be masked before
display, as done by 0x324760, and are not openable.
"""
import json
import struct
from PIL import Image

from export_native_field_menu import Export, WORK, INDEX, SHEET, PANELS, ROOT
from export_native_field_items import track, labels
from export_native_combat_hud import decode_plane
from export_native_field_store_ui import elements
from extract_radiata_assets import fis
from inventory_reader import roster
from field_event_reader import source, commands
from native_scene_assets import require
from radiata_archive import unpack_asset, member
from radiata_paf import frames

LAYOUT = ((700,3,None),(702,3,704),(708,14,710),(714,40,716))


def catalogue(out, names=None):
    # 3ab520 collects all personal records with a nonzero community.
    # 3ab200 uses the original collation key or the group and ordinal.
    code = (WORK/'module/file-0206.bin').read_bytes()
    keys = unpack_asset(member(member(code,7,member(INDEX,25)),1))
    if names is None:
        names = json.loads((ROOT/'assets/radiata-story-windows/roster-names.json').read_text(encoding='utf8'))
    text = labels(source('r/204/60'))
    # 800/2 is the new-game setup. Selector 0x48 maps to 2863d0 in
    # the variable service and updates two bits of the personal record.
    seed = {w[1]&65535:w[2] for _,op,_,_,w in commands(source('e/800/2/0'))
            if op==20 and len(w)==3 and w[0]==0xf20 and w[1]>>24==0x48}
    require(seed=={1:1},'Changed opening friend flags')
    rows = []
    for i in range(305):
        row = roster[572*i:572*(i+1)]
        if not row[0x55]:
            continue
        status = seed.get(i,row[0x11]>>3&3)
        key, = struct.unpack_from('<H',keys,2*i)
        group = row[0x55]<<16 | row[0x57]
        parts = [names[str(i)],text[3*i],text[3*i+1],text[3*i+2]]
        require(all(parts) and status==(i==1),'Changed friend status or missing bio')
        rows.append(' '.join([f'{i} {status} {key} {group}',
                              *(json.dumps(s,ensure_ascii=False) for s in parts)]))
    require(len(rows)==177,'Changed friend count')
    out.path('Config/field-friend-data.txt').write_text(
        f'RADIATA_FIELD_FRIENDS_V1 {len(rows)}\n'+'\n'.join(rows)+'\n',encoding='utf8')


def alpha(index,count):
    total = [0]*count
    for t,slots,packet in frames(member(PANELS,index)):
        require(slots==count and len(packet)==slots*12+(12 if index==710 else 0),
                'Changed book fade')
        for n in range(slots):
            i,m = struct.unpack_from('<II',packet,n*12)
            if m==0x8000:
                r,g,b,a = struct.unpack_from('<4b',packet,n*12+8)
                require(n==i and not (r or g or b),'Unexpected book color')
                total[i]+=a
            else:
                require(i==13 and m==0x200000 and n==slots-1,'Unexpected book fade')
                total[i]+=sum(packet[n*12+11::4])/4
    return total


def export(*, names=None, render_portraits=True):
    from export_native_field_status import party_members
    out = Export('friends')
    catalogue(out, names)
    # 3abf70 maps sheets 46/47 to image IDs 36/37. The title and portrait
    # are separate, asynchronously loaded, full 8-bit surfaces from 192.
    sheets = {i:unpack_asset(member(SHEET,i+10,member(INDEX,11))) for i in (36,37)}
    if render_portraits:
        portraits = (WORK/'friends-source/file-0192.bin').read_bytes()
    for actor in (*party_members(),1003):
        if not render_portraits:
            out.texture(f'friends/portrait-{actor}',path=f'Textures/UI/Menu/friends/portrait-{actor}.png')
            continue
        info,rgba = fis(unpack_asset(member(portraits,actor,member(INDEX,14))))
        image = Image.frombytes('RGBA',(info['width'],info['height']),rgba)
        require(image.size==(512,256),'Unknown friend portrait format')
        image.putalpha(image.getchannel('A').point(lambda a:min(255,a*2)))
        out.texture(f'friends/portrait-{actor}',image.transpose(Image.Transpose.ROTATE_90))
    out.texture('friends/digits',decode_plane(sheets[37],0,7).crop((256,128,456,160)))
    rows = [f'RADIATA_FIELD_MENU_HUD_V1 {len(LAYOUT)}']
    for index,count,slide in LAYOUT:
        if slide in (704,710):
            fades=alpha(slide,count)
            offsets=[(0,0)]
        else:
            fades=[0]*count
            offsets,_=track(slide,count)
        rows.append(f'{index} {count} {len(offsets)}')
        rows.extend(f'{x} {y}' for x,y in offsets)
        for i,s in enumerate(elements(PANELS,index,count)):
            x,y,w,h,sx,sy,(r,g,b,a),u,v,image,plane,palette,turn=s
            if plane==27:
                require(abs(turn-1.570796)<.00001 and index in (702,708),'Unexpected portrait')
                key='friends/portrait-1003' if index==702 else 'friends/portrait-1'
                y-=w
                w,h=h,w
            elif (index==702 or index==708 and (i<7 or i==10)
                  or index==714 and (i in (3,4) or 7<=i<=17)):
                key='-'
            else:
                require(not turn and plane in (36,44),'Unexpected book sprite')
                key=f'friends/part-{image}-{plane}-{palette}-{u}-{v}-{w}-{h}'
                if key not in out.art:
                    sheet=decode_plane(sheets[image],(plane-36)//2,palette)
                    out.texture(key,sheet.crop((u,v,u+w,v+h)))
            args = x-offsets[0][0],y-offsets[0][1],w,h,sx,sy,r,g,b,min(128,a+fades[i])
            rows.append(' '.join([key,*(f'{v:.7g}' for v in args)]))
    out.finish('field-friends',rows)
