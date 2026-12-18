"""Export named skeletal secondary-motion chains from NDNC records.

Source layout: 231f70/23d750. Opcode3b is a settling duration (302790),
not a permanent strength setting. Unrecognized constraint layouts fail.
"""
import struct,json,math
from native_scene_assets import require
def bind_dynamics(data,scene,identity):
    names={int(n['name'].rsplit('@',1)[1]):identity+'/'+n['name'] for n in scene['nodes'] if '@' in n['name']}
    result=[]
    for n in scene['nodes']:
        if n.get('source_flags',0)>>24!=23:continue
        base=n['source_resource_offset'];require(data[base:base+4]==b'NDNC','Missing dynamics resource');p=base+16
        blend,*gravity=struct.unpack_from('<4f',data,p);count,links,collider_count=struct.unpack_from('<3H',data,p+16)
        start=p+24+(4 if data[p+23] else 0);end=start+36*count
        require(0<count<=256 and 0<links<=512 and 0<=blend<=1 and not any(gravity),'Unresolved dynamics controller')
        particles=[]
        for i in range(count):
            at=start+i*36;node,collider,mass,radius,angle,damping,weight=struct.unpack_from('<II5f',data,at);flags=list(data[at+28:at+36])
            # 232118..232168: +21 is the outgoing link count; +14 in
            # the live joint stores it after allocating count * 64 bytes.
            # All other controls in the admitted family are still Boolean.
            require(node in names and (not collider or collider in names) and
                    all(v<=links if j==5 else v in (0,1) for j,v in enumerate(flags)),
                    'Unresolved dynamics particle')
            particles.append(dict(node=names[node],collider=names[collider] if collider else '',mass=mass,radius=radius,angle=angle,damping=damping,weight=weight,flags=flags))
        edges=[]
        for i in range(links):
            at=end+i*52;a,b,strength,relax,lo,hi=struct.unpack_from('<II4f',data,at);flags=list(data[at+24:at+28]);transform=struct.unpack_from('<6f',data,at+28)
            # The six extra floats are collision offset/extent, not a bone
            # transform (loader232390, collision branch1bbf80). Sebastian's
            # 8x extent belongs to a disabled collision edge. Preserve it in
            # the catalog, but do not distort the skeleton with it.
            # 232380..23238c and 1bc52c..1bc5e4: edge contact range
            # [lo,1-hi] along the bone. A negative inset extends it.
            require(a<count and b<count and flags[0]==0 and flags[2]==1 and flags[3] in (0,1,2)
                    and -1<=lo<=1 and -1<=hi<=1 and lo+hi<1 and
                    (not flags[1] or transform in ((0,0,0,1,1,1),(0,0,0,5,1,1),(0,0,0,8,1,1)) or
                     (flags[3] and transform[3:]==(1,1,1))), 'Unresolved dynamics constraint')
            # Historical catalog field "relax" is actually collision radius:
            # source 232338..23233c -> edge+24, consumed at 1bbf90.
            edges.append(dict(a=a,b=b,strength=strength,relax=relax,follow=flags[1]))
            edges[-1]['collision_transform']=transform
            if lo or hi:edges[-1]['insets']=(lo,hi)
        # 2321c8..232270 and 2322f0..232400 fill the outgoing edge list
        # by matching the edge's first index. Zero is also used by legacy
        # import fixtures with only the explicit edges populated.
        for i,point in enumerate(particles):
            if point['flags'][5]:
                require(point['flags'][5]==sum(e['a']==i for e in edges),
                        'Inconsistent dynamics link count')
        # 232450..2324d4 resolves the trailing NDNC body-collider list. It is
        # separate from the per-particle collider at particle+4.
        collider_ids=list(struct.unpack_from('<'+'I'*collider_count,data,end+52*links))
        require(collider_count<=256 and len(set(collider_ids))==collider_count and all(i in names for i in collider_ids),'Invalid body colliders')
        shapes=[]
        wanted=set(collider_ids)|{struct.unpack_from('<I',data,start+i*36+4)[0] for i in range(count)}
        wanted.discard(0)
        for node in scene['nodes']:
            sid=int(node['name'].rsplit('@',1)[1]) if '@' in node['name'] else -1
            if sid not in wanted:continue
            at=node['source_resource_offset'];kind=data[at:at+4]
            if kind==b'PCDC':
                # 237094..2370d0: radius, endpoint (0,-length,0), friction.
                radius,length,friction=struct.unpack_from('<3f',data,at+16)
                shape=dict(kind='capsule',values=[radius,length,0],friction=friction)
            elif kind==b'XBDC':
                require(sid not in collider_ids,'Body-edge box collisions require a segment/box owner')
                # 237484..2374b4 uses +4,+12,+8; +0 is not geometry.
                x,z,y,friction=struct.unpack_from('<4f',data,at+20)
                shape=dict(kind='box',values=[x,y,z],friction=friction)
            elif kind==b'PLDC':
                require(sid not in collider_ids,'Body-edge plate collision not bound')
                x,z=struct.unpack_from('<2f',data,at+24)
                require(x>0 and z>0,'Empty dynamics plate')
                shape=dict(kind='plate',values=[x,0,z],friction=0)
            elif kind==b'LPDC':
                require(sid not in collider_ids,'Body-edge plane collision not bound')
                # Infinite plane in the collider node's own XZ coordinates.
                shape=dict(kind='plane',values=[0,0,0],friction=0)
            else:raise ValueError('Unsupported skeletal collider '+repr(kind))
            # XBDC material coefficients can exceed unity (e.g. merchant
            # 304's pack). Preserve that value, not a clamped probability.
            require(all(math.isfinite(v) and 0<=v<10000 for v in shape['values']) and
                    (shape['kind']=='plane' or shape['values'][0]>0) and math.isfinite(shape['friction']) and
                    0<=shape['friction']<=(2 if shape['kind']=='box' else 1),'Invalid collider dimensions')
            shapes.append(dict(node=names[sid],body=sid in collider_ids,**shape))
        require(len(shapes)==len(wanted),'Missing skeletal collider')
        result.append(dict(actor='/'.join(identity.split('/')[:2]),owner=identity,particles=particles,edges=edges,colliders=shapes))
        if blend:result[-1]['blend']=blend
    return result
