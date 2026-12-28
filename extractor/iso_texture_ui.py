"""Decode menu, dialogue and battle atlases directly from their PAF/FIS sources.

Selectors agree with the individual export_native_field_* authoring tools.
Avoid importing their workspace-bound front ends into the ISO installer.
"""
from functools import lru_cache
import re
import struct

from PIL import Image

from export_native_combat_hud import decode_plane
from export_native_combat_portrait import compose
from export_native_dialogue_art import common_art, glyph_plane, page_corner
from export_native_settings_art import settings_art
from extract_native_pregame import logo
from iso_texture_fis import texture
from native_dialogue_windows import indexed_plane
from radiata_archive import member, unpack_asset
from radiata_paf import frames


def _wallet(data, shift, palette):
    # The paper sheet uses a 32x16 CLUT with a double row pitch.
    pre, size = struct.unpack_from('<II', data, 28)
    header = pre+16
    w, h, count, setup, psm = struct.unpack_from('<HHIIH',data,header)
    if (size, w, h, count, psm) != (2048, 256, 256, 65536, 19):
        raise ValueError('Unknown wallet atlas')
    base = header-size + (palette//2)*256 + (palette%2)*32
    lut = []
    for i in range(16):
        r, g, b, a = struct.unpack_from('<4B',data,base+128*(i//8)+4*(i%8))
        lut.append(bytes([r,g,b,min(255,2*a)]))
    pixels = data[setup+144:setup+144+count]
    return Image.frombytes('RGBA',(w,h),b''.join(lut[(p>>shift)&15] for p in pixels))


def _font(data):
    pixels = unpack_asset(member(data,2))
    if len(pixels) != 304*512:
        raise ValueError('Unexpected menu font extent')
    atlas = Image.new('RGBA',(512,608))
    for i in range(304):
        raw = pixels[512*i:512*(i+1)]
        alpha = bytes(max(0,(b>>s&15)-8)*255//7 for b in raw for s in (0,4))
        glyph = Image.new('RGBA',(32,32),'white')
        glyph.putalpha(Image.frombytes('L',(32,32),alpha))
        atlas.paste(glyph, (i%16*32,i//16*32))
    return atlas


# Fixed texture extents belong to the port's legacy selector layouts. The
# letters themselves come from the same disc font as the native settings UI.
PROFILE_WIDTHS = {'Custom':444, 'Original':476, 'Remaster':532, 'Remastered':656}


def _label(name, font, atlas):
    from native_dialogue_assets import alphabet
    if name not in PROFILE_WIDTHS:
        raise ValueError('Unknown profile label')
    letters = alphabet(font)
    advances = unpack_asset(member(font,22))
    if len(letters) != 304 or len(advances) != len(letters):
        raise ValueError('Unexpected menu font metrics')
    # Use the first matching code point, just like export_native_newgame.
    indices = [letters.index(c) for c in name]
    if not all(0 < advances[i] <= 32 for i in indices):
        raise ValueError('Invalid profile glyph advance')
    line = Image.new('RGBA',(sum(advances[i] for i in indices)+32,32))
    cursor = 0
    for i in indices:
        x,y = i%16*32,i//16*32
        line.alpha_composite(atlas.crop((x,y,x+32,y+32)),(cursor,0))
        cursor += advances[i]
    width = PROFILE_WIDTHS[name]
    label = Image.new('RGBA',(width,160),'white')
    # Preserve the common 32px baseline and both transparent side margins.
    alpha = line.getchannel('A').crop((0,0,cursor,32))
    mask = Image.new('L',label.size)
    mask.paste(alpha.resize((width-16,160),Image.Resampling.BILINEAR),(8,0))
    label.putalpha(mask)
    return label


def _slot(group, panel, slot):
    """Read a static PAF sprite by actual slot. Sparse layouts retain holes."""
    (time, count, raw), = frames(member(group,panel))
    pos = 0
    for _ in range(count):
        ix, mask = struct.unpack_from('<II',raw,pos)
        if time or mask not in (0x55555, 0x151555, 0x5415, 0x415):
            raise ValueError('Unsupported menu PAF')
        pos += 24
        u,v = (0,0)
        if mask & 0x40:
            u,v = struct.unpack_from('<HH',raw,pos)
            pos += 4
        if mask & 0x100:
            pos += 4
        w,h = struct.unpack_from('<HH',raw,pos)
        pos += 4
        sx = 1
        if mask & 0x1000:
            sx, = struct.unpack_from('<f',raw,pos)
            pos += 8
        if mask & 0x4000:
            pos += 4
        if mask & 0x40000:
            image,plane,clut,blend,turn = struct.unpack_from('<4Bf',raw,pos)
            pos += 8
            if ix == slot:
                if clut & 15 != 1 or plane not in (36,44) or not w or not h:
                    raise ValueError('Unknown panel material')
                return image, (plane-36)//2, clut>>4, (u,v,u+w,v+h), turn, sx
        if mask & 0x100000:
            pos += 16
    raise ValueError(f'Missing sprite {panel}:{slot}')


class Art:
    def __init__(self, disc, index):
        self.index = index
        self.read = lru_cache(maxsize=6)(disc.resource)
        self.menu_font = lru_cache(maxsize=1)(lambda: _font(self.read(26)))
        self.sheet = lru_cache(maxsize=12)(self._sheet)
        self.loaded = lru_cache(maxsize=12)(self._loaded)
        self.icons = lru_cache(maxsize=2)(self._icons)

    def _loaded(self, number, group, slot):
        return unpack_asset(member(self.read(number),slot,member(self.index,group)))

    def _sheet(self, index, shift, palette):
        if index == 1:
            return decode_plane(unpack_asset(self.read(190)),shift,palette)
        slot = {10:31,14:31,11:35,41:35,36:46,37:47}[index]
        raw = self.loaded(189,11,slot)
        return (_wallet if slot == 31 else decode_plane)(raw,shift,palette)

    def _icons(self, tint):
        return texture(self.loaded(189,11,36),tint,authored=False)

    def panel(self, group, panel, slot):
        image,shift,palette,box,angle,sx = _slot(self.loaded(203,10,group),panel,slot)
        tile = self.sheet(image,shift,palette).crop(box)
        if (group,panel,slot) == (5,18,0):
            tile.putdata([tuple(round(c*(100+28*(p//tile.width)/(tile.height-1))/128)
                                for c in rgba[:3])+(rgba[3],)
                          for p,rgba in enumerate(tile.getdata())])
        if abs(angle) > .01:
            tile = tile.transpose(Image.Transpose.ROTATE_90 if angle>0 else Image.Transpose.ROTATE_270)
        if sx < 0:
            tile = tile.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        return tile

    def render(self, key):
        if key == 'UI/square-enix':
            pixels,_ = logo(unpack_asset(self.read(27)))
            image = Image.fromarray(pixels)
            image.putalpha(image.getchannel('A').point(lambda a:(a*255+64)//128))
            return image
        if key == 'UI/Fonts/menu':
            return self.menu_font()
        if key.startswith('UI/Profiles/'):
            return _label(key.split('/')[-1].capitalize(), self.read(26), self.menu_font())
        if key == 'UI/Dialogue/speaker-strip':
            _, pixels = indexed_plane(unpack_asset(self.read(190)),0,1)
            image = Image.frombytes('RGBA',(512,256),pixels).crop((0,193,256,223))
            image.putalpha(image.getchannel('A').point(lambda a:(a*255+64)//128))
            return image
        if key == 'UI/Dialogue/glyph-outline':
            return glyph_plane(self.read(26))
        if key == 'UI/Dialogue/page-corner':
            return page_corner(self.read(2),self.index,self.read(203))[0]
        if key.startswith('UI/settings-'):
            return settings_art(self.loaded(189,11,42))['newgame/'+key[3:]]
        if key == 'Combat/HUD/PortraitFrame':
            return compose(*common_art(self.read(2),self.index,self.read(203),5))[0]
        if key.startswith('Combat/HUD/'):
            bank = {'Meters':(4,4),'Fills':(4,2),'Damage':(0,1),'Ailments':(0,3),'Paper':(4,0),
                    'Leader':(4,6),'LevelUp':(4,10)}[key.split('/')[-1]]
            return decode_plane(self.loaded(195,17,1),*bank)
        if key == 'UI/Store/choice-balloons':
            return decode_plane(unpack_asset(self.read(189)),4,0)
        if key.startswith(('UI/Inventory/Details/','UI/Store/Products/')):
            return texture(self.loaded(191,13,int(key.split('/')[-1])),authored=False)
        if key.startswith('UI/Inventory/items-'):
            return self.icons(int(key.split('-')[-1]))
        if key.startswith('UI/Menu/friends/portrait-'):
            image = texture(self.loaded(192,14,int(key.split('-')[-1])),authored=False)
            return image.transpose(Image.Transpose.ROTATE_90)
        if key.startswith('UI/Menu/Portraits/'):
            data = self.read(205)
            n, = struct.unpack_from('<H',data,4)
            keys = struct.unpack_from(f'<{n}I',data,8+4*n)
            portrait = unpack_asset(member(data,keys.index(int(key.split('/')[-1]))))
            return texture(portrait,authored=False).crop((1,1,63,63))
        if key.startswith('UI/Menu/Clock/Hand-'):
            hour = int(key.split('-')[-1])
            pad = Image.new('RGBA',(48,48))
            pad.paste(self.panel(5,12,3),(19,5))
            return pad.rotate(-30*hour,resample=Image.Resampling.BICUBIC)
        if key.startswith('UI/Menu/root/'):
            name, slot = key.split('/')[-1].split('-')
            names = ('back','Status','Items','Link','Friends','Settings','Load')
            return self.panel(5,18+2*names.index(name),int(slot))
        if key.startswith('UI/Menu/swing-'):
            u = 160+32*(5,4)[int(key.split('-')[-1])]
            return self.icons(0).crop((u,224,u+32,256))
        if key == 'UI/Menu/items/important':
            image = self.sheet(10,4,6)
            return Image.merge('RGBA',[c.point(lambda v:min(255,round(v*(128+d)/128)))
                                       for d,c in zip((35,0,-10,0),image.split())])
        if key.startswith('UI/Menu/items/page-'):
            return self.panel(5,int(key.split('-')[-1]),0)
        if key.startswith(('UI/Menu/items/art-', 'UI/Menu/friends/part-')):
            coords = list(map(int,key.split('-')[1:]))
            image = coords.pop(0) if len(coords) == 7 else 11
            plane,palette,u,v,w,h = coords
            return self.sheet(image,(plane-36)//2,palette).crop((u,v,u+w,v+h))
        if re.fullmatch(r'UI/(Store/panel|Menu/Panel)-\d+-\d+',key):
            panel,slot = map(int,key.split('-')[1:])
            return self.panel(8 if 'Store' in key else 5,panel,slot)
        gear = {'UI/Menu/bracket':(190,6),'UI/Menu/volty-1':(210,5),'UI/Menu/volty-2':(210,9)}
        if key in gear:
            return self.panel(5,*gear[key])
        sheet,shift,palette,crop = {
            'UI/Inventory/paper':(1,4,0,(0,0,256,256)),
            'UI/Inventory/shadow':(1,4,4,(0,0,256,256)),
            'UI/Inventory/wallet-paper':(10,4,0,None),
            'UI/Inventory/wallet-shadow':(10,4,2,None),
            'UI/Inventory/coin':(10,0,1,(38,0,64,26)),
            'UI/Inventory/digits':(10,0,7,(0,224,200,256)),
            'UI/Menu/Gauge':(11,0,1,(0,0,139,20)),
            'UI/Menu/Numbers':(11,0,1,(0,128,200,160)),
            'UI/Menu/Slash':(11,0,1,(200,128,220,160)),
            'UI/Menu/Panel-4':(10,4,4,None),
            'UI/Menu/friends/digits':(37,0,7,(256,128,456,160)),
            'UI/Menu/items/paper-10':(10,4,10,None),
            'UI/Menu/items/scroll':(10,0,5,(160,38,192,76)),
            'UI/Menu/items/selection':(1,0,11,(0,241,256,256)),
            'UI/Save/flag':(1,0,3,(192,0,256,128)),
        }[key]
        return self.sheet(sheet,shift,palette).crop(crop)
