"""Export source-contiguous native actor requests and adjacent dialogue waits.

This discovers components, not whole-event reachability. An unknown actor,
state, camera, branch or service ends a component; nothing is skipped inside
an exported span. Source coordinates and unresolved requests stay offline.
"""
import hashlib
import json
from story_event_reader import inventory
from native_motion_requests import motion_command,direct_request
from export_native_event_dialogue import compile_segment
from native_scene_script import compile_program
from native_scene_assets import require


def extract_spans(data,bank,bindings):
    commands=inventory(data)['instructions'];audit=[];resolved=set()
    for c in commands:
        if c['opcode']!=0x23:continue
        try:
            native=motion_command(c,bindings);resolved.add(c['byte_offset'])
            audit.append(dict(offset=c['byte_offset'],status='resolved',request=direct_request(c),native=native))
        except ValueError as error:audit.append(dict(offset=c['byte_offset'],status='unresolved',reason=str(error)))
    spans=[];i=0
    while i<len(commands):
        if commands[i]['byte_offset'] not in resolved:i+=1;continue
        first=i;last=i+1
        while last<len(commands):
            c=commands[last]
            # No cross-service, branching or alias inference. Only adjacent
            # actor requests, dialogue starts and the existing timer/talk waits.
            candidate=c['byte_offset'] in resolved or c['opcode']==0x89 or (
                c['opcode']==3 and c['flags']==0 and c['operands'] and c['operands'][0] in (1,4))
            if not candidate:break
            end=commands[last+1]['byte_offset'] if last+1<len(commands) else len(data)
            try:compile_segment(data,c['byte_offset'],end,bank,bindings)
            except ValueError:break
            last+=1
        start=commands[first]['byte_offset'];end=commands[last]['byte_offset'] if last<len(commands) else len(data)
        program=compile_segment(data,start,end,bank,bindings)
        spans.append(dict(source_first=start,source_last=end,source_commands=last-first,
            requests=sum(c['opcode']==0x23 for c in commands[first:last]),program=program))
        i=last
    require(sum(s['requests'] for s in spans)==len(resolved),'Native request coverage mismatch')
    return spans,audit


def export(data,bank,bindings,output):
    require(not output.exists(),'Use a new native request destination')
    spans,audit=extract_spans(data,bank,bindings);require(spans,'No bound direct motions')
    output.mkdir(parents=True);files=[];rows=[]
    for i,span in enumerate(spans,1):
        stem=f'motion-{i:03d}';logical=f'Scenes/Events/Opening/{stem}.rscript'
        target=output/logical;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(compile_program(span['program']))
        (output/(stem+'.json')).write_text(json.dumps(span['program'],indent=2)+'\n',encoding='utf8')
        rows.append({**{k:v for k,v in span.items() if k!='program'},'path':logical});files.append(logical)
    catalog='Config/opening-motion-spans.txt';target=output/catalog;target.parent.mkdir(parents=True,exist_ok=True)
    target.write_text('RADIATA_MOTION_SPANS_V1\n'+str(len(rows))+'\n'+''.join(f'"{r["path"]}"\n' for r in rows),encoding='utf8');files.append(catalog)
    report=dict(format='radiata.native-story-components.v1',files=files,spans=rows,requests=audit,
        source_event_sha256=hashlib.sha256(data).hexdigest(),runtime_source_archives=False,
        scope='Source-contiguous primary motion/dialogue components. Surrounding event, aliases, state mapping and incomplete clip properties remain unresolved.')
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    return report
