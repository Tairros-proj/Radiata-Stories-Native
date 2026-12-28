"""First-play readiness sets, not alternative asset recipes.

Inputs are validated paths relative to data/Original.  Only the shipped
binding selectors and manifest names determine priorities; no installed
asset, save, scene dump, or user override is a source.  The installer still
routes every output through its ordinary converter and digest check.
"""
import json
import shlex
from pathlib import Path


def _config(names):
    return {'Config/' + name + '.txt' for name in names.split()}


_BOOT = _config('''textures startup-card title-menu media menu-font newgame-menu
                   newgame-textures newgame-flow story-routes''') | {
    'Scenes/Intro/intro.rscene', 'Scripts/Title/title.rscript',
}
_DIALOGUE = _config('dialogue-font dialogue-window-textures')
_SAVES = _config('trainee-fields escort-fields dialogue-font field-flag-textures')


def _story(keys, name):
    """Match StoryBundle. The original opening voices use two case variants."""
    lower = name.lower()
    prefixes = ('config/' + lower + '-', 'dialogue/' + lower + '.', 'audio/music/' + lower + '/',
                'audio/effects/' + lower + '/', 'audio/voice/' + lower + '/')
    result = _DIALOGUE | {path for path in keys if path.lower().startswith(prefixes)}
    result.add('Dialogue/' + ('speakers' if lower == 'opening' else lower + '-speakers') + '.rnames')
    scene = 'Scenes/' + name.capitalize() + '/'
    result.update((scene + 'scene.rscene', scene + 'event.rscript'))
    if lower == 'opening':
        # The playable scene uses cast-motions + banked cues, not the old
        # per-fragment diagnostic paths. Those stay in the final pass.
        result -= _config('opening-motions opening-motion-spans')
        result = {k for k in result if not k.startswith('Audio/Effects/Opening/cue-')}
    return result


def _linked(roots, bindings):
    """Follow the same path references as iso_bindings without decoding a scene."""
    result = set(roots)
    for key in roots & bindings.keys():
        entry = bindings[key]
        kind, rows = entry['type'], entry['refs']
        if kind in ('textures', 'clips'):
            result.update(row[0] for row in rows)
        elif kind == 'graphs':
            result.update(rows)
        elif kind == 'routes':
            result.update(row[-1] for row in rows)
    return result


def _arena(keys):
    # The 500/2 handoff uses the two specific model banks bound by
    # iso_battle_bindings.catalogs, not every version of either fighter.
    arena = _DIALOGUE | _config('map-0388-textures campaign-start attack-vocals')
    arena.update(k for k in keys if k.startswith((
        'Config/combat-', 'Combat/Visuals/map-0388/', 'Combat/Techniques/', 'Combat/Behaviors/',
        'Combat/Stats/', 'Combat/Interface/', 'Combat/Maps/map-0388.', 'Scenes/Locations/map-0388/',
        'Combat/Motions/actor-0001/model-01/', 'Combat/Motions/actor-0003/model-03/',
        'Combat/Effects/actor-', 'Combat/Effects/charge-aura/', 'Combat/Effects/Hits/',
        'Audio/Voice/Combat/actor-0001/', 'Audio/Voice/Combat/actor-0003/',
        'Audio/Effects/Combat/Bank-4000003/', 'Textures/Combat/',
    )))
    # Match iso_battle.swings and iso_battle_speech.catalogs. The common
    # effects and speech used by road encounters belong to a later batch.
    arena.update(f'Combat/Effects/Swings/slash_{style}.rscene' for style in ('thin120','thick90','thick120'))
    arena.update(f'Audio/Effects/Combat/Common/cue-{cue:03}.wav' for cue in (17,54,99,100))
    arena.add('Audio/Music/Combat/track-030.wav')
    return arena


def _castle(keys, bindings):
    # A castle save can be the first thing loaded after the title. Include
    # the shared menu/gear/status catalogs even on saves with an edited party,
    # but not road battles, the academy tutorial or the other field district.
    # The frontend gates F8, challenges and leaving this district separately.
    roots = _SAVES | _config('''resident-challenges roadbattle-hud battle-conditions
        formation formation-textures party-forms party-form-portraits training-icons''')
    roots |= _story(keys, 'postcombat') | _story(keys, 'trainee')
    roots.update(k for k in keys if k.startswith((
        'Config/field-', 'Combat/Gear/', 'Textures/UI/', 'Audio/Voice/Field/',
        'Scenes/Trainee/', 'Audio/Effects/Combat/Common/',
    )))
    return _linked(roots, bindings)


def bundles(keys):
    """Return overlapping readiness sets. The caller deduplicates finished work."""
    keys = set(keys)
    bindings = json.loads(Path(__file__).with_name('iso_bindings.json').read_text(encoding='utf8'))
    boot = _linked(_BOOT, bindings)
    for line in bindings['Config/media.txt']['refs'][1:]:
        kind, _, path = shlex.split(line)
        if kind in ('music', 'effect'):
            boot.add(path)

    # A resume may have all its catalogs already and only be missing a
    # referenced texture or clip. Always walk the binding roots, then filter.
    candidates = keys | bindings.keys()
    opening = _story(candidates, 'opening')
    precombat = _story(candidates, 'precombat')
    # The first arena reuses Jack, Ridley and equipment materials from the
    # precombat atlas. Resolve via its binding rather than filename ranges.
    combat = _arena(keys) | _config('precombat-scene-textures')
    return {
        'boot': boot & keys,
        'opening_movie': {'Movies/opening.pss'} & keys,
        'idle_movie': {'Movies/idle.pss'} & keys,
        'opening': _linked(opening, bindings) & keys,
        'precombat': _linked(precombat, bindings) & keys,
        'combat': _linked(combat, bindings) & keys,
        'saves': _linked(_SAVES, bindings) & keys,
        'castle': _castle(candidates, bindings) & keys,
        'field': keys,
    }
