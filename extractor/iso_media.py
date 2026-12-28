"""Rebuild the native media tree from a verified US disc, without a template.

The package catalog supplies logical paths, not rendered samples. Cue numbers
are the game's own identities. Only event renumberings and the two movie
names need explicit mappings. Add another event's voice runs to LINE_RUNS
when a scene combines or skips lines originating in different voice banks.
"""
from __future__ import annotations

import errno
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

from extract_native_pregame import render
from extract_radiata_assets import decompress
from extract_radiata_resources import background_resource_id
from iso_source import Disc
from native_asset_layout import EFFECT_NAMES
from radiata_archive import keyed_slot, member, members, unpack_asset

MOVIES = {"Movies/idle.pss": 13, "Movies/opening.pss": 14}
# Independent track loops and cross-period sustained gates share one
# source sequence, but require separate native playback heads.
AMBIENT_LAYERS = {183: ((0,False),(0,True),1), 223:(0,1), 316:(0,1)}
# Inclusive native clip interval, followed by the first external voice key.
LINE_RUNS = {
    "opening": ((1, 13, 10201001),),
    "opening/event-013": ((1, 12, 10101001),),
    "opening/event-015": ((1, 20, 10103001),),
    "opening/event-017": ((1, 2, 10105001),),
    "precombat": ((1, 10, 10202001),),
    "postcombat": ((1, 2, 10202011), (3, 14, 10203001),
                   (15, 37, 10204001), (38, 48, 10204025)),
    "trainee": ((1, 25, 10301001), (26, 32, 10302001)),
    "meeting": ((1, 54, 10401001),),
    "departure": ((1, 25, 10501001), (26, 36, 10501027), (37, 59, 10502001),
                  (60, 60, 10503002), (61, 61, 10503001), (62, 69, 10503003)),
    "escort": ((1, 25, 20101001), (26, 31, 20102001)),
    "arrival": ((1, 5, 20201001),),
    "gate": ((1, 6, 20301001),),
    "summons": ((1, 8, 30101001), (9, 35, 30201001), (36, 47, 30301001)),
    "helencia": ((1, 8, 30401001), (9, 10, 30402001), (11, 21, 30403001)),
    "elfborder": ((1, 26, 30501001),),
}
# Resource ID -> external Kods descriptor slot in file 5.
DESCRIPTORS = {176: 29, 177: 28, 178: 27, 179: 26, 180: 30, 188: 31}

# These common sequences are stopped by a motion or a casting-state exit.
# Preserve both tracks of the chant and all three of the spray, including
# their different sample periods. The runtime can stop an interrupted cast
# earlier; the conversion boundary is not a gameplay timer.
# Bubble Frogger's looping spray is started on frame 33 and stopped on
# frame 120. Bound both tracks to the owner's 87-tick playback window.
CAST_LIMIT = {104: 60, 108: 120, 109: 87, 196: 120}


def converter() -> Path:
    """Use the shipped helper or the Release build; no PATH lookup."""
    if getattr(sys, "frozen", False):
        bundled = Path(sys.executable).parent / "bin/radiata_export_media.exe"
        if not bundled.is_file():
            raise FileNotFoundError(f"Missing media decoder: {bundled}. Restore the complete Native package.")
        return bundled.resolve()
    override = os.environ.get("RADIATA_MEDIA_TOOL")
    scripts = Path(__file__).resolve().parent
    candidates = [Path(override)] if override else [
        scripts / "bin/radiata_export_media.exe",
        scripts.parent / "work/native-host-20261101/build/Release/radiata_export_media.exe",
    ]
    for path in candidates:
        if path.is_file():
            return path.resolve()
    raise FileNotFoundError("Music and movie extraction needs radiata_export_media.exe. "
                            "Build that Release target or set RADIATA_MEDIA_TOOL.")


def line_key(group: str, clip: int) -> int:
    for start, end, key in LINE_RUNS.get(group.casefold(), ()):
        if start <= clip <= end:
            return key + clip - start
    raise ValueError(f"No source voice key for {group}, clip {clip}")


