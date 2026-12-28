"""Convert the original speech markers to ordinary native cue intervals.

12e270 queries VSC times/values, not the waveform amplitude. LIP is a linked
resource chunk containing VSC records keyed by the sequence's instrument ID.
No source chunks, sound processor state or executable data enter the player.
"""
import struct
from native_scene_assets import require


def decode_voice_markers(data, program):
    require(type(program) is int and 0 < program <= 65535, 'Invalid speech program')
    require(32 <= len(data) <= 128*1024*1024 and data[:4] == b'SEQW', 'Invalid speech resource')
    at=0; found=[]; visits=0
    while at+16 <= len(data) and data[at:at+4] != bytes(4):
        tag=data[at:at+4]; stride, = struct.unpack_from('<I', data, at+4)
        require(stride >= 16 and stride%16 == 0 and stride <= len(data)-at, 'Invalid speech chunk extent')
        require(tag in (b'SEQW', b'WAV ', b'LIP '), 'Uncharacterized speech chunk')
        if tag == b'LIP ':
            size, reserved = struct.unpack_from('<II', data, at+8)
            require(reserved == 0 and 16 <= size <= stride-16, 'Invalid speech marker container')
            pos=at+16; end=pos+size
            while pos < end:
                require(pos+32 <= end and data[pos:pos+4] == b'VSC ', 'Invalid speech marker record')
                length, identity, zero = struct.unpack_from('<III', data, pos+4)
                require(zero == 0 and 32 <= length <= end-pos and length%16 == 0, 'Invalid speech marker record extent')
                body=pos+16; extent, count, times_at, values_at = struct.unpack_from('<4I', data, body)
                if (length,extent,count,times_at,values_at)==(32,16,0,16,16):
                    # A present, deliberately empty VSC owns a silent mouth.
                    # Native catalogues keep the binding as a zero-duration
                    # neutral interval; absent and malformed VSCs still fail.
                    if identity==program:
                        found.append(dict(first_tick=0,ends=[0],values=[0]))
                    pos+=length
                    continue
                require(extent == length-16 and 2 <= count <= 65536 and times_at == 16 and
                        values_at == times_at+2*count and values_at+count <= extent, 'Invalid speech marker arrays')
                times=struct.unpack_from('<'+'H'*count, data, body+times_at)
                values=list(data[body+values_at:body+values_at+count])
                require(all(a<=b for a,b in zip(times,times[1:])) and values[-1] == 0,
                        'Non-monotonic/unterminated speech markers')
                require(not any(data[body+values_at+count:pos+length]), 'Unknown speech marker tail')
                if identity == program:
                    # Source searches times[1..] and returns values[i-1]. The
                    # first time is metadata, NOT the first interval boundary.
                    found.append(dict(first_tick=times[0], ends=list(times[1:]), values=values[:-1]))
                pos += length
            require(pos == end, 'Speech marker container overrun')
        at += stride; visits += 1
        require(visits <= 256, 'Speech chunk budget exceeded')
    require(len(found) == 1, 'Missing/ambiguous authored speech markers')
    return found[0]


def compile_markers(clips):
    require(0 < len(clips) <= 4096 and len({(c['channel'],c['clip']) for c in clips}) == len(clips),
            'Invalid/duplicate speech marker identities')
    lines=['RADIATA_SPEECH_MARKERS_V1',str(len(clips))]
    for c in clips:
        ends,values=c['ends'],c['values']
        require(type(c['channel']) is int and 0<=c['channel']<=255 and type(c['clip']) is int and 0<=c['clip']<=65535,
                'Invalid speech marker identity')
        require(0 < len(ends) <= 65535 and len(ends)==len(values) and
                all(type(t) is int and 0<=t<=65535 for t in ends) and
                all(a<=b for a,b in zip(ends,ends[1:])) and all(type(v) is int and 0<=v<=255 for v in values),
                'Invalid speech marker intervals')
        lines.append(f"{c['channel']} {c['clip']} {len(ends)}")
        lines.extend(f'{t} {v}' for t,v in zip(ends,values))
    return ('\n'.join(lines)+'\n').encode('ascii')
