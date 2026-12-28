"""Offline EVD-to-native scene-script compiler (bounded, fail-closed subset).

Produces editable semantic JSON and RNSCRPT1; the native runtime never receives
EVD bytecode, console addresses, instructions, or captured game state.
Scene commands are shared across scripts. Audio/movie requests remain explicit
host services so this converter cannot silently replace their implementations.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
from native_scene_assets import FormatError, require, unpack

OPS = ['stop', 'yield', 'jump', 'branch_flags', 'branch_variable', 'branch_buttons',
       'set_flags', 'query', 'timeline', 'play', 'enable', 'opacity', 'wait_clip',
       'wait_ticks', 'reset_timer', 'start_timer', 'wait_service', 'service',
       'set_variable', 'query_clip', 'release_clip', 'clear_clip_waits', 'camera', 'enable_draws',
       'position', 'rotation', 'camera_fov', 'motion', 'position_curve', 'wait_position','request_motion','position_keys','camera_parameter','camera_reset','travel_motion','motion_state','prepare_waypoints','start_waypoints','stop_waypoints','head_aim','turn','attach','detach','select_model','unload_actor','noop','host_query','stop_motion','tint','wait_motion','wait_turn','turn_to','read_flags','aim_weights']


def name_at(payload, at):
    field = payload[at:at+16]
    require(len(field) == 16 and b'\0' in field, 'Invalid EVD actor name')
    try:
        return field.split(b'\0')[0].decode('ascii')
    except UnicodeDecodeError as e:
        raise FormatError('Unsupported EVD name encoding') from e


def number(word):
    result = struct.unpack('<f', struct.pack('<I', word))[0]
    require(math.isfinite(result), 'Nonfinite EVD operand')
    return result


def convert(data, dialogue_bank=None, motion_bindings=None, locomotion_bindings=(),state_bindings=None,actor_bindings=None,path_bindings=None,look_bindings=None):
    require(data[:4] == b'EVD\x01' and len(data) >= 12, 'Not an EVD1 script')
    require(unpack(data, 4, 'II') in ((0,0),(1,0)), 'Unsupported EVD header')
    code, offsets, p = [], {}, 12
    while p < len(data):
        header, = unpack(data, p, 'I')
        opcode, count, flags = header & 255, (header >> 8) & 255, (header >> 16) & 255
        require(not header & 0x7f000000, 'Unknown EVD command header flags')
        end = p + 4 * (count+1)
        require(end <= len(data), 'Truncated EVD command')
        words = unpack(data, p+4, 'I'*count)
        payload = data[p+4:end]
        c = dict(op='', batch=bool(header >> 31), target=0, name='', integers=[], numbers=[], source_offset=p)
        def exact(n):
            require(count == n, f'Unexpected EVD operand count at {p:#x}')
        if opcode in (0, 15):
            exact(0); require(flags == 0, 'Unsupported terminator flags')
            c['op'] = 'stop' if opcode == 0 else 'yield'
        elif opcode == 2:
            require(flags == 0 and count in (1, 3), 'Unsupported branch')
            condition = words[0] >> 24
            delta = words[0] & 0xffffff
            if delta & 0x800000: delta -= 0x1000000
            c['target_offset'] = end + delta*4
            if condition == 0:
                exact(1); c['op'] = 'jump'
            else:
                exact(3); kind = condition & 127
                require(kind in (1, 2, 3), 'Unsupported EVD condition family')
                if kind in (1, 2):
                    allowed=0x600fffff if kind==1 else 0x60000fff
                    require(words[1] & ~allowed == 0, 'Unsupported indirect comparison')
                    source_compare = ((words[1] >> 29) & 3) | (4 if condition & 128 else 0)
                    # Source compares RHS against LHS (0x2ca260..2ca2c0).
                    compare = {0: 0, 2: 4, 3: 5, 4: 3, 6: 1, 7: 2}
                    require(source_compare in compare, 'Unsupported EVD comparison')
                    rhs = words[2] if words[2] < 0x80000000 else words[2]-0x100000000
                    if kind == 1:
                        c.update(op='branch_flags', integers=[words[1]&65535, ((words[1]>>16)&15)+1, rhs, compare[source_compare]])
                    else:
                        c.update(op='branch_variable', integers=[words[1]&4095, rhs, compare[source_compare]])
                else:
                    require(condition == 3 and words[1] >> 18 == 0 and words[2] & ~3 == 0, 'Unsupported button condition')
                    # Source abstract confirm/cancel slots (USA button mapping).
                    mask = (words[1]&65535) | (0x4000 if words[2]&1 else 0) | (0x2000 if words[2]&2 else 0)
                    c.update(op='branch_buttons', integers=[mask, int(bool(words[1]&0x20000)), int(bool(words[1]&0x10000))])
        elif opcode == 16:
            exact(1); require(flags <= 15, 'Unsupported flag write')
            c.update(op='set_flags', integers=[words[0]&65535,flags+1,(words[0]>>16)&((1<<(flags+1))-1)])
        elif opcode == 0x14:
            exact(3);require(flags==0 and words[0] in (0xf10,0xf30), 'Unsupported assignment')
            if words[0]==0xf10:
                c.update(op='set_variable',integers=[words[1],words[2]])
            else:
                require(words[1] in (0,1) and words[2] in (0,1), 'Unsupported display setting')
                # Desktop host policy, not an instruction to change monitor mode.
                c.update(op='service',name='display_option',integers=[words[1],words[2]])
        elif opcode == 0x23:
            require(count>=3,'Truncated actor motion request')
            from native_motion_requests import motion_command,state_command
            source=dict(opcode=opcode,flags=flags,operands=list(words),batch=c['batch'])
            if words[2]>>24==0:
                require(state_bindings is not None,'Actor state requires resolved native graph bindings')
                native=state_command(source,state_bindings)
            else:
                require(motion_bindings is not None,'Actor request requires resolved native motion bindings')
                native=motion_command(source,motion_bindings,locomotion_bindings)
            c.update(op=native['op'],name=native['name'],integers=native['integers'],numbers=native['numbers'])
        elif opcode in (0x28,0x29,0x2a):
            from native_waypoints import path_command
            require(actor_bindings is not None and path_bindings is not None,'Movement requires resolved native bindings')
            native=path_command(dict(opcode=opcode,flags=flags,operands=list(words),batch=c['batch'],byte_offset=p),actor_bindings,path_bindings)
            c.update(op=native['op'],name=native['name'],integers=native['integers'],numbers=native['numbers'])
        elif opcode == 0x2d:
            from native_aim import command
            require(actor_bindings is not None and look_bindings is not None,'Turn requires native actor/look bindings')
            c.update(command(dict(opcode=opcode,flags=flags,operands=list(words)),actor_bindings,look_bindings))
        elif opcode in (0x26,0x27):
            require(actor_bindings is not None and words and words[0] in actor_bindings,'Unresolved attachment actor')
            actor=actor_bindings[words[0]]
            if opcode==0x26:
                require(flags in (3,0x23) and count==2 and words[1] in actor_bindings,'Unconnected attachment policy')
                c.update(op='attach',name=actor+'#'+actor_bindings[words[1]],integers=[int(bool(flags&0x20))])
            else:
                require(flags in (1,0x11) and count==1,'Unconnected detach policy')
                c.update(op='detach',name=actor,integers=[int(bool(flags&0x10))])
        elif opcode == 0x45:
            require(count>=1 and not flags & ~15, 'Unsupported animation command')
            policy=words[0]; require(policy & ~0x1e == 0, 'Unsupported animation playback policy')
            named=bool(flags&8); pos=5 if named else 1
            require(count == pos + (flags&1!=0) + (flags&2!=0) + (flags&4!=0), 'Animation command size mismatch')
            first=number(words[pos]) if flags&1 else 0; pos+=int(bool(flags&1))
            last=number(words[pos]) if flags&2 else 0; pos+=int(bool(flags&2))
            speed=number(words[pos]) if flags&4 else 1
            if named:
                c.update(op='play',name=name_at(payload,4),numbers=[first,last,speed],
                         integers=[int(bool(policy&16)),int(not policy&16 and last==0),int(bool(policy&2)),int(bool(policy&4)),int(bool(policy&8))])
            else:
                require(policy==8 and flags in (0,3), 'Unsupported global timeline command')
                c.update(op='timeline',numbers=[first,1])
        elif opcode == 0x47:
            if count==0:
                require(flags in (0,1), 'Unsupported global enable command')
                c.update(op='enable_draws',integers=[flags])
            else:
                exact(4); require(flags in (0x40,0x41,0x42,0x43), 'Unsupported scene enable command')
                c.update(op='enable',name=name_at(payload,0),integers=[1-(flags&1),int(bool(flags&2))])
        elif opcode == 0x46:
            exact(4);require(flags==0x21,'Unsupported animation release')
            c.update(op='release_clip',name=name_at(payload,0),integers=[1])
        elif opcode == 0x50:
            exact(1);require(flags==5 and words[0]&65535==words[0]>>16 and 0<words[0]&65535<100,'Unsupported camera selection')
            # Source 0x27a850 formats the authored camera name, not a node ID.
            c.update(op='camera',name=f'RailCam{words[0]&65535:02}')
        elif opcode == 0x51:
            exact(0);require(flags==0,'Unsupported camera controller mode')
            c.update(op='service',name='camera_reset')
        elif opcode == 0x4e:
            exact(5); require(flags==8 and words[0]>>16==14, 'Unsupported query command')
            c.update(op='query',name=name_at(payload,4),integers=[words[0]&65535,0])
        elif opcode == 0x4d:
            exact(7); require(flags==2 and words[0]==0x40020000 and words[1]==0, 'Unsupported property command')
            c.update(op='opacity',name=name_at(payload,8),numbers=[number(words[6])])
        elif opcode == 3:
            require(count>=1, 'Truncated wait command')
            kind=words[0]&65535; selector=words[0]>>16
            if kind==1:
                exact(2); require(flags in (0,0x40,0xc0) and selector==0, 'Unsupported timer')
                c.update(op={0:'wait_ticks',0x40:'start_timer',0xc0:'reset_timer'}[flags])
                if flags!=0xc0:c['numbers']=[number(words[1])]
            elif kind==10:
                exact(5); require(flags in (1,0x81,0xc1) and selector==1, 'Unsupported clip wait')
                if flags==1:c.update(op='wait_clip',name=name_at(payload,4))
                elif flags==0x81:c.update(op='query_clip',name=name_at(payload,4),integers=[1101])
                else:c.update(op='clear_clip_waits')
            elif kind==4 and flags==0x80:
                exact(1);c.update(op='host_query',name='dialogue_busy',integers=[1101,selector])
            else:
                exact(1);require(flags==0 and kind in (2,3,4,11), 'Unsupported wait service')
                # Kind 2 is the engine's pending-work mask, NOT a visual
                # transition. Bit 0x40 waits for audio work; 0x8000 waits for
                # resource I/O (0x2f34e0 / 0x2f36a0). Preserve this host boundary.
                c.update(op='wait_service',name={2:'engine_idle',3:'screen_fade',4:'dialogue',11:'movie'}[kind],integers=[selector])
        elif opcode==0x89:
            require(dialogue_bank is not None, 'Dialogue start needs its event-local catalog')
            from native_story_assets import dialogue_command
            native=dialogue_command(dict(opcode=opcode,flags=flags,operands=list(words),batch=c['batch']),dialogue_bank)
            c.update(op=native['op'],name=native['name'],integers=native['integers'])
        elif opcode==0x67:
            require(flags in (0,16) and count==(2 if flags else 1), 'Unsupported screen effect')
            duration,policy=words[0]&65535,words[0]>>16
            if flags==0:
                require(policy in (0x10,0x13,0x1010,0x1013), 'Unsupported fade policy')
                # Color is policy bits 12..15, NOT bits 4..7. These scripts
                # use black or the light-gray preset. Source2d7e18/20 forms
                # 0xe8e8e8 for preset1 (not maximum-white0xffffff).
                color=0xe8e8e8 if policy&0x1000 else 0
                c.update(op='service',name='screen_fade',integers=[duration,int(bool(policy&1)),int(bool(policy&2)),color])
            else:
                require(policy==0x11, 'Unsupported screen transition')
                c.update(op='service',name='screen_transition',integers=[duration,words[1]])
        elif opcode in (0x70,0x71,0x72,0x75,0x7c):
            require(flags==0,'Unsupported host service flags')
            exact({0x70:2,0x71:0,0x72:1,0x75:4,0x7c:3}[opcode])
            c.update(op='service',name={0x70:'music_prepare',0x71:'music_start',0x72:'music_stop',0x75:'sound_effect',0x7c:'movie_start'}[opcode],integers=list(words))
        else:
            raise FormatError(f'Unsupported EVD opcode {opcode:#x} at {p:#x}')
        offsets[p]=len(code); code.append(c);p=end
    for c in code:
        if 'target_offset' in c:
            destination=c.pop('target_offset');require(destination in offsets,'EVD branch targets operand/outside program');c['target']=offsets[destination]
    return dict(format='radiata.native-script.v1',source_sha256=hashlib.sha256(data).hexdigest(),instructions=code,
                host_services=sorted({c['name'] for c in code if c['op'] in ('service','wait_service')}))


def compile_program(program):
    require(program['format']=='radiata.native-script.v1','Unknown native script JSON')
    code=program['instructions']; require(0<len(code)<=65536,'Invalid program size')
    out=bytearray(b'RNSCRPT1'+struct.pack('<I',len(code)))
    for c in code:
        require(c['op'] in OPS and isinstance(c['batch'],bool),'Invalid native instruction')
        name=c['name'].encode('utf8');require(len(name)<=256 and b'\0' not in name,'Invalid native script name')
        ints=c['integers']; nums=c['numbers'];require(len(ints)<=16 and len(nums)<=1024,'Native operand budget exceeded')
        require(all(type(i) is int and -2**31<=i<2**31 for i in ints),'Invalid native integer')
        require(all(type(f) in (float,int) and math.isfinite(f) and abs(f)<=3.402823466e38 for f in nums),'Nonfinite/overflowing native operand')
        require(type(c['target']) is int and 0<=c['target']<len(code),'Invalid native script target')
        op=c['op']
        shape={'stop':(0,0,False),'yield':(0,0,False),'jump':(0,0,False),'branch_flags':(4,0,False),
               'branch_variable':(3,0,False),'branch_buttons':(3,0,False),'set_flags':(3,0,False),
               'query':(2,0,True),'timeline':(0,2,False),'play':(5,3,True),'enable':(2,0,True),
               'opacity':(0,1,True),'wait_clip':(0,0,True),'wait_ticks':(0,1,False),'reset_timer':(0,0,False),
               'start_timer':(0,1,False),'wait_service':(1,0,True),'service':(len(ints),0,True),
               'set_variable':(2,0,False),'query_clip':(1,0,True),'release_clip':(1,0,True),
               'clear_clip_waits':(0,0,False),'camera':(0,0,True),'enable_draws':(1,0,False),
               'position':(0,3,True),'rotation':(0,3,True),'camera_fov':(0,1,True),'motion':(1,1,True),
               'position_curve':(0,7,True),'wait_position':(0,0,True),'request_motion':(2,4,True),'position_keys':(2,len(nums),True),
               'camera_parameter':(2,3,True),'camera_reset':(0,0,True),'travel_motion':(4,4,True),'motion_state':(4,2,True),
               'prepare_waypoints':(0,0,True),'start_waypoints':(0,0,True),'stop_waypoints':(0,0,True),'head_aim':(2,5,True),
               'aim_weights':(0,len(nums),True),
               'turn':(0,5,True),'attach':(1,0,True),'detach':(1,0,True),'select_model':(1,0,True),'unload_actor':(0,0,True),
               'noop':(0,0,False),'host_query':(2,0,True),'stop_motion':(0,0,True),'tint':(int(bool(ints)),4,True),'wait_motion':(0,0,True),'wait_turn':(0,0,True),'turn_to':(0,4,True),'read_flags':(3,0,False)}[op]
        require((len(ints),len(nums))==shape[:2] and (not shape[2] or bool(name)),'Invalid instruction shape')
        if op=='aim_weights':require(len(nums)<=7 and all(0<=f<=1 for f in nums),'Invalid aim weights')
        if op in ('branch_flags','set_flags'):require(ints[0]>=0 and 1<=ints[1]<=16 and ints[0]+ints[1]<=8192,'Invalid flag span')
        if op in ('query','query_clip','set_variable','branch_variable'):require(0<=ints[0]<4096,'Invalid script variable')
        if op=='branch_flags':require(0<=ints[3]<=5,'Invalid comparison')
        if op=='branch_variable':require(0<=ints[2]<=5,'Invalid comparison')
        if op=='branch_buttons':require(0<=ints[0]<=65535 and ints[1] in (0,1) and ints[2] in (0,1),'Invalid button predicate')
        if op=='query':require(0<=ints[1]<=15,'Invalid query slot')
        if op in ('play','enable','enable_draws','release_clip'):require(all(i in (0,1) for i in ints),'Invalid boolean policy')
        if op=='play':require(nums[2]>=0,'Negative clip speed')
        if op=='opacity':require(0<=nums[0]<=1,'Invalid opacity')
        if op=='tint':require(all(0<=f<=16 for f in nums) and (not ints or 0<=ints[0]<=65535),
                              'Invalid material multiplier or duration')
        if op=='camera_fov':require(0<nums[0]<math.pi,'Invalid camera lens')
        if op=='camera_parameter':
            require(0<=ints[0]<=5 and ints[1] in (0,1) and abs(nums[1])<=65535,'Invalid camera property')
            if nums[1]>=0:
                values=[nums[0]]+([nums[2]] if ints[1] else [])
                require(all(abs(v)<=1e8 for v in values),'Camera property exceeds bounds')
                if ints[0] in (0,1):require(all(v>0 for v in values),'Invalid focal multiplier')
                if ints[0]==3:require(all(0<v<math.pi for v in values),'Invalid base angle')
                if ints[0]==5:require(all(v>=0 for v in values),'Invalid focus distance')
        if op=='motion':require(ints[0] in (0,1,2) and nums[0]>=0,'Invalid native motion request')
        if op in ('request_motion','travel_motion'):require(ints[0] in (0,1) and -1<=ints[1]<=65535 and nums[0]>=0 and nums[1]>=0 and
            0<=nums[2]<=1000 and 0<=nums[3]<=65535 and not(nums[0]>0 and nums[3]>0),'Invalid event motion request')
        if op=='position_curve':require(0<nums[6]<=65535,'Invalid native position duration')
        if op=='travel_motion':require(ints[2] in (0,1) and ints[3] in (0,1),'Invalid native travel policy')
        if op=='motion_state':
            require(all(i in (0,1) for i in ints) and 0<=nums[0]<=1000 and 0<=nums[1]<=65535,'Invalid native state request')
            require(len(c['name'].split('#'))==2 and all(c['name'].split('#')),'Expected graph#action binding')
        if op=='head_aim':
            require(ints[0] in (0,1,2) and ints[1] in (0,1) and all(abs(f)<=2*math.pi for f in nums[:4]) and
                    (nums[4]==-1 or 0<nums[4]<=65535),'Invalid head aim policy')
            require((len(c['name'].split('#'))==2 and all(c['name'].split('#'))) if ints[0]==2 else '#' not in c['name'],'Invalid head target binding')
        if op=='turn':require(all(abs(v)<=2*math.pi for v in nums[:3]) and 0<nums[3]<=math.pi and 0<=nums[4]<=65535,'Invalid turn limit')
        if op=='turn_to':require(len(c['name'].split('#'))==2 and all(c['name'].split('#')) and abs(nums[0])<=2*math.pi and
            0<nums[1]<=math.pi and 0<=nums[2]<=65535 and (nums[3]==-1 or 0<nums[3]<=65535),'Invalid target turn')
        if op=='select_model':require(0<=ints[0]<=65535,'Invalid model variant')
        if op=='host_query':require(0<=ints[0]<4096 and 0<=ints[1]<=65535,'Invalid host query')
        if op=='read_flags':require(0<=ints[0]<4096 and 0<=ints[1]<8192 and 1<=ints[2]<=16 and ints[1]+ints[2]<=8192,'Invalid flag query')
        if op in ('attach','detach'):
            require(ints[0] in (0,1),'Invalid attachment policy')
            require((len(c['name'].split('#'))==2 and all(c['name'].split('#'))) if op=='attach' else '#' not in c['name'],'Invalid attachment binding')
        if op=='position_keys':
            require(len(nums)>=4 and len(nums)%4==0 and all(i in (0,1) for i in ints),'Invalid native path command')
            times=nums[::4];require(all(0<=t<=65535 for t in times) and all(a<b for a,b in zip(times,times[1:])),'Invalid native path times')
            require(bool(ints[0])==(times[0]>0),'Native path start/capture mismatch')
            require(all(abs(v)<=1e8 for j,v in enumerate(nums) if j%4),'Invalid native path value')
        if op in ('wait_ticks','start_timer'):require(nums[0]>=0,'Negative wait duration')
        if op=='timeline':require(nums[0]>=0 and nums[1]>=0,'Negative timeline')
        if op=='wait_service':require(0<=ints[0]<=65535,'Invalid service wait selector')
        out+=struct.pack('<4I',OPS.index(c['op']),c['batch'],c['target'],len(name))+name
        out+=struct.pack('<I',len(ints))+struct.pack('<'+'i'*len(ints),*ints)
        out+=struct.pack('<I',len(nums))+struct.pack('<'+'f'*len(nums),*nums)
    return bytes(out)
