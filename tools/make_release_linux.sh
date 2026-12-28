#!/usr/bin/env bash
# Builds the Linux player download: dist/CrimsonSkiesRecomp-<version>-Linux-x64.tar.gz
#
# Contents (one top folder CrimsonSkiesRecomp-<version>-Linux-x64/): crimsonskies (the first-start driver), xbe_recomp,
# recipe/ (compile and link recipe, runtime objects, headers, config, xdk), recomplauncher.json, LICENSE,
# THIRD_PARTY_NOTICES.txt, README-linux.txt, licenses/. Never game data or generated code: the game's program is built
# on the player's computer at first start. The version is CMakeLists.txt's project(VERSION).
#
# Usage: tools/make_release_linux.sh [--no-build]
# Environment (defaults suit the development WSL, see work notes):
#   CS_CXX / CS_CC      the clang to build with   (default ~/tools/llvm-19.1.7/bin/clang++ and clang, else PATH)
#   CS_GEN_DIR          a folder with the recompiler's output for the retail xbe (only its image_symbols.h and
#                       hook_exports.h are read, for the recipe's hashes; nothing from it is shipped)
#   CS_XBE_FILE         the retail default.xbe (only its SHA-1 is read, to know which releases to accept)
#   CS_DXC_ROOT         an unpacked linux_dxc_2025_07_14 (headers only; not shipped)
#   CS_DEPS_SDL3, CS_DEPS_VULKAN_HEADERS, CS_DEPS_ZYDIS, CS_DEPS_TOMLPLUSPLUS   local source copies of the
#                       FetchContent dependencies (else CMake downloads them)
#   CS_BUILD_DIR        (default out/build/linux-dist)
#   CS_STRICT_GLIBC=0   local test tarball only: allow programs that need a glibc newer than 2.35. The default (1) refuses
#                       them, because the manifest promises 2.35; a 0 run names the archive ...-<version>-dev-Linux-x64
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$(pwd)
NO_BUILD=0
[ "${1:-}" = "--no-build" ] && NO_BUILD=1

