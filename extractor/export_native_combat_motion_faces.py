"""Project unconditional motion-local EVD face commands into native controls.

The inset uses the live actor. Neither RMF text nor a speech event selects
these poses. Source sidecars are joined to the selected action bank by its
full motion identity, and never copied into the playable package.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex

from native_combat_motion_events import motion_combat_commands
from native_scene_assets import require


def facial_track(source):
    rows=source['commands']
    last=max((i for i,r in enumerate(rows) if r['opcode']==0x34),default=-1)
    if last<0:return []
    offsets={r['source_offset']:i for i,r in enumerate(rows)}
    result=[]
    previous=-1000
    for i,row in enumerate(rows[:last+1]):
        op=row['opcode'];words=row['operands'];flags=(row['header']>>16)&255
        if op==0xf0:
            marker=row['frame_marker']
            require(row['phase']=='frame' and (marker==-999 or marker>=0) and marker>=previous,
                    'Nonchronological or completion-dependent facial marker')
            previous=marker
        elif op==2:
            # As in native_combat_strike, follow the encoded branch target.
            # Nest depth would mistake two forward skips sharing a target
            # for a face nested inside the preceding effect-only branch.
            require(flags==0 and len(words) in (1,3) and (words[0]>>24==0)==(len(words)==1),
                    'Unsupported motion expression branch')
            delta=words[0]&0xffffff
            target=offsets.get(row['source_offset']+4*(1+len(words)+delta),-1)
            require(delta<0x800000 and target>i and
                    not any(r['opcode'] in (0x34,0xf0) for r in rows[i+1:target]),
                    'Conditional facial timing needs script execution')
        elif op in (0x21,0x22,0x23,0x2a,0x2d,0x30,0x32,0x35):
            require(flags&1 and words and words[0]==9962,'Non-effect actor mutation in facial stream')
        elif op==0x20:
            require(flags==0x41 and words and words[0] in (4002,4054,4065,4173),
                    'Unknown actor spawn in facial stream')
        elif op==0xa0:
            require((flags==11 and len(words)==1 and words[0]<=255) or (flags==3 and words==[255])
                    or (flags==1 and len(words)==5) or (flags==0x8c and not words),
                    'Unsupported battle control before expression')
        elif op==0x34:
            # Command_34 2d04b8..2d0564: actor-local operands. -999 is
            # start-of-motion, not a clip-relative frame or a global time.
            require(previous>=-999 and flags==0 and len(words)==2 and not ((words[0]|words[1])>>24),
                    'Unsupported motion facial owner')
            preset,blink,mouth=(words[0]>>s&255 for s in (0,8,16))
            minimum,spread,rate=(words[1]>>s&255 for s in (0,8,16))
            require((blink<=7 or blink==255) and (mouth<=10 or mouth in (22,255)) and
                    ((4<=mouth<=10 and minimum>0) or (minimum,spread)==(255,255)),
                    'Unsupported face or mouth timing')
            result.append(dict(frame=previous,preset=preset,blink=blink,mouth=mouth,rate=rate*.5,
                               minimum=minimum,spread=spread,offset=row['source_offset']))
        else:
            require(op in (0x0f,0x14,0x2f,0x75),'Unresolved control before motion expression')
    return result


def export(motions,actions,faces,output):
    require(not output.exists(),'Use a new component directory')
    sidecars={}
    for row in json.loads((motions/'manifest.json').read_text())['sidecars']:
        key='combat/{actor}/{group}/{slot}/{clip}'.format(**row)
        require(key not in sidecars,'Duplicate facial sidecar key')
        sidecars[key]=row
    owners={}
    for path in faces:
        lines=path.read_text().splitlines()
        require(lines[:2]==['RADIATA_FACES_V2','1'],'Expected a single native facial model')
        owner=shlex.split(lines[2])[0]
        require(owner not in owners,'Duplicate facial model')
        owners[owner]=path
    rows=actions.read_text().splitlines()
    require(rows[0]=='RADIATA_COMBAT_ACTION_MOTIONS_V1' and int(rows[1])==len(rows)-2,'Invalid action bank')
    actors={};audit=[];seen=set()
    for line in rows[2:]:
        actor,clip,key=shlex.split(line);row=sidecars.get(key)
        require(row and (row['actor'],row['clip'])==(int(actor),int(clip)) and key not in seen,'Unmatched action sidecar')
        seen.add(key)
        owner='Actor/{actor}:0/Model/{model}'.format(**row)
        require(owner in owners,'Missing facial owner')
        source=motion_combat_commands((motions/row['path']).read_bytes())
        require(source['source_sha256']==row['sha256'],'Action sidecar hash mismatch')
        track=facial_track(source)
        if not track:continue
        actors.setdefault((row['actor'],owner),[]).append((key,track))
        audit.append(dict(motion=key,source_sha256=row['sha256'],markers=track))
    require(actors and len(actors)==len(owners),'No controls for supplied facial owner')
    lines=['RADIATA_COMBAT_MOTION_FACES_V1',str(len(actors))]
    for (actor,owner),tracks in sorted(actors.items()):
        lines.append(f'{actor} {json.dumps(owner)} "Config/{owners[owner].name}" {len(tracks)}')
        for key,markers in tracks:
            lines.append(f'{json.dumps(key)} {len(markers)}')
            for marker in markers:
                lines.append(' '.join(str(marker[k]) for k in ('frame','preset','blink','mouth','rate','minimum','spread')))
    logical='Config/combat-motion-faces.txt'
    (output/'Config').mkdir(parents=True)
    (output/logical).write_text('\n'.join(lines)+'\n')
    result=dict(format='radiata.native-story-components.v1',files=[logical],tracks=audit,
                action_sha256=hashlib.sha256(actions.read_bytes()).hexdigest(),
                dependencies={f'Config/{p.name}':hashlib.sha256(p.read_bytes()).hexdigest() for p in faces})
    (output/'manifest.json').write_text(json.dumps(result,indent=2)+'\n')
    return result
