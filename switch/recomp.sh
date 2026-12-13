#!/usr/bin/env bash
# Run inside the builder. Keep generated C++ in the local build cache.
set -euo pipefail
cd "$(dirname "$0")/.."
out=out/switch
gen=$out/generated
mkdir -p "$gen"
sed '/^library *=/d' config/game.toml > "$out/game.toml"
cat switch/settings.toml.in >> "$out/game.toml"

# Reuse the translation only while the executable, configuration and compiler match.
key=$(sha256sum assets/default.xbe "$out/game.toml" "${XBE_RECOMP:-/opt/tools/xbe_recomp}" sdk/xdk/5659/*.toml)
if [[ -f "$gen/x86_func_mapping.cpp" && -f "$out/recomp.key" && "$(<"$out/recomp.key")" == "$key" ]]; then
    exit 0
fi
rm -f "$out/recomp.key"
"${XBE_RECOMP:-/opt/tools/xbe_recomp}" "$out/game.toml" assets/default.xbe "$gen" --xdk sdk/xdk
printf '%s\n' "$key" > "$out/recomp.key"