def compile_dynamics(chains):
    extended=any(c.get('blend') or any(p['mass']==0 for p in c['particles']) or
                 any('insets' in e for e in c['edges']) or
                 any(s['kind']=='plane' for s in c.get('colliders',[])) for c in chains)
    q=json.dumps;lines=['RADIATA_SKELETAL_DYNAMICS_V3' if extended else 'RADIATA_SKELETAL_DYNAMICS_V2',str(len(chains))]
    for c in chains:
        lines.append(f'{q(c["actor"])} {q(c["owner"])} {len(c["particles"])} {len(c["edges"])}')
        if extended:lines[-1]+=' '+str(c.get('blend',0))
        for p in c['particles']:
            lines.append(f'{q(p["node"])} {q(p["collider"])} '+' '.join(str(p[k]) for k in ('mass','radius','angle','damping','weight'))+' '+' '.join(map(str,p['flags'])))
        for e in c['edges']:
            lines.append(' '.join(str(e[k]) for k in ('a','b','strength','relax','follow'))+' '+' '.join(map(str,e['collision_transform'])))
            if extended:lines[-1]+=' '+' '.join(map(str,e.get('insets',(0,0))))
        lines.append(str(len(c.get('colliders',[]))))
        for s in c.get('colliders',[]):lines.append(f'{q(s["node"])} {s["kind"]} {int(s["body"])} '+ ' '.join(map(str,s['values']))+' '+str(s['friction']))
    return ('\n'.join(lines)+'\n').encode()
