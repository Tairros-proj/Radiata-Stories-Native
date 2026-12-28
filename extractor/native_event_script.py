"""Typed event linking on top of reusable native scene commands.

Unknown commands are never stripped to get a runnable output. Audit mode lists
every unconnected owner; executable export requires complete command coverage.
Source offsets exist only in editable/offline metadata, not native bytecode.
"""
import copy,struct
from native_scene_assets import require
from native_scene_script import convert,compile_program,name_at,number
from native_story_assets import (native_instruction as ins,literal_actor_position,camera_commands,camera_parameter_command,
    camera_reset_command,camera_tween_command,camera_path_command,dialogue_command)
from native_motion_requests import motion_command,state_command
from native_aim import command as turn_command
from native_waypoints import path_command
from native_combat_assets import battle_setup,battle_character

def bind_event_lifetimes(program):
    """Preserve event-scoped owners when separate scripts are statically linked."""
    result=copy.deepcopy(program);code=result['instructions']
    entries={row['start']:row['event'] for row in result['coverage']}
    require(len(entries)==len(result['coverage']) and all(0<=i<len(code) for i in entries),'Invalid event boundaries')
    require(not any(i.get('name')=='scene_event_begin' for i in code),'Event owners already linked')
    remap={};linked=[]
    for index,i in enumerate(code):
        remap[index]=len(linked)
        if index in entries:
            begin=ins('service','scene_event_begin',[entries[index]],batch=True)
            begin.update(source_event=entries[index],source_offset=-1);linked.append(begin)
        linked.append(i)
    remap[len(code)]=len(linked)
    for i in linked:
        if i['op'] in ('jump','branch_flags','branch_variable','branch_buttons'):i['target']=remap[i['target']]
    for row in result['coverage']:
        row['start']=remap[row['start']];row['end']=remap[row['end']]
        row['native_instructions']=row['end']-row['start']
    result['instructions']=linked
    if 'host_services' in result:result['host_services']=sorted(set(result['host_services'])|{'scene_event_begin'})
    compile_program(result);return result

def facial_control(op, flags, w):
    """Same actor-local controls for a continuous event and a field shot."""
    if op == 0x34:
        require(flags==1 and len(w)==3 and w[1]>>24==0 and w[2]>>24==0,'Unsupported facial policy')
        require(w[2]&65535 in (0,65535),'Unconnected mouth timing override')
        return 'face', [w[1]&255,(w[1]>>8)&255,(w[1]>>16)&255,(w[2]>>16)&255]
    require(op==0x33 and flags==5 and len(w) in (2,3) and w[1]&255==0,'Unsupported eye control')
    mode=(w[1]>>8)&255
    if mode in (4,5):
        require(len(w)==2 and w[1]>>16==0,'Invalid eye tracking')
        return ('eye_track' if mode==4 else 'eye_resume'), []
    require(mode==3 and len(w)==3,'Unconnected autonomous eye mode')
    # The rate is a percentage of full travel per tick, not a position.
    # 501/6 at 3c24 returns Ganz's eyes at 603%/tick.
    rate=struct.unpack('<f',struct.pack('<I',w[2]))[0]
    require(0<=rate<=65535 and int(rate)==rate,'Unconnected fractional eye service rate')
    x,y=struct.unpack('<bb',struct.pack('<H',w[1]>>16))
    require(abs(x)<=100 and abs(y)<=100,'Eye target outside travel')
    return 'eye_target',[x,y,int(rate)]


