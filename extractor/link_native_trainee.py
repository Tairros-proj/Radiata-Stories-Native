"""Link the next-event chain into ordinary native scene instructions.

The packed event VM is only consulted offline. Async model/music loading
barriers become resident checks, and script loops around a menu owner become
one request followed by a wait on that same request.
"""
import json,struct
from native_event_script import EventCompiler
from native_story_assets import native_instruction as ins
from native_scene_assets import require
from native_scene_script import compile_program,number
from export_native_trainee import TASK,dialogue,EVENTS,EXTRACTED,map_sources
from native_actor_assets import character_component
from radiata_archive import member,unpack_asset
from story_event_reader import inventory
from native_dialogue_assets import decode,alphabet

def read(path): return json.loads(path.read_text(encoding='utf8'))

def map_anchors(base,map_id):
    """Resolve the map's field rail, entry markers, and local save flag owner."""
    raw=(base/f'resources/file-{map_id+206:04d}.bin').read_bytes()
    nodes=read(base/f'native-backgrounds/map-{map_id:04d}.json')['nodes']
    mesh=(base/f'assets/Config/field-{map_id}-mesh.txt').read_text().splitlines()
    return resolve_anchors(raw,map_id,nodes,mesh)

def resolve_anchors(raw,map_id,nodes,mesh):
    events=unpack_asset(member(raw,2))
    def event(i): return inventory(member(events,i))['instructions']
    def unique(commands,op):
        matches=[r['operands'] for r in commands if r['opcode']==op]
        require(len(matches)==1,'Ambiguous scene task command')
        return matches[0]
    load=unique(event(99),0x20)
    where=unique(event(99),0x30)
    loop=unique(event(99),0x23)
    require(load[1]==33 and len(where)==4 and where[0]==0 and loop[0]==1 and loop[2]==0xffffffff,'Changed map save marker')
    camera=next(n for n in nodes if n['name'].startswith('RailCam01@'))
    aim=nodes[camera['camera']['target']]
    magic,mid,n,_,_=mesh[0].split()
    require(magic=='RADIATA_FIELD_MESH_V1' and int(mid)==map_id,'Wrong field mesh')
    entries={int(k):tuple(map(float,p)) for line in mesh[1:1+int(n)] for k,*p in [line.split()]}
    return dict(entries=entries,eye=camera['position'],aim=aim['position'],fov=camera['camera']['fov_horizontal'],
        flag_id=load[0],flag_pos=[number(w) for w in where[1:]],
        flag_model=load[2]&255,flag_bank=load[3]&65535,flag_clip=loop[1]&0xffffff)

def link_rows(rows):
    skips=set()
    for c in rows:
        op,w,at=c['opcode'],c['operands'],c['byte_offset']
        if op!=0x1b or w[0]&65535 not in (9,24):continue
        kind=w[0]&65535
        if kind==24 and w[0]>>16==1 or kind==9 and w[0]>>16==7:
            window=rows[rows.index(c):]
            end=next(i for i,r in enumerate(window) if r['opcode']==0x1b and r['operands']==[0x20000|kind])
            owner=window[:end+1]
            commands=[r['operands'] for r in owner if r['opcode']==0x1b]
            require(all(r['opcode'] in (0x1b,0xf,2) for r in owner),'Unexpected menu owner command')
            require([r[0]>>16 for r in commands]==([1,7,5,11,5,12,5,2] if kind==24 else [7,5,2]),'Changed menu lifecycle')
            c['notice']=(commands[1][1]&65535 if kind==24 else commands[0][1]>>16)
            c['item']=kind==24
            skips.update(r['byte_offset'] for r in owner[1:])
    return [r for r in rows if r['byte_offset'] not in skips]

