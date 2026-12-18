"""Project unconditional actor-local facial markers onto the shared face handler."""
import argparse,json,shlex,hashlib
from pathlib import Path
from native_combat_motion_events import motion_combat_commands

def require(ok,message):
    if not ok:raise ValueError(message)

def cues(source):
    rows=[];depth=0
    for c in source['commands']:
        if c.get('phase')=='end_marker':
            require(c['opcode']!=0x34,'End-marker facial cue needs completion handling');continue
        if c['opcode']==2:
            # Expression selector7 is the source ELSE form, not a new block.
            if c['operands']!=[7]:depth+=1
            else:require(depth>0,'Orphaned source else')
        if c['opcode']==15:
            require(depth>0,'Orphaned source branch end');depth-=1
        if c['opcode']!=0x34:continue
        require(depth==0,'Conditional facial cue needs event execution, not projection')
        w=c['operands'];require((c['header']>>16)&255==0 and len(w)==2 and w[0]>>24==0 and w[1]>>24==0 and
            w[1]&65535 in (0,65535) and c['phase']=='frame' and c['frame_marker']>=0,'Unsupported special facial policy')
        expression,blink,mouth=w[0]&255,(w[0]>>8)&255,(w[0]>>16)&255
        require((blink<=7 or blink==255) and (mouth<=3 or mouth in (22,255)),'Unsupported face control')
        rows.append(dict(at=c['frame_marker'],expression=expression,blink=blink,mouth=mouth,rate=((w[1]>>16)&255)*.5,source_offset=c['source_offset']))
    require(depth==0 and rows and all(a['at']<b['at']for a,b in zip(rows,rows[1:])),'Nonchronological/empty or unclosed facial marker stream')
    return rows

def face_block(path,owner):
    rows=path.read_text().splitlines();require(rows[0]=='RADIATA_FACES_V2','Unsupported face catalog')
    count=int(rows[1]);at=2;found=[]
    for _ in range(count):
        header=shlex.split(rows[at]);end=at+2+int(header[3])+int(header[4]);require(end<=len(rows),'Truncated face catalog')
        if header[0]==owner:found.append(rows[at:end])
        at=end
    require(at==len(rows) and len(found)==1,'Missing/ambiguous selected facial model')
    return '\n'.join(['RADIATA_FACES_V2','1',*found[0]])+'\n'

def export(motion,faces,special,owner,output):
    require(not output.exists(),'Use a fresh facial component');source=motion_combat_commands(motion.read_bytes());markers=cues(source)
    current=special.read_text();require(current.startswith('RADIATA_COMBAT_SPECIALS_V2\n1\n') and '\nfaces ' not in current,'Expected one special without faces')
    output.mkdir(parents=True);config=output/'Config';config.mkdir()
    (config/'combat-special-faces.txt').write_text(face_block(faces,owner))
    lines=['faces "Config/combat-special-faces.txt" '+json.dumps(owner)+' '+str(len(markers))]
    lines+=[' '.join(str(c[k])for k in ('at','expression','blink','mouth','rate'))for c in markers]
    (config/'combat-specials.txt').write_text(current.rstrip()+'\n'+'\n'.join(lines)+'\n')
    (output/'manifest.json').write_text(json.dumps(dict(files=['Config/combat-special-faces.txt','Config/combat-specials.txt'],markers=markers,
        motion_sha256=source['source_sha256'],faces_sha256=hashlib.sha256(faces.read_bytes()).hexdigest(),
        source_policy='Existing op34 expression/blink/mouth decoding; actor implicit in motion sidecar; shared FaceAnimator'),indent=2)+'\n')
    return markers
