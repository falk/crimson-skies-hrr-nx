# Stereoscopic 3D

The renderer draws the game twice, once for each eye, from two cameras. Nothing is reconstructed from a depth buffer.

## Outputs (`stereo_mode`)

| Value | Output |
|---|---|
| `sbs` | side by side, both eyes squeezed into the frame: 3D TVs, projectors, most AR glasses |
| `sbs_full` | side by side, a whole view in each half: a 32:9 output such as 3840x1080 |
| `ou` | over under, both eyes squeezed into the frame |
| `ou_full` | over under, a whole view in each half |
| `leiasr` | experimental: woven for a glasses-free display by the LeiaSR runtime, which follows your eyes |

For the squeezed and full outputs, set the display to its matching 3D mode.

`leiasr` is experimental: it was written and tested by a contributor on a Samsung Odyssey 3D, and the maintainer has no
Leia display to check it on. It needs the LeiaSR runtime, which comes with the display's own software (Acer SpatialLabs, Samsung Odyssey 3D
Hub), and the game's window on that display. Without the runtime the game says so and stays in 2D. On another display it
shows the left eye's view.
If the display is connected or switched on after the game started, press F11 twice.

## Keys

| Key | |
|---|---|
| F11 | 3D on and off |
| Ctrl+F11 | next output |
| Ctrl+F1 / Ctrl+F2 | separation: less / more depth |
| Ctrl+F3 / Ctrl+F4 | convergence: the distance level with the screen, closer / farther |
| Ctrl+F5 / Ctrl+F6 | HUD depth: at the screen / deeper |
| Ctrl+F7 | swap the eyes |
| Ctrl+F8 | separation, convergence, HUD depth and crosshair depth back to their defaults (also in the launcher: Reset 3D depth) |

F12 in 3D saves the pair of views, for LeiaSR too.

## How it works

- **Cameras.** After the title's vertex program, `StereoX` (`sdk/runtime/gpu/shaders.cpp`) adds
  `separation * (w - convergence)` to clip x: a camera moved sideways with a sheared frustum, so there is no vertical
  parallax and no keystone.
- **Each eye's targets.** Colour, depth and every effect buffer exist once per eye (`kKeyRightEye` in
  `sdk/runtime/gpu/d3d12.cpp`), so effects that read the frame back read their own eye's.
- **Shadows.** A shadow map is drawn from the light, so it is rendered once and both eyes sample it. Its coordinates are
  made from the vertex in the world, before the eye's shift, so a shadow stays on its surface in both eyes.
- **Sky.** What is drawn without a depth buffer gets the parallax of infinity, however near the title models it.
- **Markers.** Target brackets, objective markers and the aim point are 2D. They get the parallax of the point in the
  world they mark (`NoteAnchors` in `src/common/widescreen.cpp`).
- **Crosshair.** The crosshair goes as deep as a marked target under it, otherwise as `stereo_crosshair_depth` says: the
  horizon by default, the screen on a LeiaSR display (its eyes' pictures leak into each other, so a crosshair at the
  horizon is the widest double image of the frame). A VR headset always uses the horizon.
- **LeiaSR light.** The views are woven in linear light (`leiasr_linear_weave`, on by default), which takes the other
  eye's leaked light out and ghosts bright edges less. Off is the look of version 1.23. The log says which at each change.
- **Eyes drawn in runs.** The right eye's draws are recorded into a command list of their own and run after the left
  eye's run of draws, so the targets change a few times a frame instead of twice per draw. The two lists are joined
  before anything those draws use changes: any barrier on the left eye's list, a clear, a copy, a depth copy, a submit,
  Present. The right eye's draw takes the very textures the left eye's bound. `XBE_EYE_RUNS=0` draws the eyes in turn,
  to compare. In a headset the eyes are drawn in turn unless it is `1`: runs are not tested there yet.
- **Convergence.** The nearest distance is measured from the depth buffer on the GPU and read back a few frames later.

3D draws everything in view twice. In Sea Haven, with each eye drawn at 4K on an RTX 5090 and no frame cap, the same
frame runs at 171 fps, against 55 fps with the eyes drawn in turn. With `XBE_PERF=1 XBE_LOG=1` the log shows the
graphics card's time per frame, target binds and eye list joins.
