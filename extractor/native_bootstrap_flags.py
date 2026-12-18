"""Extract explicit flag assignments from a verified linear new-game prefix.

This is not a guest interpreter. Only the original unconditional zero-distance
jump and a narrow set of sequential bootstrap operations are traversed. Unknown
control flow stops extraction. Unwritten flags stay unknown, never zero-filled.
"""
from dataclasses import dataclass


def require(ok, why):
    if not ok:
        raise ValueError(why)


def uint(value, maximum, why):
    require(type(value) is int and 0 <= value <= maximum, why)
    return value


@dataclass(frozen=True)
class LiteralFlagWrite:
    source_offset: int
    first: int
    width: int
    value: int


def literal_flag_write(row):
    """USA2cc180: expression op0, destination bank0, source bank15."""
    require(row['opcode'] == 0x14 and row['flags'] == 0 and
            len(row['operands']) == 3 and row['operands'][0] == 0xf00,
            'Not an explicit literal flag assignment')
    _, packed, value = row['operands']
    uint(packed, 0xffffff, 'Unsupported flag address modifier')
    uint(value, 0xffffffff, 'Invalid source literal')
    first, width = packed & 65535, (packed >> 16)+1
    # The EE implementation shifts its 32-bit source to the right each time;
    # restrict to whole meaningful words instead of guessing >32-bit behavior.
    require(width <= 32 and first+width <= 8192, 'Flag assignment outside supported range')
    return LiteralFlagWrite(uint(row['byte_offset'], 0xffffffff, 'Invalid source offset'),
                            first, width, value & ((1 << width)-1))


def bootstrap_flag_prefix(commands):
    """Return explicit assignments before the first unresolved operation.

Inventory/equipment/default-actor and the source money assignment are traversed
only to establish sequential reachability. Their game-state effects are not
executed here. This API certifies the returned flag assignment block, not every
later script/effect or an entire game's initialized state.
    """
    require(isinstance(commands, list) and commands, 'Missing bootstrap commands')
    cursor = 12
    writes, traversed = [], []
    for row in commands:
        require(row['byte_offset'] == cursor, 'Noncontiguous bootstrap instruction layout')
        op, flags, words = row['opcode'], row['flags'], row['operands']
        uint(op, 255, 'Invalid opcode'); uint(flags, 255, 'Invalid flags')
        require(isinstance(words, list) and len(words) <= 255, 'Invalid command words')
        for word in words:
            uint(word, 0xffffffff, 'Invalid command word')
        if op == 0x14 and flags == 0 and len(words) == 3 and words[0] == 0xf00:
            writes.append(literal_flag_write(row))
        elif op == 2 and flags == 0 and words == [0]:
            # Source2cdcb0..2cdd20: no predicate; offset0 targets the next word.
            pass
        elif op == 0x15 and flags == 1 and len(words) == 1:
            pass
        elif op == 0x19 and flags == 0 and len(words) == 1:
            pass
        elif op == 0x1a and flags == 2 and len(words) == 1:
            pass
        elif op == 0x14 and flags == 0 and len(words) == 3 and words[:2] == [0xf20, 0x06000000]:
            pass
        elif op == 0x0f and flags == 0 and not words:
            pass
        else:
            return dict(writes=writes, traversed=traversed, boundary=cursor,
                        reason='unresolved-operation-or-control-flow')
        traversed.append(cursor)
        cursor += 4*(len(words)+1)
    return dict(writes=writes, traversed=traversed, boundary=cursor, reason='end-of-input')


def command_defaults_from_writes(flag_bases, writes):
    """Resolve exactly five nibbles; missing bits are an error, not zeros."""
    require(isinstance(flag_bases, (list, tuple)) and len(flag_bases) == 5,
            'Require five command flag bases')
    known = {}
    for write in writes:
        require(isinstance(write, LiteralFlagWrite), 'Need typed literal flag write')
        uint(write.first, 8191, 'Invalid first flag');uint(write.width, 32, 'Invalid flag width')
        require(write.width and write.first+write.width <= 8192, 'Invalid flag range')
        uint(write.value, (1 << write.width)-1, 'Invalid flag value')
        for bit in range(write.width):
            known[write.first+bit] = (write.value >> bit) & 1
    result = []
    for base in flag_bases:
        uint(base, 8188, 'Invalid command flag base')
        if base == 0:
            result.append(255)
            continue
        require(all(base+i in known for i in range(4)), 'Unresolved command default bits')
        value = sum(known[base+i] << i for i in range(4))
        result.append(255 if value == 15 else value)
    return result
