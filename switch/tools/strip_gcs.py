#!/usr/bin/env python3
"""strip_gcs.py ELF: rewrite libgcc's guarded control stack (GCS) instructions, which sit behind a CHKFEAT guard and
never run on the Switch, into plain ones: mrs Xt, gcspr_el0 -> mov Xt, #0 and gcspopm -> nop. Ryujinx translates whole
blocks and stops at the system registers it doesn't know, so without this any C++ throw ends the process there."""
import struct
import sys

path = sys.argv[1]
data = bytearray(open(path, "rb").read())
# section headers (ELF64 little endian): patch only executable PROGBITS sections
shoff, = struct.unpack_from("<Q", data, 0x28)
shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
count = 0
for i in range(shnum):
    _, kind, flags, _, offset, size = struct.unpack_from("<IIQQQQ", data, shoff + i * shentsize)
    if kind != 1 or not flags & 4:
        continue
    for at in range(offset, offset + size - 3, 4):
        word, = struct.unpack_from("<I", data, at)
        if word & ~0x1F == 0xD53B2520:                     # mrs Xt, gcspr_el0
            struct.pack_into("<I", data, at, 0xD2800000 | word & 0x1F)
            count += 1
        elif word & ~0x1F == 0xD52B7720:                   # gcspopm (sys #3, c7, c7, #1, Xt)
            struct.pack_into("<I", data, at, 0xD503201F)
            count += 1
open(path, "wb").write(data)
print(f"strip_gcs: {count} instructions")
