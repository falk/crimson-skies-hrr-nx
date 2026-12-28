#!/bin/sh
# A0: headless ARM64 build of the game with the installed NDK; no downloads (all dependencies are local copies)
set -e
. "$(dirname "$0")/env.sh"
CM=$SDK/cmake/${CS_CMAKE:-4.1.2}/bin
B=${CS_BUILD:-$A/build-app}
"$CM/cmake.exe" -S "$REPO" -B "$B" -DXBE_ANDROID_APP=ON -DXBE_SPLIT_GAME=ON -DXBE_BUILD_RECOMP=ON "-DXBE_GLSLANG_DIR=$A/downloads/glslang-16.6.0/src/glslang-16.6.0" "-DXBE_SPIRV_TOOLS_DIR=$A/downloads/spirv-tools/src/spirv-tools" -G Ninja "-DCMAKE_MAKE_PROGRAM=$CM/ninja.exe" \
  "-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 \
  -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS=-fsigned-char -ffp-contract=off" "-DCMAKE_C_FLAGS=-fsigned-char -ffp-contract=off" "-DXBE_GEN_DIR=$CS_GEN" \
  -DXBE_SHA1=bc4a99ad535a1346aad49de0cb67ecdc8b398ef0 \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS=$CS_DEPS/tomlplusplus-src" "-DFETCHCONTENT_SOURCE_DIR_ZYDIS=$CS_DEPS/zydis-src" "-DFETCHCONTENT_SOURCE_DIR_SDL3=$CS_DEPS/sdl3-src" \
  "-DFETCHCONTENT_SOURCE_DIR_VULKAN_HEADERS=$CS_DEPS/vulkan_headers-src" || exit 1
"$CM/ninja.exe" -C "$B" -j8 -k 0 CrimsonSkies CrimsonSkies_code csbuild csdisc xbe_recomp
