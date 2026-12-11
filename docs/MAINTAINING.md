# Maintaining the Switch port

Run [the Docker build](../README.md#build-with-docker) after editing the game or SDK.
Commit related changes together. Keep `assets/`, `generated/` and `out/` local.

- `switch/` contains the deko3d renderer, platform code and build scripts.
- `src/common/` contains the game hooks shared with the PC port.
- `config/game.toml` and `switch/settings.toml.in` define recompiler settings and hook addresses.
- `sdk/` contains the runtime and recompiler with Switch changes. Preserve its [license](../sdk/LICENSE)
  and [third-party notices](../sdk/THIRD_PARTY.txt).

## Original Windows build

See [Windows requirements](windows.md#building-from-source). `build.bat` handles the first build.

- `cmake --build out\build\release` rebuilds what changed. A runtime-only change rebuilds the exe; the game's code
  (`CrimsonSkies.dll`, translated at first start) counts as stale when it is older than the exe, so touch
  `out\build\release\CrimsonSkies.dll` and `compiler\work\CrimsonSkies\built.txt` there, or the exe translates the
  game again at its next start (several minutes).
- Shaders in `d3d12.cpp` are HLSL strings compiled at runtime with `d3dcompiler_47.dll`. Compile a changed one with
  `fxc /T ps_5_0 /E <entry>` first: a failed compile only shows in the log, at run time.
- After every build check the exe's time and its version (CMakeLists.txt `project(VERSION)`): a failed link leaves
  the old exe in place.

## Testing

- Settings for test runs live in `out\build\release\settings.toml` and point `game_path` at the retail disc image.
  `CrimsonSkies.exe --no-launcher` skips the launcher.
- The game restarts itself between menus and levels (the Xbox rebooted there): a new process with a new log in
  `logs\`. Check the process list before deciding a run ended.
- Logs: `logs\crimsonskies.log` is the newest run. Crash dumps go to `CrashDumps\`. Warnings at Report level ship in
  release builds; LOGI does not.
- F3 dumps every guest thread's stack to the log; with `XBE_CAPTURE_DIR` set it also captures the next frame (every
  draw, target and texture) for graphics bugs.
- Steam Deck: players run the Windows zip under Proton. The bundled `d3dcompiler_47.dll` is required there.

## Releasing a Windows fix

1. Bump `project(VERSION)` in CMakeLists.txt (patch number for fixes). The updater compares it with GitHub's latest
   release.
2. Commit the source changes, including any SDK edits.
3. `powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 -NoBuild` (after a build) writes
   `dist\CrimsonSkiesRecomp-<version>-win64.zip`. It refuses game files. Keep the asset name ending in
   `-win64.zip`: the built-in updater looks for exactly that, and checks GitHub's SHA-256 digest of it.
4. Unzip it into an empty folder and do a full first start as a player would (pick the disc, let it translate,
   reach the menu).
5. Check the exe's SHA-256 on VirusTotal before publishing.
6. Publish a GitHub release (tag `v<version>`) with the zip and notes: what changed, known issues, hardware tested.
   Players get it through the launcher's update popup, or RecompLauncher.

## Taking bug reports

The issue form asks for the log. Most reports so far were one of: a setting (the in-game Vibration option, an old
save), the GPU overlay notice at each restart, a controller that connects late, or a frame-rate-tied effect. The
symptom-to-cause table in RESEARCH.md ("First boot to gameplay" and the issue sections) lists each fixed one. Ask for
the newest log and the settings file; never ask for game files.

## Known limits (by design)

- The main menu's **Demos** starts a separate program on the disc (`cdx.xbe`) that is not translated; the runtime
  restarts the game and shows a note instead.
- No save states: the game's threads run as native threads, which cannot be captured and restored.
- No native Linux build: the runtime is Direct3D 12 and Win32. Proton runs the Windows build.

## Licenses

The project and SDK use the MIT license. THIRD_PARTY_NOTICES.md lists everything bundled (SDL3 zlib, Clang/LLD Apache
2.0 with LLVM exceptions, AMD FSR 1 MIT, Dear ImGui, toml++, Zydis MIT, Microsoft's redistributables). AI
assistance is stated in the README; keep doing so for new work.
