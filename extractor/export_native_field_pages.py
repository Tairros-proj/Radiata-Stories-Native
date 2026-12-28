"""Compile field dialogue from resident RMFs and blocked-door EVDs.

Each text run ends at an authored wait. The field interaction owns the
sequence (including the reward between the two guard messages), while the
normal dialogue service owns reveal, placement, and expression timing.
"""
from functools import lru_cache
import argparse
import json
import shlex
from pathlib import Path

from export_native_field_talk import compile_dialogue, rows, script_pages
from export_native_postcombat_dialogue import compile_runs, extended_timing
from field_event_reader import ROOT, pages, source
from native_field_access import access_gates
from native_dialogue_assets import compile_pages
from native_dialogue_layout import compile_layout, layout_pages
from native_scene_assets import require


def bindings(gates):
    # 9602 and 10640 were previously in the scene notice bank. Only link
    # pages that their resident programs actually request.
    leonard = script_pages('a/96/2/4')
    require({31,14,15}.issubset(leonard), 'Changed roommate branches')
    for cue, page in ((9602,31),(9614,14),(9615,15)):
        yield cue, 'a/96/2/1', [page]
    guard = 'a/1064/13'
    require(script_pages(guard+'/4') == [1], 'Changed Heavy Guardsman response')
    for cue, indices in ((10640,[1]),(10641,[2,3]),(10642,[4]),(10643,[5])):
        yield cue, guard+'/1', indices
    for slot in (8,15,17,34):
        base = f'a/1064/{slot}'
        for task, cue in ((4,106400+slot),(5,107400+slot)):
            yield cue, base+'/1', script_pages(f'{base}/{task}')
    # Merchant page 17 is a scripted selection (not a timed dialogue).
    for cue, page in ((29902,16),(29918,18),(29903,3),(29904,4),(29905,5),(29906,6)):
        yield cue, 'a/299/2/1', [page]
    import field_event_reader as field
    if field._disc:
        from export_native_field_talk import ROAD_VENDOR_PAGES, scheduled_dialogue
        for cue,page in ROAD_VENDOR_PAGES:
            yield cue, 'a/304/2/1', [page]
        for cue,(path,pages) in scheduled_dialogue(field._disc)[0].items():
            yield cue,path,pages
        from iso_challenges import dialogue
        for cue,actor,slot,page in dialogue(field._disc):
            yield cue,f'a/{actor}/{slot}/1',[page]
    for cue in sorted({row[2] for row in gates}):
        yield cue, f'e/{cue//100}/{cue%100}/1', [0]


@lru_cache(maxsize=None)
def packets(path):
    return dict(pages(source(path)))


def compile_bank(trainee_names=None):
    result = dict(format='radiata.native-dialogue.v1', messages=[], unresolved=[])
    actions, cues = {}, {}
    _, gates, notices = compile_dialogue()
    for cue, path, indices in bindings(gates):
        require(cue not in cues and indices, 'Missing/duplicate field binding')
        ids = cues[cue] = []
        for index in indices:
            from export_native_field_talk import field_tokens
            tokens = field_tokens(packets(path)[index])
            require(tokens and not any(t['op'] in ('unresolved','voice') for t in tokens),
                    f'Unsupported field control at {path}:{index}')
            # Reuse the story compiler, including its post-wait expression
            # action for Jack on "It's locked." There are no voice requests
            # in these interactions; reject any change to that assumption.
            message = dict(id=index, tokens=tokens)
            native, meta, voices = compile_runs(dict(result,messages=[message]), {index:None})
            require(not voices and len(native['messages'])==sum(t['op']=='wait' for t in tokens),
                    f'Unlinked field wait at {path}:{index}')
            for run in native['messages']:
                page = len(result['messages'])+1
                require(page<65536, 'Too many field dialogue pages')
                ids.append(page)
                actions[page] = dict(meta[run['id']], follow=None)
                result['messages'].append(dict(run,id=page))
    require(set(cues)==set(notices)|{9602,9614,9615,10640}, 'Incomplete field cue coverage')
    names = {cue:body[0] for cue,body in notices.items()}
    if trainee_names is None:
        trainee = ROOT/'Native/data/Original/Config/trainee-notices.txt'
        trainee_names = {int(cue): name for row in trainee.read_text(encoding='utf8').splitlines()[1:]
                         for cue, _, _, name, *_ in [shlex.split(row)]}
    for cue in (9602,10640):
        names[cue] = trainee_names[cue]
    names[9614] = names[9615] = names[9602]
    require(set(cues)==set(names) and all(names.values()),'Missing dialogue name')
    import field_event_reader as field
    if field._disc:
        from iso_earth_story import append_dialogue
        append_dialogue(field._disc, result, actions, cues, names)
    return result, actions, cues, names


