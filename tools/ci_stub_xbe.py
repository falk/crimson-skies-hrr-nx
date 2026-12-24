#!/usr/bin/env python3
"""CI stand-in for the game's executable: a hand-made XBE whose only code is one `ret`, and a recompiler config with
the same [symbols] and [data] names as config/game.toml, every one absent (address 0).

CI has no game disc. Running xbe_recomp on these two files gives a generated folder with the headers the hand-written
host code includes (image_symbols.h, hook_exports.h), so all of that code can be compiled. Nothing here comes from the
game: the header is built from the XBE layout and the names are the ones already in config/game.toml.

Usage: ci_stub.py <config/game.toml> <new output folder>
Writes <out>/assets/stub.xbe and <out>/config/stub.toml.
"""
import os
import re
import struct
import sys

BASE = 0x10000
HEADER = 0x1000
TEXT_VA = BASE + HEADER
RDATA_VA = TEXT_VA + 0x1000
IMAGE = HEADER + 0x2000


def stub_xbe():
    h = bytearray(HEADER)
    h[0:4] = b"XBEH"

    def put(off, val):
        struct.pack_into("<I", h, off, val)

    put(0x104, BASE)
    put(0x108, HEADER)
    put(0x10C, IMAGE)
    put(0x118, BASE + 0x200)                  # certificate (title id at +8, left 0)
    put(0x11C, 2)                             # sections
    put(0x120, BASE + 0x400)                  # section headers
    put(0x128, TEXT_VA ^ 0xA8FC57AB)          # entry, retail key
    put(0x158, RDATA_VA ^ 0x5B6D40B6)         # kernel thunk table (one zero word: no imports)
    names = {".text": 0x600, ".rdata": 0x610}
    for n, off in names.items():
        h[off:off + len(n)] = n.encode()
    for i, (name, flags, va, raw) in enumerate(
            [(".text", 4 | 2, TEXT_VA, HEADER), (".rdata", 2, RDATA_VA, HEADER + 0x1000)]):
        o = 0x400 + i * 56
        for k, v in enumerate((flags, va, 0x1000, raw, 0x1000, BASE + names[name])):
            put(o + 4 * k, v)
    text = bytearray(b"\xCC" * 0x1000)
    text[0] = 0xC3                            # ret
    return bytes(h) + bytes(text) + bytes(0x1000)


def stub_config(game_toml):
    names, section = {"[symbols]": [], "[data]": []}, None
    xdk = None
    for line in open(game_toml, encoding="utf-8"):
        line = line.split("#", 1)[0].strip()
        if line.startswith("["):
            section = line
            continue
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+)$", line)
        if not m:
            continue
        if section in names:
            names[section].append(m.group(1))
        elif section == "[xbe]" and m.group(1) == "xdk":
            xdk = int(m.group(2))
    if not all(names.values()) or xdk is None:
        sys.exit(f"{game_toml}: no [symbols] or [data] names, or no [xbe] xdk")
    out = ["[xbe]", 'path = "assets/stub.xbe"', f"xdk = {xdk}", 'out = "generated"', "partitions = 4",
           'library = "Stub.dll"', 'code_sections = [".text"]']
    for table, found in names.items():
        out += ["", table] + [f"{n} = 0" for n in found]
    return "\n".join(out) + "\n"


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    game_toml, out = sys.argv[1], sys.argv[2]
    os.makedirs(os.path.join(out, "assets"))
    os.makedirs(os.path.join(out, "config"))
    with open(os.path.join(out, "assets", "stub.xbe"), "wb") as f:
        f.write(stub_xbe())
    with open(os.path.join(out, "config", "stub.toml"), "w", encoding="utf-8", newline="\n") as f:
        f.write(stub_config(game_toml))


if __name__ == "__main__":
    main()