def recipe(name: str) -> tuple:
    """Map the package's native relative path to explicit source identities."""
    if name in MOVIES:
        return "movie", MOVIES[name]
    if name == "Audio/Music/title.wav":
        return "music", 64
    if m := re.fullmatch(r"Audio/Music/[\w-]+/track-([0-9]{3})\.wav", name):
        cue = int(m[1])
        # US music table at 0x14673e + cue*4. BGM occupies resources 42..175.
        if 1 <= cue <= 134:
            return "story-music", 41 + cue
    if m := re.fullmatch(r"Audio/Voice/([\w-]+(?:/event-[0-9]+)?)/line-([0-9]+)\.wav", name):
        return "keyed", 180, line_key(m[1], int(m[2])), 0, True
    if m := re.fullmatch(r"Audio/Voice/Field/cue-([0-9]+)\.wav", name):
        return "keyed", 176, int(m[1]), 0, True
    if m := re.fullmatch(r"Audio/Voice/Earth/clip-([0-9]{8})\.wav", name):
        return "keyed", 180, int(m[1]), 0, True
    if m := re.fullmatch(r"Audio/Voice/Combat/actor-([0-9]+)/([a-z]+)-([0-9]+)\.wav", name):
        actor, cue = int(m[1]), int(m[3])
        if m[2] == "cue":
            return "keyed", 177, cue * 10000 + actor, 0, True
        if m[2] == "resident":
            return "keyed", 178, 10000 + actor, cue, False
    for cue, stem in enumerate(EFFECT_NAMES):
        if name == f"Audio/Effects/{stem}.wav":
            return "common", cue
    if m := re.fullmatch(r"Audio/Effects/Combat/Common/cue-([0-9]+)\.wav", name):
        return "common", int(m[1])
    if m := re.fullmatch(r"Audio/Effects/Opening/cue-([0-9]+)\.wav", name):
        return "legacy-opening", int(m[1])
    if m := re.fullmatch(r"Audio/Effects/(Escort|Summons)/bank-(021|454|819)/cue-(183|223|316)-layer-([0-2])\.wav",name):
        bank,cue,layer=map(int,m.groups()[1:])
        if (m[1],bank,cue) not in (('Escort',21,183),('Escort',454,223),('Summons',819,316)) or layer>=len(AMBIENT_LAYERS[cue]):
            raise ValueError('Invalid ambient track')
        return "map",background_resource_id(bank),cue,AMBIENT_LAYERS[cue][layer]
    if m := re.fullmatch(r"Audio/Effects/[\w-]+/[Bb]ank-([0-9]+)/cue-([0-9]+)\.wav", name):
        bank, cue = int(m[1]), int(m[2])
        if bank == 0:
            return "common", cue
        if bank < 1000:
            return "map", background_resource_id(bank), cue
        if 4000000 <= bank < 5000000:
            return "keyed", 179, bank - 4000000, cue, False
        return "keyed", 188, bank, cue, False
    raise ValueError(f"No disc media recipe for {name}")


def common_controls(bank: bytes, cue: int) -> bytes:
    """Skip the final track muted at source (Csm CC8)."""
    tracks_by_cue = {24: 3, 247: 2, 250: 2}
    if cue not in tracks_by_cue:
        return bank
    data = bytearray(bank)
    start = 32 + struct.unpack_from("<I", data, 36 + 4 * cue)[0]
    tracks = data[start + 9]
    if tracks != tracks_by_cue[cue]:
        raise ValueError(f"Unexpected common sequence structure for cue {cue}")
    pos = start + 12 + struct.unpack_from("<I", data, start + 12 + 4 * (tracks - 1))[0]
    if data[pos:pos+4] != bytes([0xb0, 0, 8, 1]):
        raise ValueError(f"Unexpected mute event for cue {cue}")
    data[pos+2:pos+4] = bytes([127, 0])
    return bytes(data)


def wav_bytes(pcm, info: dict) -> bytes:
    """Stereo signed PCM, including any sampler loop used by the scene mixer."""
    payload = pcm.tobytes()
    fmt = b"fmt " + struct.pack("<IHHIIHH", 16, 1, 2, 48000, 192000, 4, 16)
    smpl = b""
    if "loop_start" in info:
        smpl = b"smpl" + struct.pack("<16I", 60, 0, 0, 20833, 60, 0, 0, 0, 1, 0, 0, 0,
                                    info["loop_start"], len(pcm)-1, 0, 0)
    body = b"WAVE" + fmt + smpl + b"data" + struct.pack("<I", len(payload)) + payload
    return b"RIFF" + struct.pack("<I", len(body)) + body


