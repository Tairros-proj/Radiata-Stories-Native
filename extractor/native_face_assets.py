"""Offline RCAD facial presets -> bounded native, named face definitions.

The player receives neither archive offsets nor source object addresses.
Slots absent from a model are explicit: the original 2b09d4 controller also
returns when a slot has no binding. A palette-driven binding is NOT an absent
morph and must be resolved separately before exporting that character.
"""
import json
import struct
from native_scene_assets import require


def decode(data):
    require(28 <= len(data) <= 1024*1024 and data[:4] == b'RCAD', 'Invalid character definition')
    require(data[9] & 128, 'Character has no facial preset definition')
    base, = struct.unpack_from('<I', data, 20)
    require(24 <= base <= len(data)-8 and base % 4 == 0, 'Invalid facial table offset')
    minimum, spread, count = struct.unpack_from('<HHI', data, base)
    require(0 < count <= 256 and base+8+4*count <= len(data), 'Invalid facial preset count')
    presets=[]
    for i in range(count):
        offset, = struct.unpack_from('<I', data, base+8+i*4)
        at=base+offset
        require(offset >= 8+4*count and offset % 4 == 0 and at <= len(data)-4, 'Invalid facial preset offset')
        flags, amplitude, reserved, size = data[at:at+4]
        require(reserved == 0 and size <= 15 and at+4+size*4 <= len(data), 'Invalid facial preset extent')
        weights=[];seen=set()
        for j in range(size):
            slot, weight, a, b = data[at+4+j*4:at+8+j*4]
            require(1 <= slot <= 15 and slot not in seen and a == b == 0, 'Invalid/duplicate facial slot')
            seen.add(slot);weights.append(dict(slot=slot,weight=weight))
        presets.append(dict(flags=flags,blink_amplitude=amplitude,weights=weights))
    return dict(blink_minimum=minimum,blink_spread=spread+1,presets=presets)


def bind(data, scene, actor):
    result=decode(data);bindings={}
    # Source 2b0250 selects the named MorphObject, not arbitrary cloth shapes.
    owners=[n for n in scene['nodes'] if n.get('source_name',n['name']) == 'MorphObject']
    require(len(owners) <= 1, 'Ambiguous facial mesh owner')
    if owners:
        meshes=[m for m in scene['meshes'] if m['id'] == owners[0]['mesh']]
        require(len(meshes)==1, 'Missing facial mesh')
        for shape in meshes[0].get('morphs',[]):
            slot=shape['source_id']+1
            require(1 <= slot <= 15 and slot not in bindings, 'Invalid facial morph selector')
            bindings[slot]=actor+'/'+shape['node']
    # 2af630..2af690 binds the eye offset controller to MorphObject only
    # when RCAD byte10 bit0 enables it. Helmet models can validly lack it.
    eye=actor+'/'+owners[0]['name'] if data[10]&1 and owners else ''
    # 2af688 retains the lookup result even when it is null. Helmet variants
    # share an enabled RCAD definition but legitimately have no MorphObject.
    result.update(actor=actor,bindings=bindings,eye=eye,
        absent_slots=[i for i in range(1,16) if i not in bindings])
    return result


def compile_faces(faces):
    require(0 < len(faces) <= 256 and len({f['actor'] for f in faces})==len(faces), 'Invalid/duplicate facial actors')
    lines=['RADIATA_FACES_V2',str(len(faces))]
    for face in faces:
        require('\n' not in face['actor'] and 0 <= face['blink_minimum'] <= 65535 and 1 <= face['blink_spread'] <= 65536,
                'Invalid facial actor clock')
        bindings=face['bindings'];presets=face['presets']
        require(len(bindings)<=15 and 0<len(presets)<=256, 'Invalid facial budgets')
        lines.append(f"{json.dumps(face['actor'])} {face['blink_minimum']} {face['blink_spread']} {len(bindings)} {len(presets)}")
        eye=face.get('eye','');require(not eye or eye.startswith(face['actor']+'/'),'Invalid eye owner')
        lines.append(json.dumps(eye))
        for slot,node in sorted(bindings.items()):
            require(type(slot) is int and 1<=slot<=15 and node.startswith(face['actor']+'/') and '\n' not in node,'Invalid face binding')
            lines.append(f'{slot} {json.dumps(node)}')
        for p in presets:
            require(type(p['flags']) is int and 0<=p['flags']<=255 and type(p['blink_amplitude']) is int and 0<=p['blink_amplitude']<=255,
                    'Invalid face preset properties')
            require(len(p['weights'])<=15 and len({w['slot'] for w in p['weights']})==len(p['weights']),'Duplicate facial weights')
            for w in p['weights']:
                require(type(w['slot']) is int and 1<=w['slot']<=15 and type(w['weight']) is int and 0<=w['weight']<=255,'Invalid facial weight')
            lines.append(' '.join(map(str,[p['flags'],p['blink_amplitude'],len(p['weights'])]+[x for w in p['weights'] for x in (w['slot'],w['weight'])])))
    return ('\n'.join(lines)+'\n').encode('utf8')
