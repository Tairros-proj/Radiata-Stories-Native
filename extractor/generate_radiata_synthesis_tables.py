"""Extract the supported game's numeric codec tables, never playback data."""
import argparse
import struct
from pathlib import Path
from generate_radiata_synthesis import extract


def main():
    p = argparse.ArgumentParser()
    p.add_argument('elf', type=Path)
    p.add_argument('output')
    args = p.parse_args()
    blob = args.elf.read_bytes()
    extract(blob)  # Supported program identity, including all three stages.
    out = ['// Generated from the original numeric tables; not an audio recording.',
           '#pragma once', '#include <array>', '#include <cstdint>',
           'namespace radiata::audio::detail {']
    for name, packets in [
        ('rotationTable', [(0x49514, 0x6c1001f0)]),
        ('dequantTable', [(0x4961c, 0x64800200), (0x49a24, 0x64800280),
                          (0x49e2c, 0x64800300), (0x4a234, 0x64800380)]),
        ('transformTable', [(0x4a644, 0x6c400300), (0x4aa4c, 0x6c400340),
                            (0x4ae54, 0x6c400380), (0x4b25c, 0x6c4003c0)]),
        ('windowTable', [(0x4b674, 0x6c400100), (0x4ba7c, 0x6c400140), (0x4be84, 0x6c080180)])]:
        quads = []
        for offset, command in packets:
            if struct.unpack_from('<I', blob, offset)[0] != command:
                raise ValueError('Unsupported numeric table layout')
            count = command >> 16 & 255
            lanes = 2 if command >> 24 == 0x64 else 4
            for n in range(count):
                values = struct.unpack_from('<'+'I'*lanes, blob, offset+4+n*lanes*4)
                quads.append(values*2 if lanes == 2 else values)
        out.append(f'inline constexpr std::array<std::array<uint32_t,4>,{len(quads)}> {name} = {{{{')
        out.extend('    {{'+','.join(f'0x{x:08x}u' for x in quad)+'}},' for quad in quads)
        out.append('}};')
    out.append('}')
    print('*** Begin Patch\n*** Add File: '+args.output)
    print('\n'.join('+'+line for line in out))
    print('*** End Patch')


if __name__ == '__main__':
    main()
