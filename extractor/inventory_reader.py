"""Audit personal inventory rows and the corresponding item/name records."""
import struct,sys
import field_event_reader as field
from field_event_reader import ROOT,TASK,EXTRACTED,alphabet,unpack_asset

def file(i):
    if field._disc:
        return unpack_asset(field._disc.resource(i))
    d=(ROOT/'work/native-combat-20261102/battle-tables') if i!=24 else TASK/'kick/source'
    return unpack_asset((d/f'file-{i:04d}.bin').read_bytes())
roster=file(18)
items=file(23)
names=file(24)
letters=alphabet(field._disc.resource(26) if field._disc else (EXTRACTED/'resources/file-0026.bin').read_bytes())
def name(id):
    chars=[]
    for w in struct.unpack_from('<21H',names,id*42):
        if w==0:break
        index=(w&255)-16+(w>>8)*240
        chars.append(' ' if w==1 else letters[index] if (w&255)>=16 and index<len(letters) else '?')
    return ''.join(chars)

def sales(i):
    return struct.unpack_from('<2I',items,28*i+12)
