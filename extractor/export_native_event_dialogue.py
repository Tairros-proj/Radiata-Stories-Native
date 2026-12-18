"""Extract all opening dialogue beats with original adjacent event waits.

Each beat is a contiguous, source-checked span. Intervening actor/camera/script
work is an explicit unresolved boundary, NEVER removed to fake a whole event.
The native runtime consumes ordinary SceneScript programs plus dialogue data.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from story_event_reader import inventory
from native_scene_assets import require
from native_scene_script import convert,compile_program
from native_dialogue_assets import alphabet,decode
from native_dialogue_timing import compile_timing
from radiata_archive import member,unpack_asset


def compile_segment(data,first,last,bank,motion_bindings=None):
    source=inventory(data);commands=source['instructions'];bounds={c['byte_offset'] for c in commands}|{len(data)}
    require(type(first) is int and type(last) is int and first<last and first in bounds and last in bounds,
            'Event segment must use complete command boundaries')
    # Reframe only offline. Relative branches still must target a complete
    # instruction inside this segment; convert() checks that independently.
    framed=b'EVD\x01'+bytes(8)+data[first:last]+bytes(4)
    native=convert(framed,dialogue_bank=bank,motion_bindings=motion_bindings)
    for instruction in native['instructions'][:-1]:instruction['source_offset']+=first-12
    native['instructions'][-1].pop('source_offset')
    native.update(source_sha256=hashlib.sha256(data).hexdigest(),source_first=first,source_last=last,
                  terminal='Explicit segment boundary, not a source event terminator')
    return native


def extract_beats(data,bank):
    commands=inventory(data)['instructions'];result=[];last_end=12
    def timer(c):return c['opcode']==3 and c['flags']==0 and not c['batch'] and len(c['operands'])==2 and c['operands'][0]==1
    for i,c in enumerate(commands):
        if c['opcode']!=0x89:continue
        require(i+1<len(commands),'Unterminated dialogue event')
        wait=commands[i+1]
        waits=wait['opcode']==3 and wait['flags']==0 and wait['operands']==[4]
        first=i
        while first>0 and timer(commands[first-1]) and commands[first-1]['byte_offset']>=last_end:first-=1
        # Speech is asynchronous in several beats: the source does actor,
        # music or sound work before waiting (or while it is still playing).
        # Do not invent a blocking wait for those pages.
        last=i+2 if waits else i+1
        while waits and last<len(commands) and timer(commands[last]):last+=1
        start=commands[first]['byte_offset'];end=commands[last]['byte_offset'] if last<len(commands) else len(data)
        require(start>=last_end,'Overlapping dialogue spans')
        result.append(dict(page=c['operands'][0],talk_offset=c['byte_offset'],source_first=start,source_last=end,
                           dialogue_wait_registered=waits,dialogue_wait_yields=waits and not wait['batch'],
                           program=compile_segment(data,start,end,bank)))
        last_end=end
    require(result,'No certified dialogue beats')
    return result


def export(event,index,font,output):
    require(not output.exists(),'Use a new event dialogue output directory')
    group=unpack_asset(member(event.read_bytes(),500,member(index.read_bytes(),0)))
    packet=unpack_asset(member(group,1));evd=member(packet,0);bank=decode(member(packet,1),alphabet(font.read_bytes()))
    timing=compile_timing(bank);beats=extract_beats(evd,bank);files=[];rows=[]
    output.mkdir(parents=True)
    def write(logical,data):
        path=output/logical;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(data);files.append(logical)
    write('Dialogue/opening.rtiming',timing)
    for beat in beats:
        logical=f"Scenes/Events/Opening/dialogue-{beat['page']:03d}.rscript"
        write(logical,compile_program(beat['program']))
        # Editable authoring/provenance outside the runtime manifest.
        (output/f"dialogue-{beat['page']:03d}.json").write_text(json.dumps(beat['program'],indent=2)+'\n',encoding='utf8')
        rows.append({**{k:v for k,v in beat.items() if k!='program'},'path':logical,
                     'source_commands':len(beat['program']['instructions'])-1})
    report=dict(format='radiata.native-story-components.v1',files=files,beats=rows,
                source_event_sha256=hashlib.sha256(evd).hexdigest(),source_dialogue_sha256=bank['source_sha256'],
                scope='All 13 dialogue beats and source-adjacent timers. Gaps are unresolved actor/camera/event boundaries, not a playable full scene.',
                runtime_source_archives=False,logical_timing='Q8 reveal + tagged speech + source wait / 42-tick post-speech hold',
                unresolved=['Inter-beat event flow and staging','Name-window presentation','Facial/expression control on page12'])
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8');return report
