# OpenXR phase 2: head look (design for approval, 2026-12-16)

Status: **step 1 prototype built and partly tested (see openxr-plan.md progress log); design approved 2026-12-16.** Parent: `docs/openxr-plan.md`. Phase 1 (floating screen) stays untouched and is
the fallback; everything here sits behind a new setting `xr_head_look`, OFF by default.

## Goal

Step 1: turning the head turns the view of the world (plane and cockpit stay in the world where the game puts them).
Step 2: the HUD stays in front of the player, pinned, while the world moves behind it.

## What the code showed (read, not yet run)

1. **The renderer cannot take a head rotation.** It makes the second eye by shifting clip x *after* the game's vertex program
   (`StereoX` in `shaders.cpp`, `FillStereoConstants` in `d3d12.cpp`). A rotation in that place would need the projection of
   every draw, and most draws are Xbox vertex programs. So the rotation goes in **where the game builds its camera**, not in
   the renderer.
2. **The game builds its view in one place.** `widescreen.cpp` already hooks the call at `0x2D6DA` (the camera's view matrix
   at camera+0x64, 12 floats: three basis rows and a translation row, scaled per output axis by `0x5DD10`). A second hook just
   after it can multiply that 3x3 (and the translation row) by the head's rotation. Lighting, fog, sky, depth, and the game's
   own world-to-screen for markers (`0x2B660`) then all follow from the one matrix. No generated code is edited: it is a hook
   in `config/game.toml` like the widescreen one.
3. **Culling is the game's, on the CPU.** `view_cull.cpp` (hook on `0x7AEB0`) already widens the box for wide screens. If the
   box is built from the same camera, it turns with the head for free; if not, it must become a much wider box. **Unknown:
   this is the first thing to check** (a fake head, see below, shows it in a minute).
4. **Both eyes share one camera build per frame**, so one head pose per frame feeds both. The eye offset stays the renderer's
   clip shift (`xr_separation`, default 3). It is "game units", not true metres: fine for a cockpit prototype, not exact scale.
5. **Layers.** Phase 1 sends two quad layers. Step 1 sends one **projection layer** (two views) with the head pose the picture
   was rendered for and a field of view that matches the render; Meta's compositor then corrects the small difference between
   that pose and where the head is at display time (that is the "late" part for comfort). Each mailbox set carries its own
   pose and FOV.
6. **The HUD is 2D drawn into the same picture.** Step 2 needs two pictures per eye: world, and HUD. The renderer already
   tells markers (a bracket over a target, found by `AnchorDistance`) from fixed HUD (gauges, crosshair, menus). Markers must
   stay with the world (they are placed by the head-turned view), fixed HUD goes to its own texture and a second layer
   (a quad in front of the plane). Menus and movies: no head look (back to the Phase 1 screen) so they are readable.

## Step 1 plan (smallest proof first)

| # | Piece | Where | Size |
|---|---|---|---|
| a | `xr::HeadPose()`: head rotation for a predicted display time, read on the game thread from the XR session (`xrLocateSpace` on a VIEW space against a LOCAL space), yaw recentre with Ctrl+F9, pose stored per mailbox set | `gpu/xr.cpp/.h` | ~120 lines |
| b | Camera hook after `0x2D6DA`: multiply the view's 3x3 and translation row by the head rotation; widen the field of view to what the headset eye shows (reuse the widescreen x/y scale); identity when off, in split screen, menus or movies | new `src/common/head_look.cpp`, `config/game.toml` | ~100 lines |
| c | Projection layer instead of quads when `xr_head_look` is on; per-eye FOV from the render (including the off-axis shear), pose from the set | `gpu/xr.cpp` | ~120 lines |
| d | Setting, CLI flag, launcher and manifest rows (same commit as the code, SOP §6) | `settings.cpp`, `launcher.cpp`, `recomplauncher.json` | ~40 lines |
| e | Wide culling if (3) needs it | `view_cull.cpp` | ~30 lines |
| f | **Fake head** for testing without a headset: `CS_FAKE_HEAD_YAW/PITCH` environment values (and later keys) feed (a) so the camera hook and the culling can be tested in the plain 2D window, screenshot by screenshot | `xr.cpp` | ~30 lines |

