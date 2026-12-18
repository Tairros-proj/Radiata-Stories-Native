"""Compile the field command wheel and original paper/label layers offline.

Physical 30:410e70 chooses six PAF layouts from table 41a6c0.
40ef70 reads pairs of persistent switches (zero=normal, one=skip,
two=reject confirm, three=do not construct). 410454/410484 also omit
Load and Friends from traversal during a battle (flag 220).
"""
from pathlib import Path
import json
import math
import struct

from PIL import Image
from export_native_combat_hud import decode_plane
from export_native_field_notices import SOURCE, INDEX, wallet_plane
from field_audio_reader import images
from field_event_reader import ROOT, source, commands
from menu_bank_reader import bank
from native_scene_assets import require
from radiata_archive import unpack_asset, member
from radiata_paf import frames

WORK = ROOT/'work/native-menu-20261213'
PANELS = bank(5)
_, BASE, CODE = next(img for img in images() if img[0] == '30')
SHEET = (SOURCE/'file-0189.bin').read_bytes()
ATLAS = {10: unpack_asset(member(SHEET, 31, member(INDEX,11))),
         11: unpack_asset(member(SHEET, 35, member(INDEX,11))),
         1: unpack_asset((SOURCE/'file-0190.bin').read_bytes())}


class Export:
    def __init__(self, name):
        self.dest = WORK/name
        self.files = []
        self.art = {}

    def path(self, file):
        p = self.dest/file
        require(not p.exists() or p.stat().st_nlink == 1, 'Refusing to change a shared install')
        p.parent.mkdir(exist_ok=True, parents=True)
        self.files.append(file)
        return p

    def texture(self, key, image=None, path=None):
        if image is not None:
            path = f'Textures/UI/Menu/{key}.png'
            image.save(self.path(path))
        require(key not in self.art and path, 'Duplicate menu texture')
        self.art[key] = path
        return key

    def finish(self, name, rows):
        def write(file, lines):
            self.path(f'Config/{file}.txt').write_text('\n'.join(lines)+'\n', encoding='utf8')
        write(name, rows)
        write(name+'-textures', ['RADIATA_TEXTURES_V2', str(len(self.art)),
                                *(f'{k} "{file}" straight' for k,file in self.art.items())])
        manifest = self.dest/'manifest.json'
        require(not manifest.exists() or manifest.stat().st_nlink == 1, 'Shared manifest')
        manifest.write_text(json.dumps(dict(files=self.files), indent=2)+'\n')
        print(self.dest, len(self.files), 'files', len(self.art), 'textures')


def root_flags():
    labels = ['Status','Items','Link','Friends','Settings','Load']
    slots = struct.unpack_from('<6I', CODE, 0x41a6c0-BASE)
    require(slots == (20,22,24,26,28,30), 'Changed merchant-free field commands')
    jumps = struct.unpack_from('<6I', CODE, 0x41af74-BASE)
    flags = [(struct.unpack_from('<I', CODE, addr-BASE)[0] & 65535) for addr in jumps]
    require(flags == list(range(439,451,2)), 'Unknown menu switch block')
    # Initial assignments persist until the later Link tutorial.
    start = {w[1]&65535: w[2] for _,op,f,_,w in commands(source('e/800/2/0'))
             if op==20 and len(w)==3 and w[0]==0xf00 and w[1]>>16==1 and w[1]&65535 in flags}
    require(start == {443:3}, 'Changed initial menu gates')
    return [(name,panel,[1,2,2,0][start.get(flag,0)]) for name,panel,flag in zip(labels,slots,flags)]


def root_motion():
    # Button reveal: 40e920; active state: 40e850. Deactivation runs
    # 38 (or 40 when retaining the current paper palette).
    tracks = []
    for index in (32,34,36,38,40):
        pos, alpha = 0, 0
        track = [(0,0)]
        for time,n,packet in frames(member(PANELS,index)):
            require(n==(3 if index<36 else 4) and time==len(track), 'Changed command animation')
            dxs = set()
            off = 0
            for i in range(3):
                slot,mask,dx,y = struct.unpack_from('<IIhh',packet,off)
                require(slot==i and mask in (32,65568) and y==0,'Unknown button movement')
                dxs.add(dx)
                off += 12
                if mask==65568:
                    expected = (10,44,65 if index==36 else 1,0)
                    require(struct.unpack_from('<4B',packet,off)==expected and i==1, 'Button palette')
                    off += 4
            if n==4:
                slot,mask,r,g,b,da = struct.unpack_from('<II4b',packet,off)
                require((slot,mask,r,g,b)==(3,0x8000,0,0,0),'Unknown label fade')
                off += 12
                alpha += da
            require(len(packet)==off,'Trailing button bytes')
            dx, = dxs
            pos += dx
            track.append((pos,alpha))
        tracks.append(track)
    require([t[-1] for t in tracks] == [(42,0),(-42,0),(16,115),(-16,-115),(-16,-115)],
            'Changed button endpoints')
    return [f'{dx} {x} {a}' for (dx,_),(x,a) in zip(tracks[0],tracks[2])]


