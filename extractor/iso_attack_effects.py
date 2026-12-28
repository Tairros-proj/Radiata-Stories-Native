"""Compile the equipped combat motion's visual sidecar into reusable layer cues."""
import json

from native_actor_assets import bind_clip, event_bank
from native_combat_motion_events import motion_combat_commands
from native_scene_assets import bind_world_particles, compile_scene, require
from native_uv_modifiers import bake_constant_uv_modifiers
from radiata_archive import member, members, unpack_asset
from export_native_combat_trails import floats, selected_scene, swing

CATALOG = 'Config/roadbattle-effects.txt'
DUEL_CATALOG = 'Config/duel-effects.txt'
LAYERS = {(4173,1): 'Stars', (4054,4): 'Charge', (4002,13): 'Pierce', (4065,1): 'Burst'}
STYLE_PARTS = {2:'slash_thin90',6:'slash_thin180',7:'slash_thick180',8:'slash_thin360',
               9:'slash_thick360',10:'slash_iai180',11:'slash_v01',12:'slash_v02',15:'punch_screw01'}
STYLE_FILES = {'Combat/Effects/Casts/4046-05.rscene',
               *(f'Combat/Effects/Swings/{name}.rscene' for name in STYLE_PARTS.values())}
MATERIALS = {
    'actor-04173-model-01/member-0001/decoded-0000/embedded-fis-00000300': 'Textures/Combat/Effects/Volty/Stars.png',
    'actor-04054-model-01/member-0001/decoded-0000/embedded-fis-00000900': 'Textures/Combat/Effects/9ce3b8a72d22b09f767b.png',
    'actor-04065-model-01/member-0001/decoded-0000/embedded-fis-00000900': 'Textures/Combat/Effects/Volty/Impact.png',
    'actor-04065-model-01/member-0001/decoded-0000/embedded-fis-00005200': 'Textures/Combat/Effects/Volty/Particles.png',
    'actor-04065-model-01/member-0001/decoded-0000/embedded-fis-0000b480': 'Textures/Combat/Effects/Volty/Arc.png',
}


def scene_name(label):
    return 'Combat/Effects/Volty/'+label+'.rscene'


def layers(source, *, only=None, until_end=None):
    blocks = motion_combat_commands(source)['commands']
    for i, row in enumerate(blocks):
        if row['opcode'] != 0x20:
            continue
        actor, *args = row['operands']
        if only is not None and actor!=only:
            continue
        burst=actor==4046
        guard=blocks[i-2] if burst else blocks[i-1]
        require(args == [17,0x10001,0x11401] and guard['operands'][1:] == [8001,0],
                'Unexpected attack effect guard or resource')
        group = {}
        for r in blocks[i+1:]:
            if r['opcode'] == 15:
                break
            group.setdefault(r['opcode'],r['operands'])
        if burst:
            require(group[0x23] in ([9962,0xe0007,0x3000005],[9962,0xe0007,0x3000001]) and group[0x2f]==[9962,0xc00000,0],
                    'Unknown axe burst')
        else:
            require(group[0x22] == [9962] and group[0x23][0:2] == [9962,7] and
                group[0x23][2] >> 24 == 3 and group[0x23][3] == 0x3f800000,
                'Unknown motion binding')
        clip = group[0x23][2] & 0xffffff
        pos = group[0x30]
        require((pos[:2] == [9962,0] and len(pos) in (2,5,6)) or
                (pos[:2]==[9962,65536] and len(pos)==5), 'Unknown effect attachment')
        bone = ''
        if len(pos) == 6:
            import struct
            bone = struct.pack('<4I', *pos[2:]).partition(b'\0')[0].decode('ascii')
        xyz = floats(pos[2:]) if len(pos)==5 else [0.,0.,0.]
        rotation = floats(group[0x2d][2:5])
        rotation[2] *= -1
        require(group[0x32][0:4] == [9962,0xa0000800,0,0x746f6f52], 'Unexpected scale owner')
        scale = floats(group[0x32][7:])
        # Follow until release/stop of the same local handle. An absent
        # follow command means a fixed placement at the spawn tick.
        variable = group[0x14][1]
        detach = row['frame_marker']
        if 0x2a in group:
            follow = group[0x2a]
            require(follow[:2] == [9962,0x12140001 if bone else 0x12100001], 'Unrecognized follow')
            for j in range(i+1,len(blocks)):
                r = blocks[j]
                if r['frame_marker'] is None:
                    # Some paired attacks keep the second handle attached
                    # until the motion's cleanup block.
                    if until_end is not None and any(k['opcode']==2 and
                            k['operands'][1:]==[variable,0] and k['frame_marker'] is None
                            for k in blocks[j:]):
                        detach=until_end
                    break
                if r['opcode'] == 2 and r['operands'][1:] == [variable,0]:
                    detach = r['frame_marker']
                    break
            require(detach > row['frame_marker'], 'Effect follow has no end')
        yield (actor,clip), dict(start=row['frame_marker'],detach=detach,bone=bone,
                                  scale=scale,position=xyz,rotation=rotation,
                                  stop=not burst and group[0x23][4]==0xffffffff)