VERSION=$(sed -n 's/^project(crimsonskies VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt | head -1)
[ -n "$VERSION" ] || { echo "no project(crimsonskies VERSION x.y.z) in CMakeLists.txt" >&2; exit 1; }
STRICT=${CS_STRICT_GLIBC:-1}
if [ "$STRICT" = 1 ]; then NAME="CrimsonSkiesRecomp-$VERSION-Linux-x64"; else NAME="CrimsonSkiesRecomp-$VERSION-dev-Linux-x64"; fi
BUILD=${CS_BUILD_DIR:-$ROOT/out/build/linux-dist}
DIST=$ROOT/dist
STAGE=$DIST/$NAME
TGZ=$DIST/$NAME.tar.gz

for t in cmake ninja tar sha256sum nm objdump strip; do command -v $t >/dev/null || { echo "$t not found" >&2; exit 1; }; done
CXXBIN=${CS_CXX:-}; CCBIN=${CS_CC:-}
[ -n "$CXXBIN" ] || { [ -x "$HOME/tools/llvm-19.1.7/bin/clang++" ] && CXXBIN=$HOME/tools/llvm-19.1.7/bin/clang++ || CXXBIN=$(command -v clang++); }
[ -n "$CCBIN" ] || { [ -x "$HOME/tools/llvm-19.1.7/bin/clang" ] && CCBIN=$HOME/tools/llvm-19.1.7/bin/clang || CCBIN=$(command -v clang); }
[ -n "$CXXBIN" ] && [ -n "$CCBIN" ] || { echo "clang not found: install clang 16 or newer or set CS_CXX and CS_CC" >&2; exit 1; }

if [ $NO_BUILD = 0 ]; then
    GEN=${CS_GEN_DIR:-$HOME/cs-linux/gen-fresh}
    XBE=${CS_XBE_FILE:-$HOME/cs-linux/work/default.xbe}
    DXC=${CS_DXC_ROOT:-$HOME/tools/dxc-2025_07_14}
    SDLD=${CS_DEPS_SDL3:-$ROOT/out/build/linux-release/_deps/sdl3-src}
    VKD=${CS_DEPS_VULKAN_HEADERS:-$ROOT/out/build/linux-release/_deps/vulkan_headers-src}
    ZYD=${CS_DEPS_ZYDIS:-$HOME/cs-linux/work/deps/zydis-src}
    TOMLD=${CS_DEPS_TOMLPLUSPLUS:-$HOME/cs-linux/work/deps/tomlplusplus-src}
    args=(-DXBE_BUILD_RECOMP=ON -DXBE_DXC_NO_BAKE=ON -DXBE_FIRST_START_TEST_HOOKS=OFF -DCMAKE_BUILD_TYPE=Release
          "-DCMAKE_C_COMPILER=$CCBIN" "-DCMAKE_CXX_COMPILER=$CXXBIN"
          "-DXBE_GEN_DIR=$GEN" "-DXBE_FILE=$XBE" "-DXBE_DXC_ROOT=$DXC")
    [ -d "$SDLD" ] && args+=("-DFETCHCONTENT_SOURCE_DIR_SDL3=$SDLD")
    [ -d "$VKD" ] && args+=("-DFETCHCONTENT_SOURCE_DIR_VULKAN_HEADERS=$VKD")
    [ -d "$ZYD" ] && args+=("-DFETCHCONTENT_SOURCE_DIR_ZYDIS=$ZYD")
    [ -d "$TOMLD" ] && args+=("-DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS=$TOMLD")
    cmake --preset linux-release -B "$BUILD" "${args[@]}"
    cmake --build "$BUILD" --target CrimsonSkies_dist
fi
[ -x "$BUILD/dist/crimsonskies" ] && [ -f "$BUILD/dist/recipe/recipe.txt" ] || { echo "no dist folder in $BUILD (build it first)" >&2; exit 1; }
grep -q "^version $VERSION\$" "$BUILD/dist/recipe/recipe.txt" || { echo "the build's recipe is not version $VERSION: rebuild" >&2; exit 1; }

# ---- assemble: only what is listed here goes in (no recursive copy of the recipe folder)
rm -rf "$STAGE" "$TGZ"
trap '[ -f "$TGZ" ] || rm -rf "$STAGE"' EXIT   # a failed check leaves no half-made folder to be taken for a release
R=$BUILD/dist/recipe
mkdir -p "$STAGE/licenses" "$STAGE/recipe/objs" "$STAGE/recipe/libs" "$STAGE/recipe/config" "$STAGE/recipe/runtime/cpu"
cp "$BUILD/dist/crimsonskies" "$BUILD/dist/xbe_recomp" "$STAGE/"
strip --strip-unneeded "$STAGE/crimsonskies" "$STAGE/xbe_recomp"
cp "$R/recipe.txt" "$STAGE/recipe/"
for o in $(grep '^obj ' "$R/recipe.txt" | cut -d' ' -f2); do   # exactly the objects the recipe names
    [ -f "$R/$o" ] && [ ! -L "$R/$o" ] || { echo "recipe object $o is not a regular file" >&2; exit 1; }
    case "$o" in objs/[0-9][0-9][0-9]-*.cpp.o|objs/[0-9][0-9][0-9]-miniz.c.o) ;; *) echo "unexpected recipe object name $o" >&2; exit 1;; esac
    cp "$R/$o" "$STAGE/recipe/$o"
