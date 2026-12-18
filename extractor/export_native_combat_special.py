"""Compile an audited special's native body/camera/hit presentation catalog.

This intentionally does not claim to execute the complete source EVD. The
selected clip, camera paths and hit marker are extracted, not hand animated.
Preparatory effect actors, negative reaction pre-roll and auxiliary impulses
remain listed in the developer report. No source archives ship at runtime.
"""
import argparse,hashlib,json,struct
from pathlib import Path
from native_combat_motion_events import motion_combat_commands
from native_scene_assets import require
from native_story_assets import camera_curve,literal_actor_position,literal_actor_orientation_target
from native_special_preparation import preparation_sequence,sequence_line


def body_effect_transforms(frame_zero,caster_position,caster_rotation):
    """Resolve the two audited actor-relative effect placements at body start."""
    attach=frame_zero[0x1c4]['operands']
    require(frame_zero[0x1c4]['opcode']==0x2a and attach[:3]==[9962,0x12150001,9953]
            and attach[3:7]==[0x70616557,0x30336e6f,0,0] and not any(attach[7:]),
            'Unsupported special attachment')
    mount=attach[3:7]
    # 0x2d1794 reads the three offset angles. Bit 0x1000 at 0x2d17dc
    # then reads two rate parameters for 0x29dcb0, NOT a literal Euler.
    # Mode 9 copies orientation (0x2d19b0 -> 0x29e3b0); mode 8 is the
    # separate literal path used by the preparation effect.
    for at,node,persistent in ((0x84,[],False),(0x190,mount,False),(0x1fc,mount,True)):
        c=frame_zero[at]
        policy=0xffff31c9 if persistent else 0x131c9
        require(c['opcode']==0x2d and ((c['header']>>16)&0xfff)==(7 if node else 3)
                and c['operands']==[9962,policy,0,0,0,0x40490fdb,0,*node,9953],
                'Unsupported special orientation capture')
    for at,node in ((0x74,[]),(0x170,mount)):
        c=frame_zero[at]
        require(c['opcode']==0x30 and ((c['header']>>16)&0xfff)==(0x23 if node else 0x21)
                and c['operands']==[9962,0,9953,*node],
                'Unsupported special position capture')
    # The loose actor copies the caster once. The weapon attachment
    # already inherits the joint transform, so its local offset is identity.
    return (caster_position,caster_rotation),([0,0,0],[0,0,0])


