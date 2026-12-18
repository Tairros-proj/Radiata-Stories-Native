"""Source386770 action-profile eligibility, not guessed available attacks.

Consumes an already-selected technique table and source-equipped command
defaults. No actor IDs, AI policy, motion schedule, or collision assumptions.
Also exports source support-effect masks used by properties12..15.
"""
import copy


def require(ok, message):
    if not ok:
        raise ValueError(message)


def integer(value, maximum, name):
    require(type(value) is int and 0 <= value <= maximum, 'Invalid ' + name)
    return value


def selection_key(model, weapon_field18):
    integer(model,255,'loaded model');require(model!=0,'Model must have successfully loaded')
    if weapon_field18 is not None:
        integer(weapon_field18,65535,'weapon field18')
    return [0,model if model&1 else model-1,0 if weapon_field18 is None else (weapon_field18>>7)&15]


def progress_defaults(flag_bases, flags):
    """Source3851c0; caller supplies certified flag state, never assumed zero."""
    require(len(flag_bases) == 5 and isinstance(flags, bytes) and len(flags) == 1024,
            'Need five source flag bases and complete8192-bit flag state')
    result = []
    for base in flag_bases:
        integer(base, 8188, 'command flag base')
        value = sum(((flags[(base+i)//8] >> ((base+i) % 8)) & 1) << i for i in range(4)) if base else 15
        result.append(255 if value == 15 else value)
    return result


def action_profile(actions, defaults):
    require(isinstance(defaults, list) and len(defaults) == 5,
            'Unresolved equipped/source-progress command defaults')
    for value in defaults:
        integer(value, 255, 'command default')
    require(isinstance(actions, list) and len(actions) <= 255, 'Invalid available-action table')
    prior = -1
    for action in actions:
        source_id = integer(action['action'], 255, 'source action')
        require(source_id > prior, 'Source available actions must be unique and ordered')
        prior = source_id
        require(len(action['metadata']) == 12, 'Invalid source action metadata')
        for value in action['metadata']:
            integer(value, 255, 'metadata byte')
    categories = [0, 1, None, 2, 3, 3, 4, 5, None, None, 3]
    entries, exclusions = [], []
    cursor = 0
    while cursor < len(actions):
        action = actions[cursor]
        cursor += 1
        source_id, kind = action['action'], action['metadata'][2]
        reason = None
        if kind in (2, 8, 9):
            reason = 'excluded-source-action-type'
        elif source_id != 14 and not 25 <= source_id < 35:
            reason = 'outside-profile-action-range'
        else:
            parameters = action['parameters']
            require(parameters and parameters[0]['parameter_index'] == 0,
                    'Parameter0 fallback is unresolved')
            if source_id != 14:
                pairs = parameters[0]['effect_pairs']
                require(len(pairs) == 4 and all(len(p) == 2 for p in pairs), 'Invalid effects')
                for pair in pairs:
                    for value in pair:
                        integer(value, 0xffffffff, 'effect word')
                if any((pair[0] & 0xfff) == 0x53 for pair in pairs):
                    if cursor < len(actions):
                        exclusions.append(dict(source_action=actions[cursor]['action'],
                                               reason='previous-parameter0-effect53-skips-enumeration'))
                    cursor += 1
                command = source_id % 50 - 25 + (source_id // 50)*10
                # 386a84..386ad0 tests slots 1 onward up to the first
                # terminator. A match jumps *past* allocation/insertion:
                # continuations cannot be chosen as independent openers.
                for value in defaults[1:]:
                    if value == 255:
                        break
                    if command == value:
                        reason = 'continuation-in-command-slots1-through4'
                        break
            if reason is None and (kind >= len(categories) or categories[kind] is None):
                reason = 'source-classifier-rejects-type'
        if reason:
            exclusions.append(dict(source_action=source_id, reason=reason))
            continue
        resolved = -3 if kind in (6, 7) else (-2 if source_id == 14 else source_id % 50 - 25)
        mask=0
        if categories[kind] in (2,5):
            for code,_ in parameters[0]['effect_pairs']:
                code=(code&0xfff)&255
                if code in (0x16,0x17):mask|=1
                elif code==0x13:mask|=0x3fe
                elif 10<=code<19:mask|=1<<(code-9)
        entries.append(dict(action=resolved, category=categories[kind], variant=source_id,
                            restricted_target=action['metadata'][3]==1,support_mask=mask,
                            source_action=source_id, source_action_type=kind))
    counts = [sum(e['category'] == c for e in entries) for c in range(6)]
    a, b = counts[0] > 0, counts[1] > 0 or counts[4] > 0
    availability = (2 if b else 0) if a else (1 if b else 3)
    return dict(format='radiata.native-action-profile.v1', command_defaults=copy.deepcopy(defaults),
                entries=entries, category_counts=counts, property6=availability,
                property7=int(counts[3] > 0), exclusions=exclusions,
                limits=['Selection layers and progress defaults must be resolved before this importer.',
                        'Support-effect metadata does not itself execute support actions.',
                        'No source parameter0 fallback invented; no motion/contact/scheduler execution.'])