done
cp "$R/libs/libSDL3.a" "$STAGE/recipe/libs/"
cp "$R/config/game.toml" "$STAGE/recipe/config/"
cp "$R/runtime/cpu/x86_context.h" "$R/runtime/cpu/x86_ops.h" "$STAGE/recipe/runtime/cpu/"
mkdir -p "$STAGE/recipe/runtime/cpu/freestanding" "$STAGE/recipe/xdk"
for h in cmath cstdint cstring limits type_traits; do   # the freestanding headers the generated code includes, by name
    [ -f "$R/runtime/cpu/freestanding/$h" ] && [ ! -L "$R/runtime/cpu/freestanding/$h" ] || { echo "freestanding/$h is missing or not a regular file" >&2; exit 1; }
    cp "$R/runtime/cpu/freestanding/$h" "$STAGE/recipe/runtime/cpu/freestanding/$h"
done
(cd "$R/xdk" && find . -type f \( -name layout.toml -o -name signatures.toml \) -print0) | while IFS= read -r -d '' f; do
    mkdir -p "$STAGE/recipe/xdk/$(dirname "$f")"; cp "$R/xdk/$f" "$STAGE/recipe/xdk/$f"; done
cp packaging/linux/recomplauncher.json packaging/linux/README-linux.txt "$STAGE/"
cp LICENSE "$STAGE/LICENSE"
{ cat THIRD_PARTY_NOTICES.md; cat packaging/linux/NOTICES-linux.md; } > "$STAGE/THIRD_PARTY_NOTICES.txt"
# licence texts: the SDK's two, then every file licenses/MANIFEST.tsv lists for Linux
cp sdk/LICENSE "$STAGE/licenses/xboxxberecomp.txt"
cp sdk/THIRD_PARTY.txt "$STAGE/licenses/xboxxberecomp-third-party.txt"
LICLIST="xboxxberecomp.txt xboxxberecomp-third-party.txt"
while IFS=$'\t' read -r plat file _; do
    case "$plat" in ''|'#'*) continue ;; *l*) ;; *) continue ;; esac
    [ -f "licenses/$file" ] || { echo "licence text missing: licenses/$file" >&2; exit 1; }
    cp "licenses/$file" "$STAGE/licenses/$file"; LICLIST="$LICLIST $file"
done < <(tr -d '\r' < licenses/MANIFEST.tsv)
SDLSRC=$(sed -n 's/^SDL3_SOURCE_DIR:STATIC=//p' "$BUILD/CMakeCache.txt")
[ -f "$SDLSRC/LICENSE.txt" ] && [ "$(tr -d '\r' < "$SDLSRC/LICENSE.txt")" = "$(tr -d '\r' < licenses/sdl3.txt)" ] ||
    { echo "licenses/sdl3.txt differs from the build's SDL3 LICENSE.txt (or it is not found): update licenses/" >&2; exit 1; }

# ---- content check over what will be packed: no game data, no generated code, nothing of the builder's
fail=0
# 1. only regular files and plain folders (no links, devices, fifos)
odd=$(find "$STAGE" ! -type f ! -type d || true)
[ -z "$odd" ] || { echo "CONTENT-CHECK: not a regular file or folder:"; echo "$odd"; fail=1; }
# 2. every file must match the allowlist; anything else (a .bin, an .xbe, a generated header, a stray archive) fails
allowed='^\./(crimsonskies|xbe_recomp|LICENSE|THIRD_PARTY_NOTICES\.txt|README-linux\.txt|recomplauncher\.json|licenses/[a-z0-9.+-]+\.txt|recipe/recipe\.txt|recipe/objs/[0-9]{3}-[A-Za-z0-9_.+-]+\.cpp\.o|recipe/objs/[0-9]{3}-miniz\.c\.o|recipe/libs/libSDL3\.a|recipe/config/game\.toml|recipe/runtime/cpu/(x86_context|x86_ops)\.h|recipe/runtime/cpu/freestanding/(cmath|cstdint|cstring|limits|type_traits)|recipe/xdk/[0-9]+/(layout|signatures)\.toml)$'
stray=$(cd "$STAGE" && find . -type f | grep -vE "$allowed" || true)
[ -z "$stray" ] || { echo "CONTENT-CHECK: files outside the allowlist:"; echo "$stray"; fail=1; }
# 2b. licenses/ holds exactly the files copied above
[ "$(cd "$STAGE/licenses" && find . -type f | sed 's|^\./||' | sort)" = "$(tr ' ' '\n' <<<"$LICLIST" | sort)" ] ||
    { echo "CONTENT-CHECK: licenses/ differs from MANIFEST.tsv's Linux list"; fail=1; }
