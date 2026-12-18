"""Jack's alternate attack and movement banks, US SLUS-21262.

The first weapon class already uses the resident slot 5 bank. The other
three use slots 2..4 on the same rig. Keep attack damage on the shared
Combat/Techniques pages, and convert motion assets through iso_motions.
"""
import struct

from iso_battle import Battle
from iso_recruit_flights import _duration, _shape, _gates, _floats, _flight, _task, animation
from iso_road_fighters import _sphere_radius
from native_bootstrap_flags import bootstrap_flag_prefix, command_defaults_from_writes
from native_combat_motion_events import motion_combat_commands
from native_combat_techniques import techniques
from native_scene_assets import require
from radiata_archive import member, unpack_asset


TABLE='Config/weapon-styles.txt'
POSES=(1,3,4,8,9,10,11,15,16,17,18,21,24,74)


def recipes():
    return {TABLE}


def motion(slot,clip):
    return f'Combat/Motions/actor-0001/model-03/group-03-slot-{slot:04d}/clip-{clip:03d}.rmotion'


def commands(src):
    flags=bootstrap_flag_prefix(src.bootstrap)['writes']
    start,base=struct.unpack_from('<II',src.elf,52+32+4)
    offsets=struct.unpack_from('<20H',src.elf,start+0x372680-base)
    return [command_defaults_from_writes(offsets[r:r+5],flags) for r in range(0,20,5)]


def weapon_projectile(src):
    # The child controller starts clip 2 with a displacement cap, waits for
    # collision or travel completion, then switches to clip 3 on either path.
    # Only the miss branch continues moving during the non-contact release.
    task=_task(src,4266)
    require([op for _,op,*_ in task]==[0x23,0x2a,0x75,0x75,3,15,2,2,0x23,0x2a,0x29,
            0x35,0,0x23,0x29,0x35,0] and task[0][-1]==[1,0x3000002,0xffffffff]
            and task[8][-1]==task[13][-1]==[1,0x3000003] and
            task[6][-1]==[0x13000013,0x40000000,1] and task[7][-1]==[0x82fffff7,1100,0]
            and task[1][2]==task[9][2]==0x50 and task[1][-1][:-1]==task[9][-1][:-1],
            'Changed traveling weapon controller')
    sounds=[]
    for _,_,flags,_,w in task[2:4]:
        require(flags==0x40 and w[0]==0xf000 and w[2]<=127,'Unknown child launch sound')
        sounds.append((w[1],w[2]))
    return sounds,_floats(task[9][-1][-1:])[0]


