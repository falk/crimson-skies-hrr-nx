# Crimson Skies: High Road to Revenge for Nintendo Switch

An unofficial homebrew port of the 2003 Xbox game, based on the
[Windows recompilation](https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo).
The build translates the Xbox executable ahead of time into native ARM64 code. The Switch renderer uses deko3d.

The primary goal is a locked **60 fps at 1280×720 in handheld mode**. The renderer can lower the
3D resolution under load. Busy combat can still drop frames. Docked mode targets 60 fps with
1920×1080 output upscaled from the same scene. Live docking works in the emulator. A physical
dock remains untested.

**Source only.** Bring your own US retail copy of Crimson Skies (MS-033, title ID `0x4D530021`).
The repository excludes disc files, translated game code and the playable NRO. Build locally.
The NRO contains code translated from your game.

## Build with Docker

You need Git, Bash and Docker with Linux containers. The builder fetches the
[recompiler fork](https://github.com/falk/XboxXBERecomp) pinned in `switch/tools/recompiler.cmake`.
The game uses the specialized runtime and XDK files in `sdk/`.

```sh
git clone https://github.com/falk/crimson-skies-hrr-nx.git
cd crimson-skies-hrr-nx
```

Copy your extracted game into `assets/` so that `assets/default.xbe` exists. If you have a
disc image, you can extract it with `python3 tools/extract_xiso.py "/path/to/your.iso" assets`.

```sh
./docker/build.sh
```

The first run downloads the toolchain and builds the compilers. Docker then mounts
`default.xbe` read-only and builds the game offline. The result is **`out/switch/crimsonskies.nro`**.
Run the same command after pulling changes. Use `JOBS=4 ./docker/build.sh` to limit parallel jobs.

## Install and play

Copy the NRO and the full contents of `assets/` to the SD card. Allow about 3.1 GiB for the game
plus space for saves and caches.

```text
/switch/crimsonskies/
    crimsonskies.nro
    game/
        default.xbe
        ...remaining disc files and folders
```

Hold **R** while launching a game from HOME to open the Homebrew Menu in application mode.
Launch **Crimson Skies**. Album applet mode has too little memory. Keep the NRO at the path above
because the game relaunches itself when starting a mission.

A, B, X and Y follow the printed labels. R and L map to Xbox Black and White. ZL and ZR are the
triggers. **+** is Start and **−** is Back. Use Joy-Cons or a Pro Controller for HD Rumble.

Pause a mission and open **Settings** to adjust graphics in the right column. Changes save to
`/switch/crimsonskies/settings.toml`. Saves live in `hdd/` beside the NRO. Release builds leave SD logging off by default.
Debug and profile builds enable it. See [Switch troubleshooting](docs/switch.md#troubleshooting) for the build and runtime options.

See [Switch settings and troubleshooting](docs/switch.md) or the [original PC instructions](docs/windows.md).

## How it was made

[docs/PLAN.md](docs/PLAN.md) is the plan (the recomp SOP translated from the Xbox 360 to the original Xbox), and
[docs/RESEARCH.md](docs/RESEARCH.md) records every bug found on the way, its cause, its fix and the outside
sources. Tools in `tools/`: `extract_xiso.py` (disc images), `xbe_info.py` (executable headers),
`guest_locks.ps1` (critical-section owners of a frozen game).

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) by TGP482, the recompiler and runtime, with fixes from
  its open pull requests by maxscipio (XDK 5659 signatures, read from this game), paulohenriquesn and
  yacineolivier-maker.
- toiletduk, who asked for VR (issue #23 on the PC port); the OpenXR headset output uses the Khronos OpenXR headers and loader
  (Apache-2.0).
- victoria4dx, who wrote the stereoscopic 3D mode (experimental, off by default; side by side, over under and
  LeiaSR outputs), pull request #22 on the PC port and #1 on its SDK fork.
- crazyriddler's frame rate patches for this game in xbased, which the frame rate unlock follows.
- Shagg's SkyRoad (MIT, https://gitlab.com/shagg88/skyroad): the ideas and function addresses behind the draw distance setting and the widescreen view-box fix (the game culls with its own 4:3 box); the code here is written fresh against this port.
- xemu issue [#2902](https://github.com/xemu-project/xemu/issues/2902) and abaire's fix, which diagnosed the menu
  text; the earlier recomps of this game by saironbusatto and sp00nznet, whose notes were checked against this one.
- [darkuni's recomp menus](https://github.com/darkuni/outrun-arcade-recomp) (MIT), by way of the Blitz recomps,
  for the launcher's design.
- StealthRook's and ROCraiderny's Steam Deck notes in issue [#2](https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo/issues/2), which the Steam Deck steps
  follow.
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) by Xintao Wang et al. (BSD-3-Clause models; the ncnn
  Vulkan program is MIT, on Tencent's ncnn, BSD-3-Clause) and [FFmpeg](https://ffmpeg.org) (Gyan Doshi's Windows
  build), which make the AI cutscenes and textures on the player's PC; neither is shipped with the release.
- Original PC port built by Claude (Anthropic) with Claude Code, directed and play-tested by nacholuver1.

Full notices: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Legal

This project's own code is MIT licensed ([LICENSE](LICENSE)). Crimson Skies and its code, assets and trademarks
belong to Microsoft; this project is not affiliated with or endorsed by Microsoft. Use it only with a copy of the
game you own.
