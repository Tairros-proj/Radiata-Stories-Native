"""Add field interaction one-shots without replacing existing music and loops."""
import hashlib,json,struct,wave
from extract_native_pregame import render
from field_event_reader import ROOT,TASK,FIELD,INDEX
from field_audio_reader import images,call
from radiata_archive import member,unpack_asset
from native_actor_assets import event_bank
from native_scene_assets import require

ORIGINAL=ROOT/'Native/data/Original'
WORK=ROOT/'work/native-fixes-20261213'
OUT=WORK/'audio'
SAMPLES=ROOT/'work/native-assets-20261030/extracted-v6/resources'
DOORS=(384,385,386,387,165,166,203,172,205,206,207,210,211,180,217)
def bank_for(area):
    if not area:return (SAMPLES/'file-0003/source.opaque').read_bytes()
    folder=FIELD/'map' if area==165 else FIELD/'map/adjacent' if area==203 else TASK/'maps'
    raw=(folder/f'resources/file-{206+area:04d}.bin').read_bytes()
    return unpack_asset(member(raw,9))

def reward():
    # 4013 is the kick reaction. Clip 4 is the find sequence, independent
    # of the initial shoe contact and the later inventory window.
    actor=(WORK/'kick-analysis/file-2139.bin').read_bytes()
    cue=unpack_asset(member(event_bank(actor,INDEX,4013,0x1401),9))
    ticks,op,selector,key,vol,end=struct.unpack_from('<6I',cue,12)
    require((ticks,op,selector,key,vol,end)==(0xb0001ef0,0x80400375,0x600000,7,127,0x30001ef0),
            'Changed acquisition sparkle')
    return key

def notifications():
    # 1b opens a window. Its sound comes from the window's virtual method,
    # not an adjacent event instruction. Validate the slot and sound wrapper
    # in the original field module before binding the common-bank sounds.
    data={name:(base,blob) for name,base,blob in images()}
    def word(image,addr):
        base,blob=data[image]
        return struct.unpack_from('<I',blob,addr-base)[0]
    def field(addr):return word('28',addr)
    cues=set()
    for at,table,expected in (
        (0x392df0,0x15ab0c,6),    # 0a: Dagol pickup
        (0x394d80,0x15b18c,6),    # 18: immediate award, 397588 creates the single-item child
        (0x3977b4,0x15b500,15),   # 18: secondary list only when +0x5f8 is nonzero
        (0x38d13c,0x15ad6c,15),   # 02: wallet rising
        (0x38d174,0x15ad6c,17),   # 02: wallet falling
    ):
        slot=field(at)
        require(slot>>16==0x8f39 and field(at+4)==0x0320f809,'Unexpected window sound dispatch')
        wrapper=word('main',table+(slot&65535))
        require(field(wrapper+0x14)==0x24060000+expected and field(wrapper+0x28)==0x240a0070
            and field(wrapper+0x2c)==call(0x2de350) and field(wrapper+0x30)==0x240b0040,
            'Unexpected field window sound')
        cues.add(expected)
    return sorted(cues)

def render_one(area,key,csm):
    bank=bank_for(area)
    if not area and key in (7,16):
        # Both tracks of the sparkle use one static CC7 volume, no CC11
        # expression. Project the constant gain into the renderer's existing
        # track-gain lane, without modifying the bank or other sequences.
        start=32+struct.unpack_from('<I',bank,36+4*key)[0]
        length=struct.unpack_from('<I',bank,start)[0]
        n=bank[start+9]
        seq=bank[start:start+length]
        require(n=={7:2,16:1}[key] and seq.count(b'\xb0\x00\x07\x65')==n
                and b'\xb0\x00\x0b' not in seq,'Unexpected source gain controls')
        data=bytearray(bank)
        for i in range(n):
            at=12+struct.unpack_from('<I',seq,12+4*i)[0]
            require(seq[at:at+4]==b'\xb0\x00\x07\x65','Not an initial volume command')
            data[start+at+2]=11
        bank=bytes(data)
    return render(bank,csm,key,banked=True,controlled=True)
