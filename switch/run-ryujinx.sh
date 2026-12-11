#!/bin/bash
# run-ryujinx.sh: out/switch/crimsonskies.nro under Ryubing (the Ryujinx fork) on the real desktop (never Xvfb: no GPU
# presentation). The emulated SD card's switch/crimsonskies/game must hold the game (a symlink to the extracted game
# works). The log goes to out/ryujinx/emulator.log.
#   RYUJINX=binary (default ~/.local/share/ryubing-patched/Ryujinx)   SECONDS_MAX=run time (default 300)
#   VSYNC=Custom (default: the guest vsync at 60 Hz on its own clock, so it holds with the screen off; Switch waits for
#   the host display, which GNOME slows to 1 Hz while the screen is blanked)
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
APP=${RYUJINX:-$HOME/.local/share/ryubing-patched/Ryujinx}
SD=${RYUJINX_CONFIG_DIR:-$HOME/.config/Ryujinx}/sdcard/switch/crimsonskies
[ -e "$SD/game/default.xbe" ] || { echo "no $SD/game/default.xbe: put the game there"; exit 1; }
cp "$REPO/out/switch/crimsonskies.nro" "$SD/"
# the full log (a release build logs errors only)
grep -q '^XBE_LOG=' "$SD/env.txt" 2>/dev/null || echo XBE_LOG=1 >> "$SD/env.txt"
mkdir -p "$REPO/out/ryujinx"
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)} DISPLAY=${DISPLAY:-:0}
if [ -z "$XAUTHORITY" ]; then for a in "$XDG_RUNTIME_DIR"/.mutter-Xwaylandauth.*; do [ -f "$a" ] && export XAUTHORITY=$a; done; fi
export SDL_VIDEODRIVER=x11 SDL_VIDEO_DRIVER=x11 LANG=C.UTF-8 DOTNET_EnableAlternateStackCheck=1
if [ -f /usr/share/vulkan/icd.d/nvidia_icd.json ]; then
    export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json __NV_PRIME_RENDER_OFFLOAD=1 __VK_LAYER_NV_optimus=NVIDIA_only
fi
# the title relaunches itself (a new profile, say): with no loader to chain through, the next run here starts it again,
# up to RUNS runs (default 3), the logs emulator.log, emulator-2.log, ...
for ((n = 1; n <= ${RUNS:-3}; n++)); do
    log=$REPO/out/ryujinx/emulator$([ $n = 1 ] || echo -$n).log
    timeout --signal=TERM --kill-after=10 "${SECONDS_MAX:-300}" "$APP" nogui "$SD/crimsonskies.nro" \
        --graphics-backend Vulkan --backend-threading Off --vsync-mode "${VSYNC:-Custom}" --custom-refresh-rate 60 \
        --disable-docked-mode --skip-user-profiles-manager > "$log" 2>&1 || true
    echo "log: $log"
    grep -aq "start it again" "$log" || break
done
