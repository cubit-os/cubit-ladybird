#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Set a stripped program's GNU build-id to the SHA-1 of the program itself
(with its build-id's bytes zeroed while hashing), and write the same id into
its separate debug file, so the id names exactly what ships and the debug
file still matches it.

    shipped-build-id.py PROGRAM DEBUG_FILE      (prints the new id)
"""
import hashlib
import struct
import sys
from pathlib import Path

NT_GNU_BUILD_ID = 3


def build_id_location(data):
    """(offset, size) of the build-id bytes in an ELF64 file, from its sections."""
    if data[:4] != b"\x7fELF" or data[4] != 2:
        raise SystemExit("shipped-build-id: not an ELF64 file")
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
    for index in range(shnum):
        base = shoff + index * shentsize
        kind, = struct.unpack_from("<I", data, base + 4)
        offset, size = struct.unpack_from("<QQ", data, base + 0x18)
        if kind != 7:  # SHT_NOTE
            continue
        at, end = offset, offset + size
        while at + 12 <= end:
            namesz, descsz, note = struct.unpack_from("<III", data, at)
            name_at = at + 12
            desc_at = name_at + ((namesz + 3) & ~3)
            if note == NT_GNU_BUILD_ID and data[name_at:name_at + namesz] == b"GNU\x00":
                return desc_at, descsz
            at = desc_at + ((descsz + 3) & ~3)
    raise SystemExit("shipped-build-id: no GNU build-id note")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    program = Path(sys.argv[1])
    data = bytearray(program.read_bytes())
    offset, size = build_id_location(data)
    if size != 20:
        raise SystemExit("shipped-build-id: the build-id is not 20 bytes (sha1)")
    data[offset:offset + size] = bytes(size)
    identity = hashlib.sha1(data).digest()
    data[offset:offset + size] = identity
    program.write_bytes(data)
    debug = Path(sys.argv[2])
    debug_data = bytearray(debug.read_bytes())
    debug_offset, debug_size = build_id_location(debug_data)
    debug_data[debug_offset:debug_offset + debug_size] = identity
    debug.write_bytes(debug_data)
    print(identity.hex())
    return 0


if __name__ == "__main__":
    sys.exit(main())
