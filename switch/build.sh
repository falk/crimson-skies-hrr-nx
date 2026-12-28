#!/bin/bash
# build.sh: out/switch/crimsonskies.nro, the game for the Switch drawn with deko3d.
#   switch/recomp.sh first (out/switch/generated from assets/default.xbe) and switch/build-uam.sh once (the shader compiler).
# Generated code is compiled with clang, host code with devkitA64's GCC, linked by devkitA64 with libnx, deko3d and UAM.
#   HOST_ONLY=1: compile the host code only (no generated code needed), to check it builds
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
SDK=$REPO/sdk; OUT=$REPO/out/switch; GEN=$OUT/generated
: "${DEVKITPRO:=/opt/devkitpro}"
UAM=${UAM:-$OUT/uam}
[ -f "$UAM/libuam.a" ] || { echo "no $UAM/libuam.a: run switch/build-uam.sh"; exit 1; }
if [ "${HOST_ONLY:-0}" = 1 ]; then
    # just enough of the generated headers for the host code to compile
    GEN=$OUT/stub-gen; mkdir -p "$GEN"; python3 "$REPO/switch/tools/stub_symbols.py" "$REPO" "$GEN/image_symbols.h"
else
    [ -f "$GEN/x86_func_mapping.cpp" ] || { echo "no generated code in $GEN: run switch/recomp.sh"; exit 1; }
fi
mkdir -p "$OUT"
A64=$DEVKITPRO/devkitA64; NX=$DEVKITPRO/libnx; H=$SDK/harness; RT=$SDK/runtime; SW=$REPO/switch/platform; DK=$REPO/switch/deko3d
GCCVER=$("$A64/bin/aarch64-none-elf-gcc" -dumpversion)
TOML=${TOML:-$OUT/tools/_deps/tomlplusplus-src/include}
[ -d "$TOML" ] || { echo "toml++ headers not found: run switch/recomp.sh (or set TOML)"; exit 1; }
JOBS=${JOBS:-$(nproc)}
unset CC CXX AR CFLAGS CXXFLAGS CPPFLAGS LDFLAGS

COMMON="-std=gnu++20 -O2 -g -fno-omit-frame-pointer -fPIE -ffunction-sections -fdata-sections -fno-strict-aliasing -ffp-contract=off -D__SWITCH__ -DNDEBUG"
CLANG="clang++ --target=aarch64-none-elf -mcpu=cortex-a57 $COMMON -O3 -flto=thin -fvisibility=hidden -fno-trapping-math -DX86_X87_FAST_PREC -fdebug-info-for-profiling -fno-math-errno -w -nostdinc++
    -isystem $A64/aarch64-none-elf/include/c++/$GCCVER -isystem $A64/aarch64-none-elf/include/c++/$GCCVER/aarch64-none-elf
    -isystem $A64/aarch64-none-elf/include"
# Set SAMPLE_PROF to an empty string to benchmark without sample PGO.
if [ -z "${SAMPLE_PROF+x}" ] && [ -f "$REPO/switch/game.prof" ]; then SAMPLE_PROF="$REPO/switch/game.prof"; fi
if [ -n "$SAMPLE_PROF" ]; then
    [ -f "$SAMPLE_PROF" ] || { echo "no sample profile $SAMPLE_PROF"; exit 1; }
    CLANG="$CLANG -fprofile-sample-use=$SAMPLE_PROF"
    echo "using sample PGO profile: $SAMPLE_PROF"
fi
GXX="$A64/bin/aarch64-none-elf-g++ -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft $COMMON -O3 -flto=auto -fno-math-errno -fno-trapping-math -fexceptions"
# Only explicit diagnostic builds log to SD. Release builds also ship with
# symbols and may include the runtime sampler, so neither implies profiling.
if [[ ${DEBUG:-0} == 1 ]]; then
    GXX="$GXX -DDEBUG=1 -UNDEBUG"
elif [[ ${PROF:-0} == 1 || ${PROFILE:-0} == 1 ]]; then
    GXX="$GXX -DXBE_PROFILE=1"
fi
HOSTINC="-I$REPO/src/common -I$RT -I$GEN -I$H -I$H/compat -I$SW -I$DK -I$NX/include -I$TOML -DXBE_RAW_VERTICES=1
    -include $H/compat/windows.h -include $SW/compat.h"
UAMINC="-I$UAM/src/source -I$UAM/src/mesa-imported"

# objects go in folders keyed by the compile line and every header, so no stale object survives a change of either
gen_key=$({ printf '%s\n' "$CLANG" "$RT" "$GEN"; [ -n "$SAMPLE_PROF" ] && sha256sum "$SAMPLE_PROF"; find "$RT/cpu" "$GEN" -maxdepth 1 -name '*.h' -type f -print0 | sort -z | xargs -0 sha256sum; } | sha256sum | cut -c1-16)
host_key=$({ printf '%s\n' "$GXX" "$HOSTINC"; find "$RT" "$REPO/src" "$SW" "$DK" "$H" "$GEN" -type f \( -name '*.h' -o -name '*.inc' \) -print0 | sort -z | xargs -0 sha256sum; } | sha256sum | cut -c1-16)
GENOBJ=$OUT/gen-$gen_key; HOST=$OUT/host-$host_key
mkdir -p "$GENOBJ" "$HOST"

