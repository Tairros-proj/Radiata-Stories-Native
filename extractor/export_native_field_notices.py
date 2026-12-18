"""Extract native item-notification art, timing curves and item-to-tile bindings."""
import hashlib,json,struct,sys
from PIL import Image
from menu_bank_reader import WORK,ROOT,INDEX,bank
from inventory_reader import items
from native_field_access import access_gates
from native_scene_assets import require
from extract_radiata_assets import fis
from extract_radiata_resources import extract
from radiata_archive import member,unpack_asset
from radiata_paf import frames
from export_native_combat_hud import decode_plane

OUT=WORK/'notices'
SOURCE=WORK/'notice-source'

def wallet_plane(data,shift,palette):
    # This sheet has a 32x16 CLUT, twice the normal CSM1 row pitch.
    # Each palette comprises two groups of eight colors four groups apart.
    pre,size=struct.unpack_from('<II',data,28)
    header=pre+16
    width,height,count,setup,psm=struct.unpack_from('<HHIIH',data,header)
    require((size,width,height,count,psm)==(2048,256,256,65536,19),'Changed wallet atlas')
    colors=header-size+(palette//2)*256+(palette%2)*32
    lut=[]
    for i in range(16):
        r,g,b,a=struct.unpack_from('<4B',data,colors+128*(i//8)+4*(i%8))
        lut.append(bytes([r,g,b,min(255,2*a)]))
    pixels=data[setup+144:setup+144+count]
    return Image.frombytes('RGBA',(256,256),b''.join(lut[(p>>shift)&15] for p in pixels))

def textures():
    resources=(SOURCE/'file-0189.bin').read_bytes()
    def atlas(slot):return unpack_asset(member(resources,slot,member(INDEX,11)))
    # Windows 18/0A and 02 are in PAF group 8. The centered item band
    # references common image 1 (190) and the wallet loads 189:31 into
    # slot 14 (38d420). 0x2c and 0x24 pick upper/lower packed planes.
    common=unpack_asset((SOURCE/'file-0190.bin').read_bytes())
    wallet=atlas(31)
    yield 'paper',decode_plane(common,4,0).crop((0,0,256,256))
    yield 'shadow',decode_plane(common,4,4).crop((0,0,256,256))
    yield 'wallet-paper',wallet_plane(wallet,4,0)
    yield 'wallet-shadow',wallet_plane(wallet,4,2)
    yield 'coin',wallet_plane(wallet,0,1).crop((38,0,64,26))
    # Wallet numbers need the alpha-only cutout, not the opaque shadow
    # palette; ink color is provided by the source sprite's own vertex tint.
    yield 'digits',wallet_plane(wallet,0,7).crop((0,224,200,256))
    for i in range(5):
        info,pixels=fis(atlas(36),palette_bank=i)
        require(info['width']==512 and info['height']==256,'Changed inventory icon page')
        image=Image.frombytes('RGBA',(512,256),pixels)
        image.putalpha(image.getchannel('A').point(lambda x:min(255,x*2)))
        yield f'items-{i}',image

def poses(group,base,count):
    # Each component in the same slide is required to have identical motion.
    # Keep each authored sample (including wallet easing and quantized fades).
    initial,=frames(member(group,base))
    require(initial[:2]==(0,count),'Changed field layout')
    states=[(0,128)]
    for i in (base+2,base+4):
        for t,n,data in frames(member(group,i)):
            require(t>0 and n==count and len(data)==n*(12 if i==base+2 else 16),'Changed slide')
            values=set()
            for index in range(n):
                p=index*(len(data)//n)
                slot,flags,x,y=struct.unpack_from('<IIhh',data,p)
                require(slot==index and y==0 and flags==(32 if i==base+2 else 0x8020),'Unsupported motion')
                alpha=0
                if flags&0x8000:
                    r,g,b,alpha=struct.unpack_from('<4b',data,p+12)
                    require((r,g,b)==(0,0,0),'Unknown color transition')
                values.add((x,alpha))
            (dx,da),=values
            states.append((states[-1][0]+dx,states[-1][1]+da))
    require(abs(states[-1][1])<=1 and all(0<=a<=128 for x,a in states[:-1]),'Invalid slide opacity')
    states[-1]=(states[-1][0],0) # authored 12 + 9x13 fade rounds down one past zero
    return states

def icons():
    # 325b40: item rows are 28 bytes. The art index and elemental color
    # are independent; many items deliberately share the same drawing.
    require(len(items)==28*1024,'Invalid item table')
    for i in range(1024):
        b=items[28*i:28*i+28]
        icon,=struct.unpack_from('<H',b,4)
        kind=b[20]>>4
        bank=b[24]&7 if kind==1 else (b[26]>>4)&7 if kind==2 else 0
        require(icon<128,'Sprite outside selected icon sheet')
        yield icon,bank if 1<=bank<=4 else 0

def gates():
    old=(WORK/'field-vocals/Config/field-talk.txt').read_text().splitlines()
    tag,n,g=old[0].split()
    require(tag=='RADIATA_FIELD_TALK_V1' and len(old)==1+int(n)+int(g),'Invalid talk base')
    # This legacy V1 overlay predates field-pages. Resolve the same
    # thresholds instead of appending every conditional knock notice.
    resolved=access_gates()
    old[1+int(n):]=[f'{m} {t} {cue}' for (m,t),cue in sorted(resolved.items())]
    old[0]=f'{tag} {n} {len(resolved)}'
    return old

def export(overlay=False, *, include_gates=True):
    if not SOURCE.exists():extract(ROOT/'work/disc-image/radiata-stories.iso',SOURCE,[189,190])
    output=WORK/'wallet' if overlay else OUT
    files=[]
    def path(file):
        p=output/file
        require(not p.exists() or p.stat().st_nlink==1,'Shared deployed file')
        p.parent.mkdir(exist_ok=True,parents=True)
        files.append(file)
        return p
    def write(name,lines):
        path(f'Config/{name}.txt').write_text('\n'.join(lines)+'\n',encoding='utf8')
    if overlay:
        for key,image in textures():
            if key in ('digits','coin','wallet-paper','wallet-shadow'):
                image.save(path(f'Textures/UI/Inventory/{key}.png'))
        (output/'manifest.json').write_text(json.dumps(dict(files=files),indent=2)+'\n')
        return
    group=bank(8)
    a=poses(group,180,6)
    b=poses(group,170,4)
    require(len(a)==21 and len(b)==17 and a[10]==(560,128) and b[8]==(276,128),'Changed window movement')
    mapping=list(icons())
    require([mapping[i][0] for i in [339,8,867]]==[32,93,51],'Unknown trainee or loot icon')
    write('field-notice',['RADIATA_FIELD_NOTICE_V1 1024 21 17',*('%d %d'%r for r in mapping+a+b)])
    cat=[]
    for key,image in textures():
        file=f'Textures/UI/Inventory/{key}.png'
        image.save(path(file))
        cat.append(f'notice/{key} "{file}" straight')
    write('field-notice-textures',['RADIATA_TEXTURES_V2',str(len(cat)),*cat])
    if include_gates:
        write('field-talk',gates())
    (OUT/'manifest.json').write_text(json.dumps(dict(files=files,paf_sha256=hashlib.sha256(group).hexdigest()),indent=2)+'\n')
    print(len(files),'files',a,b)