class EventCompiler:
    def __init__(self,models,motions,nodes,dialogue,aliases=None,equipment_bindings=None,*,postbattle=False):
        self.postbattle=postbattle
        self.models=models;self.motions=motions;self.nodes=nodes;self.dialogue=dialogue;self.aliases=aliases or {};self.selected={};self.banks={};self.background=384
        self.actors={m['actor']:f'Actor/{m["actor"]&65535}:{m["actor"]>>16}' for m in models}
        for alias,target in self.aliases.items():require(target in self.actors,'Unbound actor alias');self.actors[alias]=self.actors[target]
        require(equipment_bindings is None or isinstance(equipment_bindings,dict),'Invalid explicit equipment bindings')
        self.equipment_bindings={}
        for actor,categories in (equipment_bindings or {}).items():
            require(type(actor) is int and 0<actor<0x1000000 and actor in self.actors and self.identity(actor)==actor and 1<=actor&65535<=304,
                    'Unbound/nonpersonal equipment owner')
            require(isinstance(categories,(list,tuple,set,frozenset)) and
                    all(type(category) is int and category in (1,2,3) for category in categories) and
                    len(categories)==len(set(categories)),'Invalid equipment category bindings')
            self.equipment_bindings[actor]=frozenset(categories)
        self.paths={};self.ready_maps=set()
        self.entry_holds={}
    def identity(self,value):
        require(value in self.actors,'Unresolved actor instance/alias');return self.aliases.get(value,value)
    def actor(self,value):return self.actors[self.identity(value)]
    def skeleton(self,value):
        actor=self.identity(value);require(actor in self.selected,'Actor has not selected its model');return self.nodes[f'{actor}:{self.selected[actor]}']
    def one(self,c):
        op,flags,w=c['opcode'],c['flags'],c['operands'];at=c['byte_offset'];batch=c['batch']
        def simple(op,name='',integers=(),numbers=()):return [ins(op,name,integers,numbers,batch)]
        if op==0xf:
            require(flags==0 and not w,'Unsupported no-op');return simple('noop') # 2cd080 returns zero; scheduler still owns batch policy.
        if op==0x1a:
            # 2cb4a4/2cb4f0: explicit actor. 2cb56c: no equip/inventory
            # mutation when bit1 is clear. Display mode flags>>6 ==2 maps
            # to show(mode1) at2cb670; category is itemword>>24 at2cb668.
            # Mode 3 requests concealment from the postbattle owner. Neither
            # display mode mutates inventory or the underlying equipment slot.
            require((flags==0x81 or self.postbattle and flags==0xc1) and len(w)==2 and all(type(v) is int and 0<=v<0x100000000 for v in w)
                    and w[0]<0x1000000 and w[1]&0xffffff==0,'Unconnected equipment display mode')
            actor=self.identity(w[0]);category=w[1]>>24
            require(category in self.equipment_bindings.get(actor,()),'Unbound equipment owner/category')
            return simple('service','equipment_show' if flags==0x81 else 'equipment_hide',[actor,category])
        if op==1:
            require(flags==1 and len(w)==1 and 0<w[0]<65536,'Unsupported event continuation')
            return [ins('service','next_event',[w[0]],batch=True),ins('stop',batch=batch)]
        if op==0x12:
            require(flags==0 and len(w)==1,'Unsupported world clock control')
            values=[(w[0]>>shift)&mask for shift,mask in ((23,511),(18,31),(12,63),(6,63),(0,63))]
            return simple('service','world_clock',[-1 if v==mask else v for v,mask in zip(values,(511,31,63,63,63))])
        if op==0x1c:
            require(flags==2 and len(w)==1 and w[0]&0xffff==0 and w[0]>>16<64,'Unsupported entry point control')
            return simple('service','entry_point',[w[0]>>16])
        if op==0x39:
            require(flags&~0x3f==0 and len(w)==flags&31 and all(0<v<0x1000000 for v in w),'Unsupported ambient character removal')
            result=simple('service','ambient_remove',w)
            if flags&0x60:
                result[0]['batch']=True;result+=simple('service','ambient_autospawn',[int((flags>>5)==2)])
            return result
        if op==0xc0:
            require(flags==1 and len(w)==2 and w[1]==0x50000,'Unconnected character schedule policy')
            return simple('service','npc_schedule',[self.identity(w[0]),0,5])
        if op==0x2f:
            require(flags in (1,3) and len(w)==3 and w[2]&~w[1]==0,'Unconnected collision policy')
            result=simple('service','collision_mask',[self.identity(w[0])]+[v if v<0x80000000 else v-0x100000000 for v in w[1:]])
            if flags==3:result[0]['batch']=True;result+=simple('service','collision_active',[self.identity(w[0]),0])
            return result
        if op==0x3b:
            require(flags==1 and len(w)==2 and number(w[1])>=0 and int(number(w[1]))==number(w[1]),'Unconnected dynamics clock')
            return simple('service','dynamics_blend',[self.identity(w[0]),int(number(w[1]))])
        if op==0x5a:
            require(not w and flags&~15==0,'Unconnected camera postprocess policy')
            return simple('service','camera_effects',[flags&7])
        if op==4:
            require(flags==3 and len(w)==3 and w[0]>>24==10 and w[1]==0x3000000 and w[2]==0x90000000|(w[0]&0xffffff),'Unconnected event task policy')
            return simple('service','map_task_start',[self.background,w[0]&0xffffff])
        if op==0xb:
            require(flags==3 and len(w)==1 and w[0]<65536,'Unconnected event task cancellation')
            return simple('service','map_task_stop',[self.background,w[0]])
        if op in (0x70,0x71,0x72,0x73):
            require(flags in (0,1,2),'Unconnected music channel policy')
            if op==0x70:
                require(len(w)==2 and w[1]==0,'Unconnected music entry/fade policy')
                return simple('service','scene_music_prepare',[flags,w[0]&65535,w[0]>>16])
            if op==0x71:
                require(not w,'Invalid music start');return simple('service','scene_music_start',[flags])
            require(len(w)==1,'Invalid music stop/volume')
            return simple('service','scene_music_stop',[flags,w[0]]) if op==0x72 else simple('service','scene_music_volume',[flags,w[0]&65535,w[0]>>16])
        if op==0x74:
            require(len(w)==1 and flags in (0x1f,9),'Unconnected audio bank request')
            return simple('service','voice_base' if flags==0x1f else 'effect_bank',[w[0]*1000 if flags==0x1f else w[0]])
        if op==0x76:
            require(len(w)==1 and ((flags==0x40 and w[0]==0) or (flags==0x10 and w[0]==0x2000000)),'Unconnected sound stop policy')
            # Ambient task group4, or the calling event's context group1.
            return simple('service','scene_effect_stop',[4 if flags==0x40 else 1])
        if op==0x79:
            require(flags==0x44 and not w,'Unconnected positional sound listener');return simple('service','listener_camera')
        if op==0x20:
            require(flags==1 and len(w) in (3,4) and w[1] in (1,0x21),'Unsupported model load policy')
            actor=self.identity(w[0]);variant=w[2]&255
            require(w[2]>>8 in (0x100,0x101) and any(m['actor']==actor and m['model']==variant for m in self.models),'Unresolved model load')
            if len(w)==4:require(w[3]>>16==1,'Unsupported event bank load flags')
            if len(w)==4:self.banks[actor,3]=w[3]&65535
            self.selected[actor]=variant;return simple('select_model',self.actor(actor),[variant])
        if op==0x21:
            require(flags==1 and len(w)==2 and w[1]==1,'Unsupported actor deletion');return simple('unload_actor',self.actor(w[0]))
        if op==0x25:
            require(flags==1 and len(w)==1,'Unsupported motion reset');return simple('stop_motion',self.actor(w[0]))
        if op==0x2b:
            require(flags==0x41 and len(w)==2 and w[1]==0,'Unsupported resident motion preparation')
            actor=self.identity(w[0]);model=self.selected[actor]
            require(any(m['actor']==actor and m['model']==model and m['bank_slot']==0 for m in self.motions),'Missing resident motion bank')
            return simple('service','motion_resident',[actor,model,0])
        if op==0x32:
            require(len(w)>=3 and w[2]==0,'Unconnected timed material control')
            if flags==1 and w[1] in (2,0xe0000002):
                require(len(w)==6 and w[3:]==[0x3f800000]*3,'Unconnected nonneutral color reset')
                return simple('tint',self.actor(w[0]),numbers=[1,1,1,1])
            if flags==1 and w[1]==0x6000014a:
                require(len(w)==7,'Invalid actor color control');return simple('tint',self.actor(w[0]),numbers=[number(v) for v in w[3:]])
            require(flags==3 and len(w)==8 and w[1]==0xa0020000,'Unconnected material control')
            name=name_at(struct.pack('<4I',*w[3:7]),0)
            matches=[node for source,node in self.skeleton(w[0]).items() if source.startswith(name)]
            require(matches,'Unresolved named actor material')
            return [ins('opacity',node,numbers=[number(w[7])],batch=True if i+1<len(matches) else batch) for i,node in enumerate(matches)]
        if op==0x22:
            require(flags in (1,0x41,0x81,0xc1) and len(w)==1,'Unsupported render activation flags')
            # Source 2d3e54 disable bit7; bit6 also follows attached children.
            # Root visibility is inherited by its currently selected model.
            return simple('enable',self.actor(w[0]),[int(not(flags&128)),0])
        if op==0x23:
            actor=self.identity(w[0]);model=self.selected[actor];key=f'cast/{actor}/{model}'
            if w[2]>>24==0:
                actions={1:'idle',3:'walk',4:'run'};require(w[2] in actions,'Unconnected locomotion state')
                return [state_command(c,{(w[0]&65535,w[0]>>16,w[2]):key+'#'+actions[w[2]]})]
            matches=[m for m in self.motions if m['actor']==actor and m['model']==model and m['bank_slot']==(w[2]>>24)-1 and m['clip']==w[2]&0xffffff]
            if (actor,(w[2]>>24)-1) in self.banks:
                matches=[m for m in matches if m.get('bank_code')==self.banks[actor,(w[2]>>24)-1]]
            require(len(matches)==1,'Unresolved direct motion dependency');m=matches[0];identity=(actor&65535,actor>>16,m['bank_slot'],m['clip'])
            # Source aliases are resolved by the entry-state linker, not by the
            # generic motion parser (which must keep rejecting unbound aliases).
            bound=copy.deepcopy(c);bound['operands'][0]=actor
            label=m['bank'] if getattr(self,'qualified_banks',False) else ('base' if m['bank']=='base' else 'event')
            return [motion_command(bound,{identity:key+'/'+label+'/'+str(m['clip'])},{identity})]
        if op in (0x28,0x29,0x2a):
            if op==0x28:self.paths[at]=getattr(self,'path_namespace','')+f'route/{at}'
            return [path_command(c,self.actors,self.paths)]
        if op==0x2d:
            looks={actor:self.skeleton(actor)['LOOK'] for actor in self.actors if self.identity(actor) in self.selected and 'LOOK' in self.skeleton(actor)}
            return [turn_command(c,self.actors,looks)]
        if op==0x31:
            # 2d0ec8..2d0fa0 overwrites RCAD bone count and LOOK-parent
            # weights on the selected model, not the actor's transform.
            require(flags==1 and len(w)>=3 and w[1]==1 and 0<=w[2]<=7 and len(w)==3+w[2],'Unconnected actor descriptor fields')
            require('LOOK' in self.skeleton(w[0]),'Missing aim controller')
            weights=[number(v) for v in w[3:]]
            require(all(0<=v<=1 for v in weights),'Unsupported aim weights')
            return simple('aim_weights',self.actor(w[0]),numbers=weights)
        if op==0x26 and flags in (7,0x27):
            require(len(w)==6,'Invalid named attachment')
            name=name_at(struct.pack('<4I',*w[2:]),0)
            require(name in self.skeleton(w[1]),'Unresolved attachment bone')
            return simple('attach',self.actor(w[0])+'#'+self.skeleton(w[1])[name],[int(bool(flags&0x20))])
        if op==0x30:
            parsed=literal_actor_position(c);return simple('position',self.actor(w[0]),numbers=parsed['position'])
        if op in (0x33,0x34):
            service,args=facial_control(op,flags,w)
            actor=self.identity(w[0])
            return simple('service',service,[actor&65535,actor>>16,*args])
        if op==0x50:
            require(flags==0 and w==[0x10001],'Unconnected camera selection');return simple('camera','StoryCamera')
        if op==0x51:return [camera_reset_command(c,'StoryCamera')]
        if op==0x52:return camera_commands(c,'StoryCamera','StoryAim')
        if op==0x54:return [camera_tween_command(c,'StoryCamera','StoryAim')]
        if op==0x56:return [camera_path_command(c,'StoryCamera','StoryAim')]
        if op==0x59:return [camera_parameter_command(c,'StoryCamera')]
        if op==0x68:
            # 2d79f0 -> 127b5c -> 1284e8. Factor for the framebuffer
            # composite, not a speed multiplier on the simulation clock.
            require(flags==1 and len(w)==2 and 0<=number(w[0])<=1,'Unsupported frame blend')
            return simple('service','frame_blend',[round(number(w[0])*1000)])
        if self.postbattle and op==0x14 and flags==0 and len(w)==3:
            if w[0]==0x220 and w[1]<0x1000000 and w[2]==0x1000000|w[1]:
                return simple('service','restore_hp',[self.identity(w[1])])
            if w[0]==0xf20 and w[1]>>24==63 and w[2]==0:
                return simple('service','reset_volty',[self.identity(w[1]&0xffffff)])
        if op==0x14 and w[0]==0x310:
            require(flags==0 and len(w)==3 and w[2]==0,'Unconnected world query')
            return simple('host_query','widescreen',[w[1],0]) # 37f3b0 ->276dd0 global display bit1.
        if op==0x14 and w[0]==0x10:
            require(flags==0 and len(w)==3 and w[2]<8192,'Unconnected flag query')
            return simple('read_flags',integers=[w[1],w[2],1])
        if op==0x8a:
            require(flags in (1,0x81) and not w,'Unconnected dialogue lifecycle')
            return simple('service','dialogue_cancel')
        if op==0xc5:
            require(flags==0 and len(w)==1 and w[0]>>16==65535,'Unconnected world time/day policy')
            # 2da8a0 queues only HH:MM; field task 384130 writes both
            # smaller units as zero. Opcode 12 retains its own masks.
            return simple('service','world_clock',[-1,(w[0]>>8)&255,w[0]&255,0,0])
        if op==3 and w and w[0]&65535 in (5,6):
            require(flags==0,'Unconnected wait predicate')
            kind=w[0]&65535;selector=w[0]>>16
            if kind==5:
                require(selector==1 and len(w)==1,'Unconnected camera wait');return [ins('wait_position','StoryCamera',batch=True),ins('wait_position','StoryAim',batch=batch)]
            require(selector in (1,2,4) and len(w)==2,'Unconnected actor wait')
            return simple({1:'wait_motion',2:'wait_position',4:'wait_turn'}[selector],self.actor(w[1]))
        if op==0x40:
            require(flags==1 and len(w)==1 and str(w[0]) in self.nodes,'Unsupported map preparation')
            self.ready_maps.add(w[0]);self.prepared_map=w[0];return simple('service','map_resident',[w[0]])
        if op==0x42:
            require(flags==3 and not w and str(self.background) in self.nodes,'Unsupported current map activation')
            return simple('enable',f'Map/{self.background}',[1,0])
        if op==0x44:
            require(flags==0x33 and not w and hasattr(self,'prepared_map'),'Unsupported map activation')
            previous=self.background;self.background=self.prepared_map
            result=[]
            if previous!=self.background:result.append(ins('enable',f'Map/{previous}',[0,0],batch=True))
            # Run task-0's static map pose on every activation, including
            # re-entry after a cut. A following scripted Play owns its node.
            if self.background in self.entry_holds:
                node,marker=self.entry_holds[self.background]
                result.append(ins('play',node,[1,0,1,1,1],[marker,marker,1],batch=True))
            return result+[ins('enable',f'Map/{self.background}',[1,0],batch=batch)]
        if op==0x47:
            require(flags in (0x40,0x41,0x42,0x43) and len(w)==4,'Unsupported background visibility')
            name=name_at(struct.pack('<4I',*w),0)
            # 3128e0 performs a prefix search and permits an empty match set.
            matches=[node for source,node in self.nodes[str(self.background)].items() if source.startswith(name)]
            if not matches:return simple('noop')
            return [ins('enable',node,[int(not(flags&1)),int(bool(flags&2))],batch=True if i+1<len(matches) else batch) for i,node in enumerate(matches)]
        if op==0x45:
            payload=struct.pack('<'+'I'*len(w),*w);name=name_at(payload,4 if op==0x45 else 0)
            require(name in self.nodes[str(self.background)],'Unresolved background node')
            fragment=self.generic(c)[0];fragment['name']=self.nodes[str(self.background)][name];return [fragment]
        if op==0x16:
            b=battle_setup(c);require(b['options']<=3 and b['battle_script_high']==0 and b['manager_flag']==0,'Unconnected battle option flags')
            values=[b['map'],b['bgm'],b['options'],b['battle_script'],b['event_file'],b['event_script'],len(b['finish_checks'])]
            for rule in b['finish_checks']:values += [rule['slot'],rule['preset'],rule['parameter']]
            return simple('service','battle_prepare',values)
        if op==0x17:
            a=battle_character(c)
            return simple('service','battle_actor',[a[k] for k in ('actor','team','leader_bits','entry_half0','entry_half1','entry_half2','entry_byte3','entry_reserved','opaque_high')])
        if op==0xa and flags==2:
            require(not w,'Unexpected battle mode operands');return simple('service','battle_ready')
        if op==0x14 and len(w)==3 and (w[0] in (0xf20,0x210,0x120) or w[0] in (0xf13,0xf14) and w[1] in getattr(self,'combat_variables',set())):
            require(flags==0,'Unsupported combat initialization flags')
            control,lhs,rhs=w;dest=(control>>4)&15;source=(control>>8)&15
            # Domain numbers below are native CombatSetupDomain, not source words.
            def address(domain,value):
                if domain==15:return [2,value if value<0x80000000 else value-0x100000000,0]
                if domain==1:return [1,value,0]
                require(domain==2 and value>>24 in (0,1,63),'Unconnected combat character property')
                return [0,self.identity(value&0xffffff),{0:0,1:1,63:2}[value>>24]]
            if control==0x210:
                if not hasattr(self,'combat_variables'):self.combat_variables=set()
                self.combat_variables.add(lhs)
            return simple('service','combat_initialize',[{0:0,3:1,4:2}[control&7]]+address(dest,lhs)+address(source,rhs))
        return self.generic(c)
    def generic(self,c):
        op,flags,w=c['opcode'],c['flags'],list(c['operands'])
        target=None
        if op==2:
            delta=w[0]&0xffffff;delta-=0x1000000 if delta&0x800000 else 0;target=c['byte_offset']+4*(len(w)+1+delta);w[0]&=0xff000000
        header=op|(len(w)<<8)|(flags<<16)|(int(c['batch'])<<31)
        data=b'EVD\1'+struct.pack('<II',1,0)+struct.pack('<I',header)+struct.pack('<'+'I'*len(w),*w)+bytes(4)
        result=convert(data,dialogue_bank=self.dialogue,actor_bindings=self.actors)['instructions'][:-1]
        if target is not None:result[0]['target_source']=target
        return result
    def compile(self,rows,*,audit=False):
        output=[];offsets={};gaps=[];coverage=[]
        for c in rows:
            start=len(output);offsets[c['byte_offset']]=start
            try:
                fragment=self.one(c);require(fragment,'Event command has no explicit native outcome')
                for j,native in enumerate(fragment):
                    native.setdefault('batch',True if j+1<len(fragment) else c['batch']);native.setdefault('target',0)
                    native['source_offset']=c['byte_offset']
                output+=fragment;coverage.append(dict(source=c['byte_offset'],first=start,count=len(fragment)))
            except (ValueError,KeyError) as e:
                if not audit:raise ValueError(f'Event offset {c["byte_offset"]}, opcode {c["opcode"]:#x}: {e}') from e
                gaps.append(dict(source=c['byte_offset'],opcode=c['opcode'],reason=str(e)))
        if audit:return dict(instructions=output,coverage=coverage,gaps=gaps)
        for instruction in output:
            if 'target_source' in instruction:
                target=instruction.pop('target_source');require(target in offsets,'Branch target outside this event');instruction['target']=offsets[target]
        result=dict(format='radiata.native-script.v1',instructions=output,coverage=coverage);compile_program(result);return result
