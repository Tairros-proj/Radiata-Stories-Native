"""Offline startup-card and common menu-cue conversion from owned retail assets.

Outputs editable provenance, ordinary RGBA and 48-kHz WAVs. No original code,
console memory, sound processor, archive or save state is needed at runtime.
The SEQ converter is deliberately bounded: uncharacterized commands fail closed.
"""
import argparse
import ctypes as ct
import sys
import hashlib
import json
from pathlib import Path
import struct
import wave

import numpy as np
from PIL import Image
from extract_radiata_assets import decompress, fis


def _audio_reader(path):
    lib=ct.CDLL(str(path))
    pcm=lib.radiata_adpcm_v1
    size_ptr=ct.POINTER(ct.c_size_t)
    pcm.argtypes=[ct.c_char_p,ct.c_size_t,ct.c_void_p,ct.c_size_t,size_ptr,size_ptr]
    pcm.restype=ct.c_int
    adsr=lib.radiata_envelope_v1
    adsr.argtypes=[ct.POINTER(ct.c_int32),ct.c_int,ct.c_int,ct.c_void_p]
    adsr.restype=ct.c_int
    mix=getattr(lib,'radiata_mix_once_v1',None)
    if mix:
        mix.argtypes=[ct.c_void_p,ct.c_size_t,ct.c_void_p,ct.c_size_t,ct.c_int,
                      ct.c_double,ct.c_double,ct.c_void_p,ct.c_size_t]
        mix.restype=ct.c_int
    return pcm,adsr,mix


def _bundled_audio():
    if getattr(sys,'frozen',False) and getattr(sys,'_MEIPASS',None):
        path=Path(sys._MEIPASS)/'radiata_slz.dll'
        if path.is_absolute() and path.is_file():
            try:
                return _audio_reader(path)
            except (OSError, AttributeError):
                pass
    return None


_native_audio=_bundled_audio()


def require(value, message):
    if not value:
        raise ValueError(message)


def unpack(data, at, fmt):
    require(0 <= at <= len(data)-struct.calcsize('<'+fmt), 'Truncated source field')
    return struct.unpack_from('<'+fmt, data, at)


def elf_bytes(data, address, size):
    h = unpack(data, 0, '16sHHIIIIIHHHHHH')
    require(h[0][:6] == b'\x7fELF\x01\x01', 'Expected original little-endian ELF32')
    for i in range(h[10]):
        s = unpack(data, h[5]+i*h[9], '8I')
        if s[0] == 1 and s[2] <= address <= s[2]+s[4]-size:
            at = s[1]+address-s[2]
            return data[at:at+size]
    raise ValueError('Original data table is outside ELF segment')


def logo(overlay):
    # Startup overlay 2, function 0x383af0: decompress 0x390580. Its
    # textured quad at 0x383c7c uses (-199,-31,398,62), UV origin (1,1).
    require(unpack(overlay, 4, 'II') == (2, 0x381180), 'Wrong startup overlay')
    source, following = decompress(overlay[0xf400:])
    info, rgba = fis(source)
    require(not following and (info['width'], info['height']) == (448,64), 'Unexpected startup image')
    # Crop the explicitly authored sprite, not a screenshot/alpha bounding box.
    rgba = np.frombuffer(rgba, np.uint8).reshape(64,448,4)[1:63,1:399].copy()
    return rgba, dict(source_sha256=hashlib.sha256(overlay).hexdigest(),
        source_offset=0xf400, transform='SLZ -> FIS -> authored UV rectangle (1,1,398,62)',
        timing_source='0x383cdc / 0x383d38 / 0x383da4: 30-tick fade-in, 120-tick hold, 30-tick fade-out',
        dimensions=[398,62], bounds=[121/640,209/480,519/640,271/480])


