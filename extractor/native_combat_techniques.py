"""Strict offline importer for source-authored technique actions and hit records.

0CPA layout is grounded in original battle loader3847d8..38494c and action
decoder385370..385508. This is structured, editable extraction, not a claim
that opaque flags/damage formulas have native runtime implementations.
"""
import hashlib,math,struct
from native_scene_assets import require


def attack_parameters(raw):
    require(len(raw)==60,'Invalid attack parameter record')
    # These fields are typed by385f30..3861cc. Their gameplay meanings are
    # intentionally not guessed from numbers alone. Source rotations are
    # u16 degrees; runtime converts them with pi/180.
    radius,secondary=struct.unpack_from('<ff',raw,0x10)
    require(math.isfinite(radius) and math.isfinite(secondary),'Nonfinite attack parameter')
    return dict(parameter_index=raw[0],flags_01=raw[1],
        flags_02=raw[2],parameter_u8_03=raw[3],parameter_u16_04=struct.unpack_from('<H',raw,4)[0],
        angle_degrees_06=struct.unpack_from('<H',raw,6)[0],
        parameter_u16_08=struct.unpack_from('<H',raw,8)[0],angle_degrees_0a=struct.unpack_from('<H',raw,10)[0],
        parameter_u16_0c=struct.unpack_from('<H',raw,12)[0],flags_0e=raw[14],parameter_u8_0f=raw[15],
        parameter_float_10=radius,parameter_float_14=secondary,
        parameter_u16_18=struct.unpack_from('<H',raw,24)[0],parameter_u16_1a=struct.unpack_from('<H',raw,26)[0],
        effect_pairs=[list(struct.unpack_from('<II',raw,28+i*8)) for i in range(4)])


def techniques(data):
    require(len(data)>=64 and data[:4]==b'0CPA','Invalid technique header')
    version=struct.unpack_from('<I',data,4)[0]
    require(version>>8==0x20a,'Unsupported technique version')
    count=struct.unpack_from('<H',data,8)[0]
    require(0<count<=256,'Invalid technique section count')
    at=64;sections=[]
    for section in range(count):
        require(at+12<=len(data),'Truncated technique section')
        size=struct.unpack_from('<H',data,at+10)[0]
        require(size>=12 and at+size<=len(data),'Invalid technique section extent')
        end=at+size;maximum,combos=data[at+3],data[at+4]
        start=at+12+((combos*(combos+1)+3)&~3)
        require(start<=end,'Technique combo matrix outside section')
        actions=[];p=start;last=-1
        while p<end:
            require(p+16<=end,'Truncated technique action')
            action=struct.unpack_from('<H',data,p)[0];n=data[p+2]
            require(last<action<maximum and p+16+n*60<=end,'Invalid action ordering/extent')
            parameters=[attack_parameters(data[p+16+i*60:p+76+i*60]) for i in range(n)]
            require(all(r['parameter_index']==i for i,r in enumerate(parameters)),
                'Sparse attack parameter records require an explicit decoder')
            actions.append(dict(action=action,source_offset=p,flags_03=data[p+3],
                metadata=list(data[p+4:p+16]),parameters=parameters))
            last=action;p+=16+n*60
        sections.append(dict(source_offset=at,selectors=list(data[at:at+3]),
            default_actions=list(data[at+5:at+10]),action_upper_bound=maximum,
            combo_count=combos,combo_matrix=[list(data[at+12+i*(combos+1):at+12+(i+1)*(combos+1)]) for i in range(combos)],actions=actions))
        at=end
    #3b0e20/3ae640 copy bytes3..15 of header+10's auxiliary record into
    # the source reaction-probability bank. Null uses3ae5d0 defaults.
    probability=struct.unpack_from('<I',data,16)[0]
    require(not probability or at<=probability<=len(data)-16,'Reaction probability record outside technique tail')
    weights=list(data[probability+3:probability+16]) if probability else [20,70,80,90,95,60,40,30,20,40,60,70,80]
    # The header keeps two bounded offsets beyond the block stream; leave
    # auxiliary data offline. It must not be silently treated as game actions.
    return dict(format='radiata.native-technique-source.v1',sections=sections,reaction_weights=weights,
        source_sha256=hashlib.sha256(data).hexdigest(),unresolved_tail=dict(offset=at,bytes=len(data)-at,sha256=hashlib.sha256(data[at:]).hexdigest()),
        scope='decoded authored action metadata; action selection, parameter meanings and damage formula not certified')
