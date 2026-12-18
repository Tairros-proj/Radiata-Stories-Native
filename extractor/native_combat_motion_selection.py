"""Offline source selection for equipped combat motion banks.

This decodes resource tags, not action gameplay or inferred motion meanings.
Source3a6000..6154 chooses tagged banks;3cee60..bc uses the same slot for Volty.
"""
import struct
from native_scene_assets import require


def tagged_motion_slot(descriptor, *, model, weapon_class, profile=0, role=0):
    require(type(model) is int and 1<=model<=255 and type(weapon_class) is int and 0<=weapon_class<16,
            'Invalid motion model/weapon class')
    require(type(profile) is int and 0<=profile<16 and type(role) is int and 0<=role<3,'Invalid motion role/profile')
    require(len(descriptor)>=8 and descriptor[:4]==b'Kods','Expected tagged motion descriptor')
    control,=struct.unpack_from('<I',descriptor,4)
    count=control&65535;mode=(control>>20)&3;unit=2 if mode else 4
    require(control&0xe0000000==0x60000000 and mode<=1 and 1<count<=16384 and
            len(descriptor)>=8+2*count*unit,'Invalid tagged descriptor extent')
    tags=[int.from_bytes(descriptor[8+(count+i)*unit:8+(count+i+1)*unit],'little') for i in range(count)]
    offsets=[int.from_bytes(descriptor[8+i*unit:8+(i+1)*unit],'little') for i in range(count)]
    alternate=model if model&1 else model-1
    fallback=None
    # Source scans from slot1 and stops on an absent member. Count includes
    # its final end sentinel. Preserve source first exact/last fallback order.
    for slot in range(1,count-1):
        if offsets[slot]==(1<<(unit*8))-1 or offsets[slot+1]<=offsets[slot]:break
        tag=tags[slot]&65535
        if tag&63 != role+profile*10 or (tag>>6)&63 not in (model,alternate):continue
        kind=tag>>12
        if kind==weapon_class:return slot
        if not kind:fallback=slot
    require(fallback is not None,'No source-selected equipped motion bank')
    return fallback


def direct_weapon_motion_slot(*, model, weapon_class):
    """Source protagonist branch3a5fa8..c4, explicitly selected by caller."""
    require(type(model) is int and 1<=model<=255 and type(weapon_class) is int and 0<weapon_class<16,
            'Unresolved direct weapon motion slot')
    odd=model if model&1 else model-1
    return 5 if odd==3 else weapon_class
