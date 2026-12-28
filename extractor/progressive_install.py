"""Prioritized first play using the same converters as a standalone install.

Only ordinary, individually hash-verified files go into Original. The route
handshake contains no filenames or commands. A full disc verification is
mandatory even if a previous run published every file before interruption.
"""
from concurrent.futures import ThreadPoolExecutor, wait, FIRST_COMPLETED
from contextlib import ExitStack
import os
from pathlib import Path
import re
import shutil
import threading
import time
from types import SimpleNamespace
import uuid

from progressive_bundles import bundles
from native_disc_input import verified_image
from extract_radiata_resources import DISC_BYTES
import asset_upgrade

STATE = '.radiata-play'
MARKER = 'unfinished'
ORDER = ('boot','opening_movie','idle_movie','opening','precombat','combat',
         'saves','castle','field')


def state_folder(api, package):
    folder = api.checked_path(package, STATE)
    folder.mkdir(exist_ok=True)
    return folder


def marker(api, package):
    path=api.checked_path(package, STATE+'/'+MARKER)
    if path.exists() and (not path.is_file() or path.stat().st_nlink!=1 or
                          path.stat().st_size>64 or path.read_bytes()!=b'Radiata first play 1'):
        raise ValueError('Unknown setup marker. Move it aside: '+str(path))
    return path


def finish(api, package):
    path=marker(api,package)
    if path.exists():
        path.unlink()


class Progress:
    def __init__(self, api, package, token, groups, total):
        if not re.fullmatch('[0-9a-f]{32}',token):
            raise ValueError('Invalid install token')
        self.api=api
        self.package=package
        self.folder=state_folder(api,package)/token
        self.folder.mkdir()
        with (self.folder/'worker.txt').open('x',encoding='ascii') as owner:
            owner.write(f"{os.getpid()} {api.digest(package/'package.json')}")
        self.request=self.folder/'request.txt'
        self.request.touch(exist_ok=False)
        self.groups=groups
        self.total=total
        self.ready=set()
        self.state='running'
        self.count=0
        self.started=time.monotonic()
        self.stop=threading.Event()
        self.lock=threading.Lock()
        self.thread=threading.Thread(target=self.heartbeat,daemon=True)
        self.error=None
        self.last_request=''
        self.offset=0

    def write(self):
        with self.lock:
            line=f'{self.state} {self.count} {self.total} ' + ' '.join(sorted(self.ready))
            temp=self.folder/(uuid.uuid4().hex+'.tmp')
            dest=self.api.checked_path(self.folder,'status.txt')
            with temp.open('x',encoding='ascii') as out:
                out.write(line+'\n')
            for i in range(50):
                try:
                    temp.replace(dest)
                    return
                except PermissionError:
                    if i==49: raise
                    time.sleep(.02)

    def heartbeat(self):
        while not self.stop.wait(3):
            try:
                self.write()
            except Exception as exc:
                self.error=exc
                return

    def priority(self):
        if self.error: raise self.error
        path=self.api.checked_path(self.folder,'request.txt')
        if path.stat().st_size>65536:
            raise ValueError('Too many priority requests')
        with path.open('rb') as src:
            src.seek(self.offset)
            for line in src:
                if not line.endswith(b'\n'): break
                self.offset+=len(line)
                key=line.decode('ascii').strip()
                if key in ORDER:
                    self.last_request=key
                    print('Requested:',key,flush=True)
        return self.last_request if self.last_request not in self.ready else ''

    def update(self, missing, *, verified=False):
        self.count=self.total-len(missing)
        for name in ORDER:
            if name=='field' and not verified: continue
            if name not in self.ready and self.groups[name].isdisjoint(missing):
                self.ready.add(name)
                print(f'Ready {name} at {time.monotonic()-self.started:.2f}s ({self.count}/{self.total})',flush=True)
        self.write()

    def __enter__(self):
        self.write()
        self.thread.start()
        return self

    def __exit__(self,kind,value,trace):
        self.stop.set()
        self.thread.join()
        self.state='failed' if kind else 'complete'
        self.write()



def tasks(api,jobs,rows,groups,todo,workers):
    rest=set(todo)
    queue=[]
    for rank,key in enumerate(ORDER):
        names=groups[key] & rest
        rest-=names
        if not names: continue
        if key=='boot':
            batches=[(SimpleNamespace(__name__='iso_boot'),names)]
        else:
            batches=api.tasks_for(jobs,rows,names,workers)
            # Avoid a huge scene job at the end. Preserve actor and audio
            # partitions (including aliases) and the existing table batches.
            heavy=('iso_scenes','iso_motions','iso_textures','iso_party_visual',
                   'iso_media','iso_battle','iso_mission_visual','iso_attack_audio')
            batches.sort(key=lambda b: heavy.index(b[0].__name__) if b[0].__name__ in heavy else len(heavy))
        for module,batch in batches:
            queue.append((rank,module,batch))
    if rest:
        raise ValueError('No install stage for '+min(rest))
    return queue


def choose(queue,groups,request):
    if not request: return 0
    if request=='field':
        # Continue needs the world and rosters, not the optional attract
        # movie first. Keep boot mandatory, then prioritize the long tail.
        return next((i for i,(r,_,_) in enumerate(queue) if ORDER[r] in ('boot','field')),0)
    return next((i for i,(r,_,keys) in enumerate(queue)
                 if r==0 or not groups[request].isdisjoint(keys)),0)


