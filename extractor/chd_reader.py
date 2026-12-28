"""Bounded read-only access to the normalized sectors of a local CHD.

No files are generated in this mode. The installer still requires a separate
whole-image identity check and exact per-output hashes before completion.
"""
from collections import OrderedDict
from contextlib import contextmanager
from contextvars import ContextVar
from pathlib import Path
import struct
import subprocess
import threading
import weakref

from extract_radiata_resources import DISC_BYTES

_PAGE = 256 * 1024
_MAX_PAGES = 128
_TRANSFER = 4 * 1024 * 1024
_READY = b'RCHD\x01\0\0\0'
_shared = ContextVar('chd_reader', default=None)


def borrowed_reader(path):
    current = _shared.get()
    return current[1] if current is not None and current[0] == path else None


@contextmanager
def share_reader(iso):
    """Share only within a single converter batch, never across installs.

    All Disc instances constructed inside this scope still check the PVD and
    TOC. They borrow the already open, write-locked CHD and its bounded LRU.
    """
    path = Path(iso)
    if path.suffix.lower() != '.chd':
        yield
        return
    path = path.resolve(strict=True)
    if borrowed_reader(path) is not None:
        yield
        return
    reader = ChdReader(path)
    token = _shared.set((path,reader))
    try:
        yield
    finally:
        _shared.reset(token)
        reader.close()


def _helper():
    from native_disc_input import converter
    return converter()


def _close(child):
    # EOF allows clean helper shutdown. Closing stdout first also releases
    # a writer interrupted by the user while transferring a large block.
    try:
        child.stdout.close()
        try:
            child.stdin.close()
        except BrokenPipeError:
            pass
        try:
            child.wait(timeout=3)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
    finally:
        child.stderr.close()


class ChdReader:
    """One private helper and a 32 MiB normalized-page cache per reader."""
    def __init__(self, path):
        # Lazy import avoids an iso_source/native_disc_input import cycle.
        from native_disc_input import _check_chd
        _check_chd(path)
        self._lock = threading.Lock()
        self._pages = OrderedDict()
        self._child = child = subprocess.Popen(
            [str(_helper()), '--read', str(path)], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        self.close = weakref.finalize(self, _close, child)
        try:
            if child.stdout.read(8) != _READY:
                self._failure('Incompatible CHD decoder or unsupported disc')
        except BaseException:
            self.close()
            raise

    def _failure(self, reason):
        # The helper never issues diagnostics on a successful request.
        # Close the request channel first, then collect its single error.
        try:
            self._child.stdin.close()
        except BrokenPipeError:
            pass
        error = self._child.stderr.read(2048).decode('utf-8', 'replace').strip()
        raise ValueError(f'{reason}: {error or "decoder stopped unexpectedly"}')

    def _request(self, at, count):
        try:
            self._child.stdin.write(struct.pack('<QQ', at, count))
            self._child.stdin.flush()
            data = self._child.stdout.read(count)
            if len(data) != count:
                self._failure(f'Truncated CHD read at byte {at}')
            return data
        except BrokenPipeError:
            self._failure(f'CHD decoder disconnected at byte {at}')

    def read(self, at, count):
        if (not isinstance(at, int) or not isinstance(count, int) or at < 0 or
                count < 0 or count > 256*1024**2 or at + count > DISC_BYTES):
            raise ValueError('Invalid normalized CHD range')
        if not count:
            return b''
        with self._lock:
            if not self.close.alive:
                raise ValueError('Closed CHD reader')
            try:
                # Coalesce adjacent misses but don't decompress an already
                # cached page a second time. Cache both indexes and shared
                # resources; release old pages in long sequential reads.
                result = bytearray(count)
                written = 0
                while count:
                    start = at - at % _PAGE
                    page = self._pages.get(start)
                    if page is None:
                        stop = start + _PAGE
                        limit = min(start + _TRANSFER, at + count)
                        while stop < limit and stop not in self._pages:
                            stop += _PAGE
                        block = self._request(start, min(stop, DISC_BYTES)-start)
                        for delta in range(0,len(block),_PAGE):
                            self._pages[start+delta] = block[delta:delta+_PAGE]
                            if len(self._pages) > _MAX_PAGES:
                                self._pages.popitem(last=False)
                        page = self._pages[start]
                    else:
                        self._pages.move_to_end(start)
                    skip = at-start
                    size = min(count, len(page)-skip)
                    result[written:written+size] = page[skip:skip+size]
                    written += size
                    count -= size
                    at += size
                return bytes(result)
            except BaseException:
                # Never reuse a partially consumed protocol response.
                self.close()
                raise
