"""Import source locomotion profiles into named, editable native state graphs.

Only the ordinary idle/walk/jog/run family is certified here. Combat, stance
switches, jumps and notifications remain explicit unresolved dependencies.
Original tables and profile bits stay in this offline importer, never the game.
"""
import json
import math
import struct
from native_scene_assets import require


def source_tables(elf):
    h=struct.unpack_from('<16sHHIIIIIHHHHHH',elf)
    require(h[0][:6]==b'\x7fELF\x01\x01','Expected source ELF32')
    segments=[struct.unpack_from('<8I',elf,h[5]+i*h[9]) for i in range(h[10])]
    def read(address,n):
        for s in segments:
            if s[0]==1 and s[2]<=address and address+n<=s[2]+s[4]:
                return elf[s[1]+address-s[2]:s[1]+address-s[2]+n]
        raise ValueError('Missing source state table')
    rows=[]
    for i in range(12):
        pointer,flags,notify,next_state,next_sub,pad=struct.unpack('<IHBBBB2x',read(0x34fdc0+12*i,12))
        rows.append(dict(flags=flags,notify=notify,next=next_state,next_sub=next_sub,
                         actions=[list(read(pointer+3*j,3)) for j in range(7)] if pointer else []))
    requests=[list(read(0x34fe50+2*i,2)) for i in range(17)]
    require(requests[1]==[1,0] and requests[3]==[2,0] and requests[4]==[2,1],'Unexpected source locomotion request table')
    require([rows[i]['next'] for i in range(1,7)]==[255,3,4,3,1,1],'Unexpected source locomotion successor table')
    return dict(rows=rows,requests=requests)


def edge(state,blend=0,boundary=False,travel=True):
    return dict(state=state,blend=float(blend),first=0.,boundary=bool(boundary),blend_translation=bool(travel))


def import_profile(clips,tables,*,field_gaits=False):
    """clips maps source base-bank clip numbers to native immutable motion keys.

    Availability is discovered from the bank, including missing start/stop
    clips and one/two-stride variants. No per-character motion hand-authoring.
    """
    require(1 in clips,'Locomotion profile has no neutral pose')
    rows=tables['rows'];names={1:'idle',2:'start',3:'left',4:'right',5:'stop-left',6:'stop-right'}
    # The field handler requests sub-family 2 at intermediate stick pressure.
    # Resolve that family through the same ELF table as walk (3) and run (4).
    families=('walk','run','jog') if field_gaits else ('walk','run')
    actions={'idle':(1,0)}
    for sub,action in enumerate(families):
        require(tables['requests'][3+sub]==[2,sub],'Unexpected source gait selector')
        if sub*30+3 in clips:actions[action]=(2,sub)
    def state_name(state,sub):return 'idle' if state==1 and sub==0 else f'{families[sub]}/{names[state]}'
    def transition(current,sub,action,forced=False):
        requested,gait=actions[action]
        row=rows[0 if forced else current]
        state,flags,blend=row['actions'][requested-1]
        if state==0:
            require(current in (5,6),'Unresolved locomotion action transition')
            e=transition(1,0,action);e['boundary']=True
            if action=='idle':e=edge('idle',boundary=True)
            return e
        # Same-gait movement requests are persistent; finite start/stop clips
        # reach their natural boundary before that request is reconsidered.
        if not forced and current in range(2,7) and requested==2 and sub==gait:
            if current in (2,3,4):return edge(state_name(current,sub))
            e=transition(1,0,action);e['boundary']=True;return e
        # 2bc890: missing start uses the first stride and a four-tick pre-key.
        # The source tests the current gait's start capability, not target gait.
        if state==2 and sub*30+2 not in clips:state,flags,blend=3,1,4
        if state==4 and gait*30+4 not in clips:state=3
        if state in (5,6):
            available=[s for s in (5,6) if sub*30+s in clips]
            if not available:state,gait,flags,blend=1,0,2,10
            elif available==[5]:state,gait,flags,blend=5,sub,2,10
            elif available==[6]:state,gait=6,sub;flags,blend=(flags,blend) if flags&4 else (0,0)
            else:gait=sub
        require(state in names and 0<=gait<len(families) and gait*30+state in clips,'Unresolved locomotion profile destination')
        return edge(state_name(state,gait),blend if flags&3 else 0,flags&4,flags&1)
    states={}
    for sub,family in enumerate(families):
        for state in range(1,7):
            clip=sub*30+state
            if clip not in clips:continue
            # Alternate idle poses are a different state-selection family.
            if state==1 and sub!=0:continue
            if state!=1 and family not in actions:continue
            name=state_name(state,sub);row=rows[state]
            next_state=row['next'];next_sub=row['next_sub']
            if next_state==255:natural=edge(name)
            else:
                target_sub=sub if next_sub==255 else next_sub
                if next_state==4 and target_sub*30+4 not in clips:next_state=3
                require(target_sub*30+next_state in clips,'Unresolved natural motion successor')
                natural=edge(state_name(next_state,target_sub))
            states[name]=dict(motion=clips[clip],next=natural,actions={action:transition(state,sub,action) for action in actions})
    entries={a:transition(0,0,a,True) for a in actions}
    resumes={a:{**e,'blend':10.,'blend_translation':True} for a,e in entries.items()}
    return dict(format='radiata.motion-graph.v1',states=states,entries=entries,resumes=resumes,
                source=dict(family='ordinary-locomotion',clips=sorted(clips),requests={a:1 if a=='idle' else 3+actions[a][1] for a in actions}))