def next_job(queue, groups, request, normalized):
    if normalized:
        return choose(queue, groups, request)
    # Even one vocal timing table needs the motion banks of every
    # recruit. A late CHD seek storm can take longer than unpacking the
    # disc. Do useful work instead, then run the scan on the verified ISO.
    eligible = [i for i, (rank, mod, _) in enumerate(queue)
                if ORDER[rank] != 'field' and mod.__name__ != 'iso_attack_audio']
    if not eligible:
        return None
    return eligible[choose([queue[i] for i in eligible], groups, request)]


def schedule(api,package,rows,jobs,source,stage,todo,missing,status,updates):
    workers=min(2,api.worker_limit())
    for name in ('OPENBLAS_NUM_THREADS','OMP_NUM_THREADS','MKL_NUM_THREADS'):
        os.environ[name]='1'
    queue=tasks(api,jobs,rows,status.groups,todo,workers)
    running={}
    # Reserve one slot for whole-image validation. The short boot task
    # gets the reader first. ISO sources can verify in parallel immediately.
    normalized=None
    validator=None
    started=time.monotonic()
    with ExitStack() as stack, ThreadPoolExecutor(max_workers=workers) as pool:
        def normalize():
            return stack.enter_context(verified_image(source,stage.parent,background=True))

        while queue or running or not normalized:
            if validator is not None and validator.done() and not normalized:
                normalized=validator.result()
                print(f'Full disc verified after {time.monotonic()-started:.1f}s.',flush=True)
            if validator is None and 'boot' in status.ready:
                validator=pool.submit(normalize)
            limit=workers if normalized else (max(1,workers-1) if workers>1 or not validator else 0)
            while queue and len(running)<limit:
                hint=status.priority()
                i=next_job(queue,status.groups,hint,normalized)
                if i is None: break
                rank,module,batch=queue[i]
                if rank and 'boot' not in status.ready: break
                queue.pop(i)
                print(f'[{status.count}/{status.total}] {ORDER[rank]} {module.__name__}: {len(batch)}',flush=True)
                future=pool.submit(api.convert,package,normalized or source,stage,module,batch,rows)
                running[future]=(batch,time.monotonic())
            waiting=set(running)
            if validator is not None and not normalized: waiting.add(validator)
            if not waiting:
                if normalized and not queue: break
                raise RuntimeError('Cannot schedule required installation stage')
            finished,_=wait(waiting,timeout=1,return_when=FIRST_COMPLETED)
            for future in finished:
                if future==validator: continue
                batch,before=running.pop(future)
                future.result()
                # convert already checks names, sizes, hashes and links.
                # Never publish a partial file or announce an incomplete tier.
                api.publish(package,stage,batch,updates,rows)
                missing-=batch
                status.update(missing)
                print(f'Published {len(batch)} verified files in {time.monotonic()-before:.1f}s.',flush=True)



def install(api,package,rows,jobs,source,token):
    source=Path(source).resolve(strict=True)
    if source.suffix.lower() not in ('.chd','.iso') or not source.is_file():
        raise ValueError('Choose a standalone US CHD or ISO.')
    groups=bundles(rows)
    if not groups['boot'] or groups['field']!=set(rows):
        raise ValueError('Manifest does not contain a complete boot profile')
    with api.session(package,rows) as stage, Progress(api,package,token,groups,len(rows)) as status:
        base=api.checked_path(package,'data/Original')
        size=DISC_BYTES if source.suffix.lower()=='.chd' else 0
        def reserve(todo):
            need=size+sum(rows[k]['bytes'] for k in todo)+768*1024**2
            if shutil.disk_usage(package).free<need:
                raise OSError(f'Not enough free space. Allow {need/1024**3:.1f} GiB for setup.')
        existing=base.exists()
        if existing:
            # Never consider an old file ready solely because it exists.
            # Verify/repair boot first, leaving ALL remaining groups gated.
            boot=groups['boot']
            pending,updates=asset_upgrade.inventory(api,package,{k:rows[k] for k in boot})
            todo=api.recover(stage,pending,rows,subset=boot)
        else:
            pending,updates=set(rows),{}
            todo=api.recover(stage,pending,rows)
        reserve(todo)
        mark=marker(api,package)
        if not mark.exists():
            with mark.open('xb') as f:
                f.write(b'Radiata first play 1')
        base.mkdir(parents=True,exist_ok=True)
        if existing:
            if todo:
                api.convert(package,source,stage,SimpleNamespace(__name__='iso_boot'),todo,rows)
            api.publish(package,stage,pending,updates,rows)
            unverified=rows.keys()-boot
            status.update(unverified)
            pending,updates=asset_upgrade.inventory(api,package,{k:rows[k] for k in unverified})
            todo=api.recover(stage,pending,rows)
            reserve(todo)
        resumed=pending-todo
        api.publish(package,stage,resumed,updates,rows)
        pending-=resumed
        status.update(pending)
        schedule(api,package,rows,jobs,source,stage,todo,pending,status,updates)
        if pending:
            raise ValueError('Unfinished conversion: '+min(pending))
        api.verify(base,rows,rows)
        asset_upgrade.record(api,package,rows)
        finish(api,package)
        status.update(pending,verified=True)
        print(f'Installed and verified all {len(rows)} files in {time.monotonic()-status.started:.1f}s.',flush=True)