# generated code: an object is rebuilt when its partition is newer
if [ "${HOST_ONLY:-0}" != 1 ]; then
    export CLANG RT GEN GENOBJ
    ls "$GEN"/x86_recomp.*.cpp "$GEN"/x86_func_mapping.cpp | xargs -P "$JOBS" -I{} sh -c '
        o="$GENOBJ/$(basename {} .cpp).o"; [ "$o" -nt {} ] && exit 0
        $CLANG -I"$RT" -I"$GEN" -c {} -o "$o.tmp" && mv "$o.tmp" "$o"'
    # merge the 64 ThinLTO bitcode partitions into one optimized native AArch64 relocatable object
    if [ ! -s "$GENOBJ/gen_lto.o" ] || [ -n "$(find "$GENOBJ" -maxdepth 1 -name 'x86_*.o' -newer "$GENOBJ/gen_lto.o" -print -quit)" ]; then
        echo "ThinLTO merge generated partitions..."
        ld.lld -r --lto-O3 --thinlto-jobs="$JOBS" -o "$GENOBJ/gen_lto.o.tmp" "$GENOBJ"/x86_*.o && mv "$GENOBJ/gen_lto.o.tmp" "$GENOBJ/gen_lto.o"
    fi
fi

# host code: the SDK runtime without its Windows and Linux parts (window and settings, input, XAudio2, the PC renderers), the game's
# portable hooks, this folder's platform layer and renderer
SRC="$(ls "$RT"/*/*.cpp | grep -Ev '/runtime/(app|linux)/|/core/input.cpp|/audio/xaudio2.cpp' |
         grep -Ev '/gpu/(backend_common|d3d11|d3d12|leiasr|movies|shader_builds|spirv|texturedumper|vulkan|vulkan_api|xr).cpp')
     $REPO/src/game/hooks.cpp $REPO/src/common/frame_rate.cpp $REPO/src/common/widescreen.cpp $REPO/src/common/feedback.cpp
     $REPO/src/common/view_cull.cpp $REPO/src/common/draw_distance.cpp
     $REPO/src/common/cheats.cpp $REPO/src/common/campaign_hooks.cpp $REPO/src/common/campaign_scenes.cpp $REPO/src/common/fast_math.cpp
     $(ls "$SW"/*.cpp) $(ls "$DK"/*.cpp)"
objs=(); compile_jobs=()
for f in $SRC; do
    o=$HOST/$(echo "${f#/}" | tr / _ | sed 's/\.cpp$/.o/'); objs+=("$o")
    [ -s "$o" ] && [ "$o" -nt "$f" ] && continue
    echo "compile ${f#$REPO/}"
    extra=""; case $f in */shader_cache.cpp) extra=$UAMINC ;; esac
    ( $GXX $HOSTINC $extra -c "$f" -o "$o.tmp" && mv "$o.tmp" "$o" ) &
    compile_jobs+=("$!")
    [ "$(jobs -r | wc -l)" -ge "$JOBS" ] && wait -n
done
fail=0
for j in "${compile_jobs[@]}"; do wait "$j" || fail=1; done
[ $fail = 0 ] || exit 1
[ "${HOST_ONLY:-0}" = 1 ] && { echo "host code compiled"; exit 0; }

"$A64/bin/aarch64-none-elf-g++" -specs="$NX/switch.specs" -g -O3 -flto=auto -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
    -Wl,--gc-sections -Wl,--wrap=__cxa_throw -Wl,--wrap=threadCreate -Wl,--wrap=threadClose -Wl,--wrap=svcSendSyncRequest -Wl,--wrap=dkMemBlockCreate -Wl,-Map,"$OUT/crimsonskies.map" "${objs[@]}" "$GENOBJ/gen_lto.o" "$UAM/libuam.a" \
    -L"$NX/lib" -ldeko3d -lnx -o "$OUT/crimsonskies.elf"
python3 "$REPO/switch/tools/strip_gcs.py" "$OUT/crimsonskies.elf"  # libgcc's unreachable GCS code, which Ryujinx rejects
"$DEVKITPRO/tools/bin/nacptool" --create "Crimson Skies" "Crimson Skies recomp" "0.1" "$OUT/crimsonskies.nacp" >/dev/null
"$DEVKITPRO/tools/bin/elf2nro" "$OUT/crimsonskies.elf" "$OUT/crimsonskies.nro" --nacp="$OUT/crimsonskies.nacp" >/dev/null
echo "built $OUT/crimsonskies.nro"