def _equipped_layers(src,bindings,out,add):
    from iso_recruit_flights import _duration
    source=src.archive(4002)
    model=unpack_asset(member(source,1))
    base=src.extract_scene(model,'swing')
    clips=event_bank(source,src.index,4002,0x1401)
    for slot in (2,3,4,5):
        bank=src.component(1,3,slot)
        for action in (range(27,35) if slot==5 else (*range(25,35),75)):
            sidecar=unpack_asset(member(bank,2*action+1))
            duration=_duration(bank,action)
            for actor in (4173,4054,4002,4065,4046):
                for key,row in layers(sidecar,only=actor,until_end=duration):
                    _,clip=key
                    if actor==4002 and clip==90:
                        # The US axe spin requests a nonexistent motion on
                        # the fourth of five layers. Do not clone its peers.
                        require((slot,action,row['start'])==(3,75,38) and 180 not in members(clips),
                                'Unexpected missing spin layer')
                        continue
                    if key not in bindings:
                        if actor==4002:
                            binary,part,length=selected_scene(base,model,unpack_asset(member(clips,clip*2)),
                                                             allow_aux=clip in (2,6,7,8,10,15))
                            require(part=={4:'slash_thin120',5:'slash_thick120',**STYLE_PARTS}[clip],
                                    'Unknown equipped swing')
                            path=f'Combat/Effects/Swings/{part}.rscene'
                        else:
                            require(key in ((4046,5),(4046,1)),'Unknown equipped effect')
                            body=unpack_asset(member(src.component(actor,0,1),1))
                            token=f'actor-{actor:05d}-model-01/member-0001/decoded-0000'
                            scene=src.extract_scene(body,token)
                            scene['emitters'],gaps=bind_world_particles(body,scene,token,combat_particles=True,
                                mesh_births=True,allow_radial_sprites=True,volume_radial=True)
                            require(not gaps,'Missing burst emitter')
                            obj=bind_clip(scene,unpack_asset(member(src.component(actor,5,1),2*clip)),
                                          allow_incomplete=True,source_model=body)
                            binary,length=compile_scene(obj),obj['motion_duration']
                            path=f'Combat/Effects/Casts/4046-{clip:02}.rscene'
                        bindings[key]=(path,length,'')
                        if path in STYLE_FILES:out[path]=binary
                    row.update(motion=f'combat/1/3/{slot}/{action}',mount='Actor/1:0')
                    add(row,*bindings[key])


def _duel_slashes(src):
    import struct
    from iso_road_fighters import extra_strikes
    from iso_mission_visual import DUEL, road_fighters
    from iso_scenes import actor_name
    # Verify the source part and its clock, rather than inferring style
    # from the weapon. Clip 13 shares Jack's Volty stab mesh.
    source=src.archive(4002)
    model=unpack_asset(member(source,1))
    base=src.extract_scene(model,'swing')
    clips=event_bank(source,src.index,4002,0x1401)
    parts={}
    extra={}
    for actor,clip in extra_strikes(src):
        extra.setdefault(actor,[]).append(clip)
    for key, _, slot in road_fighters(src,DUEL):
        if not key >> 16:
            continue
        bank=src.component(key&65535,3,slot)
        for n in (25,26,*extra.get(key&65535,())):
            if 2*n+1 not in members(bank):
                continue
            fas=unpack_asset(member(bank,2*n))
            at,=struct.unpack_from('<I',fas,12)
            duration,=struct.unpack_from('<f',fas,at+28)
            require(fas[at:at+4]==b'HFAS' and duration.is_integer() and 0<duration<=36000,
                    'Invalid slash motion clock')
            event=unpack_asset(member(bank,2*n+1))
            for (_,clip), row in layers(event,only=4002,until_end=int(duration)):
                if clip not in parts:
                    _, part, length=selected_scene(base,model,unpack_asset(member(clips,2*clip)))
                    require(part in ('slash_thick90','slash_thin120','slash_thick120','stab01'),
                            'Unregistered resident slash')
                    path=scene_name('Pierce') if part=='stab01' else f'Combat/Effects/Swings/{part}.rscene'
                    parts[clip]=path,length
                require(not row['stop'], 'Unexpected resident slash stop')
                row.update(motion=f'combat/{key}/3/{slot}/{n}',mount=actor_name(key))
                yield row,*parts[clip]