# 3. denylist on top (names that must never appear, whatever the allowlist says)
bad=$(cd "$STAGE" && find . -type f | grep -E -i '\.(bin|xbe|iso|xiso|bik|xpr|xwb|xsb|wma|dll|exe)$|x86_recomp\.[0-9]|x86_func_mapping|exports\.def|imports\.def|image_symbols|hook_exports|/generated/|default\.xbe|(^|/)gen(/|$)|\.cpp$' || true)
[ -z "$bad" ] || { echo "CONTENT-CHECK: forbidden file names:"; echo "$bad"; fail=1; }
big=$(find "$STAGE" -type f -size +40M || true)
[ -z "$big" ] || { echo "CONTENT-CHECK: unexpectedly large files: $big"; fail=1; }
# 4. symbols, in every object and archive, recursively; an nm error fails the check.
#    Generated code defines X86FuncMappings & co and thousands of __imp__sub_XXXXXXXX functions: none may be defined anywhere.
#    A few hand-written objects (the runtime's library HLE in sdk/runtime/xdk and two game hooks in src/common) define
#    strong sub_XXXXXXXX symbols: they bind an HLE function or a hook to the address of the game function it replaces
#    (some names are built by macros from the address tables the recompiler wrote; the addresses are metadata, not code).
#    That is accepted only for the objects and the exact counts pinned below (a change must be made here on purpose),
#    only when the object's source is a hand-written file in this tree, and only as text symbols. Anything else fails.
ERRF=$(mktemp); trap 'rm -f "$ERRF"; [ -f "$TGZ" ] || rm -rf "$STAGE"' EXIT
declare -A PINNED=( [bink.cpp]=5 [crt_math.cpp]=12 [d3d8.cpp]=120 [dsound.cpp]=108 [xapi.cpp]=9 [xnet.cpp]=36 [draw_distance.cpp]=1 [view_cull.cpp]=1 )
while IFS= read -r -d '' o; do
    # nm's diagnostics (unrecognized member, no symbols) are kept apart and fail the check: nothing is skipped silently.
    # (None occur with the current objects and libSDL3.a; an empty member would have to be proven empty and allowed here.)
    syms=$(nm --defined-only "$o" 2>"$ERRF") || { echo "CONTENT-CHECK: nm failed on $o"; fail=1; continue; }
    [ ! -s "$ERRF" ] || { echo "CONTENT-CHECK: nm reported on $o: $(head -3 "$ERRF")"; fail=1; continue; }
    if grep -qE ' [A-Za-z] (X86FuncMappings|X86Continuations|X86CodeBase|X86CodeEnd|X86EntryPoint)$|__imp__sub_[0-9A-Fa-f]{8}$' <<<"$syms"; then
        echo "CONTENT-CHECK: generated code symbols defined in $o"; fail=1; continue; fi
    subs=$(grep -E ' [A-Za-z] sub_[0-9A-Fa-f]{8}$' <<<"$syms" || true)
    [ -n "$subs" ] || continue
    n=$(wc -l <<<"$subs")
    case "$o" in
        *.cpp.o) src=$(basename "$o" | sed -E 's/^[0-9]{3}-//; s/\.o$//') ;;
        *) echo "CONTENT-CHECK: $o defines $n sub_ symbols but is not a hook object"; fail=1; continue ;;
    esac
    [ "${PINNED[$src]:-}" = "$n" ] || { echo "CONTENT-CHECK: $o defines $n sub_ symbols, the pinned count for $src is ${PINNED[$src]:-none}"; fail=1; continue; }
    grep -qvE ' [Tt] sub_' <<<"$subs" && { echo "CONTENT-CHECK: $o defines sub_ symbols that are not text"; fail=1; }
    files=$(find -L src sdk/runtime -name "$src" -type f 2>/dev/null || true)
    [ -n "$files" ] || { echo "CONTENT-CHECK: no hand-written source $src for $o"; fail=1; continue; }
