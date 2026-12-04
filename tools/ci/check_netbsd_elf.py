#!/usr/bin/env python3
"""Check the native ELF brand using the kernel's bounded PT_NOTE scan."""
import pathlib
import struct
import sys


def native_note(data):
    if len(data) < 64 or data[:7] != b'\x7fELF\x02\x01\x01':
        raise ValueError('expected little-endian ELF64')
    _, typ, machine, _, _, phoff, _, _, _, entsize, count, _, _, _ = struct.unpack_from('<16sHHIQQQIHHHHHH', data)
    if typ not in (2, 3) or machine != 62 or entsize != 56 or phoff + count * entsize > len(data):
        raise ValueError('expected native amd64 executable program headers')
    for i in range(count):
        kind, _, off, _, _, size, _, _ = struct.unpack_from('<IIQQQQQQ', data, phoff + i * entsize)
        if kind != 4 or size > 1024 or off + size > len(data):
            continue
        end = off + size
        while off + 12 <= end:
            namesz, descsz, note = struct.unpack_from('<III', data, off)
            off += 12
            desc = off + ((namesz + 3) & ~3)
            next_note = desc + ((descsz + 3) & ~3)
            if next_note > end:
                break
            if note == 1 and namesz == 7 and descsz == 4 and data[off:off+7] == b'NetBSD\0':
                version, = struct.unpack_from('<I', data, desc)
                if version:
                    return version
            off = next_note
    raise ValueError('no NetBSD identification note in a PT_NOTE of at most 1024 bytes')


if __name__ == '__main__':
    try:
        print(f'NetBSD ELF brand: version {native_note(pathlib.Path(sys.argv[1]).read_bytes())}')
    except (OSError, ValueError, struct.error) as error:
        sys.exit(f'NetBSD ELF check failed: {error}')
