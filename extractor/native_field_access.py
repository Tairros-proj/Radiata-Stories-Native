"""Resolve first-control access from ordered RBAD rows and owning door tasks.

An NPC room can contain a 'nobody answered' message without actually taking
that branch. Only emit a gate when the active path suppresses map transfer.
"""
from export_native_field_district import WORK, STUBS, verify_routes
from field_event_reader import commands, source
from native_scene_assets import require


def program(path):
    return {pc:(op,f,w) for pc,op,f,_,w in commands(source(path))}


def assignments():
    # Global schedule 184 branches by story id. At 500 its list is the
    # same pair of temporary assignments issued by event 500/5.
    global_schedule = program('s/184/0')
    start = global_schedule[0x21fc]
    require(start == (2,0,[0x02000009,3,500]), 'Unknown story schedule dispatch')
    assigned = {}
    for pc,(op,f,w) in global_schedule.items():
        if pc < 0x220c + 4*(start[2][0]&0xffffff):
            continue
        if not op:
            break
        require((op,f)==(0xc0,1), 'Unsupported assignment task')
        assigned[w[0]] = w[1]
    initial = {w[0]:w[1] for op,f,w in program('e/500/5/0').values() if (op,f)==(0xc0,1)}
    require({k:v for k,v in initial.items() if v&65535} == assigned and assigned,
            'Unresolved temporary schedule')
    return assigned


def jump(next_pc, packed):
    delta = packed & 0xffffff
    return next_pc + 4*(delta - (0x1000000 if delta & 0x800000 else 0))


def absent_response(area, slot, flags, assigned):
    """Trace only the absent-resident path. Reject new schedules, don't guess."""
    code = program(f'm/{area}/{slot}')
    pc = 12
    # Some halls dispatch through a story-dependent local wrapper.
    while code[pc][0]==2:
        branch,flag,value = code[pc][2]
        require(branch>>24==1 and flags.get(flag,0)!=value, 'Unhandled story door override')
        pc += 16
    if code[pc][0]==4:
        _,mode,args = code[pc]
        require(mode in (3,0x83) and code[pc+8][0]==0, 'Unknown local door task')
        code = program(f'm/{area}/{args[0]&65535}')
    require(code[0x18][:2]==(0x15,1), 'Missing door resident')
    actor = code[0x18][2][0]&65535
    # CheckCondition 0x0d (0x2c8744): actor schedule equals zero.
    branch,subject,schedule = code[0x20][2]
    require(code[0x20][0]==2 and branch>>24==13 and not subject and not schedule
            and not assigned.get(actor), f'Unsupported active door resident {actor}')
    pc = jump(0x30,branch)
    bits = {**flags,99:1,916:0}
    group = cue = None
    for _ in range(24):
        op,f,w = code[pc]
        pc += 4*(1+len(w))
        if op==0:
            require(bool(bits[99]) != bool(cue), 'Ambiguous door outcome')
            return cue
        if op==2:
            if len(w)==3:
                require(w[0]>>24==1, 'Unsupported cleanup branch')
                if bits.get(w[1],0)!=w[2]:
                    continue
            pc = jump(pc,w[0])
        elif op==0x10:
            bits[w[0]&65535] = w[0]>>16
        elif op==6:
            group, = w
        elif op==4:
            require(group==810 and f==1 and not cue, 'Unknown door notice')
            cue = group*100+w[0]
        else:
            require(op in (3,0xf,0x8a), 'Unsupported cleanup task')
    raise ValueError('Loop in absent resident branch')


def access_gates(routes=None, *, story=None):
    flags, links = verify_routes(WORK) if routes is None else routes
    assigned = assignments()
    gates = {}
    for (area,trigger),(dest,slot) in links.items():
        if not slot:
            continue
        code = program(f'm/{area}/{slot}')
        group = cue = None
        for pc,(op,f,w) in code.items():
            if op==6:
                group, = w
            if op!=4:
                continue
            if group==500:
                require(not dest and w==[7] and flags.get(107)==1, 'Unknown story boundary')
                # Resolve the door task in the same story state used to select
                # the field meshes, not just any event mentioned by its code.
                require(code[pc-40] == (2, 0, [0x81000009, 107, 1]) and
                        code[pc-16] == (16, 0, [107]) and f == 1, 'Changed story door gate')
                if story is not None:
                    story[area,trigger] = group,w[0]
            elif group in (809,810):
                # 210/7's explicit lock ends before the generic door body.
                require(f==0x81 and (not dest or code[pc+8][0]==0), 'Changed gate dialogue call')
                cue = group*100+w[0]
            else:
                # Normal Confirm skips the exceptional flag 916 path and
                # sets 99. The local task may clear 99 to cancel entry.
                require(code[12]==(16,0,[916]) and code[0x170]==(2,0,[23])
                        and code[0x1d4]==(16,0,[0x10063]) and f==0x83
                        and code[pc+8][2][1:]==[99,0], 'Unknown door return convention')
                cue = absent_response(area,w[0]&65535,flags,assigned)
                for opcode,_,args in code.values():
                    if opcode==2 and len(args)==3 and args[0]>>24==1 and args[1] in (705,717):
                        require(flags.get(args[1],0)!=args[2], 'Story room access changed')
            break
        if cue:
            require(not dest or dest in STUBS, 'Dialogue blocks a reachable area')
            gates[area,trigger] = cue
        else:
            require(dest not in STUBS, 'Empty scene with no stop event')
    return gates
