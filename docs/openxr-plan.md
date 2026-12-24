# OpenXR / VR output: plan (draft for approval, 2026-12-15)

Status: **proposal only, no code written.** Origin: issue #23 (request for OpenXR on top of stereo 3D 1.23.0).
Test rig: the maintainer's early Quest 2 over Air Link (works, see memory `openxr-issue-23`). Known caveat: NVIDIA driver 621.47
triggers Meta's "Link may freeze" warning (fix would be a rollback to 591.86 or older; not done, needs the maintainer's OK).

## Where we start (measured by reading the code)

- The renderer already draws the game twice a frame, one off-axis camera per eye, into per-eye colour/depth/effect targets
  (`sdk/runtime/gpu/d3d12.cpp`: `kKeyRightEye`, `DrawStereoFrame`, `ApplyStereo`; shader shift `StereoX` in
  `sdk/runtime/gpu/shaders.cpp`; modes in `sdk/runtime/gpu/stereo.h`). `docs/STEREO_3D.md` describes it.
- `leiasr` is a precedent for an output that hands the two eye images to an outside runtime (`gpu/leiasr.h`), so an XR
  output fits the same slot in `DrawStereoFrame`.
- The game renders with a fixed sheared frustum and the game's own camera. Nothing reads a head pose.

## Levels (Architectural challenge, SOP §4)

1. **Local:** reuse the existing per-eye targets; copy each into an OpenXR swapchain image (GPU copy, no readback).
2. **Subsystem:** show the pair in a headset as a **floating screen** (OpenXR quad layer, one image per eye). Cheap and
   comfortable, because the runtime does the head-relative placement and reprojection.
3. **Architecture:** true VR: head pose drives the in-game camera, projection layer with per-eye FOV, HUD placed in the
   cockpit, controller aiming. Needs the game's view matrix to be steerable, which is the unknown.

## Phases (each ends in something the maintainer can look at; each needs approval to start)

| Phase | What you would see | Scope | Main risk |
|---|---|---|---|
| 0. Survey (no code) | a table in `docs/research.md` | Known-blockers survey: open-source flat-to-VR injectors and other D3D12 OpenXR integrations (licences read from the licence file), Quest Link / Virtual Desktop OpenXR behaviour | none |
| 1. Cinema mode | the game on a big floating screen in the Quest, with real depth per eye, no head control | new setting `stereo_mode = "openxr"`, OpenXR loader loaded at run time (no hard dependency), D3D12 graphics binding (`XR_KHR_D3D12_enable`), one swapchain per eye, copy from the eye targets, frame loop paced by `xrWaitFrame` | frame pacing vs the game's own present; Link freeze bug; per-eye resolution and sharpness |
| 2. Head look | turning your head turns the cockpit camera | read the head pose each frame and feed yaw/pitch into the game's camera/view matrix; reproject if the game's FPS < headset rate | the camera matrix is built by the console game code; may need hand-found hooks and a patch-table entry (never hand-edit generated code) |
| 3. Comfort + controls | HUD at a readable depth, menus on a panel, controller as a pad or aim | reuse HUD depth and anchor work from stereo 3D; map controller buttons to the existing pad path | motion comfort; the maintainer's own tolerance is the test |

Recommended stop points: after phase 1 (already worth releasing as "experimental VR cinema mode"), and again after a
feasibility check of phase 2 before committing to it.

## Constraints and rules that apply

- OpenXR SDK is Apache-2.0: fine to link or load; credit it in `THIRD_PARTY_NOTICES.md`. Load `openxr_loader.dll` at run time
  so the exe still starts without a headset.
- Windows only at first (Quest Link runtime); say so in the READMEs. Settings key + CLI flag + `recomplauncher.json` row in
  the same commit as the code (SOP §6).
- Review: Codex review is mandatory (renderer, timing, over ~150 lines). Fable only if a phase-2 design decision is
  disputed.
- Measurements before claims: log fps (median and 5th percentile), per-eye time and `xrWaitFrame` slack per run, and the
  build identity; test under strain (3D already costs about 2x GPU).
- Content rule: no game data or captures of generated code leave the machine; screenshots of the headset view are fine.
- Launch rules: every test run is announced (how many, how long, hands on or off the controller) and needs the
  maintainer's yes first. Recorded counts below are the caps.

## Proposed first test batch (phase 1, after code review)

1. Boot with `stereo_mode = openxr`, headset linked: counters show frames submitted equals frames drawn (1 run, 2 min, attract
   demo; hands off).
