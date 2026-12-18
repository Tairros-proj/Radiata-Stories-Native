"""Compile decoded combat behavior to bounded, named native operations.

The runtime never reads BCB bytes, numeric source opcodes, or packed variables.
Unsupported source behavior is retained as an explicit diagnostic trap at the
same graph position. This does not implement the complete source AI scheduler.
"""
import argparse
import collections
import json
import hashlib
import math
import struct
from pathlib import Path


class Unsupported(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise ValueError(message)


def supported(condition, message):
    if not condition:
        raise Unsupported(message)


def integer(value):
    supported(type(value) is int and -2147483648 <= value <= 2147483647, 'integer outside native range')
    return value


def register(value, comparison=False, whole=False):
    supported(set(value) == {'bank', 'index', 'bit', 'modifier'}, 'invalid register schema')
    bank, index, bit, modifier = (value[key] for key in ('bank','index','bit','modifier'))
    supported(all(type(x) is int for x in (bank,index,bit,modifier)), 'noninteger register field')
    supported(bit == 255 or not whole and 0 <= bit < 32, 'unsupported bit-addressed register form')
    supported(modifier == 0 or comparison and 0 <= modifier < 6, 'register modifier unresolved')
    banks = {0:('actor',12), 1:('group',8), 2:('single',1), 4:('shared',8), 5:('result',16), 6:('condition',8)}
    supported(bank in banks, 'shared/reference register bank unresolved')
    name, count = banks[bank]
    supported(0 <= index < count, 'register index outside independently verified capacity')
    return f'{name} {index}' if bit==255 else f'bit {name} {index} {bit}'


def operand(value, allow_float=False):
    supported(type(value) is dict and len(value) == 1, 'invalid operand schema')
    if 'integer' in value:
        return f'integer {integer(value["integer"])}'
    if 'variable' in value:
        return 'register ' + register(value['variable'])
    if allow_float and 'float' in value:
        number=value['float'];supported(type(number) in (int,float) and math.isfinite(number),'invalid float operand')
        return 'float '+repr(float(number))
    raise Unsupported('noninteger source operand conversion unresolved')


def literal(value, expected):
    return value == {'integer': expected}


def compile_catalog(source, order_groups=None):
    require(source.get('format') == 'radiata.native-combat-behavior-source.v1', 'Wrong decoded behavior format')
    rows = source['instructions']
    if order_groups is not None:
        require(len(order_groups)==31 and all(type(x) is int and -128<=x<=127 for x in order_groups),'Invalid authored order-group mapping')
    require(0 < len(rows) <= 65536, 'Behavior instruction count exceeds limit')
    offsets = [row['offset'] for row in rows]
    require(all(type(n) is int and n >= 0 for n in offsets) and offsets == sorted(set(offsets)), 'Invalid instruction offsets')
    mapping = {offset:index for index,offset in enumerate(offsets)}
    entries=[]
    state_destinations=set()
    def entry(kind, group, state, slot, offset):
        if offset:
            require(offset in mapping, 'Entry references missing instruction')
            require(all(type(x) is int and 0 <= x <= 65535 for x in (group,state,slot)), 'Invalid behavior entry index')
            entries.append((kind,group,state,slot,mapping[offset]))
    for slot, offset in enumerate(source['hooks']):
        require(slot < 11, 'Unsupported program hook count')
        entry('program_hook',0,0,slot,offset)
    for group in source['groups']:
        g=group['index']
        for slot,offset in enumerate(group['hooks']):
            require(slot < 2, 'Unsupported group hook count');entry('group_hook',g,0,slot,offset)
        for state in group['states']:
            s=state['index']
            for step,offset in enumerate(state['steps']):
                entry('step',g,s,step,offset)
                if step == 0 and offset:
                    state_destinations.add((g,s))
            for slot,offset in enumerate(state['hooks']):
                require(slot < 3, 'Unsupported state hook count');entry('state_hook',g,s,slot,offset)
    require(0 < len(entries) <= 4096 and len({e[:4] for e in entries}) == len(entries), 'Invalid/duplicate behavior entries')
    instructions=[];unsupported=[];counts=collections.Counter()
    for row in rows:
        n=row.get('native',{});kind=n.get('kind');flags=row['flags'];op=row['opcode'];words=row['operands']
        try:
            if kind == 'return':
                supported(flags==0,'return flags unresolved');line='return'
            elif op==1:
                supported(flags==0 and not words,'reset lifecycle form unresolved');line='reset_behavior'
            elif kind in ('advance_step','set_step','set_state'):
                supported(flags==0,'state command flags unresolved')
                if kind=='advance_step':line=kind
                elif kind=='set_step':
                    value=n['values'][0];supported(type(value) is int and 0<=value<=65535,'step out of range');line=f'set_step {value}'
                else:
                    g,s=n['values'];supported((g,s) in state_destinations,'dynamic/unavailable state destination');line=f'set_state {g} {s}'
            elif kind in ('assign','bitwise_and'):
                supported(flags&~3==0,'assignment flags unresolved')
                line=f'{kind} {register(n["destination"],whole=kind!="assign")} {operand(n["value"],allow_float=kind=="assign")}'
            elif kind=='compare':
                supported(flags&~3==0,'comparison flags unresolved')
                comparison=n['comparison'];supported(comparison in ('eq','ne','le','lt','ge','gt'),'unknown comparison')
                line=f'compare {register(n["destination"],True)} {comparison} {operand(n["lhs"],True)} {operand(n["rhs"],True)}'
            elif kind=='branch':
                supported(flags&~7==0,'branch flags unresolved')
                require(n['target'] in mapping,'Branch outside instruction graph')
                line=f'branch {mapping[n["target"]]} {int(n["invert"])} {operand(n["condition"])}'
            elif kind=='random_result':
                supported(flags==0,'random command flags unresolved')
                low=integer(n['minimum']);high=integer(n['exclusive_maximum'])
                supported(low<=high,'descending random range unresolved');line=f'random_result integer {low} integer {high}'
            elif kind=='read_character_property':
                supported(flags==5, 'character property flags unresolved')
                properties={0:'read_health_percent',1:'read_identity',2:'read_state_mask',3:'read_special_readiness',
                            5:'read_attack_result',6:'read_action_availability',7:'read_category3_availability',
                            8:'read_alternate_eligibility',9:'read_selection_eligibility',22:'read_control_response_chance',23:'read_normal_response_chance'}
                selector=n['selector'].get('integer')
                if selector in (12,13,14,15):
                    supported(literal(n['character'],-2),'profile support actor scope unresolved')
                    line=f'read_profile_support {selector}'
                elif selector==17:
                    supported(literal(n['character'],-2) or literal(n['character'],-3),'action metric actor scope unresolved')
                    line='read_action_metric '+('self' if literal(n['character'],-2) else 'target')
                else:
                    supported(literal(n['character'],-2),'non-self character adapter unresolved')
                    supported(type(selector) is int and selector in properties,'character property adapter unresolved')
                    line=properties[selector]
            elif op==0x2001:
                supported(flags&~0x3ff==0 and len(words)==5,'movement operands/flags unresolved')
                from native_combat_behavior import operand as source_operand
                values=[source_operand(word,flags,2*index) for index,word in enumerate(words)]
                supported(literal(values[3],-3) or 'variable' in values[3],
                          'movement target must be current target or native target register')
                line='request_movement '+' '.join(operand(value,allow_float=index in (1,2)) for index,value in enumerate(values))
            elif kind=='request_attack':
                supported(flags&~15==0 and (literal(n['parameter'],0) or n['parameter']=={'float':0.0}), 'attack scalar adapter unresolved')
                if literal(n['selector'],106):line='request_special_attack integer 0'
                else:
                    selector=n['selector'].get('integer')
                    supported('variable' in n['selector'] or type(selector) is int and (0<=selector<100 or selector in (103,108)),
                              'attack selector adapter unresolved')
                    line='request_attack '+operand(n['selector'])
            elif op in (0x2015,0x200c):
                supported(flags==1 and (words==[0xfffffffe] or op==0x2015 and words==[0xfffffffd]), 'non-self character selector unresolved')
                line='read_target_action_status' if words==[0xfffffffd] else {0x2015:'read_action_status',0x200c:'read_target'}[op]
            elif op==0x201a:
                supported(flags==1 and words in ([0xfffffffe],[0xfffffffd]),'interaction-history actor scope unresolved')
                line='read_interaction_history '+('self' if words[0]==0xfffffffe else 'target')
            elif op==0x2018:
                supported(flags==1 and words in ([0xfffffffe],[0xfffffffd]),'team query actor scope unresolved')
                line='read_team_info '+('self' if words[0]==0xfffffffe else 'target')
            elif op==0x2022:
                supported(flags==1 and words==[8], 'queued order type adapter unresolved')
                line='cancel_special_orders'
            elif op==0x2020:
                supported(flags==1 and words==[0xfffffffe], 'non-self active-order selector unresolved')
                line='read_active_order'
            elif op==0x16:
                supported(flags==0 and not words,'nested selection hook form unresolved');line='run_selection_hook'
            elif op==0x2021:
                supported(flags&~3==0 and len(words)==1,'selection staging form unresolved')
                from native_combat_behavior import operand as source_operand
                line='stage_action_selection '+operand(source_operand(words[0],flags,0))
            elif op==0x2000:
                supported(flags==0 and not words,'stop movement form unresolved');line='stop_movement'
            elif op==0x200f:
                supported(flags in (0,1) and len(words)==1,'action control operand unresolved')
                from native_combat_behavior import operand as source_operand
                line='set_action_control '+operand(source_operand(words[0],flags,0))
            elif op==0x2006:
                supported(flags&~15==0 and len(words)==2,'facing operands unresolved')
                from native_combat_behavior import operand as source_operand
                angle=source_operand(words[0],flags,0);target=source_operand(words[1],flags,2)
                supported(literal(target,-3) or 'variable' in target,'facing actor scope unresolved')
                line=('face_current_target '+operand(angle,allow_float=True)) if literal(target,-3) else ('face_target '+operand(angle,allow_float=True)+' '+operand(target))
            elif op==0xe002:
                supported(flags==4 and len(words)==2 and words[1]==0xfffffffe,'team relation actor scopes unresolved')
                from native_combat_behavior import operand as source_operand
                other=source_operand(words[0],flags,0)
                supported('variable' in other,'team relation needs a native actor handle')
                line='read_same_team '+operand(other)
            elif op==0x2029:
                supported(flags in (0,1) and len(words)==1,'combo probability operand unresolved')
                from native_combat_behavior import operand as source_operand
                line='raise_combo_chance '+operand(source_operand(words[0],flags,0))
            elif op==0x2009:
                supported(flags==0 and not words,'target action operand unresolved');line='request_target_action'
            elif op==0x2026:
                supported(flags==0x55 and words in ([4,3,0,0],[0,0,0,0]),'condition kind/response/operand adapter unresolved')
                line='watch_priority_targets' if words[0]==4 else 'clear_behavior_conditions'
            elif op==0x201f:
                supported(len(words)==3 and flags&~0x3f==0,'target query operands unresolved')
                selector=words[0];supported(selector&~0xfffff==0,'target query flags unresolved')
                mode=selector&65535
                supported((flags==0x15 and words[1:]==[0,0]) or (mode==2 and flags in (0x11,0x15) and words[2]==0),'target query operands unresolved')
                modes={0:'distance',2:'status',3:'shuffle',6:'distance',8:'unfiltered',9:'unfiltered',11:'targets_origin',
                       12:'unfiltered',13:'same_team_others',14:'same_team',15:'different_team',16:'least_targeted',21:'active_player'}
                supported(selector&65535 in modes,'target query mode unresolved')
                line='query_targets '+modes[selector&65535]+' '+' '.join(str(int(bool(selector&(1<<bit)))) for bit in (16,17,18,19))
                if mode==2:
                    from native_combat_behavior import operand as source_operand
                    line+=' '+operand(source_operand(words[1],flags,2))
            elif op in (0x200b,0x201b):
                supported(flags in (0,1) and len(words)==1,'target operation operand unresolved')
                from native_combat_behavior import operand as source_operand
                target=source_operand(words[0],flags,0)
                supported('variable' in target or op==0x200b and literal(target,-1) or op==0x201b and literal(target,-3),'literal actor identity is not a native target handle')
                line=('assign_target' if op==0x200b else 'read_target_gap')+' '+operand(target)
            elif op==0x13:
                supported(flags in (0,1) and len(words)==1,'action-choice operand unresolved')
                from native_combat_behavior import operand as source_operand
                selector=source_operand(words[0],flags,0)
                supported('variable' in selector or selector.get('integer') in (103,106,108),'action-choice selector adapter unresolved')
                line='validate_action_choice '+operand(selector)
            elif op==0x14:
                supported(flags&~3==0 and len(words)==1 and order_groups is not None,'authored order-group table unavailable or invalid flags')
                from native_combat_behavior import operand as source_operand
                line='lookup_result '+operand(source_operand(words[0],flags,0))+' 31 '+' '.join(map(str,order_groups))
            elif op in (0x1001,0x1002):
                supported(flags&~3==0 and len(words)==2,'arithmetic flags/shape unresolved')
                from native_combat_behavior import variable as source_variable,operand as source_operand
                line=('add' if op==0x1001 else 'subtract')+' '+register(source_variable(words[0]),whole=True)+' '+operand(source_operand(words[1],flags,0))
            elif op==0x1006:
                supported(flags&~3==0 and len(words)==2,'bitwise OR flags/shape unresolved')
                from native_combat_behavior import variable as source_variable,operand as source_operand
                line='bitwise_or '+register(source_variable(words[0]),whole=True)+' '+operand(source_operand(words[1],flags,0))
            elif op==5:
                supported(flags&~15==0 and len(words)==3 and 0<=words[0]<=65535,'indexed state form unresolved')
                from native_combat_behavior import operand as source_operand
                line=f'set_state_indexed {words[0]} '+operand(source_operand(words[1],flags,0))+' '+operand(source_operand(words[2],flags,2))
            else:
                raise Unsupported('gameplay/core operation adapter unresolved')
        except Unsupported as error:
            message=f'Source operation {op:04x} at {row["offset"]:x}: {error}'
            require(len(message)<=256,'Unsupported diagnostic exceeds budget')
            line='unsupported '+json.dumps(message)
            unsupported.append(dict(instruction=mapping[row['offset']],source_offset=row['offset'],reason=str(error),source_opcode=op))
        instructions.append(line);counts[line.split()[0]]+=1
    catalog='RADIATA_COMBAT_BEHAVIOR_V1\ninstructions '+str(len(instructions))+'\n'+'\n'.join(instructions)
    catalog+='\nentries '+str(len(entries))+'\n'+'\n'.join(' '.join(map(str,e)) for e in entries)+'\nend\n'
    report=dict(format='radiata.native-combat-behavior-compile.v1',source_sha256=source.get('source_sha256'),
        instructions=len(instructions),entries=len(entries),operation_counts=dict(sorted(counts.items())),unsupported=unsupported,
        instruction_source_offsets=offsets,scope='Bounded native core, regular scheduler lane and explicit host hooks; event arbitration and gameplay adapters remain incomplete.')
    return catalog,report