class TraineeCompiler(EventCompiler):
    qualified_banks=True
    path_namespace='trainee/'
    map_sources=staticmethod(map_sources)
    def one(self,c):
        op,f,w,at=c['opcode'],c['flags'],c['operands'],c['byte_offset']
        def seq(*commands):
            commands[-1]['batch']=c['batch'];return list(commands)
        def service(name,*args):return seq(ins('service',name,args))
        def adjusted(*words,flags=f):return super(TraineeCompiler,self).one(dict(c,flags=flags,operands=list(words)))
        def map_audio(rows,ambient):
            linked=[ins('service','effect_bank',[self.background])]
            for cue in rows:
                mode,key,gain,pan,*_=cue['operands']
                require(mode==(0x880000 if ambient else 0x280000) and gain>>16 in (0,12),'Changed map sound policy')
                if cue['flags']==130:
                    label=struct.pack('<4I',pan,*_).split(b'\0')[0].decode('cp932')
                    owner=self.nodes[str(self.background)].get(label)
                    require(owner and ambient,'Unknown positional map sound')
                    linked.append(ins('service','sound_at#'+owner,[0x890000,key,gain&65535]))
                    continue
                linked.append(ins('service','sound_effect',[0x890000 if ambient else 0x290000,key,gain&65535,pan]))
            if self.effects:linked.append(ins('service','effect_bank',[self.effects]))
            return seq(*linked)
        if op==0x74 and f==9:self.effects=w[0]
        if op==0x75 and w[0]==0x280000:return map_audio([c],False)
        if op==4 and f==3 and w==[0x0a00012a,0x03000000,0x9000012a]:
            return map_audio(self.map_sources(self.background)['ambient'],True)
        if op==0xb and f==3 and w==[298]:
            return service('scene_effect_stop',4)
        if op==1:
            require(w==[EVENTS[EVENTS.index(c['source_event'])+1]],'Changed linked event')
            return service('scene_event_begin',w[0])
        if op==0:
            if c['source_event']!=18:return seq(ins('yield'))
            return seq(ins('service','enter_field',[163,1]),ins('stop'))
        if op==0x1b and 'notice' in c:
            key=c['notice']
            requests=[ins('service','inventory_adjust',[1,key,1])] if c['item'] else []
            # The source window manager exposes its close acknowledgement
            # via variable 18. Its following release barrier still reads it.
            return requests+[ins('service','story_notice',[key]),ins('wait_service','story_notice',[key],batch=False),
                ins('set_variable',integers=[18,1])]
        if op==0x2b and f==65 and w[1]==3:
            actor=self.identity(w[0])
            require((actor,3) in self.banks,'Missing loaded event bank')
            return service('motion_resident',actor,self.selected[actor],3)
        if op==0x29 and f in (1,3):
            # Pause before the cut and resume. The previous movement is
            # stopped, then the next path is queued explicitly by 0x28.
            return adjusted(*w,flags=5)
        if op==0x28 and f==11:return adjusted(*w,flags=3)
        if op==0x2d and w[1]&65535==0x91 and f==3 and len(w)==4:
            return seq(ins('turn_to',self.actor(w[0])+'#'+self.actor(w[3]),numbers=[number(w[2]),0.12,0,w[1]>>16]))
        if op==0x2d and w[1]&65535 in (0x291,0x29f):
            # A yaw-only target or release with zero yaw offset.
            require(w[2]==0,'Nonzero yaw offset')
            return adjusted(w[0],w[1]&~0x80,*w[3:])
        if op==0x44:
            activate=super().one(c)
            rgb=self.map_sources(self.background)['environment_colour']
            activate[-1]['batch']=True
            return seq(*activate,ins('service','fog_colour',[rgb,rgb,0]))
        if op==0x47 and not w and f in (0,1):
            return seq(ins('enable',f'Map/{self.background}',[1-f,0]))
        if op==0x47 and f==65 and len(w)==4:
            name=struct.pack('<4I',*w).split(b'\0')[0].decode('cp932')
            matches=[n for k,n in self.nodes[str(self.background)].items() if k.startswith(name)]
            return seq(*(ins('enable',n,[0,0]) for n in matches)) if matches else seq(ins('noop'))
        if op==0x4d and f==0 and w[0]==10 and len(w)==5:
            return seq(ins('tint',f'Map/{self.background}',[w[1]],[number(a) for a in w[2:]]+[1]))
        if op==0x59 and f==224 and len(w)==2:
            duration=number(w[1])
            require(-1<=duration<=65535 and duration==int(duration),'Invalid fog colour duration')
            return service('fog_colour',self.map_sources(self.background)['environment_colour'],
                           w[0]&0xffffff,int(duration))
        if op==3 and w==[327686,96]:
            return seq(ins('wait_motion',self.actor(w[1])),ins('wait_turn',self.actor(w[1])))
        if op==3 and w[0]==7 and w[1] in (720896,983040,196608):
            return seq(ins('wait_service','engine_idle',[32]))
        if op==3 and w==[65549]:return seq(ins('wait_service','engine_idle',[64]))
        if op==0x8a and not w and f in (0,128):return service('dialogue_cancel')
        if op==0x19 and f in (1,3) and w[0]==9900:
            return service('inventory_adjust',1,w[1]&65535,(1 if f==1 else -1)*(w[1]>>16))
        if op==0x1a and f==3 and w==[9900,65875]:return service('equip_item',1,339)
        if op==0x21 and w[1]==64:
            # Release event control, not the live model.
            return seq(ins('stop_waypoints',self.actor(w[0])))
        if op==0xc0 and w[1]==327682:return service('npc_schedule',w[0],2,5)
        if op==2 and w==[2399141883,96,0]:return seq(ins('wait_service','engine_idle',[32]))
        if op==0x30 and f==97 and w==[1,65536,1]:
            x,y,z,_=self.anchors['entries'][w[2]]
            return seq(ins('position',self.actor(w[0]),numbers=[x,0,z]))
        if op==0x2d and w==[1,65995,0,0,0,1]:
            return seq(ins('rotation',self.actor(w[0]),numbers=[0,self.anchors['entries'][w[-1]][3],0]))
        if op==0x13 and f==64 and not w:
            return service('scene_music_prepare',0,6,25000)
        if op==0x14 and w==[3840,318,0]:return seq(ins('set_variable',integers=[318,0]))
        if op==0x52 and f==5 and self.background==165:
            # Exterior reverse projection through map 165's one-sided
            # bedroom wall. Restore the visibility on the next interior cut.
            outside=number(w[0])>861 and number(w[3])<861
            return [ins('enable',self.nodes['165']['kabe03'],[int(not outside),0])]+super().one(c)
        if op==0x52 and f==5 and self.background==163:
            # Foreground walls are one-sided. A camera looking in from
            # outside the room should not render the rear of that wall.
            outside=number(w[2]) < -330
            gates=[ins('enable',self.nodes['163'][k],[int(not outside),1]) for k in ('door-flam','kabe02','EVA_DOOR03')]
            return gates+super().one(c)
        if op==0x50 and f==5 and w==[65537]:
            return seq(ins('camera','StoryCamera'))
        if op==0x51 and f==19 and w==[0]:
            return seq(ins('camera_reset','StoryCamera'))
        if op==0x55 and f==1 and w==[0,3212836864,9900]:
            hide=[ins('enable',self.nodes['163'][k],[0,1]) for k in ('door-flam','kabe02','EVA_DOOR03','ADummy01')]
            return hide+seq(ins('position','StoryCamera',numbers=self.anchors['eye']),
                       ins('position','StoryAim',numbers=self.anchors['aim']),
                       ins('camera_fov','StoryCamera',numbers=[self.anchors['fov']]))
        if op==0x39 and f==34 and w==[6555726,96]:
            a=self.anchors;require(w[0]==a['flag_id'],'Unbound save flag actor')
            flag=self.actor(w[0]);self.selected[w[0]]=model=a['flag_model']
            clip=f"cast/{w[0]}/{model}/event-{a['flag_bank']:04x}/{a['flag_clip']}"
            return super().one(dict(c,batch=True))+seq(ins('select_model',flag,[model]),
                ins('enable',flag,[1,0]),ins('position',flag,numbers=a['flag_pos']),
                ins('request_motion',clip,[1,-1],[0,0,1,0]))
        if op==0x2d and w[1]==0xffff06d1 and w[-1]==6555726:
            return seq(ins('head_aim',self.actor(1)+'#'+self.actor(w[-1]),[2,1],[0,0,0,0,-1]))
        if op==0x54 and f==101 and w[-2:]==[1,6555726]:
            point=[v+number(offset) for v,offset in zip(self.anchors['flag_pos'],w[1:4])]
            return seq(ins('position_keys','StoryAim',[1,1],[number(w[0]),*point]))
        if op==0x79 and f==4:return service('listener_player')
        if op==0x31 and w[1]==623 and w[2]==3:
            return seq(ins('aim_weights',self.actor(1),numbers=[number(v) for v in w[3:6]]))
        if op==0x31 and w==[9900,1024]:return service('collision_active',1,1)
        if op==0x32 and w[1]==0xe000014a:return adjusted(w[0],0x6000014a,*w[2:])
        if op==0x1a and f==65 and w==[9900,1<<24]:
            return seq(ins('enable',self.actor(1),[1,0]))
        if op==0x1b and w==[458757,50,2147516416,4294901760]:
            return service('entry_point',1)
        return super().one(c)

