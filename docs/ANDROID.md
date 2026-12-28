# Crimson Skies Recomp for Android (experimental)

The app contains no game data and no game code. On first start your phone builds the game's code from your own disc.

## You need
- A 64-bit ARM phone with Android 11 or newer and a recent Vulkan driver (1.1 or newer; very old or basic drivers may not do). Tested on one phone only: Samsung Galaxy S23 FE
  (Snapdragon 8 Gen 1).
- Your own disc image (`.iso`) of the original Xbox game, USA release.
- About 4.5 GB for the disc image and 1 GB more for the app and the first start.

## Install
1. Copy your disc image to the phone's Download folder.
2. Open `CrimsonSkies-Android-arm64.apk` on the phone. Android asks you to allow installing from that app.
3. Start Crimson Skies Recomp, tap **Choose disc image** and pick your `.iso`.
4. Keep the screen open while the game is prepared (about 3 minutes on the tested phone). Then tap **Play**.

After an app update the game is prepared again (a few minutes). Do not move or delete your disc image: the game reads it where it is.

## Controls
- Controller (Bluetooth, or USB): the Xbox layout.
- Touch controls appear when no controller is connected.
- Cheats: on the start screen, or during play with **Select** (on screen: **BACK**). Select does not reach the game.

## Known issues
- The game does not pause while the cheats menu is open.
- No controller rumble.
- Long sessions have not been tested for heat or battery use.
- Other phones and GPUs are untested.
- Only the USA release is supported (not the Australian Store package the Windows version accepts).
- Uninstalling the app deletes its saves.

## Building from source
Built on Windows so far (Git Bash). You need:

- the Android SDK with NDK 27.1.12297006, build-tools 37.0.0, platform android-37.0 and CMake 4.1.2;
- a JDK 21 and Python 3.10 or newer;
- a desktop build of this project made from your own disc (its `generated/game` folder and its `_deps` folder).

In `downloads/` of the work folder (the folder that holds your clone), unpack these so the paths are exactly as shown:

| Path | What | SHA-256 of the download |
|---|---|---|
| `glslang-16.6.0/src/glslang-16.6.0` | [glslang](https://github.com/KhronosGroup/glslang), tag 16.6.0 (commit e1b562a) | `a405dc18a69941044cf0cae820c0c2bd960f92dcb3810d0bc249447cc46f04e9` |
| `spirv-tools/src/spirv-tools` | [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools), commit ef96ed7 (zip) | `2a7666cfaec2818516019fccb8101a6e57c589417bef83a3c61d19ed63de1c1f` |
| `spirv-tools/src/spirv-tools/external/spirv-headers` | [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), commit 4965431 (zip) | `b33782a6ccd124e6e02634f6382456b0aba2242c6ec5b68d07be20ee77a5b6bc` |
| `zig-0.17.1/zig-aarch64-linux-0.17.1` | [Zig](https://ziglang.org/download/) 0.17.1 for aarch64 Linux | `a1546d5646eb184437918d6635ca6b762a0e889eac09cef720ee7a1ed3fe7795` |

```sh
export ANDROID_SDK=... JAVA_HOME=... CS_DEPS=... CS_GEN=...   # or in env_local.sh in the work folder
git submodule update --init
sh android/build_app.sh
sh android/build_apk.sh        # debug APK; "release" for an unsigned one, then android/sign_release.ps1
```

## Problems
The logs are on the phone in `Android/data/org.csrecomp.crimsonskies/files/data/logs/`.

Made with AI assistance (Claude). Credits and licences: the **Licences** button on the start screen.