2. Same scene, 2D vs openxr vs `sbs`: fps median and 5th percentile (ABBA, 2 runs each, 2 min).
3. The maintainer's eye test in the headset: mission 1 and the menus (about 10 min, controller theirs).
Stop early if Link freezes twice (then the driver rollback becomes the first question).

## Questions for the maintainer

1. Approve phase 0 (the survey) now? It is reading only.
2. Approve phase 1 as the first build target (floating screen)? Phase 2 stays a separate decision after a feasibility check.
3. Allow rolling the NVIDIA driver back, only if the freeze bug blocks testing? (Not needed to start.)
4. Reply from the requester (headset model and link method) still pending on issue #23.

## Progress log

- 2026-12-15: phase 0 survey done (`docs/openxr-survey.md`), phase 1 design approved (`docs/openxr-phase1-design.md`).
  Phase 1 first cut written and **builds** (not committed, not reviewed, not run): `sdk/runtime/gpu/xr.h`, `xr.cpp`,
  headers in `sdk/runtime/third_party/openxr` (release-1.1.65), mode `openxr` in `stereo.h`/`settings.cpp`, hook in
  `gpu/d3d12.cpp` (`PublishToHeadset`, `ApplyStereo`), keys (Ctrl+F9 recentre), launcher row. `openxr_loader.dll` built from
  the same tag into scratch (`...\scratchpad\openxr-dl\build\src\loader`), copied beside `out\build\release\CrimsonSkies.exe`.
  Requester (toiletduk): Quest 2, Virtual Desktop + SteamVR, wants the plain flat viewpoint, no cockpit view.
- Next, in order: (1) first headset run: 1 run, about 2 min, dev build, settings.toml backed up and `stereo_mode = "openxr"`,
  user wears the headset in Link, check the log (`xr:` lines: runtime, frames, published, submitted) and the doubled-image
  risk on Link; (2) fixes; (3) Codex review loop; (4) test on SteamVR runtime; (5) manifest row, README, THIRD_PARTY_NOTICES,
  loader fetch pinned with SHA-256, VirusTotal on the loader; (6) reply on issue #23.
- Untested guesses to check first: swapchain format B8G8R8A8_UNORM_SRGB copy from UNORM; image state RENDER_TARGET at
  acquire; fence value `fence_value_ + 1`; quad facing/position maths; 16:9 eye views stretched onto the window.

## Progress log, 2026-12-16 (second session)

First headset tests on Quest 2 / Air Link / Meta runtime (8 runs). Phase 1 works: floating screen steady through
intro, menu, mission load and flight; depth 3 looks right.

Found and fixed (all in sdk, uncommitted):
1. Headset stayed black after the game's self-relaunch (every mission / menu change relaunches the exe).
   Cause: old and new process both held an OpenXR session; when the old process exited, Meta gave focus to Dash and the
   new session went FOCUSED -> VISIBLE -> SYNCHRONIZED (state 5->4->3), shouldRender false, zero layers.
   Fix: kernel::Relaunch passes XBE_RELAUNCH_PARENT; app::PreviousInstanceGone() (handover.cpp) gates xr::Create in
   ApplyStereo (xr_pending_); the old process calls xr::StopForExit() (clean RequestExitSession/EndSession/Destroy)
   before _Exit, which cut its exit from ~14 s to <1 s.
2. Empty frames from "newest picture finished?" check chasing a moving fence: now mailbox of 4 sets with seq numbers,
   the headset shows the newest FINISHED set, else re-submits the released swapchain images (never empty, never waits).
3. VR depth: new setting xr_separation (default 3; monitor default 25 is far too strong); Ctrl+F1/F2/F8, launcher row,
   manifest row and README row use the output in use.
Reviews: Fable and Codex consulted twice (agreed with the diagnoses); the final code has NOT had the Codex diff review yet.

Open: Codex review of the final diff; test on SteamVR runtime; second relaunch test (quit to menu) not seen in logs;
head-driven camera (Phase 2) is a separate decision; docs/STEREO_3D.md, THIRD_PARTY_NOTICES, loader fetch with SHA-256 and
bundling in the release, VirusTotal check; xr.cpp stats line is LOGR (fine); nothing committed.

## Progress log, 2026-12-16 (phase 2, head look; branch `openxr-phase2-headlook`, nothing committed)

