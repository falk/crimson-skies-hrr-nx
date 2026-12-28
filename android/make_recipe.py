"""assets/recipe.zip: what the app's first start needs to make libgame.so from the player's disc (no generated code, no
game data). usage: python -I make_recipe.py <game repo> <generated code dir> <stripped libmain.so> <zig folder> <out.zip>
The generated code dir only gives the hashes of two headers, which the phone's recompiler must reproduce."""
import hashlib
import pathlib
import sys
import zipfile

game, gen, libmain, zig, out = map(pathlib.Path, sys.argv[1:6])
sdk = game / "sdk"


def sha1(data):
    return hashlib.sha1(data).hexdigest()


files = {}  # name in the zip -> path


def tree(folder, name):
    for f in sorted(folder.rglob("*")):
        if f.is_file() and f.suffix != ".md":
            files[f"{name}/{f.relative_to(folder).as_posix()}"] = f


for h in ("x86_context.h", "x86_ops.h"):
    files[f"runtime/cpu/{h}"] = sdk / "runtime" / "cpu" / h
tree(sdk / "runtime" / "cpu" / "freestanding", "runtime/cpu/freestanding")
tree(sdk / "xdk", "xdk")
# C and C++ libraries for other systems, sanitizers and documentation: the generated code is freestanding
SKIP = {"libc", "libcxx", "libcxxabi", "libtsan", "libunwind", "lldb", "docs", "build-web"}
for d in sorted((zig / "lib").iterdir()):
    if d.name in SKIP:
        continue
    if d.is_dir():
        tree(d, f"zig-lib/{d.name}")
    else:
        files[f"zig-lib/{d.name}"] = d
files["config/game.toml"] = game / "config" / "game.toml"
files["game_library.c"] = sdk / "runtime" / "linux" / "game_library.c"
files["outline_atomics.S"] = game / "android" / "stage2" / "outline_atomics.S"

flags = ("-target aarch64-linux-android -std=c++20 -O2 -fPIC -fno-sanitize=undefined -fdata-sections "
         "-ffunction-sections -funwind-tables -fstack-protector-strong -fsigned-char -ffp-contract=off "
         "-fno-strict-aliasing -nostdinc -nostdinc++ -w -mno-outline-atomics -DNDEBUG -DANDROID -DX86_GAME_CODE "
         "-I$RECIPE/runtime -I$GEN").split() + ["-isystem", "$RECIPE/runtime/cpu/freestanding"]
xdk_id = sha1(b"".join(sha1(p.read_bytes()).encode() for n, p in files.items() if n.startswith("xdk/")))
# whatever can change the library: the app's runtime, the compiler and every file of the recipe. (The app also
# prepares again after any app update: SetupActivity marks a build with the install time)
host_id = sha1(b"".join(sha1(p.read_bytes()).encode() for p in [libmain, zig / "zig", *files.values()]))
recipe = ["# written by android/make_recipe.py for runtime/linux/first_start_linux.cpp", "version android",
          "game_exe libgame.so", "host_id " + host_id, "xdk_id " + xdk_id]
recipe += [f"gen_file_sha1 {n} {sha1((gen / n).read_bytes())}" for n in ("image_symbols.h", "hook_exports.h")]
recipe += ["cflag " + f for f in flags]

with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("recipe.txt", "\n".join(recipe) + "\n")
    for name, path in files.items():
        z.write(path, name)
print(f"recipe.zip: {len(files) + 1} files, {out.stat().st_size >> 20} MB")
