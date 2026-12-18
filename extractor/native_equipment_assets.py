"""Descriptor-independent conversion of verified native equipment declarations.

The new-game script's unconditional prefix establishes each actor's equipment.
Conditional gift/inventory branches are deliberately NOT evaluated. This importer
does not execute guest instructions or infer data from rendered appearances.
"""
import hashlib
import struct

from native_scene_assets import require


def bootstrap_equipment(commands, actor):
    """Extract an actor's guaranteed equip prefix, stopping at control flow.

Source800/2 selects the default actor with15, adds items with19, and equips
them with1a. Once a branch appears we cannot certify unconditional reachability
without compiling its expressions; retaining that boundary prevents accidental
application of conditional rewards. Other later actor contexts are independent.
    """
    require(type(actor) is int and 1<=actor<=304,'Invalid equipment actor')
    starts=[i for i,c in enumerate(commands) if c['opcode']==0x15 and c['flags']==1 and c['operands']==[actor]]
    require(len(starts)==1,'Missing or ambiguous equipment bootstrap actor')
    selected=[];possessed=set();boundary=None
    for c in commands[starts[0]+1:]:
        op,flags,w=c['opcode'],c['flags'],c['operands']
        if op in (0,2,0x15):boundary=c['byte_offset'];break
        if op==0x19:
            require(flags==0 and len(w)==1 and w[0]>>24==0,'Unresolved unconditional inventory form')
            require(w[0]>>16>0,'Empty initial inventory quantity')
            possessed.add(w[0]&65535)
        elif op==0x1a:
            require(flags==2 and len(w)==1 and w[0]>>24==0,'Unresolved initial equipment form')
            item=w[0]&65535;slot=w[0]>>16
            require(item in possessed and slot in (1,2),'Unowned/unsupported initial equipment')
            selected.append(dict(item=item,slot=slot,source_offset=c['byte_offset']))
        elif op==0x14:
            # Jack's opening money assignment follows his equipment prefix.
            require(flags==0 and len(w)==3 and w[0]==0xf20 and w[1]==0x06000000,'Unresolved bootstrap expression')
        else:raise ValueError(f'Unresolved equipment bootstrap opcode {op:02x}')
    require(boundary is not None,'Unterminated bootstrap actor prefix')
    return dict(actor=actor,items=selected,source_boundary=boundary,
                scope='guaranteed initial equipment prefix; conditional inventory is not imported')


def item_visual(table, item):
    """Decode source item visuals, preserving unknown and non-prop references.

Source296e5c..68 indexes28bytes/item;296e70..80 uses category byte14>>4.
296f00..48 packs mount suffix fromhalf18 bits7..10 andbyte1b bits6..7.
296f50..74 passes the two leading u16s to297bc0, which only accepts actual
prop IDs3001..3186.297cd0..d24 builds WeaponNN/ShieldNN/AccesoNN names.
    """
    require(type(item) is int and 0<item<1024 and len(table)==1024*28,'Invalid source item table/index')
    raw=table[item*28:(item+1)*28]
    category=raw[0x14]>>4
    require(category in (1,2,3),'Item has no supported equipment category')
    mount_class=(struct.unpack_from('<H',raw,0x18)[0]>>7)&15
    variant=raw[0x1b]>>6
    suffix=mount_class*10+variant
    require(suffix<100,'Unresolved source attachment name overflow')
    mount=('Weapon','Shield','Acceso')[category-1]+f'{suffix:02d}'
    props=[];unused=[]
    for slot,prop in enumerate(struct.unpack_from('<HH',raw)):
        if 3001<=prop<=3186:props.append(dict(slot=slot,actor=prop,model=1,mount=mount))
        elif prop:unused.append(dict(slot=slot,value=prop,reason='outside source prop acceptance range'))
    return dict(item=item,category=category,attachments=props,non_prop_fields=unused,
                source_sha256=hashlib.sha256(raw).hexdigest())


def equipment_visuals(commands, table, actor, *, category=None):
    result=bootstrap_equipment(commands,actor)
    result['visuals']=[dict(item_visual(table,i['item']),equip_slot=i['slot']) for i in result['items']]
    if category is not None:
        require(category in (1,2,3),'Invalid equipment display category')
        result['visuals']=[v for v in result['visuals'] if v['category']==category]
    return result