Design: `docs/openxr-phase2-design.md` (approved). Built in a worktree; prototype behind `xr_head_look` (off by default).
Done and checked:
- 2D fake head sweeps (`CS_FAKE_HEAD_SWEEP`, `CS_FAKE_FOV`, `CS_FAKE_LEVEL`, trigger file `fakehead.go`): camera turns correctly at every angle; the game's own view box follows (it is built in camera space from the same matrix), no extra culling work needed.
- Field of view read from the game camera: 60 degrees vertical at 4:3 (tangents 0.7698 x 0.5774), used for the layer's fov.
- In the Quest 2 (Air Link, Meta): head turning left/right/180 correct; menus and pause on the floating screen (flight is detected with the sway hook); sway forced off in VR.
Open: DOUBLE VISION in flight (near and far, fixed by closing one eye); not shear sign, eye swap or zero depth. Candidates (Fable + Codex, independent): per-eye orientation, vertical/roll mismatch, temporal doubling (60 Hz on 72), HUD/reticle fixation, runtime layer handling.
Next headset run (short, seated, with stop word): read the log line `xr: eye orientations differ by ..`; F5 cycles tests (1, 0, -1, identical picture in both eyes); ideally a calibration grid sent to both swapchains.
Review: Codex (high findings fixed: shown_ publication, tracking fallback, all-or-nothing head state, shear snapshot, placed_ gating, recenter once). Not fixed: leveling singularity in loops (test), flight-state invalidation on pause. Codex must be re-run on the final diff.
Not started: step 2 (HUD on its own layer, markers re-projected), reticle placement (0xEC310 is moved off screen only), comfort vignette, settings rows in launcher/manifest/README, commit.

## Progress log, 2026-12-16 late (double vision SOLVED; step 1 geometry works; step 2 needed)

Cause of the double vision: Meta's PC runtime reports `fovMutable 0` and draws each eye with its OWN off-centre field of view (Quest 2: eye 0 -52/+45 deg, eye 1 -45/+52, up 48, down 50) whatever a layer declares. Pictures made for a shared symmetric view therefore land ~16 degrees apart. Found by a synthetic grid (identical pictures, four declared-fov variants: all double; a grid drawn for each eye's own fov: nearly single, cross showed as an "H" = small left-right offset left).
Fix (built, tested in the headset by the user): the world picture is made for the located per-eye fov. One camera width/height (half tangents averaged over the eyes), plus a per-eye shift in the renderer (`stereo::g_xr_native`, added to the shear for all draws incl. HUD, markers) so each eye's frustum is its own; the layer declares the located fov. Result: single vision in flight, head turning right.
Not settled: how big the world looks. At true angular scale the chase-camera plane fills ~1/3 of the picture (~30 degrees) and looks about 2x too large to the user; the user's visible window is ~+-35 degrees (3.5 grid lines of 10 degrees), the HUD sits at the picture's edges (+-48) and is out of view/too high. Pictures at the 2x test setting (Ctrl+F6, `CS_XR_ZOOM`) look "pixelated" (half the pixels per degree). Likely not a geometry error; it is the HUD (step 2) and camera distance/resolution choices. Test keys (all VR only, Ctrl+): F5 eye tests (1,0,-1, same picture, grid), F6 world size, F10 left-right trim, F9 recentre. Env: CS_XR_TEST (34 = grid cycle, 7 = native grid), CS_XR_ZOOM.
Next: step 2 (HUD on its own layer, in view, size/distance setting), world size/pixel density option, left-right trim question ("H"), remove test modes, Codex loop on the final diff (not repeated since the high fixes), settings rows (launcher, manifest, README), commit sdk first then pointer. Untested: other headsets, SteamVR, inverted flight/loops with level horizon.

## Progress log, 2026-12-17 (step 2: HUD in view; headset-tested by the user)

