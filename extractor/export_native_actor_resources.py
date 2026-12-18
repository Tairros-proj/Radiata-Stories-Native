"""Reusable source-load-driven native actor/model/motion component exporter.

Dependencies are explicit EVD character-load records. Source archives/sidecars
stay in developer extraction; only compiled scenes/motions are runtime assets.
Partial animation semantics are retained in the offline manifest, never hidden.
"""
import argparse,hashlib,json
from pathlib import Path
from native_scene_assets import extract as model_scene,compile_scene,require
from native_actor_assets import character_component,event_bank,bind_clip
from native_motion_requests import transition_policies
from extract_radiata_resources import character_resource_id
from extract_radiata_assets import extract
from radiata_archive import member,members,unpack_asset

def export(resources,index,loads,decoder,working,output):
    require(not working.exists() and not output.exists(),'Require fresh actor extraction/output')
    models={};banks={}
    for row in loads:
        require(row['opcode']==0x20 and row['flags']==1,'Unsupported actor load')
        actor,control,*payload=row['operands'];at=0;model=None
        require(0<actor<0x1000000 and actor!=9900,'Resolve actor aliases before exporting')
        for bit in range(11):
            if not control&(1<<bit):continue
            require(at<len(payload),'Truncated actor load');word=payload[at];at+=1
            if bit==0:
                model=word&255
                require(model!=255,'Model-preserving load needs prior-state resolution')
                models.setdefault(actor,set()).add(model)
            elif 2<=bit<=9:
                require(model is not None,'Motion load needs explicit model')
                banks.setdefault((actor,model),{}).setdefault(bit-2,set()).add(word&65535)
        require(at==len(payload) and control>>11==0,'Unexpected actor load operands')
    raw=working/'resolved';raw.mkdir(parents=True);resolved=[];actors={}
    for actor in sorted(models):
        source=resources/f'file-{character_resource_id(actor&65535):04d}.bin';data=source.read_bytes();actors[actor]=data
        for model in sorted(models[actor]):
            component=character_component(data,index,actor&65535,0,model)
            name=f'actor-{actor:05d}-model-{model:02d}';(raw/(name+'.bin')).write_bytes(component)
            resolved.append(dict(identity=name,file=name+'.bin',sha256=hashlib.sha256(component).hexdigest(),lineage=[dict(character=actor,model=model,source=source.name)]))
    extracted=working/'extracted';extract(raw,extracted,decoder,resolved=resolved)
    output.mkdir(parents=True);rows=[];motions=[];sidecars=[];failures=[]
    for actor in sorted(models):
        for model in sorted(models[actor]):
            name=f'actor-{actor:05d}-model-{model:02d}'
            source=list((extracted/f'resources/{name}/member-0001/decoded-0000').glob('source.*'));require(len(source)==1,'Ambiguous actor geometry')
            base=model_scene(source[0],geometry_only=True);dest=output/(name+'.rscene');dest.write_bytes(compile_scene(base));dest.with_suffix('.json').write_text(json.dumps(base,indent=2)+'\n')
            rows.append(dict(actor=actor,model=model,path=dest.name,nodes=len(base['nodes']),meshes=len(base['meshes']),unresolved=base['unresolved']))
            component=character_component(actors[actor],index,actor&65535,0,model)
            sources=[]
            if 4 in members(component):sources.append(('base',0,None,unpack_asset(member(component,4))))
            sources += [(f'event-{code:04x}',slot,code,event_bank(actors[actor],index,actor&65535,code)) for slot,codes in banks.get((actor,model),{}).items() for code in sorted(codes)]
            for bank,slot,code,data in sources:
                for entry in members(data):
                    if entry==0:continue
                    if entry%2:
                        side=member(data,entry);require(side[:4]==b'EVD\x01','Unknown motion sidecar')
                        dest=working/'sidecars'/name/bank/f'clip-{entry//2:03d}.evd';dest.parent.mkdir(parents=True,exist_ok=True);dest.write_bytes(side)
                        sidecars.append(dict(actor=actor,model=model,bank=bank,clip=entry//2,path=str(dest)));continue
                    try:
                        clip=bind_clip(base,member(data,entry),allow_incomplete=True);clip.update(meshes=[],emitters=[],motion_only=True)
                        for node in clip['nodes']:node['mesh']=''
                        transition_policies(clip);binary=compile_scene(clip)
                    except ValueError as error:
                        failures.append(dict(actor=actor,model=model,bank=bank,clip=entry//2,reason=str(error)));continue
                    relative=f'{name}/{bank}/clip-{entry//2:03d}.rmotion';dest=output/relative;dest.parent.mkdir(parents=True,exist_ok=True);dest.write_bytes(binary)
                    motions.append(dict(actor=actor,model=model,bank=bank,bank_slot=slot,bank_code=code,clip=entry//2,path=relative,unresolved=clip['unresolved']['actor_animation'],source_animation_overwrites=clip.get('source_animation_overwrites',[])))
            print(name,'converted',flush=True)
    (output/'manifest.json').write_text(json.dumps(dict(models=rows,motions=motions,motion_sidecars=sidecars,failed_clips=failures,scope='Development resources: reported failed/partial clips block complete event publication'),indent=2)+'\n')
    print('native models',len(rows),'motion clips',len(motions),'failed clips',len(failures))
