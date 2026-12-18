"""Offline source actor requests -> explicit native motion queue commands.

Only resolved direct banks and ordinary replace/append policies are accepted.
State machines, context copies, auxiliary layers and dynamic actor aliases need
their own owners; they are never guessed from nearby archive member numbers.
"""
import math
import struct
from native_scene_assets import require
from native_story_assets import native_instruction


def direct_request(command,*,locomotion=False):
    flags=command['flags'];words=command['operands']
    require(type(flags) is int and 0<=flags<=255 and all(type(w) is int and 0<=w<=0xffffffff for w in words),
            'Invalid actor motion source words')
    require(command['opcode']==0x23 and flags&1 and flags&~63==0,
            'Only explicit primary actor motion requests are connected')
    require(len(words)==3+sum(bool(flags&bit) for bit in (2,4,8,16,32)), 'Invalid actor motion operand count')
    actor=words[0];policy=words[1];variant=words[2]>>24;clip=words[2]&0xffffff
    require(0<actor&65535<9900 and actor>>16<=255,'Dynamic/invalid actor motion identity needs a binding')
    # The low word owns queue/locomotion policy. Context-copy bits are in
    # bits16..23 (2d3b68,2d3cd0), not low flags2/4/8. They remain separate
    # unsupported requests until their corresponding native owners connect.
    require(policy>>16==0,'Unsupported motion context-copy policy')
    require(0<=policy<8 if locomotion else policy in (0,1),'Unconnected motion locomotion/playback policy')
    require(1<=variant<=8 and clip>0,'Motion state or unresolved bank selector')
    at=3;blend=first=last=0.;speed=1.;repeats=0
    def scalar():
        nonlocal at
        v=struct.unpack('<f',struct.pack('<I',words[at]))[0];at+=1
        require(math.isfinite(v),'Nonfinite actor motion parameter');return v
    if flags&2:blend=scalar()
    if flags&4:first=scalar();blend=0. # Source explicitly clears pre-roll for a seek.
    if flags&8:last=scalar()
    if flags&16:speed=scalar()
    if flags&32:
        v=words[at];repeats=v if v<0x80000000 else v-0x100000000
    require(first>=0 and last>=0 and 0<=speed<=1000 and 0<=blend<=65535 and -1<=repeats<=65535,
            'Unsupported actor motion range, speed, pre-roll or repeat count')
    require(last==0 or first<=last and (first<last or repeats==0),'Invalid actor motion range/repeat combination')
    result=dict(actor=actor&65535,actor_variant=actor>>16,bank_slot=variant-1,clip=clip,
                replace=bool(policy&1),repeats=repeats,first=first,last=last,speed=speed,blend=blend)
    if locomotion:result.update(root_translation=bool(policy&2),root_rotation=bool(policy&4))
    return result


def motion_command(command,bindings,locomotion_bindings=()):
    request=direct_request(command,locomotion=True)
    identity=tuple(request[k] for k in ('actor','actor_variant','bank_slot','clip'))
    require(identity in bindings,'Unresolved event motion bank/clip binding')
    travel=request['root_translation'] or request['root_rotation']
    require(not travel or identity in locomotion_bindings,'Unresolved locomotion owner for event motion')
    return native_instruction('travel_motion' if travel else 'request_motion',bindings[identity],
        [int(request['replace']),request['repeats']]+([int(request['root_translation']),int(request['root_rotation'])] if travel else []),
        [request[k] for k in ('first','last','speed','blend')],batch=command.get('batch',True))


def state_command(command,bindings):
    """Resolve a source state selector to an editable native graph/action.

    Unlike a direct clip, the source state request ignores first/last/repeats
    (2d3c18); its graph owns that range and natural successors. Optional speed
    and nonzero pre-roll remain meaningful. Dynamic aliases need explicit
    caller bindings, not a hardcoded assumption about the current party leader.
    """
    flags=command['flags'];words=command['operands']
    require(command['opcode']==0x23 and type(flags) is int and flags&1 and flags&~63==0 and
            all(type(w) is int and 0<=w<=0xffffffff for w in words),'Invalid actor state source request')
    require(len(words)==3+sum(bool(flags&bit) for bit in (2,4,8,16,32)),'Invalid actor state operand count')
    actor,policy,state=words[:3]
    require(actor>>16<=255 and state>>24==0 and state>0 and 0<=policy<8,'Unsupported actor state/context policy')
    identity=(actor&65535,actor>>16,state)
    require(identity in bindings,'Unresolved actor state graph/action')
    key=bindings[identity];require(len(key.split('#'))==2 and all(key.split('#')),'Invalid native state binding')
    index=3;blend=0.;speed=1.
    for bit in (2,4,8,16,32):
        if not flags&bit:continue
        word=words[index];index+=1
        if bit==32:continue
        value=struct.unpack('<f',struct.pack('<I',word))[0]
        require(math.isfinite(value),'Nonfinite actor state parameter')
        if bit==2:blend=value
        elif bit==4:blend=0.
        elif bit==16:speed=value
    require(0<=blend<=255 and 0<=speed<=1000,'Unsupported actor state timing')
    # Native graph edges retain the source byte-duration representation.
    return native_instruction('motion_state',key,[policy&1,int(bool(policy&2)),int(bool(policy&4)),int(blend!=0)],
        [speed,float(int(blend))],batch=command.get('batch',True))


def transition_policies(scene):
    """Native metadata, no runtime source type/flag vocabulary.

    Float Hermite pre-key setters accept captured values; compressed rotation
    uses its separate linear pre-key setter. A one-shot/static binding is an
    evaluation optimization AFTER tick zero, not a prohibition on pre-roll:
    0x229b90 visits those curve objects and calls the same typed pre-key setter;
    0x220350..3bc only suppresses later static evaluation once time is >= 0.
    Discrete curves still have no interpolating pre-key.
    """
    scene['motion_transitions']=True
    for track in scene['tracks']:
        for c in track['channels']:
            c['transition']=0
            if c.get('source_binding_flags',0) in (0,1):
                if c.get('source_type')==0x135:c['transition']=2
                elif c.get('source_type') in (0,2,3,5,9,0x0d,0x27,0x2c,0xfb,0xfe):c['transition']=1
    return scene
