"""Reusable offline native-scene composition; preserves rig/material ownership.

Subtrees are taken from extracted native scene documents, not guest memory.
Cross-boundary skeleton, morph, camera or particle-pool references fail closed.
Transforms are preserved; this does not invent placement or a gameplay camera.
"""
import copy
from native_scene_assets import require


def validate_links(scene):
    require(scene['format']=='radiata-native-scene-v1' and not scene.get('motion_only'), 'Expected a geometry scene')
    nodes=scene['nodes']; names={n['name']:i for i,n in enumerate(nodes)}
    require(len(names)==len(nodes), 'Duplicate composition node')
    meshes={m['id']:m for m in scene['meshes']}
    require(len(meshes)==len(scene['meshes']), 'Duplicate composition mesh')
    for i,node in enumerate(nodes):
        require(type(node['parent']) is int and -1<=node['parent']<i, 'Scene parents must be earlier nodes')
        require(not node['mesh'] or node['mesh'] in meshes, 'Missing composition mesh')
        if node.get('camera',{}).get('fov_horizontal',0):
            require(node['camera']['target'] in range(len(nodes)), 'Missing camera target')
    for mesh in meshes.values():
        for binding in mesh.get('skin',{}).get('bones',[])+mesh.get('morphs',[]):
            require(binding['node'] in names, 'Missing skeletal/morph composition binding')
    for emitter in scene.get('emitters',[]):
        require(emitter['node'] in names and (not emitter.get('pool_owner_node') or emitter['pool_owner_node'] in names), 'Missing emitter/pool composition binding')
    for track in scene['tracks']:
        require(track['node'] in names or all(c['property']=='ambient' for c in track['channels']), 'Missing composition track node')


def subtrees(scene, roots):
    validate_links(scene)
    require(roots and len(roots)==len(set(roots)), 'Missing/duplicate subtree roots')
    names={n['name']:i for i,n in enumerate(scene['nodes'])}
    require(set(roots)<=names.keys(), 'Unknown subtree root')
    root_ids={names[name] for name in roots}; selected=set()
    for i,node in enumerate(scene['nodes']):
        if i in root_ids:
            require(node['parent']==-1, 'Subtree extraction needs a detached logical root')
        if i in root_ids or node['parent'] in selected: selected.add(i)
    indices=sorted(selected); remap={old:new for new,old in enumerate(indices)}
    out=copy.deepcopy(scene);out['nodes']=[copy.deepcopy(scene['nodes'][i]) for i in indices]
    kept={n['name'] for n in out['nodes']}
    for old,node in zip(indices,out['nodes']):
        node['parent']=-1 if old in root_ids else remap[node['parent']]
        if node.get('camera',{}).get('fov_horizontal',0):
            require(node['camera']['target'] in remap, 'Camera target crosses subtree boundary')
            node['camera']['target']=remap[node['camera']['target']]
    mesh_ids={n['mesh'] for n in out['nodes'] if n['mesh']}
    out['meshes']=[m for m in out['meshes'] if m['id'] in mesh_ids]
    out['tracks']=[t for t in out['tracks'] if t['node'] in kept]
    out['emitters']=[e for e in out.get('emitters',[]) if e['node'] in kept]
    validate_links(out)
    return out


def compose(scenes):
    require(scenes, 'No scenes to compose')
    out=dict(format='radiata-native-scene-v1',ticks_per_second=scenes[0]['ticks_per_second'],
             nodes=[],meshes=[],tracks=[],emitters=[],unresolved={})
    names=set();mesh_ids=set();ambient=0
    for scene in scenes:
        validate_links(scene)
        require(scene['ticks_per_second']==out['ticks_per_second'], 'Mismatched native scene clocks')
        local={n['name'] for n in scene['nodes']};ids={m['id'] for m in scene['meshes']}
        require(not names&local and not mesh_ids&ids, 'Composition requires unique native node/mesh identities')
        names.update(local);mesh_ids.update(ids);offset=len(out['nodes'])
        for source in scene['nodes']:
            node=copy.deepcopy(source)
            if node['parent']>=0: node['parent']+=offset
            if node.get('camera',{}).get('fov_horizontal',0): node['camera']['target']+=offset
            out['nodes'].append(node)
        for key in ('meshes','tracks','emitters'):out[key].extend(copy.deepcopy(scene.get(key,[])))
        # Retain provenance warnings offline; never mistake a composed asset for
        # newly certified animation/effect support.
        out['unresolved'].setdefault('components',[]).append(copy.deepcopy(scene.get('unresolved',{})))
        ambient+=sum(c['property']=='ambient' for t in scene['tracks'] for c in t['channels'])
    require(ambient<=1, 'Ambiguous scene-global ambient owners')
    validate_links(out)
    return out
