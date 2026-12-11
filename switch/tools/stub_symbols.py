#!/usr/bin/env python3
# image_symbols.h for HOST_ONLY builds: every SYM(name) the runtime uses, from config/game.toml's [symbols] where
# listed, so the host code compiles before the game is recompiled. Not for linking.
import re, sys, pathlib
repo = pathlib.Path(sys.argv[1]); out = pathlib.Path(sys.argv[2])
syms = {}
sec = None
for line in (repo / "config/game.toml").read_text().splitlines():
    line = line.split("#")[0].strip()
    if line.startswith("["): sec = line; continue
    m = re.match(r"(\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)", line)
    if sec == "[symbols]" and m: syms[m.group(1)] = int(m.group(2), 0)
used = set()
for p in list((repo / "sdk/runtime").rglob("*.[ch]*")) + list((repo / "src").rglob("*.cpp")):
    used |= set(re.findall(r"\b(?:SYM|HAS)\((\w+)\)", p.read_text(errors="ignore")))
    used |= set(re.findall(r"\b(?:SYM|HAS)_(\w+)", p.read_text(errors="ignore")))
lines = ['#pragma once', '#define IMAGE_XBE "default.xbe"']
for i, n in enumerate(sorted(used | set(syms))):
    v = syms.get(n, 0)
    lines += [f"#define SYM_{n} {v if v else 0xFFFF0000 + i:08X}", f"#define HAS_{n} {1 if v else 0}"]
out.write_text("\n".join(lines) + "\n")