def field_page_table(bank, cues, names):
    """Store the presentation of each RMF run independently of speaker identity.

    CTalk 0x2f2fd0 reads the second speaker operand. At 0x2f3060 mode&3==0
    requests the automatic bust-up; 1 keeps the world actor only. Bit 2
    suppresses both glyph and voice-driven mouth updates (0x2eb3ec, 0x2f14f8).
    Compile to native values: portrait, world only, or no visible speaker.
    """
    presentation = {}
    for page in bank['messages']:
        speaker, = (t for t in page['tokens'] if t['op']=='speaker')
        mode = speaker['mode']
        require(mode in (0, 1, 5), 'Unconverted field speaker presentation')
        presentation[page['id']] = {0:0, 1:1, 5:2}[mode]
    table = [f'RADIATA_FIELD_PAGES_V2 {len(cues)}']
    for cue, ids in cues.items():
        name = names[cue]
        # Anonymous notices use a neutral layout actor. It must not
        # acquire the last resident's model just because one is nearby.
        modes = [2 if name=='-' else presentation[i] for i in ids]
        table.append(' '.join(map(str, [cue,len(ids),*ids,json.dumps(name,ensure_ascii=False),*modes])))
    return table


def repeat_catalog(routes=None):
    # Task 96/2/4: mask 4 is the one-off page. A new interaction after
    # 216000 scene ticks (one game hour) resets only the regular greeting.
    # Schedule 8, property 15: the first increment produces 2, then >2.
    task = rows('a/96/2/4')
    require(task[0x50]==(2,[0x82000004,0x40000001,216000]) and
            task[0x124]==(0x14,[3879,0x1d000000,4]) and
            task[0x3f0]==(2,[0x2000004,0x60000001,2]) and
            [task[p] for p in (0x144,0x400,0x410)]==[(0x89,[31]),(0x89,[14]),(0x89,[15])],
            'Changed resident repeat branch')
    residents, _, notices = compile_dialogue()
    gates = access_gates(routes)
    require(set(gates.values())<=set(notices), 'Gate uses an unlinked response')
    import field_event_reader as field
    from export_native_field_talk import scheduled_dialogue
    scheduled,shifts=scheduled_dialogue(field._disc)[2:] if field._disc else ({},[])
    version=3 if shifts else 2
    result = [f'RADIATA_FIELD_TALK_V{version} {len(residents)+len(scheduled)} {len(gates)}']
    for row in residents:
        cue = row[0]
        require(row[3:8]==[0,1,0,cue,0], 'Unexpected greeting')
        talk = [0x10000+96,3,0,9602,0,1,9614,0,2,9615,0,3600,1] if cue==9602 else [*row[3:8],0,0]
        if cue==30402:
            # Property 29 bit 1 is persistent across shifts and map changes.
            # The introduction ends the task; only its repeat opens the shop.
            talk = [0x20000+304,2,0,30408,0,1,30402,0,0,0]
        result.append(' '.join(map(str,[*row[:3],*talk,*row[8:],0,0])))
    result.extend(' '.join(map(str,row)) for row in scheduled.values())
    result.extend(f'{m} {t} {cue}' for (m,t),cue in sorted(gates.items()))
    if shifts:
        result.append(str(len(shifts)))
        result.extend(' '.join(map(str,row)) for row in shifts)
    return ('\n'.join(result)+'\n').encode('utf8')


def repeat_audio():
    # At this assignment the ordinary 75:40 greeting uses the same bank
    # and key as the initial greeting. Keep the existing audio files intact.
    task = rows('a/96/2/4')
    require(task[0x134]==task[0x1f0]==(0x75,[0x3d0000,2,127]),'Changed greeting audio')
    source = ROOT/'Native/data/Original/Config/trainee-audio.txt'
    lines = source.read_text().splitlines()
    tag, music, count = lines[0].split()
    require(len(lines)==int(count)+int(music)+1,'Invalid base audio bank')
    path, = [s.split(' ',2)[2] for s in lines if s.startswith('176 9602 ')]
    for cue in (9614,9615):
        if not any(s.startswith(f'176 {cue} ') for s in lines):
            lines.append(f'176 {cue} {path}')
    lines[0] = f'{tag} {music} {len(lines)-int(music)-1}'
    return ('\n'.join(lines)+'\n').encode('utf8')


def stage(files, out):
    (out/'Config').mkdir(parents=True,exist_ok=True)
    manifest = (json.dumps(dict(files=list(files)),indent=2)+'\n').encode('utf8')
    for name, data in {**files, 'manifest.json':manifest}.items():
        path = out/name
        require(not path.exists() or path.stat().st_nlink==1, 'Refusing to update a shared install')
        path.write_bytes(data)


def export(out=ROOT/'work/field-check-20261214/pages'):
    bank, actions, cues, names = compile_bank()
    font = ROOT/'Native/data/Original/Config/dialogue-font.txt'
    advances = {int(fields[0]):int(fields[1]) for line in font.read_text().splitlines()[2:]
                if (fields:=shlex.split(line))}
    layouts = layout_pages(bank, advances)
    speakers = {row['id']:row['actor']['character'] for row in layouts}
    require(len(speakers)==len(bank['messages']) and [speakers[i] for i in cues[9602]]==[0,0,1],
            'Field dialogue lost window or speaker switch')
    table = field_page_table(bank, cues, names)
    files = {'Config/field-talk.txt':repeat_catalog(),
             'Config/trainee-audio.txt':repeat_audio(),
             'Config/field-pages.rdialogue':compile_pages(bank),
             'Config/field-pages.rtiming':extended_timing(bank,actions),
             'Config/field-pages.rlayout':compile_layout(layouts),
             'Config/field-pages.txt':('\n'.join(table)+'\n').encode('utf8')}
    stage(files,out)
    print(len(cues),'field cues;',len(layouts),'timed pages;',len(files),'files')
