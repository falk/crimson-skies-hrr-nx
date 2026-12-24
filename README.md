# Crimson Skies: High Road to Revenge — native PC recompilation

<a href="https://recomplauncher.com/game/crimson-skies-high-road-to-revenge-repo"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An unofficial native Windows port of **Crimson Skies: High Road to Revenge** (original Xbox, 2003), made by
*static recompilation* with [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp): the game's x86 code is
translated ahead of time into a normal x64 program, with the Xbox kernel, Direct3D 8, DirectSound and input
reimplemented on Windows underneath. No emulator runs at play time.

> **AI-assisted project.** The code, build scripts, debugging and documentation in this repository are written by
> [Claude](https://claude.com/claude-code) (Anthropic's AI, via Claude Code), directed and play-tested by
> [nacholuver1](https://github.com/nacholuver1). Every commit carries a `Co-Authored-By: Claude` trailer. Treat it
> like any community project: read the code, and report problems in Issues.

**This repository contains no game data.** No disc image, no game files, and none of the code translated from the
game's executable: a release translates the game's code on the player's own PC, from their own copy.

**Status: complete.** The campaign runs with sound and saves, at 30 to 240 fps, in true widescreen (16:9 up
to 32:9 ultrawide). Since 1.16.0 the port is feature complete: only bug fixes from here on. Known issue: the main
menu's **Demos** (Microsoft's demo launcher, `cdx.xbe`) is not translated; picking it restarts the game with a note.
[docs/MAINTAINING.md](docs/MAINTAINING.md) is the guide for anyone who works on it later.

## What players say

> "This is like having my childhood back. Amazing."

> "game runs perfectly good... needless to say... a masterpiece"

*Player reports on [RecompLauncher](https://recomplauncher.com/game/crimson-skies-high-road-to-revenge-repo), December 2026.*

## Playing

1. Download the latest `-win64.zip` from [Releases](../../releases) and unzip it anywhere. It is portable.
2. Run `CrimsonSkies.exe`. The launcher opens: on its **Game** row, pick your own **Crimson Skies: High Road to
   Revenge** disc image (original Xbox, USA retail; `.iso`, a whole dump or an xiso) or the extracted game's
   `default.xbe`, wherever it is. (Or put the `.iso` or the extracted files in the `assets` folder.)
   **Xbox Store version (Windows, the Xbox app's "Backward Compatibility" copy):** use the launcher's **Xbox Store
   version** row: it converts that install into `assets\CrimsonSkies.iso` once (4.4 GB, a few minutes, nothing else is
   touched). See [docs/store-import.md](docs/store-import.md).
3. Pick your settings and press **START GAME**.
4. The first start translates the game's code for your PC behind a progress window (a few minutes, about 1
   on an 8-core CPU; once). Later starts take a few seconds.

**To quit,** hold **Ctrl + Alt** for 3 seconds, or **Back + Start** on a controller for 2 seconds, then answer
**Yes** in the "Quit to desktop?" box. **Alt+F4** (any display mode) and a window's close button also quit, without
asking. The game's own menus have no quit option.

**Streaming:** the game restarts itself between the menus and each level (the Xbox rebooted there too), so a stream
of the game window (Discord's **Applications** tab) can stop at a loading screen. Share your whole screen instead
(the **Screens** tab).

Needs Windows 10 or 11, 64-bit, and a Direct3D 12 GPU. The player guide is [release/README.txt](release/README.txt).

### Steam Deck and Linux

**Linux PC, testers wanted:** there is an experimental native Linux build,
[the 1.26.0 Linux test release](https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo/releases/tag/v1.26.0-linux-test2).
It has not been run with a real graphics card or real sound, and flying and missions are untested. Its release notes
say what you need and what to report. It does not support the Steam Deck or SteamOS yet.

**Steam Deck:** use the Windows build, which runs under Proton at a steady 60 fps (it also works on a Linux PC):

1. In Desktop Mode, extract the zip with **Ark** (Extract archive here) and check that `CrimsonSkies.exe` sits
   next to the `assets`, `compiler` and `licenses` folders. Some SteamOS unzip tools flatten the folders.
2. Steam: **Add a Non-Steam Game**, pick `CrimsonSkies.exe`, and in Properties, Compatibility, force Proton
   (Experimental or the newest).
3. In Gaming Mode, start it, pick your game and settings (Fullscreen, 1280x800, 60 fps) and press **START GAME**.
   The first start translates the game's code (several minutes on the Deck, once).

Since 1.9.1 the release carries Microsoft's `d3dcompiler_47.dll` next to the exe, which Proton loads instead of its
own (that one leaves the screen black), so Protontricks and launch options are no longer needed. If shaders still
fail to compile under Wine, the game says so in a message box.

For longer battery life on the Deck: Render resolution 75% with Upscaling FSR 1 and Sharpening 50% looks close to
native at 1280x800 and leaves the GPU more idle.

## Settings

The launcher keeps related options together: **Display**, **Graphics**, **Sharper pictures and text**, **3D and VR**, **Controls**, **Sound and language** and **Cheats** each open their own page (Esc or B goes back). It sets display mode, resolution, render resolution (up to 300%, supersampling above 100%), FXAA, FSR 1 upscaling and sharpening, a 4:3 original aspect,
texture filtering, texture packs, video upscaling, vsync, frame rate, FPS counter, trigger and crash rumble, and audio output. Every choice is saved in
`settings.toml` beside the executable:

| Key | Values |
|---|---|
| `game_fps` | 30 (the original) to 240; 60 by default. The renderer's `fps_cap` is raised to match. |
| `camera_sway` | the camera's turbulence sway in percent, 0 (off) to 100 (the original, default) |
| `draw_distance` | how far ahead the level is drawn, in percent of the original far clip: 100 (default) to 400. Higher shows distant things sooner and costs speed on big levels. |
| `fov` | field of view in percent of the original, 80 to 130 (100 by default). On a widescreen output the 3D view fills the monitor's shape, 16:9 up to 32:9. |
| `fit_hud` | on a widescreen output the HUD and menus keep their 4:3 shape and layout, centered (on by default); off stretches them to the width |
| `show_fps` | FPS counter in the corner; **F2** toggles it in game |
| `cheat_keys` | on by default: in game **F5** health, **F6** ammo, **F7** boost, **F8** planes, **F9** money, **F10** tokens turn each cheat on or off, with a note on screen (for this session; the launcher's rows are the start state) |
| (key) | **F12** saves the picture, without the FPS counter, as a PNG in `screenshots\` beside the exe |
| `stereo_mode` | stereoscopic 3D, each eye rendered from a camera of its own: `off` (default), `sbs` and `ou` (both eyes squeezed side by side or over under in one frame, for 3D TVs and AR glasses), `sbs_full` and `ou_full` (a whole view in each half of the output), `leiasr` (experimental: glasses-free displays with the LeiaSR runtime, Acer SpatialLabs and Samsung Odyssey 3D; written and tested by a contributor on one Samsung display, not tested by the maintainer). **F11** turns it on and off, **Ctrl+F11** goes through the outputs. `openxr` (experimental) shows the two eyes as a screen floating in a VR headset (built for any OpenXR runtime, but tested only on a Meta Quest 2 over Air Link with the Meta runtime; SteamVR and other headsets are untested; needs `openxr_loader.dll` beside the exe and the headset set as the OpenXR runtime); **Ctrl+F9** puts the screen back in front of you, and `xr_screen_width` and `xr_distance` (centimetres) set its size and distance. See [docs/STEREO_3D.md](docs/STEREO_3D.md). In VR the game limits itself to the headset's refresh rate and renders at no more than 100%. If the headset still runs at half rate in heavy scenes (Meta calls this spacewarp), open `OculusDebugTool.exe` (in the Meta Horizon Link folder under `Support\oculus-diagnostics`), set **Asynchronous Spacewarp** to **Disabled**, and leave it open while you play. |
| `stereo_separation` | how far apart the eyes are: the shift of the horizon in each eye, in tenths of a percent of half the picture's width (25 by default). **Ctrl+F1** / **Ctrl+F2** |
| `xr_separation` | the same for the VR headset output (`stereo_mode = "openxr"`), which needs far less: 3 by default. In game **Ctrl+F1** / **Ctrl+F2** change the depth of the output in use, so with the headset on they change this one; the launcher's **3D depth** row does the same. |
| `xr_head_look` | VR headset (experimental): turning your head turns the view of the world, and the HUD is pulled into your view. Off by default (the floating screen). **Ctrl+F9** recentres. Menus and loading stay on the floating screen. Quest 2 over Air Link with the Meta runtime is what it was tested on; other headsets and SteamVR are untested. |
| `xr_level_horizon` | with head look: the horizon stays level, only your head tilts it (on by default) |
| `xr_hud_scale` | with head look: the HUD's size in percent of the picture (60 by default, 100 is the game's). **Ctrl+Page Up** / **Ctrl+Page Down** |
| `xr_hud_lock` | with head look: the HUD and radar stay with the plane, so you can turn your head and look at them (off by default: they follow your head) |
| `xr_camera_back` | with head look: the chase camera pulled back from the plane, in game units (12 by default; 0 is the game's own distance). **Ctrl+Home** / **Ctrl+End** |
| `xr_eye_height` | with head look: the height in pixels of each eye's picture (1800 by default, 16:9); higher is sharper and heavier for the graphics card. Needs a restart |
| `xr_boost_effect` | with head look: shows the afterburner's lens effect, which is hidden by default |
| `stereo_convergence` | the distance that is level with the screen, in the game's units (14 by default, the player's plane). **Ctrl+F3** / **Ctrl+F4** |
| `stereo_auto_convergence` | brings the convergence closer while something near fills the view, so it doesn't stand out of the screen too far (on by default) |
| `stereo_hud_depth` | the HUD's depth in percent of the horizon's: 0 (default) is the screen. **Ctrl+F5** / **Ctrl+F6**. Target markers take the depth of their target. |
| `stereo_crosshair_depth` | the crosshair's depth, 0 (the screen) to 100 (the horizon), or -1 (default): the horizon, and the screen with `leiasr`, where the eyes' pictures leak into each other. Over a marked target it takes the target's depth. A VR headset always uses the horizon. **Ctrl+F8** puts it back to -1. |
| `leiasr_linear_weave` | `leiasr` (experimental): the two views are woven in linear light (on by default), which ghosts less; off is the look of version 1.23 |
| `stereo_swap_eyes` | swaps the left and right eye (off by default). **Ctrl+F7** |
| (key) | **Ctrl+F8**, or the launcher's **Reset 3D depth** row, puts the separation, convergence, HUD depth and crosshair depth back to their defaults |
| `fxaa` | FXAA on the final image |
| `fsr` | AMD FSR 1 upscaling (EASU) of a frame stretched to the output: below 100% render resolution, or the 4:3-wide frame widened to a wide screen (on by default); off is a bilinear stretch |
| `sharpening` | AMD FSR 1 sharpening (RCAS) of the final image, 0 (off, default) to 100 |
| `original_aspect` | 4:3 on any screen with bars at the sides; the game is told of a 4:3 TV, as on the console without widescreen (off by default) |
| `upscale_videos` | cutscenes and stills: bicubic upscaling and deinterlacing (on by default) |
| `ai_movies` | AI cutscenes: `movies\ai\<movie>.mp4` beside the exe, made on the player's PC by the launcher's **AI cutscenes** row (or `--ai-movies`), is drawn in place of each Bink movie with the Bink file's own timing and sound (on by default; does nothing until they are made). See [docs/AI_UPSCALING.md](docs/AI_UPSCALING.md). |
| `ai_textures` | AI textures: `textures\ai\`, made on the player's PC by the launcher's **AI textures** row (or `--ai-textures`) from every texture in the game's level bundles, is drawn below the player's own pack (off by default; the row's Make turns it on). The flight HUD is made sharper too: its flat icons get smooth edges, its dials and aiming crosshair are upscaled and its counter digits redrawn. The menus' button and stick icons and arrows are upscaled too; lettering drawn in pictures and data textures stay the game's. |
| `sharp_text` | experimental, off by default: the game's messages and counters are redrawn sharp with matching Windows fonts (Arial, Impact, Gill Sans MT; Gill Sans comes with Microsoft Office, and without it Windows substitutes another font). The launcher's **Sharp text** row. |
| `render_percent` | of the output height; above 100 renders bigger and averages down (a VR headset is held at 100 or below) |
| `anisotropic_filtering` | 0 (as the game asks), 2, 4, 8, 16 |
| `custom_textures`, `dump_textures`, `texture_dump_format` | texture packs, from the SDK's texture dumper: images in `textures\replacement\` whose names hold a texture's 16-hex-digit key replace it at any resolution (on by default; PNG or DDS, subfolders allowed, reloaded while running); `dump_textures` writes each texture the game uses once to `textures\dumps\` as `<w>x<h>_<key>_<format>.png` (format 0) or `.dds` (1) to edit or upscale. The player README has the steps. |
| `language` | the console language the game sees: 1 English, 3 German, 4 French (text and voices), 7 Korean, 8 Chinese traditional (text) |
| `display_mode`, `width`, `height`, `vsync`, `audio_output` | the SDK's display and audio settings |
| `game_path` | the game: a disc image (`.iso`) or the extracted game's folder; empty uses `assets` |
| `input_device` | 0 auto (keyboard, mouse and controller; the controller only vibrates when used last), 1 controller only, 2 keyboard and mouse (no controller rumble) |
| `keyboard_player` | the player (1-4) the keyboard and mouse fly as; 2 to 4 for local split-screen beside controllers (a controller on the same player number shares that plane) |
| `[controls]` | the keyboard and mouse bindings, set on the launcher's **Key bindings** page, including one key for each of the 14 aerial maneuvers |
| `hotas_player`, `hotas_deadzone`, `[hotas]` | a USB flight stick, throttle or pedals (any joystick Windows does not treat as a gamepad) flies that player: 0 off (default), 1-4; the dead zone in percent. Axis and button numbers, a second device and calibration are in the `[hotas]` table, and `[hotas.maneuvers]` puts a maneuver (Immelmann, rolls, ...) on a spare button: see `docs/hotas.md` |
| `mouse_mode` | what moving the mouse does: 0 nothing (default: the keys steer, the mouse buttons fire), 1 the left stick (steer), 2 the right stick (roll, speed, maneuvers) |
| `mouse_sensitivity`, `mouse_pitch` | how far the mouse pushes the stick; on the left stick, whether it pitches too |
| `impulse_triggers` | Xbox One / Series trigger motors follow the guns, afterburner and crashes (on by default) |
| `crash_rumble` | crashes held and faded into a strong jolt; false keeps the game's very short one (on by default) |
| `cheat_health`, `cheat_ammo`, `cheat_boost`, `cheat_planes`, `cheat_money`, `cheat_tokens` | cheats, all off by default: the game's own god cheat at every spawn; your secondary weapon never runs out; your boost never runs out; every plane unlocked (the hangar's planes and the plane select) and still upgradable, an upgrade you buy being kept; 999,999 money and 999 upgrade tokens, with buying and upgrades costing nothing. None of them are written to your save, and saving still works with them on; money and tokens earned while those two are on aren't kept. |
| `launcher` | false starts the game directly |
| `check_updates` | the launcher asks GitHub for the latest release when it opens and offers a newer one in a popup (on by default); **Update now** downloads the win64 zip, checks its SHA-256 against the one GitHub lists, moves the new files over the old ones and restarts. Settings, saves and the game are not in the zip, so they stay. |

Command line: `--no-launcher` skips the launcher once, `--launcher` shows it even when it is turned off,
`--no-update-check` skips the update check once, `--ai-movies` and `--ai-textures` make the AI cutscenes or textures
without a window (progress lines on stdout) and exit, `--prepare` is RecompLauncher's setup step (what its ticks add
with `--ai-movies` / `--ai-textures`, else nothing). The version is `project(VERSION)` in `CMakeLists.txt`;
`tools/make_release.ps1` packs that version.

## Building from source

Requirements (Windows x64): Visual Studio 2022 with **Desktop development with C++**, **C++ Clang tools for
Windows** and **C++ CMake tools for Windows** (`build.bat` offers to add the last two), Git, Python 3 for the
tools, and your own disc.

```bat
git clone --recursive https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo.git
cd Crimson-Skies-High-Road-To-Revenge-Repo
python tools\extract_xiso.py "path\to\your.iso" assets
build.bat
```

`build.bat` translates the game (about 15 minutes on 8 cores) and writes `out\build\release\CrimsonSkies.exe`.
`powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 -Version 1.0.0` packs the player download into
`dist\`, without any game data or translated code.

`sdk/` is a submodule on [nacholuver1/XboxXBERecomp](https://github.com/nacholuver1/XboxXBERecomp), branch
`crimson-skies`: upstream plus the fixes this game needed (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

## Target build

The retail USA `default.xbe`: title `0x4D530021`, built 2003-09-21, SHA-256
`f923b28f390d0c036cdc7cf3a2d9becd7d9b2e61314a6c7b3278116bc25b98ba`. Other releases and the 2003-12-09 beta have other
addresses and won't run with this config.

## How it was made

[docs/PLAN.md](docs/PLAN.md) is the plan (the recomp SOP translated from the Xbox 360 to the original Xbox), and
[docs/RESEARCH.md](docs/RESEARCH.md) records every bug found on the way, its cause, its fix and the outside
sources. Tools in `tools/`: `extract_xiso.py` (disc images), `xbe_info.py` (executable headers),
`guest_locks.ps1` (critical-section owners of a frozen game).

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) by TGP482, the recompiler and runtime, with fixes from
  its open pull requests by maxscipio (XDK 5659 signatures, read from this game), paulohenriquesn and
  yacineolivier-maker.
- toiletduk, who asked for VR (issue #23); the OpenXR headset output uses the Khronos OpenXR headers and loader
  (Apache-2.0).
- victoria4dx, who wrote the stereoscopic 3D mode (experimental, off by default; side by side, over under and
  LeiaSR outputs), pull request #22 here and #1 on the SDK fork.
- crazyriddler's frame rate patches for this game in xbased, which the frame rate unlock follows.
- Shagg's SkyRoad (MIT, https://gitlab.com/shagg88/skyroad): the ideas and function addresses behind the draw distance setting and the widescreen view-box fix (the game culls with its own 4:3 box); the code here is written fresh against this port.
- xemu issue [#2902](https://github.com/xemu-project/xemu/issues/2902) and abaire's fix, which diagnosed the menu
  text; the earlier recomps of this game by saironbusatto and sp00nznet, whose notes were checked against this one.
- [darkuni's recomp menus](https://github.com/darkuni/outrun-arcade-recomp) (MIT), by way of the Blitz recomps,
  for the launcher's design.
- StealthRook's and ROCraiderny's Steam Deck notes in issue [#2](../../issues/2), which the Steam Deck steps
  follow.
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) by Xintao Wang et al. (BSD-3-Clause models; the ncnn
  Vulkan program is MIT, on Tencent's ncnn, BSD-3-Clause) and [FFmpeg](https://ffmpeg.org) (Gyan Doshi's Windows
  build), which make the AI cutscenes and textures on the player's PC; neither is shipped with the release.
- Built by Claude (Anthropic) with Claude Code, directed and play-tested by nacholuver1.

Full notices: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Legal

This project's own code is MIT licensed ([LICENSE](LICENSE)). Crimson Skies and its code, assets and trademarks
belong to Microsoft; this project is not affiliated with or endorsed by Microsoft. Use it only with a copy of the
game you own.
