# Switch recompiler settings

The builder uses Python 3.11 or newer and the Switch helper from the pinned
XboxXBERecomp revision. The helper generates `out/switch/game.toml` from
`config/game.toml`. It enables call summaries, flag liveness and inlining of
short functions that return a constant, register or single 32-bit load.
It also records the native source inputs so a new override forces translation.
Keep the source list in `switch/recomp.sh` complete when adding native code.
The vendored runtime uses its existing REP implementation.

For a local comparison, set `inline_leaf = false` under `[xbe]` in the input
config and rebuild. To disable only the load case, set `inline_load_leaf = false`.
Keep the same sample PGO profile and handheld settings for both builds.

## Switch Lite tutorial check

The scripted tutorial ran at fixed 1280×720 with CPU, GPU and memory clocks
of 1020, 460.8 and 1600 MHz. Each row covers 2,541 frames from the two-second
reports ending between 28 and 69 seconds after the mission relaunch. FPS uses
total frames divided by elapsed time. Times are frame-weighted means in ms.

| Build | FPS | Title busy | GPU | Frames over 17.5 ms | Worst ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 838f6e3 | 60.07 | 5.95 | 8.68 | 0 | 16.90 |
| SDK 92c1f5f | 60.05 | 5.72 | 8.70 | 1 | 22.19 |
| SDK 92c1f5f repeat | 60.04 | 5.79 | 8.70 | 1 | 20.74 |

The compiler inlined 483 call sites. These runs show about 0.2 ms of CPU
headroom at the frame cap. The earlier transition still had spikes, including
a 36.76 ms frame in the repeat. This sample covers only the tutorial.
