#!/usr/bin/env bash
# Builds the game natively for macOS (Apple Silicon): out/build/mac-release/CrimsonSkies, with MoltenVK (Vulkan on Metal)
# and Microsoft's shader compiler beside it. Safe to run again: finished steps are skipped.
#
# Usage: tools/build_mac.sh [your-disc.iso]     (the disc image is needed once, or extract it into assets/ yourself)
# Needs: Xcode or its Command Line Tools, cmake, ninja, git, python3, and the sdk submodule
# Everything lands in git-ignored folders: assets/ (the game), generated/ (its translated code), out/.
set -euo pipefail
ISO=${1:-}
case "$ISO" in ""|/*) ;; *) ISO=$PWD/$ISO ;; esac
cd "$(dirname "$0")/.."
ROOT=$PWD
DEPS=$ROOT/out/deps
B=$ROOT/out/build/mac-release
DXC_TAG=v1.8.2505.1   # the release cmake/XbeRecomp.cmake and cmake/XbeRecomp-linux.cmake pin
MVK_TAG=v1.4.2
MVK_SHA=f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e

[ "$(uname -sm)" = "Darwin arm64" ] || { echo "this script is for Apple Silicon Macs" >&2; exit 1; }
for t in cmake ninja git python3 clang++ curl; do command -v $t >/dev/null || { echo "$t not found" >&2; exit 1; }; done
[ -f sdk/cmake/XbeRecomp-linux.cmake ] || git submodule update --init --recursive
mkdir -p "$DEPS"

if [ ! -f assets/default.xbe ]; then
    [ -n "$ISO" ] || { echo "no assets/default.xbe: give your disc image, tools/build_mac.sh <game.iso>" >&2; exit 1; }
    [ ! -e assets ] || { echo "assets/ is there without default.xbe: move it away first" >&2; exit 1; }
    # under another name until it is whole, so a run cut short is not taken for finished
    python3 -I tools/extract_xiso.py "$ISO" out/assets.partial
    mv out/assets.partial assets
fi

# Microsoft publishes no macOS build of the shader compiler: made from its source (about 2 minutes)
if [ ! -f "$DEPS/dxc-build/lib/libdxcompiler.dylib" ]; then
    [ -d "$DEPS/dxc-src/.git" ] || git clone --depth 1 --branch $DXC_TAG \
        https://github.com/microsoft/DirectXShaderCompiler.git "$DEPS/dxc-src"
    git -C "$DEPS/dxc-src" submodule update --init --recursive --depth 1
    # current Apple clang refuses a std:: specialization DXC makes; its sources need no regenerating
    cmake -S "$DEPS/dxc-src" -B "$DEPS/dxc-build" -G Ninja -C "$DEPS/dxc-src/cmake/caches/PredefinedParams.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DHLSL_DISABLE_SOURCE_GENERATION=ON \
        -DSPIRV_BUILD_TESTS=OFF -DLLVM_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF \
        -DCMAKE_C_FLAGS=-w "-DCMAKE_CXX_FLAGS=-w -Wno-invalid-specialization"
    ninja -C "$DEPS/dxc-build" dxcompiler
fi
mkdir -p "$DEPS/dxc"
ln -sfn ../dxc-src/include "$DEPS/dxc/include"
ln -sfn ../dxc-build/lib "$DEPS/dxc/lib"

MVK=$DEPS/moltenvk/MoltenVK/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib
if [ ! -f "$MVK" ]; then
    mkdir -p "$DEPS/moltenvk"
    curl -fL -o "$DEPS/moltenvk/MoltenVK-macos.tar" \
        "https://github.com/KhronosGroup/MoltenVK/releases/download/$MVK_TAG/MoltenVK-macos.tar"
    echo "$MVK_SHA  $DEPS/moltenvk/MoltenVK-macos.tar" | shasum -a 256 -c -
    tar -xf "$DEPS/moltenvk/MoltenVK-macos.tar" -C "$DEPS/moltenvk"
fi

# the recompiler, the game's code through it, then everything
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBE_BUILD_RECOMP=ON -DXBE_RECOMP_ONLY=ON
cmake --build "$B" --target xbe_recomp
# made again when anything it is made from changes; by checksum, as a file put in its place can have an older date
INPUTS=$(find config sdk/xdk assets/default.xbe "$B/xbe_recomp" -type f \( -name '*.toml' -o -name default.xbe -o -name xbe_recomp \) \
    -exec shasum -a 256 {} + | LC_ALL=C sort)
STAMP=generated/game/inputs.sha256   # written last, so a run cut short is not taken for finished
if [ ! -f generated/game/x86_func_mapping.cpp ] || [ "$INPUTS" != "$(cat "$STAMP" 2>/dev/null)" ]; then
    rm -f "$STAMP"
    "$B/xbe_recomp" config/game.toml assets/default.xbe generated/game --xdk sdk/xdk
    printf '%s\n' "$INPUTS" > "$STAMP"
fi
cmake -S . -B "$B" -DXBE_RECOMP_ONLY=OFF "-DXBE_GEN_DIR=$ROOT/generated/game" "-DXBE_FILE=$ROOT/assets/default.xbe" \
    "-DXBE_DXC_ROOT=$DEPS/dxc" -DXBE_DXC_NO_BAKE=ON
cmake --build "$B" --target CrimsonSkies
cp "$MVK" "$DEPS/dxc-build/lib/libdxcompiler.dylib" "$B/"
echo "built: $B/CrimsonSkies"
