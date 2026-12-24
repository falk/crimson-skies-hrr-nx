#!/usr/bin/env bash
# The Linux compile check (.github/workflows/linux.yml runs it; it also runs on a developer's machine): every
# hand-written source of the Linux build compiles, with no game data. The game's generated code is replaced by the
# recompiler's output for a one-instruction stand-in (tools/ci_stub_xbe.py), so nothing is linked into a game program:
# only the object files, the recompiler and the first-start driver. It does not run the game.
#
# Usage: tools/ci_linux.sh [new build folder, default out/build/linux-ci]
# Environment: CC, CXX (clang 16 or newer; default clang, clang++), CS_DXC_ROOT (the unpacked linux_dxc release; headers
# only), CS_CMAKE_ARGS (more arguments for the configure step, e.g. -DFETCHCONTENT_SOURCE_DIR_SDL3=...)
set -euo pipefail
cd "$(dirname "$0")/.."
B=$(realpath -m "${1:-out/build/linux-ci}")
DXC=${CS_DXC_ROOT:-$HOME/tools/dxc-2025_07_14}
[ -f "$DXC/include/dxc/dxcapi.h" ] || { echo "DXC headers not found in $DXC (set CS_DXC_ROOT)" >&2; exit 1; }
[ ! -e "$B/stub" ] || { echo "$B/stub exists: give a new build folder" >&2; exit 1; }
# shellcheck disable=SC2206  # CS_CMAKE_ARGS is meant to split into arguments
args=("-DCMAKE_C_COMPILER=${CC:-clang}" "-DCMAKE_CXX_COMPILER=${CXX:-clang++}" -DXBE_BUILD_RECOMP=ON
      -DXBE_DXC_NO_BAKE=ON "-DXBE_DXC_ROOT=$DXC" ${CS_CMAKE_ARGS:-})

# 1. the recompiler alone, to make the stand-in's generated folder
cmake --preset linux-release -B "$B" "${args[@]}" -DXBE_RECOMP_ONLY=ON
cmake --build "$B" --target xbe_recomp
python3 -I tools/ci_stub_xbe.py config/game.toml "$B/stub"
"$B/xbe_recomp" "$B/stub/config/stub.toml" --xdk sdk/xdk

# 2. everything hand-written
cmake --preset linux-release -B "$B" "${args[@]}" -DXBE_RECOMP_ONLY=OFF \
    "-DXBE_GEN_DIR=$B/stub/generated" "-DXBE_FILE=$B/stub/assets/stub.xbe"
cmake --build "$B" --target CrimsonSkies_host CrimsonSkies_dxc CrimsonSkies_gen CrimsonSkies_start xbe_recomp

# 3. the player download's static files
python3 -c 'import json,sys; json.load(open(sys.argv[1]))' packaging/linux/recomplauncher.json
bash -n tools/make_release_linux.sh
echo "linux compile check: ok"
