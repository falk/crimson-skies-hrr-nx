#!/usr/bin/env bash
# Build the toolchain first. Only the offline container can read the game executable.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ ! -f assets/default.xbe ]]; then
    echo "Place your extracted US game in assets/ so assets/default.xbe exists." >&2
    exit 1
fi

jobs=${JOBS:-8}
image=crimson-skies-builder
docker build -t "$image" --build-arg JOBS="$jobs" -f docker/Dockerfile .
mkdir -p out/switch
docker run --rm --network none --user "$(id -u):$(id -g)" -e JOBS="$jobs" -e DEBUG -e PROFILE -e PROF \
    -v "$PWD/assets/default.xbe:/work/assets/default.xbe:ro" \
    -v "$PWD/config:/work/config:ro" -v "$PWD/src:/work/src:ro" \
    -v "$PWD/switch:/work/switch:ro" -v "$PWD/out/switch:/work/out/switch" \
    "$image" bash -ec 'bash switch/recomp.sh && bash switch/build.sh'