def read_move(src,bank,action,follow):
    clip=action['action']
    stream=motion_combat_commands(unpack_asset(member(bank,2*clip+1)))['commands']
    duration=_duration(bank,clip)
    windows=[];cues=[];branches=[]
    volumes=[];shots=[]
    pending=None
    for i,r in enumerate(stream):
        at=r['frame_marker']
        if at is None: # on-stop cleanup is not a timed window
            continue
        w=r['operands']
        if r['opcode']==0x20 and (w[1]==19 or w[0]==4046):
            sub=stream[i+1:next(j for j in range(i+1,len(stream)) if stream[j]['opcode']==0xf)]
            def call(op):
                args,=(k['operands'] for k in sub if k['opcode']==op and k['frame_marker']==at)
                require(args[0]==9962,'Unexpected detached target')
                return args
            if w[1]==19:
                position=call(0x30)
                require(w==[4266,19,65537,65537,0x11401] and clip==75 and
                        position[:2]==[9962,0] and len(position)==5 and
                        call(0x2f)==[9962,0xc00000,0xc00000] and
                        call(0xd0)==[9962,0x2ffffff,0xff0002ff] and
                        any(x['opcode']==4 and x['operands']==[0x40001,9962] for x in sub),
                        'Changed weapon projectile dispatch')
                payload=(call(0xd0)[-1]>>16)&255
                sounds,tail=weapon_projectile(src)
                flight=_flight(src,w[0],_floats(position[2:]))
                require(flight[0]==1 and flight[-1]==0 and payload<len(action['parameters']),
                        'Unknown weapon projectile geometry')
                shots.append([at,payload,tail,1,clip,w[0],*flight])
                cues.extend((at,0,sample,gain) for sample,gain in sounds)
                continue
            placement=call(0x30)
            require((placement==[9962,0] or (placement[:2]==[9962,65536] and len(placement)==5)) and call(0x23)[:2]==[9962,0xe0007] and
                    call(0x2f)==[9962,0xc00000,0],'Unexpected weapon burst')
            offset=_floats(placement[2:]) if len(placement)==5 else (0,0,0)
            scale,=set(_floats(call(0x32)[-3:]))
            parameter=call(0xd0)[-1]>>16&255
            child=src.component(w[0],5,1)
            motion_id=call(0x23)[2]&0xffffff
            (start,mask),(stop,clear)=_gates(child,motion_id)
            key,shape=_shape(src,w[0])
            require(mask==0xc00000 and not clear and shape['kind']==1 and not any(shape['center'])
                    and parameter<len(action['parameters']), 'Unexpected burst geometry')
            tracks=animation(unpack_asset(member(child,motion_id*2)),retain_unsupported=True)
            radius,=(c for t in tracks if t['node']==key for c in t['channels'])
            volumes.append([parameter,w[0],at,start,stop,0,2,*offset,1,1,1,*_sphere_radius(radius,scale)])
        if r['opcode']==0x75:
            selector=w[0]>>16
            require(selector in (0,0xf) and w[2]<=127 and 0<=at<=duration,'Unknown style cue')
            cues.append((at,10001 if selector else 0,w[1],w[2]))
        if r['opcode']!=0xa0:
            continue
        mode=r['header']>>16&255
        require(mode in (3,11,12,140) and 0<=at<=duration,'Unknown strike control')
        if mode==3:
            command,=w
            branches.append((at,command))
        elif mode==11:
            parameter,=w
            if parameter==255:
                require(pending and pending[0]<at,'Unmatched weapon contact close')
                windows.append((pending[0],at,pending[1]))
                pending=None
            else:
                require(not pending and parameter<len(action['parameters']),'Invalid contact payload')
                pending=(at,parameter)
    require(windows and not pending,'Missing weapon contact')
    branch=0
    if follow is not None:
        branch,=(at for at,command in branches if command in (follow,255))
        require(branch>windows[0][0],'Unreachable weapon link')
    return duration,branch,windows,cues,branches,volumes,shots


def catalog(src):
    pages=techniques(unpack_asset(member(unpack_asset(src.read(183)),1)))['sections']
    defaults=commands(src)
    rows=['RADIATA_WEAPON_STYLES_V3 4']
    bursts=[];shots=[]
    for slot in (1,2,3,4):
        a,b,*unused=defaults[slot-1]
        require(0<=a<10 and 0<=b<10 and unused==[255]*3,'Unexpected active command chain')
        clips=(*range(25,35),75)
        rows.append(f'{slot} {25+a} {25+b} 75 {len(clips)}')
        binding=5 if slot==1 else slot
        bank=src.component(1,3,binding)
        page,=(p for p in pages if p['selectors']==[0,0,slot])
        for i,clip in enumerate(clips):
            action,=(r for r in page['actions'] if r['action']==clip)
            duration,branch,windows,cues,branches,volumes,fired=read_move(src,bank,action,b if i==0 else None)
            bursts.extend([slot,clip,*v] for v in volumes)
            shots.extend([slot,*v] for v in fired)
            rows.append(f'{clip} {duration} {branch} {len(windows)} {len(cues)} {len(branches)} "{motion(binding,clip)}"')
            rows.extend(' '.join(map(str,r)) for r in (*windows,*cues,*branches))
        poses=POSES if slot!=1 else ()
        rows.append(str(len(poses)))
        for clip in poses:
            require(_duration(bank,clip)>0,'Missing alternate stance')
            rows.append(f'{clip} "{motion(slot,clip)}"')
    rows.append(str(len(bursts)))
    rows.extend(' '.join(f'{v:.9g}' if isinstance(v,float) else str(v) for v in burst) for burst in bursts)
    require(len(shots)==1 and shots[0][0]==2,'Changed weapon flight list')
    rows.append(str(len(shots)))
    rows.extend(' '.join(f'{v:.9g}' for v in shot) for shot in shots)
    return ('\n'.join(rows)+'\n').encode('ascii')


def generate(iso,output,scratch,wanted):
    if not wanted:
        return
    require(wanted==recipes(),'Unknown style output')
    payload=catalog(Battle(iso,scratch))
    path=output/TABLE
    path.parent.mkdir(parents=True,exist_ok=True)
    with path.open('xb') as f:
        f.write(payload)
