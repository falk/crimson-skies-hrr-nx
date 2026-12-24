# OpenXR phase 1: floating-screen mode (design, 2026-12-15)

Status: **design for approval, no code.** Parent: `docs/openxr-plan.md`; leads: `docs/openxr-survey.md` (leads, not facts).

## Goal and non-goals

Show the game on a big world-locked screen in a headset (Quest 2 over Link/Air Link first), with real depth, using the two
eye pictures the stereo 3D renderer already makes. Non-goals: head-driven camera, controller input, HUD redesign (phases 2-3).
Pad, keyboard and mouse keep working on the desktop window as today.

## Design

1. **A new stereo output `openxr`** (value appended to `stereo::Mode`, name in `app/settings.cpp`'s `kStereoModes`).
   It reuses everything under `stereo::g_on`: two cameras, per-eye targets, per-eye UI. Only the last step differs: where
   `DrawStereoFrame` puts the two views in the backbuffer, `openxr` hands them to the headset. The desktop window shows the
   left eye (as `leiasr` does when it has no weaver).
2. **`gpu/xr.h` / `gpu/xr.cpp`**, same shape as `gpu/leiasr.h`: `xr::Output::Create(device, error)` returns null with a
   sentence for the player when there is no runtime, no headset or the call fails; the game stays in 2D and says why.
   - `openxr_loader.dll` is loaded at run time (`LoadLibrary`), the exe starts without it. The Khronos headers are
     vendored under `third_party/openxr` (Apache-2.0, notice in `THIRD_PARTY_NOTICES.md`); the loader DLL ships beside the
     exe, fetched at packaging with a pinned tag and SHA-256.
   - Instance with `XR_KHR_D3D12_enable`; D3D12 adapter from `xrGetD3D12GraphicsRequirementsKHR` (must be the same adapter
     as the game's: compare LUIDs, fail with a message if not). Session on the game's device and **its own command queue**.
   - One swapchain per eye. Format: pick from `xrEnumerateSwapchainFormats`, prefer a UNORM BGRA/RGBA 8-bit one that matches
     our eye targets (gamma checked by looking, see tests). Size: a fixed per-eye size (default 1920x1080, setting later),
     not the window size, so the window's size never changes what the headset gets.
   - Quad layers: two `XrCompositionLayerQuad`, `eyeVisibility` left / right, one per eye image, in a LOCAL space, centre
     2.5 m ahead, 16:9, world-locked (comfort: head movement is reprojected by the runtime, not by us). Settings:
     `xr_screen_size` (width in metres, default 3.2) and `xr_distance`; a key recentres.
3. **Threads and pacing (the main risk, survey finding 4).** `xrWaitFrame` blocks to the headset's rate (72/90 Hz), the game
   runs at 60. So the XR loop (`xrWaitFrame`, `xrBeginFrame`, copy, `xrEndFrame`) lives on its own thread and the render
   thread only **publishes** the newest eye pair into a small mailbox (2 sets of eye textures owned by `xr.cpp`, copied in
   with a fence value). The XR thread, each headset frame, waits that fence on its queue, copies the newest set into the
   acquired swapchain images and submits. A headset frame with no new game frame resubmits the previous pair; the world-locked
   quad stays smooth while the content runs at the game's rate. The render thread never waits on the headset.
4. **Separation follows the screen.** The game's separation is a fraction of picture width at the horizon, so for eyes 63 mm
   apart the right value is about `1000 * 0.063 / screen_width_m` (about 20 for a 3.2 m screen vs the default 25). `openxr`
   mode uses that unless the player changes separation; to be confirmed by eye and by a measured disparity.
5. **Failure handling.** Session lost, headset off, runtime missing: drop the output, show 2D, post a one-line note, never
   crash; the mode can be turned on again with F11 twice (as `leiasr`).

## Files touched (estimate 600-800 lines)

new: `sdk/runtime/gpu/xr.h`, `xr.cpp`, `third_party/openxr/*`. Changed: `gpu/stereo.h` (mode), `gpu/d3d12.cpp`
(`DrawStereoFrame` branch, `ApplyStereo` create/destroy), `app/settings.cpp` (mode name, `xr_*` keys, CLI flags),
`src/common/launcher.cpp` and `recomplauncher.json` (rows, same commit), `stereo_keys.cpp` (recentre key; Ctrl+F11 cycle
includes `openxr` only when a runtime is found), `docs/STEREO_3D.md`, README, `THIRD_PARTY_NOTICES.md`, packaging scripts.
The sdk change is a separate commit in the SDK fork with the pointer bump here (as for the stereo merge).

## Test plan (numbers fixed before the run)

- **Counters first** (per SOP §7): per 5 s, frames drawn, mailbox publishes, XR frames submitted, repeats, copy time, `xrWaitFrame`
  wait, runtime name. Pass: submitted is within 1 of the headset rate x seconds, publishes equal frames drawn, 0 stalls of the
  render thread over 2 minutes.
- Run 1: attract demo, 2 min, `openxr`, hands off the controller. Run 2: same scene `sbs` and 2D for the fps comparison
  (ABBA, 2 runs each, medians and 5th percentile). Fail if `openxr` costs more than 10% fps versus `sbs` at the same eye size.
- **Link-specific check** (survey finding 5): a doubled flat image was seen on Meta's PC software in another recomp; look at
  the quad layout on Link in the first run and log the runtime name.
- Eye test (the maintainer, about 10 min): mission 1 and menus; comfort, sharpness, text readability, gamma, eye swap.
- Stop early if Link freezes twice (then the driver question comes first; the survey suggests 621.47 may already be fixed).
- Review: Codex loop on the final source (renderer, threading, over 150 lines).

## Open questions

1. Is a fixed 1920x1080 per eye sharp enough on a Quest 2 (about 20 pixels per degree at the quad's size is the limit)? First
   look decides; higher sizes cost GPU (3D is about 2x already).
2. D3D12 specifics the survey could not verify (binding struct, queue rules, quad eyeVisibility): confirm from the OpenXR
   spec text during the build, before the first run.
3. The UI overlays (ImGui) are drawn per eye on the full-size view: readable in the headset? Probably too small; may need a scale.
4. Should phase 1 ship as an experimental release on its own (my recommendation) or wait for head look?