Total about 350-450 lines: over the 150-line mark, so the Codex loop is mandatory, and Fable is worth one consult on this design.

Comfort rules (fixed before testing): the horizon never rolls except with the head (roll comes straight from the head, no game
smoothing); no added acceleration or camera shake from us (the game's own chase-camera sway stays, it is the game's); the pose
is sampled once per camera build and the runtime corrects it at display; a recentre key; head look is off in menus and movies.
If the plane's own banking tilts the whole world (the game's camera rolls with the plane) that is the game's behaviour and the
likeliest cause of discomfort: **first test: roll with the plane vs a level horizon** (a setting to cancel the camera's roll
is possible later, but it changes the feel of flight and needs your say).

## Risks (honest)

- **Culling and billboards:** things outside the game's own view box are never drawn; sprites, smoke and lens flares may be
  built from camera vectors the hook does not touch and look wrong at big angles. Worst case: look sideways and see holes.
- **Field of view:** a flat 1920x1080 picture covers about 100 degrees across; looking further turns into an edge of the picture
  (black/empty). Quest 2 sees about 96 by 90 degrees per eye, so the picture will be a little short of the whole view and the
  sharpness drops when widened (pixels per degree). Likely acceptable for a first proof; raising the render size costs GPU.
- **Latency:** the head pose is sampled on the game thread (60 Hz) and corrected by the runtime; at display the correction is
  rotation-only, so fast head turns show the picture's edge. No fix without rendering at the headset's rate.
- **Relaunch handover** (the game restarts between menu and mission): the session logic from Phase 1 stays; the head recentre
  is lost at each relaunch (recentre key, later maybe carried over).
- **Game side effects** of changing the camera matrix: aiming, targeting, radar or scripted cameras read the same matrix (or its
  inverse). Looking away may move the aim reticle's world target. To be found by play-testing; if aiming breaks the hook has
  to rotate only what is drawn, not what the game logic reads.
- **Step 2 is harder than step 1** (two layers, marker classification, the existing hud/anchor code is tuned for one flat
  picture). I cannot yet say it works; the honest estimate is a day of work after step 1 if markers classify cleanly, more if not.

## Test plan

Each test is announced beforehand (runs, minutes, hands on or off the controller) and needs your yes.

1. **No headset (me, 2D window, 2 runs of ~2 min, hands off):** fake head yaw 0/45/90/180, pitch 0/45: screenshots show whether
   culling lets the world through, whether sky/sun/billboards follow, whether aim/markers survive. Pass: no missing ground or
   buildings at 90 degrees; nothing flips at 180. This decides if (e) is needed.
2. **Headset, step 1 (you, ~10 min, 2 runs):** mission start, level flight, a bank, a roll, looking left/right/behind. You tell me
   comfort, picture edges, doubled or tearing images. Log line each 5 s: poses used, layers submitted, stale-pose age in ms.
3. Phase 1 mode (`xr_head_look = off`) must still give exactly the floating screen: one run after the changes.
4. Step 2 gets its own design note once step 1 passed.

Stop conditions: sickness, culling holes within 60 degrees of straight ahead that (e) cannot fix, or the aim breaking in a way
the hook cannot avoid. Then Phase 1 is released as it is.

## Review