Design: `docs/openxr-phase2-design.md` (step 2 section; option A "pull the HUD inward in the same picture" approved, B = own layer not built).
Built and tested in the Quest 2 (Air Link, Meta runtime), all behind `xr_head_look`:
- HUD pull-in: fixed-HUD draws scaled about the frame centre (`xr_hud_scale`, default 60; shader y scale `hud[2..3]`); markers, crosshair and the aiming ring stay with the world. User: "HUD readable, size 60 is good; radar and HUD good". Ctrl+PageUp/PageDown.
- Camera pull-back `xr_camera_back` (view translation z += n units, default 12; user: "that distance is about right"). Ctrl+Home/End. The plane "too big" was the game's chase-camera distance at true angular size.
- Picture size `xr_eye_height` (default 1800 -> 3200x1800; was 1080p, which gave ~11 pixels per degree vertically on a near-square fov). User asked for max resolution; 3200x1800 not yet judged for sharpness/fps (60 game fps observed at 2560x1440, 72 headset Hz).
- Special moves (Immelman etc.) no longer drop to the floating screen: flight is now noted from the player's plane update (`Cheats_Plane`), not from the chase-camera sway hook. User: special moves look good.
- Afterburner lens effect hidden in VR (`xr_boost_effect`, default off): a small 2D draw reading a rendered picture is skipped. User: better without. (The one-time log line never showed: LOG_FIRST may not reach the release log; judged by eye.)
- Aiming reticle pulsed big/small and sat off target when small: the ring had no anchor, so it flipped between world and pulled-in HUD. Fable and Codex independently gave the same diagnosis; fix: record the 0xEC310 placement as an anchor (`widescreen.cpp`). User: "reticle is steady now".
Not done: Codex review of this final diff (running 2026-12-17), "H" left-right offset (xr_trim still a test key), step-1 test keys/modes to remove (F5/F6/F10, CS_XR_TEST), in-app launcher rows (manifest and README rows done), HUD on its own layer (option B, only if wanted), HUD looks slightly oval (16:9 picture on a near-square fov; square eye picture would fix it but needs the menu quad and PresentAspect work), SteamVR and other headsets untested, nothing committed.

### 2026-12-17 (late): HUD stays with the plane, sharper HUD textures
- New setting `xr_hud_lock` (off by default; on in the test settings): the fixed HUD is moved to where the plane's forward direction lies in the head-turned picture (`stereo::g_xr_hud`, set in `head_look::Apply`, used in `FillStereoConstants`). Headset test: "all perfect" (HUD and radar stay with the plane, look up at them freely).
- 18 Real-ESRGAN upscaled HUD textures in `textures/replacement` (brackets, reticle): user: "sharper now". Not yet reviewed by Codex: the lock change (small, renderer constants only).
- Still open: Codex pass on the lock change, `xr_trim` (H offset), removing step-1 test keys, in-app launcher rows, commit (only on the user's word).
- HUD lock Codex review: round 1 three findings (behind-the-viewer flip, stale offsets, per-draw atomics); first two fixed, third accepted (same design as native shear). Round 2: no issues. Fixes not re-run in the headset.
- Headset check 2026-12-17: HUD slides out of view when turning far (fixed flip), 3200x1800 picture sharp and smooth.
- Left-right offset (H trim): user judged the played state good; that state is the default (trim 0, never saved), so no setting is needed. Decided 2026-12-17.
- Test keys removed 2026-12-17: Ctrl+F5 (eye test), Ctrl+F6 (world size) and Ctrl+F10 (left-right trim) no longer do anything in VR. Kept: the CS_XR_TEST / CS_XR_ZOOM / CS_FAKE_* environment switches (no key, off unless set, for no-headset tests).
- Launcher screen rows added 2026-12-17 (VR head look, level horizon, HUD stays with plane, HUD size, camera distance, picture sharpness, afterburner effect). Builds; not yet looked at on screen.
- Launcher looked at on screen 2026-12-17 (1440p): rows overlapped with the 7 new ones, so the launcher text now shrinks to fit when rows are many; all rows readable after.
- Launcher: the VR rows moved to their own "VR settings" page (opens from one row under Reset 3D depth; Esc/B or Back returns). Checked on screen at 1440p with the keys.
- Launcher: the cheats are on a "Cheats" page too (same Back / Esc behaviour as the VR page). Checked on screen at 1440p.

### Wrap-up 2026-12-17
Step 2 finished and committed (not pushed). See the memory note openxr-issue-23 and the commits f0468bd..e91e49e. Open: SteamVR/other headsets untested, HUD oval (16:9 picture on a near-square fov), HUD on its own layer (option B) not built, release version bump/notes, merge or PR left to the user.
- 1.24.0 packaged (dist, gitignored), VirusTotal 0/68 exe and 0/58 loader, clean-folder first start 2026-12-17: unzipped, translated the game code, "game is ready" prompt, Start, intro movie plays. Not published yet.

### 2026-12-18: 1.24.1 (issue #23)
- Stutter while turning the head: the camera was built 8-9 times a picture, each with a new pose; the layer was told the last. Latched per picture (sdk xr.cpp). Log line "head samples per picture" (spread 0.00 after). User confirmed by eye on Quest 2.
- Reticle off with the head turned: caller 0xEC310 was narrowed by fit_hud without the 1/k spread (widescreen.cpp, VR only). User confirmed. Flat widescreen not checked.
