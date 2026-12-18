"""Export the inventory initialization and live page-specific PAF decorations."""
import struct
from PIL import Image
from export_native_field_menu import ROOT, Export, ATLAS, PANELS, decode_plane, wallet_plane
from export_native_field_store_ui import elements
from inventory_reader import items
from field_event_reader import source, commands
from native_scene_assets import require
from radiata_archive import member
from radiata_paf import frames


def starting_items():
    # 800/2 assigns per-actor inventory in display order. FieldStore already
    # owns the consumable quantities; equipment and story deltas have their
    # own owners too. Only seed initial key items, never a second copy of gear.
    actor = 0
    rows = {}
    for _, op, mode, _, words in commands(source('e/800/2/0')):
        if op == 0x15 and mode == 1:
            actor = words[0]
        if actor == 1 and op == 0x19 and mode == 0:
            item = words[0] & 65535
            rows[item] = words[0] >> 16 if items[28*item+20] >> 4 == 9 else 0
    # 500/5 grants the uniform and charter via award windows, then
    # moves Jack's original armour into the key item list.
    for _, op, mode, _, w in commands(source('e/500/5/0')):
        if (op, mode, w[0] if w else None) in ((0x1b, 1, 0x70018), (0x19, 1, 0x26ac)):
            rows[w[1] & 65535] = 0
    require(list(rows) == [823,832,866,867,81,338,584,586,2,7,339,8,1] and
            [(i,n) for i,n in rows.items() if n] == [(2,1),(7,1)], 'Changed Jack inventory')
    return [f'RADIATA_FIELD_ITEM_ORDER_V1 {len(rows)}', *(f'{i} {n}' for i,n in rows.items())]


def export():
    out = Export('itemfix')
    out.dest = ROOT/'work/field-check-20261214/itemfix'
    out.path('Config/field-item-order.txt').write_text('\n'.join(starting_items())+'\n')
    rows = ['RADIATA_FIELD_MENU_HUD_V1 5']

    # PAF 82 adds (+35,0,-10) to the paper's four RGB multipliers. The
    # sprite renderer caps tint at 1, so bake the brighter material offline.
    image = wallet_plane(ATLAS[10], 4, 6)
    rgb = [0,0,0,0]
    for _,_,p in frames(member(PANELS,82)):
        rgb = [a+b for a,b in zip(rgb,struct.unpack_from('<4b',p,24))]
    require(rgb == [35,0,-10,0], 'Changed Important colour track')
    warm = Image.merge('RGBA', [channel.point(lambda v: min(255,round(v*(128+d)/128)))
                                for d,channel in zip(rgb,image.split())])
    out.texture('items/important',warm)
    out.texture('items/tab-active',path='Textures/UI/Menu/Panel-4.png')
    rows += ['76 2 1','0 0','items/important 245 -20 256 256 1.4 1.4375 128 128 128 128',
             'items/tab-active 203 109 256 256 .3125 .15 128 128 128 128']

    # Shared selection underline (PAF 4) and the page scroll marker (364).
    line, = elements(PANELS,4,1)
    require(line[7:12] == (0,241,1,36,11),'Changed cursor underline')
    out.texture('items/selection',decode_plane(ATLAS[1],0,11).crop((0,241,256,256)))
    rows += ['4 1 1','0 0','items/selection 265 90 256 15 1.28 1 128 128 128 128']
    packet = next(iter(frames(member(PANELS,364))))[2]
    require(struct.unpack_from('<6H',packet,32)==(160,38,3,0,32,38),'Changed scroll marker')
    out.texture('items/scroll',wallet_plane(ATLAS[10],0,5).crop((160,38,192,76)))
    rows += ['364 1 1','0 0','items/scroll 590 61 32 38 1 1 128 128 128 128']
    for page in (516,518):
        # PAF 520 and 522 animate both layers in lockstep.
        offsets = [0]*31
        for tick,n,p in frames(member(PANELS,page+4)):
            require(n==2 and p[4:12]==p[16:24],'Changed page motion')
            offsets[tick] = struct.unpack_from('<h',p,8)[0]
        rows.append(f'{page} 2 {len(offsets)}')
        pos = 0
        for dx in offsets:
            pos += dx
            rows.append(f'{pos} 0')
        require(pos==0,'Non-looping page motion')
        for x,y,w,h,sx,sy,tint,u,v,i,p,c,_ in elements(PANELS,page,2):
            key = f'items/page-{page}'
            if key not in out.art:
                out.texture(key,decode_plane(ATLAS[i],(p-36)//2,c).crop((u,v,u+w,v+h)))
            rows.append(' '.join(map(str,(key,x-320,y-240,w,h,sx,sy,*tint))))
    out.finish('field-item-extra',rows)