Codex loop on the final diff (renderer, threading, over 150 lines). One Fable consult on the method (is "rotate the camera
matrix in the game" the right place; are the comfort checks enough), before code, if you agree.

## What other projects did (research, 2026-12-16; second-hand, licences read by a helper from the licence files)

Nothing exists for Xbox recomp + OpenXR head look. Closest: Halo CE (OpenCE PR 85, AGPL, ideas only; HaloCEVR, no licence, ideas
only; BotW-BetterVR, MIT, reusable with credit; HookshotVR, GPL, ideas only).
- **Culling:** HaloCEVR writes position/facing/up into the same camera struct the game culls with, per eye; OpenCE culls once with
  a wide FOV from the head centre. Both agree with our plan: the head must go into whatever the game culls with, not only into the
  drawn matrix. Check `0x7AEB0`'s inputs first; if it reads a different camera struct, rotate that too (or widen the box).
- **HUD:** all three redirect the HUD's draws to a separate texture and submit it as a quad layer. Two details to copy: the
  game leaves HUD alpha unusable (OpenCE derives alpha from brightness), and world-anchored markers must be re-projected onto the
  HUD panel (BetterVR `interface_hooks.cpp`: ray to plane), otherwise they drift. This confirms the step-2 split into "markers
  with the world / fixed HUD pinned", and says the marker re-projection is real work.
- **Comfort shipped by others:** recentre key and recentre on session focus; level horizon in vehicles (OpenCE); vignette
  (HookshotVR); menus and cutscenes on a world-fixed quad. Added to our test list: level-horizon option, vignette later.
- **Pitfalls:** games with camera interpolation need care (Halo's Chimera); camera glitches at vehicle/checkpoint transitions
  (watch mission starts and relaunches); Meta's PC runtime misrenders layers in two projects: test on Air Link early (we do) and
  keep the Phase 1 quad mode as the fallback.

# Step 2: the HUD in view (design for approval, 2026-12-16 late)

Status: **for approval.** Behind the existing off-by-default `xr_head_look`; Phase 1 floating screen stays the fallback.

## Evidence (read, not yet run)

- The HUD is 2D drawn into the same picture as the world, as "pretransformed" draws. The renderer already tells them apart
  (`FillStereoConstants`, `HudFit`, `AnchorDistance` in `d3d12.cpp`): fixed HUD, markers (a bracket with a world distance) and
  the crosshair; and it already moves every fixed-HUD draw by a per-draw x scale and offset (`hud` constants, used for wide
  screens, `shaders.cpp` ~928). Y has no such constant yet.
- Meta shows about +-35 degrees of the picture's +-48 to this user, so anything drawn in the outer 25% of the picture is lost.

## Options

| | A. Pull the HUD inward in the same picture | B. HUD on its own layer (a quad in front of the face) |
|---|---|---|
| What | fixed-HUD draws scaled about the picture centre (x and y) by a setting (default 60%); markers and crosshair stay where the world puts them | HUD draws redirected to a second texture per eye, submitted as a quad layer, size and distance settings |
| Size | ~40 lines: one shader constant, one setting | several hundred lines: second render target, alpha repair (the game leaves HUD alpha unusable), re-projecting markers onto the panel, menus, split screen |
| Risk | low; a draw of several pieces (panel + text) all move the same way; a misclassified marker would drift | medium-high; the 'markers must be re-projected' work is real, and the renderer is shared with the 2D modes |
| Gain | HUD readable in view within minutes of testing | HUD fixed in space, sharp at any distance, independent of world pixel density |

My pick: **A first**. If the HUD then looks too blurry or you want it pinned in space, B gets its own design with the evidence.
I will not start B without your yes.

## World size and sharpness (decide with a short test, not by guessing)

The chase-camera plane being ~30 degrees wide is the game's own camera distance, rendered at true angular size. Honest options:
(1) a setting `xr_world_zoom` (what Ctrl+F6 does now; at 2 the world is 2x smaller but half the pixels per degree, so softer);
(2) raise the eye picture size (1920x1080 now, spread over ~100 degrees = ~19 pixels per degree; the Quest 2 panel is ~20), which
costs GPU; (3) a plain camera-distance change in the game (risky, changes flight feel). Plan: promote (1) to a saved setting
(default 1.5) and test 1.0/1.5/2.0 once with the HUD pulled in; (2) only if 1.5 looks pixelated.

The "H" left-right offset: `xr_trim` stays a test key; I will log the located eye positions and the shear so you can set one saved value.

## Test plan

1. No headset: 2D window with `CS_FAKE_FOV=100` shows the pulled-in HUD in screenshots (F12), at 50/60/70%. ~2 runs of 1 min, hands off.
2. Headset, one short run (about 5 minutes, you hold the controller): HUD scale 60 then 50 and 70 by key, zoom 1.0/1.5/2.0. You say what you can read.
3. Phase 1 mode and normal 2D unchanged (HUD scale only applies with head look in flight).

## Settings rows (same commit as the code)

`xr_head_look`, `xr_level_horizon`, `xr_fov` (step 1, still missing) plus `xr_hud_scale`, `xr_world_zoom`: setting, CLI flag,
launcher row, `recomplauncher.json`, README.