done < <(find "$STAGE" -type f \( -name '*.o' -o -name '*.a' \) -print0)
# 4b. the test hook of the first-start driver (CS_DXC_URL) must not be in the release program
if grep -qa 'CS_DXC_URL' "$STAGE/crimsonskies"; then echo "CONTENT-CHECK: crimsonskies contains the CS_DXC_URL test hook (XBE_FIRST_START_TEST_HOOKS was on)"; fail=1; fi
# 5. nothing of the builder's
leak=$(grep -rlaF -e "$HOME" "$STAGE" || true)
[ -z "$leak" ] || { echo "CONTENT-CHECK: the builder's home folder ($HOME) appears in:"; echo "$leak"; fail=1; }
for f in crimsonskies xbe_recomp; do file "$STAGE/$f" 2>/dev/null | grep -q 'ELF 64-bit' || { echo "$f is not a 64-bit ELF"; fail=1; }; done
[ $fail = 0 ] || { echo "CONTENT-CHECK: FAILED, nothing packed"; exit 1; }
echo "CONTENT-CHECK: clean ($(cd "$STAGE" && find . -type f | wc -l) files)"

# ---- glibc ceiling of the programs (the objects are linked on the player's machine, against its own libc). The manifest
# promises 2.35, so a program that needs more is refused unless CS_STRICT_GLIBC=0 (a local '-dev' test tarball)
maxg=$(for f in crimsonskies xbe_recomp; do objdump -T "$STAGE/$f" | grep -o 'GLIBC_[0-9.]*' ; done | sed 's/GLIBC_//' | sort -V | tail -1)
echo "glibc needed by the programs: ${maxg:-none} (baseline 2.35)"
if [ -n "$maxg" ] && [ "$(printf '%s\n2.35\n' "$maxg" | sort -V | tail -1)" != "2.35" ]; then
    if [ "$STRICT" = 1 ]; then rm -rf "$STAGE"; echo "needs glibc $maxg > 2.35: build on ubuntu:22.04 (or CS_STRICT_GLIBC=0 for a local test tarball)" >&2; exit 1; fi
    echo "WARNING: needs glibc $maxg, newer than 2.35: this is a local -dev tarball, not for release"
fi

# ---- pack, then check the archive itself
SRC_EPOCH=$(git log -1 --format=%ct 2>/dev/null || date +%s)
(cd "$DIST" && tar --owner=0 --group=0 --numeric-owner --sort=name --mtime="@$SRC_EPOCH" -czf "$TGZ" "$NAME")
listing=$(tar -tzf "$TGZ")
echo "$listing" | grep -E '^/|(^|/)\.\.(/|$)' && { echo "archive has absolute or .. paths" >&2; exit 1; }
tops=$(echo "$listing" | cut -d/ -f1 | sort -u)
[ "$tops" = "$NAME" ] || { echo "archive has more than one top folder: $tops" >&2; exit 1; }
echo "$listing" | grep -q "^$NAME/recomplauncher.json\$" || { echo "recomplauncher.json missing at the top" >&2; exit 1; }
python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$STAGE/recomplauncher.json" || { echo "recomplauncher.json is not valid JSON" >&2; exit 1; }
echo "$(echo "$listing" | wc -l) entries, $(du -h "$TGZ" | cut -f1)"
sha256sum "$TGZ"
