"""assets/licenses.txt: the licence of everything inside the APK, as one text the app shows.
usage: python -I make_licenses.py <game repo> <deps folder (unused since licenses/)> <downloads folder> <out.txt>
Every file must exist: a missing licence stops the build."""
import pathlib
import sys

game, deps, downloads, out = map(pathlib.Path, sys.argv[1:5])
zig = downloads / "zig-0.17.1" / "zig-aarch64-linux-0.17.1"
glslang = downloads / "glslang-16.6.0" / "src" / "glslang-16.6.0"
spirv = downloads / "spirv-tools" / "src" / "spirv-tools"

parts = [
    ("Crimson Skies Recomp (this app)", game / "LICENSE"),
    ("Xbox XBE Recomp: the recompiler and runtime (TGP482; nacholuver1's fork)", game / "sdk" / "LICENSE"),
    ("Credits and third-party notices of the project", game / "THIRD_PARTY_NOTICES.md"),
    ("glslang", glslang / "LICENSE.txt"),
    ("SPIRV-Tools", spirv / "LICENSE"),
    ("SPIRV-Headers", spirv / "external" / "spirv-headers" / "LICENSE"),
    ("Zig (the compiler on the phone)", zig / "LICENSE"),
    ("LLVM, Clang, LLD and libc++ (inside Zig and the app): Apache-2.0 with LLVM exceptions",
     zig / "lib" / "libcxx" / "LICENSE.TXT"),
    ("musl (the C library inside Zig)", zig / "lib" / "libc" / "musl" / "COPYRIGHT"),
]
# every text licenses/MANIFEST.tsv lists for Android (SDL, Zydis, toml++, zlib, ...): one version of them for all releases
for line in (game / "licenses" / "MANIFEST.tsv").read_text(encoding="ascii").splitlines():
    if line and not line.startswith("#"):
        platforms, name, component, _ = line.split("\t")
        if "a" in platforms:
            parts.append((component, game / "licenses" / name))
text = "".join(f"{'=' * 72}\n{title}\n{'=' * 72}\n\n{path.read_text(encoding='utf-8', errors='replace')}\n\n"
               for title, path in parts)
out.write_text(text, encoding="utf-8", newline="\n")
print(f"licenses.txt: {len(parts)} parts, {len(text) >> 10} KB")