def interaction_text(actor,slot,dialogue_ids):
    """Decode just the resident interaction pages; other RMFs may use a custom font."""
    from extract_radiata_resources import character_resource_id
    directory=TASK.parent/('actors/all/resources' if actor<1000 else f'map/person-{actor}')
    data=(directory/f'file-{character_resource_id(actor):04d}.bin').read_bytes()
    idx=(EXTRACTED/'system-resources/file-0005.bin').read_bytes()
    bank=member(character_component(data,idx,actor,7,slot),1)
    require(bank[:4]==b'RMF1','Unexpected character dialogue packet')
    letters=alphabet((EXTRACTED/'resources/file-0026.bin').read_bytes())
    _,_,end,count=struct.unpack_from('<4I',bank,4)
    offsets=list(struct.unpack_from('<'+str(count)+'I',bank,24))+[end]
    for page in dialogue_ids:
        a,b=offsets[page:page+2]
        packet=b'RMF1'+struct.pack('<6I',206,0,28+b-a,1,28+b-a,28)+bank[a:b]
        text=decode(packet,letters)
        require(not text['unresolved'],'Unresolved dialogue action')
        lines=[]
        for token in text['messages'][0]['tokens']:
            if token['op']=='text':lines.extend(token['text'].splitlines())
        require(lines,'No interaction text');yield lines
