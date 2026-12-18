"""Offline typed movement paths. These are destinations, not timed splines."""
import json,math,struct
from native_scene_assets import require
from native_story_assets import native_instruction


def model_collision_policy(rcad):
    # 2818fc -> 2a2030 copies RCAD+0x60 into the collider policy.
    require(len(rcad)>=0x64 and rcad[:4]==b'RCAD','Invalid actor movement descriptor')
    return struct.unpack_from('<I',rcad,0x60)[0]


def collision_command(command,policies):
    require(command['opcode']==0x2f and command['flags'] in (1,3) and len(command['operands'])==3,'Unsupported actor collision command')
    actor,mask,value=command['operands']
    require(actor in policies and all(type(v) is int and 0<=v<=0xffffffff for v in (mask,value)),'Unresolved actor collision binding')
    policies[actor]=(policies[actor]&~mask)|(value&mask) # 290890 -> 2a2030


def decode_path(command,*,grounded,actions=None):
    flags=command['flags'];words=command['operands'];actions=actions or {0:'',3:'walk',4:'run'}
    require(command['opcode']==0x28 and flags in (3,7) and 4<=len(words)<=769 and (len(words)-1)%3==0,'Unsupported waypoint source form')
    require(type(grounded) is bool and all(type(w) is int and 0<=w<=0xffffffff for w in words),'Invalid waypoint source values')
    actor=words[0];require(actor>>16<=255 and actor&65535,'Invalid waypoint actor')
    points=[]
    for i in range(1,len(words),3):
        x,y,z,reserved,speed,arrival,state=struct.unpack('<hhhHHBB',struct.pack('<3I',*words[i:i+3]))
        require(reserved==0 and state in actions,'Unresolved waypoint callback/distance/state policy')
        points.append(dict(position=[x,y,z],speed=speed/1000.,arrival=arrival,action=actions[state]))
    # 2d319c -> 29ba30 passes flags>>1. Policy bit 1 inhibits writing
    # heading to the actor at 299ac0, not the path's own travel heading.
    return dict(format='radiata.waypoints.v1',grounded=grounded,points=points,steer=not bool(flags&4),
                source=dict(actor=actor&65535,variant=actor>>16,offset=command.get('byte_offset')))


def compile_path(path):
    require(path.get('format')=='radiata.waypoints.v1' and type(path['grounded']) is bool,'Invalid native waypoint format')
    points=path['points'];require(0<len(points)<=256,'Invalid native waypoint count')
    steer=path.get('steer',True);require(type(steer) is bool,'Invalid waypoint steering policy')
    lines=[f'RADIATA_WAYPOINTS_V1 {len(points)} {int(path["grounded"])}' if steer else
           f'RADIATA_WAYPOINTS_V2 {len(points)} {int(path["grounded"])} 0']
    for p in points:
        xyz=p['position'];speed=p['speed'];radius=p['arrival'];action=p['action']
        require(len(xyz)==3 and all(type(v) in (int,float) and math.isfinite(v) and abs(v)<=1e8 for v in xyz),'Invalid waypoint position')
        require(type(speed) in (int,float) and math.isfinite(speed) and 0<=speed<=1000 and type(radius) in (int,float) and math.isfinite(radius) and 0<=radius<=65535,'Invalid waypoint movement policy')
        require(type(action) is str and action.isascii() and len(action)<=256 and '\0' not in action,'Invalid waypoint action')
        lines.append(' '.join(f'{v:g}' for v in [*xyz,speed,radius])+' '+json.dumps(action))
    return ('\n'.join(lines)+'\n').encode()


def path_command(command,actor_bindings,path_bindings):
    op=command['opcode'];words=command['operands'];flags=command['flags']
    require(words and all(type(w) is int and 0<=w<=0xffffffff for w in words),'Invalid movement source words')
    require(words[0] in actor_bindings,'Unresolved movement actor/alias')
    name=actor_bindings[words[0]]
    if op==0x28:
        require(flags in (3,7) and command['byte_offset'] in path_bindings,'Unresolved movement path')
        return native_instruction('prepare_waypoints',path_bindings[command['byte_offset']],batch=command.get('batch',True))
    if op==0x2a:
        require(flags==1 and len(words)==2 and words[1]==0,'Unconnected waypoint start selector')
        return native_instruction('start_waypoints',name,batch=command.get('batch',True))
    require(op==0x29 and flags==5 and len(words)==1,'Unconnected movement stop policy')
    return native_instruction('stop_waypoints',name,batch=command.get('batch',True))
