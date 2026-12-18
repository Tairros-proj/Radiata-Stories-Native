"""Offline, bounded inspection of source field sounds and their call sites."""
import sys,struct
import field_event_reader as field
from radiata_archive import unpack_asset
from field_event_reader import ROOT,TASK

def images():
    disc=field._disc
    main=disc.elf() if disc else (ROOT/'analysis/transition-loaded-memory.elf').read_bytes()
    n=struct.unpack_from('<I',main,28)[0]
    size,count=struct.unpack_from('<HH',main,42)
    segments=[]
    for i in range(count):
        k,pos,addr,_,length=struct.unpack_from('<5I',main,n+size*i)
        if k==1:
            segments.append((addr,main[pos:pos+length]))
    if disc:
        # The notification table is in the bootstrap segment, while the
        # choice/gear tables reside in the second. Keep virtual addresses.
        base=min(addr for addr,_ in segments)
        data=bytearray(max(addr+len(raw) for addr,raw in segments)-base)
        for addr,raw in segments:
            data[addr-base:addr-base+len(raw)]=raw
        yield 'main',base,bytes(data)
    else:
        for addr,raw in segments:
            yield 'main',addr,raw
    for id in (28,30,31):
        data=unpack_asset(disc.resource(id) if disc else (TASK/f'kick/source/file-{id:04d}.bin').read_bytes())
        yield str(id),struct.unpack_from('<I',data,8)[0],data

def call(addr):return 0xc000000|addr>>2