def instruments(bank):
    require(bank[:4] == b'SEQW', 'Expected common SEQW bank')
    wave_at, sequence_size = unpack(bank, 4, 'II')
    require(32+sequence_size <= wave_at and bank[wave_at:wave_at+4] == b'WAV ', 'Invalid SEQW extents')
    sample_offset, meta_size, sample_size = unpack(bank, wave_at+8, 'III')
    sample_at = wave_at+sample_offset
    require(32+meta_size <= sample_offset and sample_at+sample_size <= len(bank), 'Invalid WAV extents')
    # Csm 0x2e30/0x2fa8: linked program roots, then key/velocity zones.
    result = {}; pos=wave_at+32; end=pos+meta_size
    while unpack(bank,pos,'I')[0]:
        stride, program = unpack(bank,pos,'HH')
        require(stride>=8 and pos+stride<=end and program not in result, 'Invalid program root')
        zone=pos+4; zones=[]
        while unpack(bank,zone,'I')[0]:
            length, extra = unpack(bank,zone,'HH')
            require(length>=20 and zone+length<=pos+stride and extra<=length-20, 'Invalid instrument zone')
            flags, _, _ = unpack(bank,zone+4,'BBH')
            key_lo,key_hi,vel_lo,vel_hi = unpack(bank,zone+8,'4B')
            left,right,transpose,fine = unpack(bank,zone+12,'BBbb')
            offset, = unpack(bank,zone+16,'I')
            require(offset%16==0 and offset<sample_size, 'Invalid sample offset')
            # Csm 0x32bc: optional trailing 24-byte articulation, otherwise
            # original default at Csm+0x57e8. Reject modulators not yet decoded.
            articulation=bank[zone+length-extra:zone+length] if extra else struct.pack('<HHBBH4I',0x053f,0x5fc3,127,64,0,4,0,0,0)
            require(len(articulation)>=6, 'Truncated articulation')
            adsr1,adsr2,volume,pan = unpack(articulation,0,'HHBB')
            zones.append(dict(offset=offset,keys=[key_lo,key_hi],velocities=[vel_lo,vel_hi],
                flags=flags,left=left,right=right,transpose=transpose,fine=fine,
                adsr1=adsr1,adsr2=adsr2,volume=volume,pan=pan,
                characterized=len(articulation)==24 and not any(articulation[12:]) and flags&~7==0 and pan==64))
            zone+=length
        result[program]=zones;pos+=stride
    return result, bank[sample_at:sample_at+sample_size]


