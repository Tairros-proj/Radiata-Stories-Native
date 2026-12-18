"""Stable, artist-facing paths, separate from extraction addresses and IDs.

IDs in scene binaries remain unchanged. New content should add a mapping here
or export its own logical paths; runtime loaders never infer archive offsets.
"""
from pathlib import Path
from PIL import Image

_INTRO_PREFIX = 'file-1196/member-0003/decoded-0000/embedded-fis-'
INTRO_NAMES = {
    '00000380': 'Intro/feathers',
    '00003080': 'UI/memory-card-missing',
    '00013780': 'UI/memory-card-space',
    '00024c80': 'UI/broadband-unit-message',
    '00036100': 'Intro/mural-machinery',
    '00046b80': 'Intro/parchment',
    '0004c180': 'Intro/clouds-green',
    '0006da80': 'Intro/clouds-sepia',
    '0008e400': 'Menu/title-options-and-credits',
    '0009f400': 'Intro/mural-history',
    '000aff00': 'Intro/mural-battle',
    '000c0800': 'Effects/feather-glow',
    '000c7200': 'Effects/light-particles',
    '000ccd80': 'Intro/stone-and-foliage',
    '000de100': 'Intro/city-panorama',
    '000fec00': 'Intro/dragon-silhouette',
    '00107200': 'Intro/figure-runes',
    '0010fc80': 'UI/controller-message',
    '00120300': 'UI/display-options',
    '00141380': 'UI/display-confirmation',
    '00155600': 'Effects/light-shafts',
    '0015ac00': 'Intro/cloud-strips',
    '0015db00': 'Intro/prologue-text',
    '0017e480': 'Intro/character-silhouettes',
    '0018ea80': 'Menu/title-logo',
    '001afb00': 'Menu/title-logo-glow',
    '001d0480': 'Intro/castle-sketch',
    '001d8e00': 'Intro/character-sketches',
    '001e9b00': 'UI/e3-mark',
    '001eef80': 'Intro/rune-text',
}
TEXTURE_PATHS = {_INTRO_PREFIX + k: 'Textures/' + v + '.png' for k, v in INTRO_NAMES.items()}
TEXTURE_PATHS.update({
    'file-0002/decoded-0000/embedded-fis-00187160': 'Textures/Effects/smoke.png',
    'file-0190/decoded-0000': 'Textures/UI/menu-frame-and-icons.png',
    'fragment-00000000e1d18000/member-0001/decoded-0000/embedded-fis-00000300': 'Textures/Effects/particle-atlas.png',
    'startup/square-enix': 'Textures/UI/square-enix.png',
})
EFFECT_NAMES = ('menu-move', 'menu-confirm', 'menu-invalid')


def rgba_to_png(source: Path, destination: Path, width: int, height: int) -> None:
    """Lossless RGB + reversible 129-level authored-alpha expansion for editors."""
    pixels = source.read_bytes()
    if len(pixels) != width * height * 4 or max(pixels[3::4]) > 128:
        raise ValueError('Unexpected authored texture layout: ' + str(source))
    image = Image.frombytes('RGBA', (width, height), pixels)
    image.putalpha(image.getchannel('A').point(lambda a: (a * 255 + 64) // 128))
    destination.parent.mkdir(parents=True, exist_ok=True)
    image.save(destination, format='PNG')


def original_rgba(path: Path) -> bytes:
    with Image.open(path) as image:
        image = image.convert('RGBA')
        image.putalpha(image.getchannel('A').point(lambda a: (a * 128 + 127) // 255))
        return image.tobytes()
