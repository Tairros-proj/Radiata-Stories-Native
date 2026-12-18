"""Link the ordinary combat-return entry of event 500/3, up to its next_event."""
from native_event_script import EventCompiler
from native_scene_assets import require


def normal_entry(rows):
    """Select the branch entered with the debugger-only flag 8000 clear."""
    by_offset={r['byte_offset']:r for r in rows}
    require(len(by_offset)==len(rows) and list(by_offset)==sorted(by_offset),'Duplicate or unordered event offsets')
    for at,op,words in ((52,0x14,[0x10,1009,8000]),(68,0x10,[8000]),(76,2,[0x20000ac,1009,0])):
        row=by_offset.get(at)
        require(row and row['opcode']==op and row['flags']==0 and row['operands']==words,'Changed postbattle debug-entry condition')
    branch=by_offset[76]['operands']
    start=76+4*(1+len(branch)+(branch[0]&0xffffff))
    require(start in by_offset,'Missing normal postbattle entry')
    return [r for r in rows if r['byte_offset']<=76 or r['byte_offset']>=start]


def compile_event(rows,models,motions,nodes,dialogue,*,audit=False):
    compiler=EventCompiler(models,motions,nodes,dialogue,{9900:1},equipment_bindings={1:{1},92:{1}},postbattle=True)
    compiler.qualified_banks=True
    compiler.path_namespace='event/3/'
    compiler.selected={1:1}
    compiler.background=135
    return compiler.compile(normal_entry(rows),audit=audit)
