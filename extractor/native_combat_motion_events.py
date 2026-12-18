"""Decode authored combat commands without flattening script control flow.

Resident Command_a0 at2d9c60 selects mode via flags&0x3f. Mode0b
at2da060 attaches parameters or calls Action::DoDamageForVolty. This module
does not execute branches, resolve character aliases or supply damage math.
"""
import hashlib,struct
from native_scene_assets import require


def combat_command(flags,words):
    mode=flags&0x3f
    if mode!=11:return None
    require(words,'Missing combat control word')
    control=words[0];explicit_a=bool(control&(1<<24));explicit_b=bool(control&(1<<25));volty=bool(control&(1<<26))
    require(len(words)==1+explicit_a+(explicit_b if volty else 0),'Invalid combat actor operands')
    require(control&0xf8000000==0,'Unsupported combat control bits')
    result=dict(kind='volty_damage' if volty else ('attack_parameter_clear' if control&255==255 else 'attack_parameter_set'),
        parameter_index=control&255,control_word=control,
        actor={'expression':words[1]} if explicit_a else {'default':True})
    if volty:
        result['target']={'expression':words[1+explicit_a]} if explicit_b else {'default':True}
        result['technique_action']=12
    return result


def motion_combat_commands(data):
    require(len(data)>=12 and data[:4]==b'EVD\x01','Invalid motion event header')
    limit=struct.unpack_from('<I',data,8)[0]*4
    require(12<=limit<=len(data) and limit%4==0,'Invalid motion event command extent')
    at=12;commands=[];frame=None;phase='unspecified'
    while at<limit:
        word=struct.unpack_from('<I',data,at)[0];op=word&255
        count=(word>>8)&255 if op<240 else 0
        require(at+4*(count+1)<=limit,'Truncated motion event command')
        words=list(struct.unpack_from('<'+str(count)+'I',data,at+4))
        row=dict(source_offset=at,header=word,opcode=op,operands=words)
        if op==240:
            kind=(word>>28)&7
            if kind==3:
                value=(word>>8)&0xfffff;frame=value-(1<<20) if value&(1<<19) else value
                phase='frame'
            elif kind==7:frame=None;phase='end_marker'
            else:frame=None;phase='other_marker'
        row['frame_marker']=frame;row['phase']=phase
        if op==0xa0:
            decoded=combat_command(word>>16,words)
            if decoded is not None:row['combat']=decoded
        commands.append(row);at+=4*(count+1)
    return dict(format='radiata.native-combat-motion-source.v1',source_sha256=hashlib.sha256(data).hexdigest(),
        command_end=limit,commands=commands,
        scope='source command stream; frame markers are not flattened execution times; branches and aliases need native event execution')
