"""Strict reusable BCB-to-native-IR importer, grounded in original code.

Structure:3d7cd0..3d8220; bytecode headers:3d8e60..3d90c0.
This preserves the whole authored graph. Unknown gameplay operations remain
explicit source operations, never silently discarded or replaced with AI.
"""
import hashlib,math,struct
from native_scene_assets import require


def variable(word):
    return dict(bank=word&255,index=(word>>8)&255,bit=(word>>16)&255,modifier=word>>24)


def operand(word,flags,bit):
    if not flags&(1<<bit):return dict(variable=variable(word))
    if flags&(2<<bit):
        value=struct.unpack('<f',struct.pack('<I',word))[0]
        require(math.isfinite(value),'Nonfinite behavior literal')
        return dict(float=value)
    return dict(integer=struct.unpack('<i',struct.pack('<I',word))[0])


def instruction(data,at):
    require(at%4==0 and at+4<=len(data),'Invalid behavior instruction offset')
    op,count,flags=struct.unpack_from('<HBB',data,at)
    start=at+4
    if count&128:
        require(start+4<=len(data),'Truncated extended behavior header')
        flags|=struct.unpack_from('<H',data,start)[0]<<8;start+=4
    count&=127
    require(start+count*4<=len(data),'Truncated behavior operands')
    words=list(struct.unpack_from('<'+'I'*count,data,start));end=start+count*4
    row=dict(offset=at,opcode=op,flags=flags,operands=words,next_offset=end)
    # Operand-flag positions are command-specific (not a generic two-bit
    # encoding per word). These verified forms follow their exact handlers.
    if op==0:
        require(count==0,'Invalid behavior return');row['native']=dict(kind='return')
    elif op in (2,3,4):
        require(count==int(op>=3),'Invalid behavior state command')
        row['native']=dict(kind={2:'advance_step',3:'set_step',4:'set_state'}[op],
            values=[words[0]&65535,words[0]>>16] if op==4 else words)
    elif op==6:
        require(count==2,'Invalid behavior random command')
        row['native']=dict(kind='random_result',minimum=words[0],exclusive_maximum=words[1])
    elif op==0x1000:
        require(count==2,'Invalid behavior assignment')
        row['native']=dict(kind='assign',destination=variable(words[0]),value=operand(words[1],flags,0))
    elif op==0x1005 and words and words[0]>>16&255==255:
        require(count==2,'Invalid behavior bitwise command')
        row['native']=dict(kind='bitwise_and',destination=variable(words[0]),value=operand(words[1],flags,0))
    elif op==0x1007:
        require(count==3 and words[0]>>24<6,'Invalid behavior comparison')
        row['native']=dict(kind='compare',destination=variable(words[0]),
            comparison=('eq','ne','le','lt','ge','gt')[words[0]>>24],
            lhs=dict(variable=variable(words[1])),rhs=operand(words[2],flags,0))
    elif op==0x1009:
        require(count==2,'Invalid behavior branch')
        row['native']=dict(kind='branch',target=words[0],condition=operand(words[1],flags,0),invert=bool(flags&4))
    elif op==0x2001:
        require(count==5,'Invalid behavior movement command')
        row['native']=dict(kind='request_movement',mode=operand(words[0],flags,0),
            scalar=operand(words[1],flags,2),angle=operand(words[2],flags,4),
            target=operand(words[3],flags,6),movement_flags=operand(words[4],flags,8))
    elif op==0x2005:
        require(count==2,'Invalid behavior attack command')
        row['native']=dict(kind='request_attack',selector=operand(words[0],flags,0),parameter=operand(words[1],flags,2))
    elif op==0x2016:
        require(count==2,'Invalid behavior property command')
        row['native']=dict(kind='read_character_property',selector=operand(words[0],flags,0),character=operand(words[1],flags,2))
    return row


def behavior(data):
    require(len(data)>=64 and data[:4]==b'1bcb','Invalid behavior header')
    require(struct.unpack_from('<I',data,4)[0]>>8==0x116,'Unsupported behavior version')
    require(data[8]&1==0 and data[9]&2==0,'Unsupported behavior format flags')
    def u16(p):
        require(0<=p<=len(data)-2,'Behavior table outside asset')
        return struct.unpack_from('<H',data,p)[0]
    def u32(p):
        require(0<=p<=len(data)-4,'Behavior table outside asset')
        return struct.unpack_from('<I',data,p)[0]
    refs=[];groups=[];groups_end=64+16*u16(10);metadata_end=groups_end
    for g in range(u16(10)):
        at=64+g*16;n=u16(at+2);ptr=u32(at+4)
        require(n==0 or ptr>=groups_end,'Invalid behavior state table')
        row=dict(index=g,offset=at,source_id=u16(at),states=[],hooks=[u32(at+8),u32(at+12)])
        refs.extend(row['hooks']);metadata_end=max(metadata_end,ptr+n*20)
        for i in range(n):
            p=ptr+i*20;count=u16(p+2);start=u32(p+4)
            steps=[u32(start+k*4) for k in range(count)]
            sub=dict(index=i,offset=p,source_id=u16(p),steps=steps,hooks=[u32(p+8),u32(p+12),u32(p+16)])
            metadata_end=max(metadata_end,start+count*4)
            refs.extend(steps+sub['hooks']);row['states'].append(sub)
        groups.append(row)
    hooks=[u32(p) for p in range(16,60,4)];refs+=hooks
    nonzero=sorted(set(x for x in refs if x));require(nonzero,'Empty behavior graph')
    start=nonzero[0];require(start>=metadata_end,'Behavior code overlaps metadata')
    rows=[];at=start
    while at<len(data):
        row=instruction(data,at);rows.append(row);at=row['next_offset']
    by_offset={r['offset']:r for r in rows}
    require(all(p in by_offset for p in nonzero),'Behavior entry point not an instruction')
    for r in rows:
        if r.get('native',{}).get('kind')=='branch':
            require(r['native']['target'] in by_offset,'Behavior jump not an instruction')
    return dict(format='radiata.native-combat-behavior-source.v1',source_sha256=hashlib.sha256(data).hexdigest(),
        header_flags=list(data[8:10]),groups=groups,hooks=hooks,entries=nonzero,instructions=rows,
        scope='authored graph and verified core operations; gameplay hooks and execution not implemented')
