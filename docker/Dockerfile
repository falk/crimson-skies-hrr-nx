FROM devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282

RUN apt-get update && apt-get install -y --no-install-recommends \
    clang lld g++ cmake ninja-build git bison flex python3 python3-mako ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
ARG JOBS=8
COPY switch/build-uam.sh switch/
COPY switch/deko3d/uam-library.patch switch/deko3d/
RUN bash switch/build-uam.sh -o /opt/uam && rm -rf /opt/uam/src/.git

COPY sdk/ sdk/
COPY switch/tools/CMakeLists.txt switch/tools/recompiler.cmake switch/tools/
RUN cmake -S switch/tools -B /opt/tools -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /opt/tools --target xbe_recomp -j "$JOBS" \
    && mkdir -p assets out/switch

ENV HOME=/tmp UAM=/opt/uam TOML=/opt/tools/_deps/tomlplusplus-src/include