def sequence(bank, effect, *, direct=False, banked=False, loops=None, controls=None, layer=None,
             stop_tick=None):
    require(controls is None or banked, 'Track controls require a banked sequence')
    table=32; payload_size=unpack(bank,8,'I')[0]
    if direct:
        # Csd 0x4c24..0x4c6c: without the -1 directory marker, index zero
        # starts at the sequence itself. +6 and +8 are allocation metadata,
        # NOT MIDI resolution; tempo is the independent byte at +10.
        require(effect==0 and unpack(bank,table,'I')[0]!=0xffffffff,'Invalid direct sequence request')
        offset=0
    else:
        require(unpack(bank,table,'I')[0]==0xffffffff, 'Unsupported sequence directory')
        first=unpack(bank,table+4,'I')[0]
        require(0<=effect<first//4-1, 'Effect outside sequence directory')
        offset=unpack(bank,table+4+4*effect,'I')[0]
    start=table+offset
    length,identity,allocation,priority,tracks,tempo,short = unpack(bank,start,'IHH4B')
    if stop_tick is not None:
        require(banked and tempo==75 and 0<stop_tick<=360 and layer is None and loops is not None,
                'Invalid bounded effect clock')
    require((banked or identity==effect) and (direct or banked or (allocation==48 and priority==1)) and short in (0,1) and 0<tracks<=16 and tempo>0,
            'Unsupported sequence header')
    require(offset+length<=payload_size and length>=12+4*tracks, 'Invalid sequence extent')
    notes=[]
    for track in range(tracks):
        if layer is not None and track!=layer:continue
        pos=start+12+unpack(bank,start+12+track*4,'I')[0]; tick=0; program=None; bank_bits=0; stack=[];track_loops=[]
        envelope_masks=[0xffff,0xffff];envelope_values=[0,0];last_note_end=0
        previous_key=60;glide=0;port=False;send=0;vibrato_delay=0 # Csm 0x44fc
        def byte():
            nonlocal pos
            require(start+12+4*tracks<=pos<start+length, 'Track leaves sequence')
            value=bank[pos];pos+=1;return value
        def vlq():
            value=0
            for _ in range(4):
                b=byte();value=(value<<7)|(b&127)
                if not b&128:return value
            raise ValueError('Unbounded sequence delta')
        for _ in range(4096):
            command=byte();delay=vlq()
            a=delay if command<128 and short else vlq() if command<128 else byte()
            b=byte()
            if command<128:
                # Long ambient gaps use a key-0, zero gate/velocity event
                # carrying only a delta. It advances the sequencer clock
                # without changing the previous note or triggering a voice.
                if not (banked and not short and delay>0 and command==a==b==0):
                    require(program is not None and a>0 and b>0, 'Unsupported note-off/tied note')
                    note=dict(track=track,tick=tick,duration=a,key=command,velocity=b,program=program)
                    if envelope_masks!=[0xffff,0xffff]:note['envelope_override']=[envelope_masks.copy(),envelope_values.copy()]
                    if port and glide:note['glide']=[previous_key,glide]
                    if send:note['reverb_send']=send # Retain routing metadata; export the dry signal.
                    previous_key=command
                    notes.append(note);last_note_end=max(last_note_end,tick+a)
            elif command==0xc0:
                # Csm 0x2888..0x28cc retains the bank selector set by CC32.
                require(a<128 and b<128,'Invalid instrument selector')
                program=bank_bits|(b<<7)|a
            elif command==0xb0 and a==32:
                require(b<128,'Invalid instrument bank')
                bank_bits=b<<14 # Csm 0x25e0..0x2614, not a reverb command.
            elif stop_tick is not None and command==0xb0 and a in (2,3,4):
                # Csm 1fd8..2034 stores modulation delay/rate/ramp. The
                # per-voice delay (31c0..31cc) prevents 19b8..19dc from
                # applying either modulation control before a bounded stop.
                if a==2:
                    vibrato_delay=b
                require(tick==0 and vibrato_delay>=stop_tick, 'Unresolved active modulation')
            elif controls is not None and command==0xb0 and a in (5,7,10,11,12,65,91):
                # Csm 2038,2058,2140,216c,2198,26f0,2758: portamento, volume, stereo
                # pan, expression, fine tuning, glide switch, effect send.
                require(b<128,'Invalid track controller')
                if a==5:glide=b
                elif a==65:port=bool(b)
                elif a==91:send=b
                else:controls.setdefault(track,[]).append((tick,a,b))
            elif controls is not None and command==0xe0:
                # Csm 2a4c: signed, big-endian, not a MIDI 14-bit value.
                bend=(a<<8)|b
                controls.setdefault(track,[]).append((tick,command,bend if bend<32768 else bend-65536))
            elif banked and command==0xb0 and 24<=a<=31:
                # Csm table5820[24..31] ->23a0..25dc. These controls replace
                # individual ADSR fields;0060c..640 merges instrument words
                # with the track mask/value on voice preparation. A changing
                # envelope on an already playing voice needs its own timeline,
                # so admit pre-note setup only. Previous notes in the
                # track may have finished (e.g. common cue 178); each note
                # already owns its ADSR snapshot, including its release.
                require(tick>=last_note_end,'Unconnected mid-voice envelope change')
                word,mask,value_mask,shift=((0,0x80ff,127,8),(0,0xff0f,15,4),
                    (1,0xe03f,127,6),(1,0xffe0,31,0),(0,0xfff0,15,0),
                    (0,0x7fff,1,15),(1,0x3fff,3,14),(1,0xffdf,1,5))[a-24]
                envelope_masks[word]&=mask
                envelope_values[word]=(envelope_values[word]&mask)|((b&value_mask)<<shift)
            elif command==0xb0 and a==0x7f:
                break
            elif command==0xb0 and a==0x7e:
                pass # Source marker increments a counter; it is NOT all-notes-off.
            elif banked and command==0xb0 and a==0x7c:
                # Csd 0xc30..0xcb8: push the next command pointer; nesting <=4.
                require(len(stack)<4,'Sequence loop nesting exceeds source limit')
                stack.append(dict(position=pos,tick=tick+delay,count=None,cycles=0))
            elif banked and command==0xb0 and a==0x7d:
                # Csd 0xcc0..0xda8: count zero repeats until a host stop;
                # nonzero is the total iteration count (not extra repeats).
                require(stack,'Sequence loop end without start');loop=stack[-1]
                if loop['count'] is None:loop['count']=b
                loop['cycles']+=1
                if b==0:
                    require(loops is not None and len(stack)==1,'Unbound/nested infinite sequence loop')
                    period=(tick+delay-loop['tick'])/loop['cycles']
                    require(period>0 and period==int(period),'Invalid infinite sequence period')
                    # Long, sparse field sequences (e.g. map cue 273)
                    # only need three periods for the same two-period
                    # convergence check. Keep the existing short exports.
                    if stop_tick is not None:
                        # A caster owns the stop event. Decode the full intro
                        # and as many cycles as that particular cast needs.
                        # A looping PCM would reset the evolving ADSRs.
                        repeat=tick+delay<stop_tick
                    else:
                        repeat=loop['cycles']<(4 if period*8>=3600 and layer is not None else 3 if period*8>=3600 else 8)
                        if not repeat:track_loops.append(dict(first=loop['tick'],period=int(period),cycles=loop['cycles']))
                else:repeat=loop['cycles']<loop['count']
                if repeat:pos=loop['position']
                else:stack.pop()
            else:
                raise ValueError(f'Uncharacterized sequence command {command:#x}/{a:#x}')
            tick+=delay
            require(tick<(10800 if loops is not None and (stack or track_loops) else 3600),
                    'Unbounded effect duration')
        else:
            raise ValueError('Unterminated sequence')
        require(not stack,'Unterminated sequence loop')
        if track_loops:
            require(len(track_loops)==1 and (tracks==1 or layer is not None),'Unconnected multi-track loop export')
            loops.extend(track_loops)
    require(notes, 'Empty effect')
    # Csd 0x4ce0: tempo*65536/75 accumulated once per 60-Hz service tick.
    return notes, 60*tempo/75


def adpcm(data, offset):
    """Decode a bounded mono PSX ADPCM sample into ordinary PCM and loop bounds."""
    if _native_audio and isinstance(data,bytes) and 0<=offset<len(data):
        # Avoid sizing each common-bank cue for the entire remaining bank.
        available=len(data)-offset
        maximum=min(available//16*28,48000*30)
        cap=min(maximum,48000*4)
        written=ct.c_size_t()
        loop=ct.c_size_t()
        while cap:
            dest=np.empty(cap,dtype=np.float64)
            status=_native_audio[0](data[offset:offset+(cap//28)*16],cap//28*16,
                                    dest.ctypes.data,cap,ct.byref(written),ct.byref(loop))
            if status==0:
                return dest[:written.value],None if loop.value==ct.c_size_t(-1).value else loop.value
            if cap==maximum:
                break   # Reference path supplies the detailed diagnostic.
            cap=maximum
    filters=((0,0),(60,0),(115,-52),(98,-55),(122,-60))
    values=[];history=[0,0];loop=None
    for at in range(offset,len(data)-15,16):
        header,flags=data[at:at+2];shift=header&15;predictor=header>>4
        require(shift<=12 and predictor<len(filters) and flags<=7, 'Invalid ADPCM block')
        if flags&4:loop=len(values)
        f0,f1=filters[predictor]
        for b in data[at+2:at+16]:
            for nibble in (b&15,b>>4):
                n=nibble if nibble<8 else nibble-16
                value=max(-32768,min(32767,((n<<12)>>shift)+((history[0]*f0+history[1]*f1+32)>>6)))
                values.append(value);history=[value,history[0]]
        if flags&1:
            require(not(flags&2) or loop is not None, 'ADPCM loop lacks start')
            return np.asarray(values,dtype=np.float64),loop if flags&2 else None
    raise ValueError('ADPCM sample lacks end marker')


def envelope(adsr1,adsr2,hold,limit):
    """Offline amplitude-envelope conversion; no SPU state in the native host."""
    attack=((adsr1>>10)&31,7-((adsr1>>8)&3),bool(adsr1&0x8000),False,32767)
    decay=((adsr1>>4)&15,-8,True,True,min(32767,((adsr1&15)+1)*2048))
    down=bool(adsr2&0x4000);step=7-((adsr2>>6)&3)
    sustain=((adsr2>>8)&31,~step if down else step,bool(adsr2&0x8000),down,0)
    release=(adsr2&31,-8,bool(adsr2&32),True,0)
    phases=(attack,decay,sustain,release);phase=0;level=0;counter=0;out=[]
    if _native_audio and 0<limit<=1440000 and 0<=hold<2**31:
        params=[]
        for shift,step,exponential,down,target in phases:
            params.extend((max(1,32768>>max(0,shift-11)),step*(1<<max(0,11-shift)),
                           exponential,down,target))
        dest=np.empty(limit,dtype=np.float64)
        n=_native_audio[1]((ct.c_int32*20)(*params),hold,limit,dest.ctypes.data)
        require(n>0, 'Unbounded effect envelope')
        return dest[:n]
    for i in range(limit):
        if i==hold:phase=3;counter=0
        shift,step,exponential,down,target=phases[phase]
        count=max(1,32768>>max(0,shift-11));delta=step*(1<<max(0,11-shift))
        if exponential:
            if down:delta=(delta*level)>>15
            elif level>24576:count=max(1,count//4)
        counter+=count
        if counter>=32768:counter=0;level=max(0,min(32767,level+delta))
        out.append(level/32768)
        if phase!=2 and (level<=target if down else level>=target):
            if phase==3:break
            phase+=1
    require(len(out)<limit or level==0, 'Unbounded effect envelope')
    return np.asarray(out)


def held_notes(notes):
    """Csd1268..12e0 refreshes an active track/key's gate without key-on.

    The voice retains its original velocity/program. A gate expiring on the
    next note's tick is not overlapping (117c runs the gate countdown first).
    """
    result=[];active={}
    for n in sorted(notes,key=lambda n:(n['tick'],n['track'])):
        key=n['track'],n['key'];previous=active.get(key)
        if previous is not None and n['tick']<previous['tick']+previous['duration']:
            previous['duration']=n['tick']+n['duration']-previous['tick']
            previous['gate_extensions']=previous.get('gate_extensions',0)+1
        else:
            previous=dict(n);result.append(previous);active[key]=previous
    return result


def control_track(note,z,pitch,controls,length,*,with_volume=False,ticks_per_second=60):
    """Evaluate the original 60 Hz track controls, maintaining resampler phase."""
    def key_index(key):
        # Csm 0xfc4: fold out-of-range keys into the coefficient table by octaves.
        while key<=0:key+=12
        while key>=84:key-=12
        return key
    steps=[];pans=[];expressions=[];volumes=[];cursor=0
    state={7:127,10:64,11:127,12:64,0xe0:0}
    previous,duration=note.get('glide',(60,0))
    origin=pitch[key_index(previous+z['transpose'])]
    for k in range((length+799)//800):
        # CC timestamps are sequence ticks, but the mixer services voices
        # every 800 output frames. A non-default tempo (e.g. recovery) can
        # advance more than one sequence tick per service.
        while cursor<len(controls) and (controls[cursor][0]-note['tick'])*60<=k*ticks_per_second:
            _,cc,value=controls[cursor];cursor+=1;state[cc]=value
        # Csm 0xe98..1078: 12-semitone default bend range, 64 fine
        # steps per semitone. Signed division truncates towards zero.
        fine=int(state[0xe0]*12/128)+z['fine']+state[12]-64
        key=key_index(note['key']+z['transpose']+int(fine/64))
        sign=1 if fine>=0 else -1
        step=pitch[key]+sign*(abs(pitch[key+sign]-pitch[key])*(abs(fine)%64)//64)
        if k<duration:
            # Csm 0x754..830 increments age before pitch update 0x10c4.
            step-=int((step-origin)*(duration-k)/(duration+1))
        steps.append(min(16383,step));pans.append(state[10]);expressions.append(state[11]);volumes.append(state[7])
    def frames(values):return np.repeat(np.asarray(values,dtype=np.int64),800)[:length]
    increments=frames(steps)
    result=(np.cumsum(increments)-increments)/4096,frames(pans),frames(expressions)
    return (*result, frames(volumes)) if with_volume else result


def hold_sample_cycle(env, start, limit):
    """Make the held part loop-safe without exceeding the amplitude budget."""
    cycle=env[start:]
    drift=np.ptp(cycle)
    if drift<limit:
        cycle[:]=cycle[0]
        return
    # Long, slowly decaying room beds can cross the budget at their far
    # end (e.g. the 13.3 s stairwell sample). The midpoint minimizes the
    # maximum absolute error. Ease the last few attack samples into that
    # level, and continue to reject pronounced or modulated envelopes.
    require(drift<2*limit and cycle[0]>0 and np.all(cycle[1:]<=cycle[:-1]),
            'Uncharacterized evolving sustained envelope')
    delta=drift/2
    n=min(start,128)
    if n:
        ramp=env[start-n:start]
        ramp-=np.minimum(ramp,np.arange(n)*(delta/n))
    cycle[:]=cycle[0]-delta


def render(bank,csm,effect,*,direct=False,banked=False,controlled=False,retrigger=False,layer=None,linked_bank=None,
           stop_tick=None,silent_speech=False):
    controls={} if controlled else None
    programs,samples=instruments(bank);loops=[];notes,ticks_per_second=sequence(bank,effect,direct=direct,banked=banked,loops=loops,controls=controls,layer=layer[0] if isinstance(layer,tuple) else layer,stop_tick=stop_tick)
    # The game's own pitch coefficients, not an equal-temperament guess. This
    # table was independently matched against the original-module save-state oracle.
    pitch=unpack(elf_bytes(csm,0x59cc,192),0,'96H')
    require(pitch[0]==133 and pitch[60]==4286, 'Unexpected source pitch coefficients')
    # Old, unbanked Opening WAV paths predate gate refresh support. Rebuild
    # those release files exactly without changing current banked playback.
    if not retrigger:
        notes=held_notes(notes)
    if isinstance(layer,tuple):
        # A gate that is refreshed every period sustains independently of
        # the short notes on its track. It needs its own sample loop.
        notes=[note for note in notes if (note.get('gate_extensions')==loops[0]['cycles']-1)==layer[1]]
    # A single overlapping note across every infinite sequence iteration is
    # one held sample voice, not a repeated short fragment of that sample.
    sustained=bool(loops and len(notes)==1 and notes[0].get('gate_extensions')==loops[0]['cycles']-1)
    budget=30
    if loops and not sustained and loops[0]['cycles'] in (3,4):
        budget=160 if layer is not None else 90
    # Csm 0x2e30..0x2fa4 looks up the complete program number across
    # loaded banks. Offsets belong to the bank owning that program.
    linked,linked_samples=instruments(linked_bank) if linked_bank is not None else ({},None)
    result=np.zeros((48000*budget,2),dtype=np.float64);end=0;sample_loop_start=None
    decoded={}
    for note in notes:
        program=note['program']
        zones,source=(programs[program],samples) if program in programs else (linked.get(program,[]),linked_samples)
        selected=[z for z in zones if z['keys'][0]<=note['key']<=z['keys'][1] and z['velocities'][0]<=note['velocity']<=z['velocities'][1]]
        require(len(selected)==1, 'Uncharacterized layered/key-split instrument')
        z=selected[0];require(z['characterized'], 'Selected instrument modulation/flags are not characterized')
        sample=(id(source),z['offset'])
        if sample not in decoded:
            if len(decoded)>=8:
                decoded.clear()
            decoded[sample]=adpcm(source,z['offset'])
        pcm,loop=decoded[sample]
        key=note['key']+z['transpose'];fine=z['fine'];key+=int(fine/64);fine=abs(fine)%64*(1 if fine>=0 else -1)
        require(1<=key<95, 'Pitch outside characterized range')
        step=pitch[key]+((pitch[key+1]-pitch[key])*fine//64 if fine>=0 else -((pitch[key]-pitch[key-1])*(-fine)//64))
        hold=round(note['duration']/ticks_per_second*48000)
        if sustained:
            require(loop is not None,'Sustained sequence requires a characterized sample loop')
            # Export the attack and one whole source sample cycle at its
            # original pitch. The WAV loop owns continued playback, not Csd.
            sample_loop_start=round(loop*4096/step)
            loop_frames=round((len(pcm)-loop)*4096/step)
            hold=sample_loop_start+loop_frames
            require(0<sample_loop_start<hold<48000*29,'Sustained sample exceeds export budget')
        adsr=[z['adsr1'],z['adsr2']]
        if 'envelope_override' in note:
            masks,values=note['envelope_override'];adsr=[(a&m)|v for a,m,v in zip(adsr,masks,values)]
        # Direct speech uses the same 30s output budget as held samples.
        # Some one-shot lines have an authored gate longer than 8s.
        env=envelope(*adsr,hold,48000*30 if sustained or direct or layer is not None else 48000*8)
        if sustained:
            env=env[:hold]
            # The offline PCM owner cannot reproduce an indefinitely evolving
            # ADSR. Bound held-level error to <0.23% on split layers
            # (the 8.67s cave bed decays ~0.2%), <0.2% elsewhere;
            # faster envelopes must gain a native envelope owner, not be baked.
            hold_sample_cycle(env,sample_loop_start,1/450 if layer is not None else 1/512)
        track=(controls or {}).get(note['track'],[])
        pan,expression,volume=64,127,127
        if track or 'glide' in note:
            require(not loops and (ticks_per_second==60 or 'glide' not in note),
                    'Unsupported controller loop or glide tempo')
            positions,pan,expression,volume=control_track(note,z,pitch,track,len(env),with_volume=True,
                                                          ticks_per_second=ticks_per_second)
        mix=_native_audio[2] if _native_audio and len(_native_audio)>2 else None
        fast=(mix and loop is None and not track and 'glide' not in note and 0<step<=65535
              and pcm.dtype==env.dtype==np.float64 and pcm.flags.c_contiguous and env.flags.c_contiguous)
        if not fast:
            if not track and 'glide' not in note:
                positions=np.arange(len(env))*step/4096
            if loop is None:
                env=env[positions<len(pcm)-1];positions=positions[:len(env)]
                if track or 'glide' in note:pan,expression,volume=pan[:len(env)],expression[:len(env)],volume[:len(env)]
            else:
                positions=np.where(positions>=len(pcm),loop+(positions-loop)%(len(pcm)-loop),positions)
            if sustained:
                # Match the loop endpoints at the nearest whole output frame;
                # avoid a fractional resampler phase discontinuity at the seam.
                positions[sample_loop_start:]=loop+np.arange(loop_frames)*(len(pcm)-loop)/loop_frames
            # Resample the decoded asset offline; runtime plays an ordinary WAV.
            low=np.floor(positions).astype(int);high=low+1
            high=np.where(high>=len(pcm),loop if loop is not None else len(pcm)-1,high)
            mono=(pcm[low]*(1-(positions-low))+pcm[high]*(positions-low))*env
        velocity=note['velocity'];curve=z['flags']&3
        if curve==1:velocity=velocity*(velocity+1)//128
        elif curve==2:velocity=velocity*(128-velocity)//128
        gain=(velocity*127*z['volume']*127)>>21
        # Csm 0x1400..0x1444 multiplies all three controller lanes
        # before shifting. A later CC11 must not overwrite CC7.
        gain=(gain*127*volume*expression)>>21;gain=(gain*127**2)>>14
        gains=np.stack([np.minimum(16383,(127-pan)*z['left']*gain//64)/16384,
                        np.minimum(16383,pan*z['right']*gain//64)/16384],axis=-1)
        at=round(note['tick']/ticks_per_second*48000)
        if fast:
            require(0<=at<=len(result),'Effect exceeds export limit')
            frames=mix(pcm.ctypes.data,len(pcm),env.ctypes.data,len(env),step,
                       gains[0],gains[1],result[at:].ctypes.data,len(result)-at)
            require(frames>=0,'Effect exceeds export limit')
        else:
            frames=len(mono)
            require(at+frames<=len(result), 'Effect exceeds export limit')
            result[at:at+frames]+=mono[:,None]*gains
        end=max(end,at+frames)
        note.update(sample_offset=z['offset'],pitch_step=step,adsr=adsr,frames=frames)
    loop_start=None
    if sustained:
        onset=round(notes[0]['tick']/ticks_per_second*48000)
        loop_start=onset+sample_loop_start;end=onset+hold
    elif loops:
        loop=loops[0];period=round(loop['period']/ticks_per_second*48000)
        loop_start=round(loop['first']/ticks_per_second*48000)+(loop['cycles']-2)*period;loop_end=loop_start+period
        require(period>0 and loop_start>=period and loop_end<=len(result),'Invalid rendered loop interval')
        # Two successive settled periods must match; never fake a seamless
        # loop by discarding stateful tails or joining unlike waveform spans.
        require(np.max(np.abs(result[loop_start-period:loop_start]-result[loop_start:loop_end]))<.01,'Sequence loop has not reached a periodic waveform')
        end=loop_end
    if stop_tick is not None:
        require(not loops and end>=800*stop_tick, 'Bounded cue ends before its stop')
        end=800*stop_tick
    pcm=np.clip(np.rint(result[:end]),-32768,32767).astype('<i2')
    peak=max(-int(pcm.min()),int(pcm.max())) if len(pcm) else 0
    if silent_speech:
        # Deliberate silent speech is not a failed mixer. Verify the
        # decoded, pre-envelope waveform itself, not just its output gain.
        require(direct and len(notes)==len(decoded)==1 and not loops and len(pcm)>0
                and peak==0 and not np.any(next(iter(decoded.values()))[0]),
                'Expected authored silent voice')
    else:
        require(peak>0, 'Silent effect export')
    info=dict(id=effect,ticks_per_second=ticks_per_second,notes=notes,frames=len(pcm),peak=peak)
    if controls:info['controls']=controls
    if loop_start is not None:info['loop_start']=loop_start;info['source_loops']=loops
    if sustained:info['loop_policy']='held-source-sample; bounded stationary sustain level'
    return pcm,info


def export(extracted,output):
    require(not output.exists(), 'Use a new export directory')
    overlay=(extracted/'resources/file-0027/decoded-0000/source.opaque').read_bytes()
    bank=(extracted/'resources/file-0003/source.opaque').read_bytes()
    csm=(extracted/'resources/file-0001/decoded-0005/source.opaque').read_bytes()
    pixels,card=logo(overlay)
    rendered=[render(bank,csm,i) for i in (0,1,2)] # shared move/confirm/invalid requests
    output.mkdir(parents=True)
    (output/'square-enix.rgba').write_bytes(pixels.tobytes())
    preview=pixels.copy();preview[:,:,3]=np.minimum(preview[:,:,3].astype(int)*255//128,255)
    Image.fromarray(preview).save(output/'square-enix.png')
    (output/'textures.txt').write_text('RADIATA_TEXTURES_V1\n1\nstartup/square-enix 398 62 square-enix.rgba\n')
    (output/'card.txt').write_text('RADIATA_CARD_V1\nstartup/square-enix\n30 120 30\n'+ ' '.join(map(str,card['bounds']))+'\n')
    for pcm,metadata in rendered:
        with wave.open(str(output/f"effect-{metadata['id']:03d}.wav"),'wb') as w:
            w.setnchannels(2);w.setsampwidth(2);w.setframerate(48000);w.writeframes(pcm.tobytes())
    report=dict(format='radiata.native-pregame-assets.v1',logo=card,
        bank_sha256=hashlib.sha256(bank).hexdigest(),csm_sha256=hashlib.sha256(csm).hexdigest(),
        effects=[m for _,m in rendered],
        scope='Original common cues 0/1/2, offline ADPCM/sequence/articulation conversion; linear asset resampling, no console reverb simulation. Other sequence commands fail closed.')
    (output/'provenance.json').write_text(json.dumps(report,indent=2)+'\n')
    return report


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--extracted',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();print(json.dumps(export(a.extracted,a.output),indent=2))