def export(main,motion,output,*,actor,model,script,caster,idle,alive,dead,effect_world=None):
    document=json.loads(main.read_text());commands=document['instructions']
    by_offset={c['byte_offset']:c for c in commands}
    # This audited selection is explicit; an unrelated source event is never
    # accepted merely because it has a similar duration or attack parameter.
    body=by_offset[0x374]
    require(body['opcode']==0x23 and body['operands']==[9953,0xe0007,0x04000001],
            'Uncertified special body motion/context')
    require(by_offset[0x3e4]['opcode']==0x23 and by_offset[0x3e4]['operands'][:3]==[9954,7,0x01000001],
            'Uncertified target motion')
    stream=motion_combat_commands(motion.read_bytes())
    hits=[c for c in stream['commands'] if c.get('combat',{}).get('kind')=='volty_damage']
    require(len(hits)==1,'Expected exactly one audited special damage marker')
    hit=hits[0];damage=hit['combat']
    require(hit['source_offset']==0x4d0 and hit['frame_marker']==585 and
            damage['actor']=={'expression':9955} and damage['target']=={'expression':9956},
            'Special aliases/marker differ from the audited branch graph')
    eye=camera_curve(by_offset[0x494]);aim=camera_curve(by_offset[0x520])
    lens=by_offset[0x640]
    require(lens['opcode']==0x56 and lens['flags']==80 and len(lens['operands'])==2 and lens['operands'][1]==0,
            'Unsupported special camera lens')
    fov=struct.unpack('<f',struct.pack('<I',lens['operands'][0]))[0]
    # Positions and active Euler orientation are direct source literals.
    caster_position=literal_actor_position(by_offset[0x35c])['position']
    target_position=literal_actor_position(by_offset[0x398])['position']
    caster_rotation=literal_actor_orientation_target(by_offset[0x18c])['rotation']
    target_rotation=literal_actor_orientation_target(by_offset[0x3b0])['rotation']
    rows=['RADIATA_COMBAT_SPECIALS_V1','1',f'{actor} {model} {script}',
          ' '.join(json.dumps(s)for s in (caster,idle,alive,dead))]
    rows+=[' '.join(format(v,'.9g')for v in values)for values in
           (caster_position,caster_rotation,target_position,target_rotation)]
    rows.append(f"{damage['technique_action']} {damage['parameter_index']} {hit['frame_marker']} {fov:.9g}")
    for curve in (eye,aim):
        rows.append(str(len(curve['keys'])))
        rows+=[' '.join(format(v,'.9g')for v in [key['time'],*key['value']])for key in curve['keys']]
    if effect_world is not None:
        rows[0]='RADIATA_COMBAT_SPECIALS_V2'
        f=lambda value:struct.unpack('<f',struct.pack('<I',value))[0]
        prep=by_offset[0x1bc];wait=by_offset[0x350];capture=by_offset[0x1f8];orbit=by_offset[0x218]
        spin=by_offset[0x244];zoom=by_offset[0x250]
        require(prep['opcode']==0x23 and prep['operands']==[9953,0xe0007,0x0100000b], 'Unsupported special preparation motion')
        require(wait['opcode']==3 and wait['operands'][0]==1 and f(wait['operands'][1])==80,'Unsupported special preparation wait')
        require(capture['opcode']==0x55 and capture['operands'][:3]==[2,0xbf800000,9953], 'Unsupported preparation camera capture')
        require(orbit['opcode']==0x52 and orbit['flags']==0x16 and orbit['operands'][0]==15 and orbit['operands'][4:7]==[0,0,0], 'Unsupported preparation camera orbit')
        require(spin['opcode']==0x52 and spin['operands'][0]==0xffff0001 and zoom['opcode']==0x52 and zoom['operands'][0]==0x780010,'Unsupported camera spin/zoom')
        require(by_offset[0x31c]['operands']==[4152,7,0x03000001], 'Unsupported preparation effect motion')
        frame_zero={c['source_offset']:c for c in stream['commands'] if c['frame_marker']==0}
        require(frame_zero[0x28]['operands']==[4188,17,65537,70657] and frame_zero[0x124]['operands']==[4189,17,65537,70657], 'Unsupported body effect instance selection')
        require(frame_zero[0xa8]['operands']==[9962,7,0x03000001,0x3f800000,0] and frame_zero[0x230]['operands']==[9962,7,0x03000001,0x3f800000,0], 'Unsupported body effect motion')
        loose,mounted=body_effect_transforms(frame_zero,caster_position,caster_rotation)
        world=json.loads(effect_world.read_text());prefix=f'Actor/{actor}:0/Model/{model}/'
        mounts=[n['name']for n in world['nodes'] if n['name'].startswith(prefix) and n.get('source_name')=='Weapon30']
        require(len(mounts)==1,'Missing/ambiguous source Weapon30 effect mount')
        preparation=80
        # Runtime bank1 maps to the actor's selected equipped weapon group3.
        pieces=caster.split('/');prep_key='/'.join((pieces[0],pieces[1],'3',pieces[3],'11'))
        rows.append(f'{preparation} {json.dumps(prep_key)}')
        rows.append(' '.join(format(f(v),'.9g') for v in capture['operands'][3:]))
        values=[f(orbit['operands'][1]),f(spin['operands'][1]),f(orbit['operands'][2]),f(orbit['operands'][3]),f(zoom['operands'][1]),120]
        rows.append(' '.join(format(v,'.9g') for v in values))
        effect_position=literal_actor_position(by_offset[0x2e0])['position']
        effect_rotation=literal_actor_orientation_target(by_offset[0x2f8])['rotation']
        fx=[(4152,0,'',effect_position,effect_rotation),(4188,preparation,'',*loose),
            (4189,preparation,mounts[0],*mounted)]
        rows.append(str(len(fx)))
        for identity,at,mount,position,rotation in fx:
            rows.append(f'{identity} 1 {at} {json.dumps(f"combat-effect/{identity}/1")} {json.dumps(mount)}')
            rows.append(' '.join(format(v,'.9g')for v in position+rotation))
        rows.append(sequence_line(preparation_sequence(document,world)))
    output.parent.mkdir(parents=True,exist_ok=True);output.write_text('\n'.join(rows)+'\n')
    report=dict(format='radiata-native-special-body-v1',source_event_sha256=document['source_sha256'],
        source_motion_sha256=stream['source_sha256'],compiled_sha256=hashlib.sha256(output.read_bytes()).hexdigest(),
        selected=dict(actor=actor,model=model,script=script,caster_motion=caster),
        body_source_offset=0x374,damage_source=hit,
        source_bank_evidence='3a6200/3a6268 selects equipped group3 into runtime bank0;2d3c68 maps variant1 to bank0',
        supported=['selected native caster motion with root motion','source literal participant placement',
            'source eye/aim WeightedChord camera curves','authored585 special HP transaction',
            'source target alive/dead reaction selection','motion-complete flag0x1299 gauge signal'],
        limitations=['preparatory camera/effect actor4152 sequence not presented',
            'temporary VFX actors/particles and auxiliary camera roll not presented',
            'target carrier negative10-frame pre-roll and explicit physics impulse not yet applied',
            'special voice and hit effect callbacks not yet presented',
            'post-special normal encounter reactivation needs separate native action reset'],
        scope='Playable native special body, not full cinematic visual/audio parity')
    if effect_world is not None:
        report['format']='radiata-native-special-body-v2'
        report['supported']+=['source80-tick preparation and equipped-base11 motion','source preparation camera orbit/zoom',
            'source4152 preparation mesh animation','source4188 caster-relative shockwaves and impact',
            'source4189 Weapon30 attachment with inherited orientation']
        report['orientation_source_evidence']='2d1794 offsets;2d17dc bit1000 rate pair -> 29dcb0;372bd4 mode9 capture -> 29e3b0'
        report['camera_source_evidence']='2d6fa8/2d7148 heading;2c15f0 clamped angular velocity;2d72a0 proportional distance radius/height;271020 linear scalar curves'
        report['limitations']=report['limitations'][2:]+['Emitter particle distributions and unsupported material controls remain omitted',
            'Resource-ready waits are immediate for resident native assets; source30-tick scene fade precedes title hold',
            'Badge4054 and auxiliary camera roll are not yet presented']
        report['effect_world_sha256']=hashlib.sha256(effect_world.read_bytes()).hexdigest()
    return report
