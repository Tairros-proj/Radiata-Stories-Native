"""Offline battle-entry fields, not a replacement combat simulation.

Command16/17 layout follows verified original handler/consumer work recorded
in the pinned evd_leaf reference. Unknown condition semantics and order fields
stay explicit; this exporter never substitutes a hard-coded Ridley fight.
"""
from native_scene_assets import require


def compile_initialization(operations):
    """Compile verified stat operations to named native fields, no guest words."""
    require(0<len(operations)<=4096,'Invalid combat initialization size')
    def operand(value,destination=False):
        domain=value.get('domain')
        if domain=='literal':
            n=value.get('value');require(not destination and type(n) is int and -2147483648<=n<=2147483647,'Invalid combat literal')
            return f'literal {n}'
        if domain=='event':
            n=value.get('id');require(type(n) is int and 0<=n<=65535,'Invalid event variable')
            return f'event {n}'
        require(domain=='character','Unknown combat operand domain')
        actor=value.get('actor');prop=value.get('property')
        require(type(actor) is int and 0<actor<0x1000000 and prop in (0,1,63),'Unresolved combat stat')
        return f'actor {actor} '+{0:'hp',1:'max_hp',63:'volty'}[prop]
    rows=[]
    for operation in operations:
        op=operation.get('operation');require(op in ('set','multiply','divide'),'Unimplemented native combat arithmetic')
        rows.append(f'{op} {operand(operation["target"],True)} {operand(operation["value"])}')
    return ('RADIATA_COMBAT_SETUP_V1\n'+str(len(rows))+'\n'+'\n'.join(rows)+'\n').encode()


def battle_setup(command):
    w=command['operands']
    require(command['opcode']==0x16 and command['flags']==0 and len(w)>=6,'Unsupported battle setup')
    require(all(type(x) is int and 0<=x<=0xffffffff for x in w),'Invalid battle word')
    require(w[2]>>24==0,'Unknown finish-check control bits')
    checks=[];at=3
    for slot in range(3):
        kind=w[2]>>(8*slot)&255
        if not kind:continue
        require(kind<=0x25 and at<len(w),'Invalid/truncated finish check')
        checks.append(dict(slot=slot,preset=kind,parameter=w[at]));at+=1
    require(len(w)==at+3,'Truncated/trailing battle setup')
    return dict(map=w[0]&65535,bgm=w[0]>>16,options=w[1],finish_checks=checks,
                battle_script=(w[at]&65535) or 1,battle_script_high=w[at]>>16,
                event_file=w[at+1]&65535,event_script=(w[at+1]>>16)&32767,
                manager_flag=w[at+1]>>31,opaque_final=w[at+2])


def battle_character(command):
    w=command['operands']
    require(command['opcode']==0x17 and command['flags']==1 and len(w)==4,'Only explicit battle character entries supported')
    require(all(type(x) is int and 0<=x<=0xffffffff for x in w),'Invalid battle character word')
    require(w[0]<0x1000000,'Unsupported character selector')
    return dict(actor=w[0],entry_half0=w[1]&65535,entry_half1=(w[1]>>16)-65536 if w[1]&0x80000000 else w[1]>>16,
                entry_half2=w[2]&65535,entry_byte3=(w[2]>>16)&255,entry_reserved=w[2]>>24,
                team=w[3]&15,leader_bits=(w[3]>>4)&15,opaque_high=w[3]>>8)


def encounter_entry(commands):
    setup=None;actors=[];transition=None
    for c in commands:
        if c['opcode']==0x16:
            require(setup is None,'Multiple battle configurations need control-flow resolution')
            setup=battle_setup(c)
        elif c['opcode']==0x17:
            require(setup is not None,'Battle entry before setup');actors.append(battle_character(c))
        elif c['opcode']==0xa and c['flags']==2:
            require(not c['operands'] and setup is not None and actors,'Invalid battle mode handoff')
            require(transition is None,'Multiple battle handoffs need control-flow resolution');transition=c['byte_offset']
    require(transition is not None,'No explicit battle mode handoff')
    require(len({a['actor'] for a in actors})==len(actors),'Duplicate battle actor')
    # Preserve the source's actual initialization, including dependent temporary
    # arithmetic. Do not replace HP/Volty policy with guessed encounter stats.
    pending=set();initial=[]
    setup_at=next(c['byte_offset'] for c in commands if c['opcode']==0x16)
    for c in reversed([c for c in commands if c['opcode']==0x14 and c['byte_offset']<setup_at]):
        if len(c['operands'])!=3:continue
        control,lhs,rhs=c['operands'];target=control>>4&15;source=control>>8&15;op=control&7
        if target!=2 and not(target==1 and lhs in pending):continue
        require(control>>12==0 and not control&8 and target in (1,2) and source in (1,2,15),'Unsupported battle property initialization')
        def address(domain,value):
            if domain==2:return dict(domain='character',actor=value&0xffffff,property=value>>24)
            if domain==1:return dict(domain='event',id=value)
            return dict(domain='literal',value=value if value<0x80000000 else value-0x100000000)
        initial.append(dict(source_offset=c['byte_offset'],operation=('set','add','subtract','multiply','divide','modulo','and','or')[op],
                            target=address(target,lhs),value=address(source,rhs)))
        if target==1 and op==0:pending.discard(lhs)
        if source==1:pending.add(rhs)
    require(not pending,'Unbound battle initialization event values')
    return dict(format='radiata.battle-entry.v1',setup=setup,actors=actors,source_transition=transition,
        initialization=list(reversed(initial)),
        unresolved=['finish-check preset semantics','character order half fields','battle AI/attack/plugin data','Volty trigger/damage behavior'])