class SoundSource:
    def __init__(self, disc: Disc):
        self.disc = disc
        self.index = disc.resource(5)
        self.common = disc.resource(3)
        self.tables = {}
        # System resource 1 contains a chain of compressed sound modules.
        chain = disc.resource(1)
        for index in range(6):
            if index == 5:
                self.csm, _ = decompress(chain)
                break
            following = struct.unpack_from("<I", chain, 12)[0]
            if chain[:3] not in (b"SLZ", b"SLE") or not 16 <= following < len(chain):
                raise ValueError("Broken sound driver module chain")
            chain = chain[following:]

    def keyed(self, resource: int, key: int) -> bytes:
        # Compute offsets from the external descriptor and validated extent;
        # never load the whole 200 MB story voice archive for a single line.
        if resource not in self.tables:
            table = member(self.index, DESCRIPTORS[resource])
            self.tables[resource] = table, members(range(self.disc.size(resource)), table)
        table, spans = self.tables[resource]
        lo, hi = spans[keyed_slot(table, key)]
        return self.disc.resource(resource, lo, hi - lo)

    def render(self, kind, *args) -> bytes:
        options = dict(banked=True)
        if kind == "keyed":
            resource, key, cue, direct = args
            bank = self.keyed(resource, key)
            options.update(direct=direct, banked=resource != 180)
            if (resource,key,cue,direct)==(180,30201025,0,True):
                # Dormant alternative 502/2 page 24 has both a neutral VSC
                # and an all-zero ADPCM voice. Preserve the original duration.
                from native_lip_assets import decode_voice_markers
                if decode_voice_markers(bank,25506)!=dict(first_tick=0,ends=[0],values=[0]):
                    raise ValueError('Unexpected vocal markers on the silent alternative')
                options['silent_speech']=True
        elif kind == "map":
            resource, cue, *layers = args
            if layers:options.update(layer=layers[0])
            bank = unpack_asset(member(self.disc.resource(resource), 9))
            options.update(controlled=True)
        elif kind == "common":
            cue, = args
            bank = common_controls(self.common, cue)
            options.update(controlled=cue > 2, banked=cue > 2)
            if cue in CAST_LIMIT:
                options.update(stop_tick=CAST_LIMIT[cue])
            if cue == 264:
                # Hunterwolf's call uses program 2312 from the active
                # battle map (69), absent from the common sample bank.
                options.update(linked_bank=unpack_asset(member(self.disc.resource(background_resource_id(69)), 9)))
            elif cue == 187:
                # Track 2 selects program 2179 from the arena, not the
                # common bank. All six supported arenas share this sample.
                options.update(linked_bank=unpack_asset(member(self.disc.resource(background_resource_id(15)), 9)))
            elif cue in (141, 145):
                # The rockfall track requests program 2271. It is loaded by
                # the battle arena, not by the overworld mine or common bank.
                options.update(linked_bank=unpack_asset(member(self.disc.resource(background_resource_id(12)), 9)))
        elif kind == "legacy-opening":
            cue, = args
            bank = self.keyed(188, 500010)
            options.update(retrigger=True)
        else:
            raise ValueError(f"Unknown sound recipe {kind}")
        return wav_bytes(*render(bank, self.csm, cue, **options))


def _deliver(decoded: Path, dest: Path, *, last: bool):
    # Windows rename never replaces an existing target. Only move the last
    # copy: aliases are independent files, never links to each other.
    if last and os.name == "nt":
        try:
            decoded.rename(dest)
            return
        except OSError as error:
            if error.errno != errno.EXDEV and getattr(error, "winerror", None) != 17:
                raise
    # Different volumes, or a platform where rename would allow overwrite.
    with decoded.open("rb") as src, dest.open("xb") as out:
        shutil.copyfileobj(src, out, length=1024 * 1024)


def stream(disc: Disc, scratch: Path, dest: Path, mode: str, resource: int, tool: Path,
           *, aliases=()):
    """Convert one source extent at a time. Use ASCII names inside scratch:
    the release C++ converter predates the launcher's Unicode path support.
    """
    with tempfile.TemporaryDirectory(prefix="media-", dir=scratch) as folder:
        with (Path(folder) / "source.bin").open("xb") as source:
            size = disc.size(resource)
            block = 1024 * 1024
            for pos in range(0, size, block):
                source.write(disc.resource(resource, pos, min(block, size-pos)))
        subprocess.run([str(tool), mode, "source.bin", "decoded.bin"], cwd=folder,
                       check=True, stdout=subprocess.DEVNULL,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        decoded = Path(folder) / "decoded.bin"
        for alias in aliases:
            _deliver(decoded, alias, last=False)
        _deliver(decoded, dest, last=True)


def generate(iso: Path, output: Path, scratch: Path, wanted: set[str]) -> None:
    """Write only the requested files under a caller-owned fresh staging root."""
    # Deduplicate only identical conversion plans, including mode, bank and
    # layer. A title and a story request can use different loop offsets for
    # the same disc resource. Never consult previously installed media.
    requests = {}
    for name in sorted(wanted):
        requests.setdefault(recipe(name), []).append(name)
    if not requests:
        return
    disc = Disc(iso)
    scratch.mkdir(exist_ok=True, parents=True)
    sound = tool = None
    count = 0
    for plan, names in requests.items():
        count += len(names)
        if len(wanted) > 30 and (count % 50 < len(names) or plan[0] in ('movie', 'music', 'story-music')):
            print(f'  Media {count}/{len(wanted)}: {names[0]}', flush=True)
        destinations = [output / name for name in names]
        for dest in destinations:
            dest.parent.mkdir(parents=True, exist_ok=True)
        if plan[0] in ("movie", "music", "story-music"):
            if tool is None:
                tool = converter()
            stream(disc, scratch, destinations[0], *plan, tool, aliases=destinations[1:])
        else:
            if sound is None:
                sound = SoundSource(disc)
            payload = sound.render(*plan)
            for dest in destinations:
                with dest.open("xb") as file:
                    file.write(payload)