def root():
    out = Export('root2')
    rows = ['RADIATA_FIELD_MENU_V1 4 6']
    for palette,path in [(0,'Inventory/wallet-paper'),(2,'Inventory/wallet-shadow'),(4,'Menu/Panel-4')]:
        out.texture(f'root/paper-{palette}',path=f'Textures/UI/{path}.png')
    # Half-turns and mirrored halves converted into upright, independent
    # texture coordinates so native overlays require no signed viewports.
    def emit(index, name):
        (_,count,raw), = frames(member(PANELS,index))
        require(count == 4, 'Expected four root parts')
        offset = 0
        for i in range(count):
            slot, mask, _, _, _, x,y,u,v,px,py,w,h,sx,sy = struct.unpack_from('<5I2h2H2h2H2f',raw,offset)
            offset += 44
            require(i==slot and mask in (0x55555,0x151555) and (px,py)==(0,0),'Changed menu root')
            if mask==0x55555:
                tint = list(struct.unpack_from('<4B',raw,offset))
                offset += 4
            image,plane,pal,blend,turn = struct.unpack_from('<4Bf',raw,offset)
            offset += 8
            if mask==0x151555:
                corners = struct.unpack_from('<16B',raw,offset)
                offset += 16
                tint = [round(sum(corners[j::4])/4) for j in range(4)]
            require(image in (10,11) and pal&15==1 and plane in (36,44) and not blend, 'Changed root skin')
            palette=pal>>4
            x,y,w,h = x+320,y+240,w*sx,h*sy
            if image==10:
                key=f'root/paper-{palette}'
                require(key in out.art and sx>0 and sy>0 and turn==0,'Unknown paper variant')
            else:
                atlas = decode_plane(ATLAS[image], (plane-36)//2, palette)
                tile = atlas.crop((u,v,u+round(w/sx),v+round(h/sy)))
                if index==18 and slot==0:
                    # This half is darker at the outer edge and reaches the
                    # right paper's exact tint at the join. A uniform mean
                    # exposes the join as a vertical stripe in bright light.
                    require(corners==(100,100,100,128)*2+(128,)*8,
                            'Changed parchment gradient')
                    tile.putdata([tuple(round(c*(100+28*(p//tile.width)/(tile.height-1))/128)
                                        for c in rgba[:3])+(rgba[3],)
                                  for p,rgba in enumerate(tile.getdata())])
                    tint=[128]*4
                if abs(turn)>.01:
                    require(abs(abs(turn)-math.pi/2)<.001, 'Unexpected paper turn')
                    tile = tile.transpose(Image.Transpose.ROTATE_90 if turn>0 else Image.Transpose.ROTATE_270)
                    w,h = h,w
                    if turn>0:y-=h
                    else:x-=w
                if w<0:
                    # Negative X scale mirrors this vignette's texels.
                    # Its authored x=-2 is the left edge of the right half.
                    require(index==18 and slot==3,'Unexpected mirror')
                    tile=tile.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
                    w=-w
                key = out.texture(f'root/{name}-{slot}',tile)
            row = ' '.join([key,*(f'{a:.7g}' for a in (x,y,w,h,*tint))])
            rows.append(row)
            if i==1:
                selected = row.replace('root/paper-0 ','root/paper-4 ')
        require(offset==len(raw), 'Trailing menu root bytes')
        if index!=18:rows.append(selected)

    emit(18,'back')
    for name,index,enabled in root_flags():
        rows.append(f'{name} {enabled}')
        emit(index,name)
    rows.extend(root_motion())
    out.finish('field-menu',rows)