def compile_graph(graph):
    require(graph.get('format')=='radiata.motion-graph.v1','Invalid native graph format')
    states=graph['states'];entries=graph['entries'];resumes=graph.get('resumes',{})
    require(0<len(states)<=256 and 0<len(entries)<=256 and len(resumes)<=256,'Invalid graph size')
    def name(n):
        require(isinstance(n,str) and n and len(n.encode('utf8'))<=256 and '\0' not in n,'Invalid graph name')
        # C++ std::quoted uses backslash escaping, not JSON unicode escapes.
        require(n.isascii(),'Graph identifiers must be ASCII');return json.dumps(n)
    def target(e):
        require(e['state'] in states,'Unresolved graph target')
        blend=e.get('blend',0);first=e.get('first',0)
        require(all(type(v) in (int,float) and math.isfinite(v) for v in (blend,first)) and 0<=blend<=65535 and 0<=first<=1e9 and not(blend and first),'Invalid graph timing')
        wait=e.get('boundary',False);travel=e.get('blend_translation',True)
        require(type(wait) is bool and type(travel) is bool,'Invalid graph policy')
        return f'{name(e["state"])} {blend:g} {first:g} {int(wait)} {int(travel)}'
    lines=[f'RADIATA_MOTION_GRAPH_V1 {len(states)} {len(entries)} {len(resumes)}']
    for key,state in states.items():
        actions=state.get('actions',{});n=state.get('next');require(len(actions)<=256,'Graph action budget')
        lines.append(f'{name(key)} {name(state["motion"])} {int(n is not None)} {len(actions)}')
        if n:
            require(not n.get('boundary',False),'Automatic graph edge cannot defer');lines.append(target(n))
        for action,e in actions.items():
            require(action in entries,'Unresolved graph action');lines.append(name(action)+' '+target(e))
    for values in (entries,resumes):
        for action,e in values.items():
            require(action in entries,'Unresolved resume action');lines.append(name(action)+' '+target(e))
    if 'facing' in graph:
        rate,tolerance=graph['facing']
        require(all(math.isfinite(v) and 0<v<=math.pi for v in (rate,tolerance)),'Invalid movement facing profile')
        lines.append(f'facing {rate:.9g} {tolerance:.9g}')
    return ('\n'.join(lines)+'\n').encode('utf8')
