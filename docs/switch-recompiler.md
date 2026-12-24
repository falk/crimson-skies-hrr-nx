# Switch recompiler settings

The builder uses Python 3.11 or newer and the Switch helper from the pinned
XboxXBERecomp revision. The helper generates `out/switch/game.toml` from
`config/game.toml`. It enables call summaries, flag liveness and inlining of
short functions that return a constant, register or single 32-bit load.
With `--host-stack` it also folds displacements into addresses, keeps the
stack as a host pointer and leaves out return addresses that no callee reads.
Calls of the C runtime's `_ftol2` are converted in place. The vendored
`sdk/runtime/cpu/x86_ops.h` carries the macros these options need, so copy them
again when a newer pin changes them.
It also records the native source inputs so a new override forces translation.
Keep the source list in `switch/recomp.sh` complete when adding native code.
The vendored runtime uses its existing REP implementation.

For a local comparison, set `inline_leaf = false` under `[xbe]` in the input
config and rebuild. To disable only the load case, set `inline_load_leaf = false`.
`host_stack`, `elide_return_pc`, `disp_fold` and `inline_ftol` work the same way.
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

### Host stack and return addresses

SDK fb55c73 with `--host-stack` against 824bd8e without it, seconds 47 to 88
after the relaunch (2,420 frames a run). Runs alternated between the builds.

| Session | Before, title busy ms | After, title busy ms |
| --- | ---: | ---: |
| Late prototype, 5 runs each | 5.64 (5.58 to 5.70) | 5.47 (5.32 to 5.68) |
| Final code, 4 runs each | 5.56 (5.46 to 5.64) | 5.44 (5.25 to 5.60) |

That is 2 to 3% less game thread work. Single runs overlap. Every run held
60 FPS and the picture was the same.

### 2 MB guest memory blocks

The same build with `XBE_MEM_BLOCKS=1` and without, four alternating runs each,
over the same seconds. The port now sets it unless `XBE_MEM_BLOCKS` is given;
`XBE_MEM_BLOCKS=0` restores the 1 MB chunks, which mostly land on 4 KB pages.

| Guest memory | Title busy ms |
| --- | ---: |
| 1 MB chunks | 5.41 (5.37 to 5.48) |
| 2 MB blocks | 5.25 (5.09 to 5.32) |

It can cost up to 2 MB more memory for each area the game commits.