def compile_attack(src,duel=False):
    bank = src.component(1,3,5)
    def sidecar(n):
        return unpack_asset(member(bank,2*n+1))
    rows, out, bindings = [], {}, {}
    def add(row, path, duration, billboard=''):
        fields = [row['motion'],path,row['mount'],row.get('bone',''),billboard]
        values = [row['start'],row['detach'],duration,*row['scale'],*row['position'],*row['rotation']]
        rows.append(' '.join([json.dumps(k) for k in fields]+[format(v,'.9g') for v in values]))
    for n in (25,26):
        row = swing(sidecar(n),(1,3,5,n))
        # Shared thin120 asset is already compiled by iso_battle.swings.
        require(row['clip']==4,'Changed standard slash clip')
        add(row,'Combat/Effects/Swings/slash_thin120.rscene',40)
    for (actor,clip), row in layers(sidecar(75)):
        row.update(motion='combat/1/3/5/75',mount='Actor/1:0')
        path=scene_name(LAYERS[actor,clip])
        raw=src.archive(actor)
        model=unpack_asset(member(src.component(actor,0,1),1))
        token=f'actor-{actor:05d}-model-01/member-0001/decoded-0000'
        if actor==4002:
            token='swing'
        base=src.extract_scene(model,token)
        motion=unpack_asset(member(event_bank(raw,src.index,actor,0x1401),2*clip))
        billboard=''
        if actor==4002:
            binary,_,duration=selected_scene(base,model,motion)
        else:
            base['emitters'], gaps=bind_world_particles(model,base,token,combat_particles=True)
            require(not gaps,'Unbound attack emitter: '+str(gaps))
            if actor==4054:
                _,clips,_=bake_constant_uv_modifiers(base,model,{clip:motion})
                obj=clips[clip]
                billboard='BillDummy01@11'
            else:
                obj=bind_clip(base,motion,allow_incomplete=True,source_model=model)
            require(all(g['reason']=='unresolved animation auxiliary data' for g in
                        obj['unresolved']['actor_animation']),'Unsupported attack animation')
            require(all(m['texture'] in MATERIALS for m in obj['meshes']+obj['emitters']),
                    'Missing texture binding')
            duration=obj['motion_duration']
            binary=compile_scene(obj)
        require(path not in out,'Repeated effect clip')
        out[path]=binary
        if row['stop']:
            duration=row['detach']-row['start']
        add(row,path,duration,billboard)
        bindings[actor,clip]=(path,duration,billboard)
    _equipped_layers(src,bindings,out,add)
    if not duel:
        from iso_mission_visual import ROAD_BATTLE,road_fighters
        from iso_scenes import actor_name
        # Hostile attack banks can attach the same burst with a different
        # offset, scale and stop time. Bind every packed instance separately.
        for key,_,slot in road_fighters(src,ROAD_BATTLE):
            if key&65535!=1015:continue
            bank=src.component(key&65535,3,slot)
            (effect,cue),=layers(unpack_asset(member(bank,51)),only=4065)
            require(effect==(4065,1) and cue['stop'],'Unexpected enemy burst')
            cue.update(motion=f'combat/{key}/3/{slot}/25',mount=actor_name(key))
            add(cue,scene_name(LAYERS[effect]),cue['detach']-cue['start'])
    if duel:
        out.clear()
        for row,path,duration in _duel_slashes(src):
            add(row,path,duration)
    out[DUEL_CATALOG if duel else CATALOG]=('\n'.join(['RADIATA_ATTACK_EFFECTS_V1',str(len(rows)),*rows])+'\n').encode()
    return out
