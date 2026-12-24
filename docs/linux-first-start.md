# Linux: building the game code on the player's machine (design note, not code)

Status: design only (Linux milestone M3). Today the Linux executable has the recompiled code linked in at build
time (`CrimsonSkies` from `XBE_GEN_DIR`); a release cannot ship that code (no generated code in any release), so a
player's copy has to make it from their own game files, as the Windows build does.

## What the Windows exe does at first start (runtime/app/game_code.cpp)
1. `PrepareGameCode` takes a named mutex (one build at a time), reads the xbe from the game folder or the mounted disc
   image, and stamps it: `<exe size> <exe time> <SHA-1 of the xbe>` in `<exe>_built.txt`. The DLL is current when its
   stamp equals that line (or, for a build.bat DLL, is newer than the exe and the xbe is the release the exe was built from).
2. Stale: a progress window opens and a worker thread runs, in the compiler folder (`compiler/`):
   - `xbe_recomp <config.toml> <xbe> <work dir> --xdk <xdk dir>` translates the xbe to C++ in `work/<image>/`:
     `x86_func_mapping.cpp`, `x86_recomp.0..N-1.cpp`, `x86_recomp_shared.h`, `exports.def` (N = `[xbe] partitions`
     of the config; 65 files for this game).
   - `clang -target x86_64-pc-windows-msvc -fms-compatibility-version=19.40 -std=c++20 -O2 -march=x86-64-v2
     -fno-strict-aliasing -DNDEBUG -DX86_GAME_CODE -nostdinc -nostdinc++ -w -isystem include/freestanding -Iinclude -c
     <part>.cpp -o <part>.obj.tmp`, one process per part, as many at once as RAM allows (512 MB budgeted per job),
     renamed to `.obj` when whole (a closed window or crash keeps finished objects).
   - `lld-link /dll /noentry /nodefaultlib /machine:x64 /opt:noicf /def:exports.def /implib:code.lib` against the
     exe's import library (`<exe>.lib`), then the stamp is written, then `dispatch::Load` does `LoadLibrary` and
     `GetProcAddress` for `X86FuncMappings`, `X86Continuations`, `X86CodeBase/End`, `X86EntryPoint`.
3. The compiler folder (clang.exe, lld-link.exe, xbe_recomp.exe, headers) can be deleted afterwards; the DLL and stamp stay.

## Linux plan
Inputs on the player's machine: the game's xbe (from their disc image/folder), the recompiler config (`config/*.toml`),
`xdk/`, the runtime headers (`runtime/cpu/*.h`, `runtime/cpu/freestanding/`, `image_symbols.h`, `hook_exports.h`), and a
C++20 clang (system `clang`/`clang++` 16+ found on PATH, `$CC`/`$CXX`, or a pinned download below).
Output: `libCrimsonSkies_code.so` in the data folder (`$XDG_DATA_HOME/CrimsonSkies/code/`), with its stamp file.

Steps (same order and same resumable objects as Windows, build dir `$XDG_CACHE_HOME/CrimsonSkies/work/`):
1. **Translate**: `xbe_recomp` is plain C++20 with Zydis and toml++ (no `windows.h` or `_WIN32` in tools/recomp, 2.8k
   lines); it must ship as a Linux binary next to the exe (not yet built or run on Linux: first thing to try in M4).
2. **Compile** each part with the flags the Linux CMake target already uses for the generated code
   (cmake/XbeRecomp-linux.cmake, `${target}_gen`): `-std=c++20 -O2 -fno-strict-aliasing -ffp-contract=off -nostdinc
   -nostdinc++ -w -DNDEBUG -DX86_GAME_CODE -isystem runtime/cpu/freestanding -Iruntime -I<work dir>`, plus `-fPIC`
   (new, for a shared object) and `-march=x86-64-v2` (as Windows; the M0 build does not set it, check parity first).
   `-ffp-contract=off` must stay: it is a correctness flag, not a speed choice.
3. **Link** `clang++ -shared -fuse-ld=lld -o libCrimsonSkies_code.so *.o -Wl,--allow-shlib-undefined`. The code calls
   back into the exe (runtime, HLE, the game's hooks): the exe is linked `-rdynamic` (or `-Wl,--export-dynamic-symbol`
   for the `exports.def` names) so these resolve at `dlopen`; the hooks' strong symbols in the exe replace the code's
   weak aliases, as in the Windows build. `exports.def` is a Windows linker file: on Linux the five tables
   (`X86FuncMappings`, `X86Continuations`, `X86CodeBase`, `X86CodeEnd`, `X86EntryPoint`) get default visibility and the
   `__imp__sub_*` names are only needed if the exe references them (to check in M4).
4. **Load**: `dispatch::Load` gets a Linux branch that `dlopen`s the .so (RTLD_NOW | RTLD_LOCAL) and `dlsym`s the five
   tables; today's Linux `Load()` (tables are plain symbols of the exe) stays for developer builds.
5. **UI**: no GUI toolkit is assumed: progress goes to the SDL window if one is open (the same bar the settings panel
   draws), else to stderr and `compile.log` in the logs folder; failure shows the last 1500 bytes of that log.

## Numbers from the existing WSL build (this PC: 16 cores, 15 GB RAM, clang 19.1.7, `nice 19`)
- Generated source: 65 files, 118 MB of C++ (`x86_recomp.N.cpp` plus the mapping file); 15 MB of objects at -O2;
  the exe is 18 MB with all of it linked in.
- Clean -O2 build of the exe including the 65 parts: 37-39 s wall at `-j8` (M0 log, "clean -O2 rebuild"). A player
  with 4 cores should expect about 2 to 3 minutes for compile plus link, plus the translation (not measured on Linux).
- Biggest part (`x86_recomp.57.cpp`, 2.3 MB): 3.0 s and 213 MB peak RSS at -O2 (`/usr/bin/time -v`), so the Windows
  budget of 512 MB per job holds; jobs = min(cores, free RAM / 512 MB).
- Disk: sources 118 MB + objects 15 MB + .so (about 15 MB), so ask for 512 MB free in the cache folder (Windows asks 1 GB
  for both images). The sources and objects can be deleted after a successful link (the stamp keeps the build).

## What must ship
- `CrimsonSkies` (the exe, no generated code), `xbe_recomp` (Linux), `config/`, `xdk/`, `include/cpu` and
  `include/freestanding` headers, `image_symbols.h`, `hook_exports.h`, LLVM-LICENSE.txt. No game data, no generated code.
- A compiler: use the system one when present (`clang++` >= 16, libstdc++ headers not needed because of `-nostdinc++`;
  the freestanding headers carry what the code uses). Otherwise offer the pinned LLVM download below (1.65 GB, so only
  on a "no compiler found" prompt, never silently). gcc is not supported (the code relies on clang's builtins).

## Pinned downloads (same rules as the Windows fetch steps: pinned URL, size, SHA-256, own folder, no admin)
| What | URL | Size | SHA-256 |
|---|---|---|---|
| DXC, Linux (shader compiler for the Vulkan renderer: `lib/libdxcompiler.so`, `include/dxc`) | https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.8.2505.1/linux_dxc_2025_07_14.x86_64.tar.gz | 12,648,060 | f2213da1fc99dc8778c8823078e16ba97c7f80f86a1d4520ab1adf4b462bc48c |
| LLVM 19.1.7 (optional, no system clang) | https://github.com/llvm/llvm-project/releases/download/llvmorg-19.1.7/LLVM-19.1.7-Linux-X64.tar.xz | 1,653,440,720 | 4a5ec53951a584ed36f80240f6fbf8fdd46b4cf6c7ee87cc2d5018dc37caf679 |

DXC fetch step (first start, or the launcher's setup step): download to a new temp folder, check size and SHA-256 and
refuse on mismatch (never delete an existing folder: stop and say what to move), list the tarball and refuse absolute or
`..` paths, unpack only `lib/libdxcompiler.so` (and `lib/libdxil.so`, which the bridge does not need for SPIR-V) plus
the two licence files into `$XDG_DATA_HOME/CrimsonSkies/dxc/`, run nothing from it except `dlopen` of the full path
(`XBE_DXC_DIR` overrides). The runtime needs only the library; `include/dxc` is for building the exe.
Licences: DXC is the LLVM Release License (University of Illinois/NCSA, `LICENSE-LLVM.txt`) with Microsoft's own terms for
the build (`LICENSE-MS.txt`, read before shipping any DXC file ourselves: we do not redistribute it, the player's
machine fetches it from Microsoft's release, as on Windows). LLVM 19.1.7 is Apache-2.0 with LLVM exceptions. SDL3
(zlib) is linked statically; Vulkan comes from the system loader (`libvulkan.so.1`) at run time.

## Open points for M4
Build and run `xbe_recomp` on Linux; PIC cost of the .so (every cross-module call goes through the PLT: measure with
the replay harness before choosing .so over a linked-in exe built by a user-side `clang++` link of the same objects,
which avoids PIC and the export problem at the price of relinking the exe on the player's machine); where the launcher
or AppImage puts the cache (AppImage is read only); the progress UI without a window.

## Where the first start and the game write (M4c: portable by default)

One rule, in `sdk/runtime/linux/paths_linux.cpp`, used by the first-start driver (`crimsonskies`), the game program it
builds and starts, the crash handler, the shader cache, screenshots and the DXC fetch (all take `DataDir()`). Order:

1. `RECOMPLAUNCHER_DATA` (the launcher's `{data}`): everything there, settings included.
2. `portable.txt` beside the install: everything directly in the install folder (the older switch, kept).
3. `<install>/data/`, when the install folder is writable (the default; nothing leaves the folder): `gamecode/` (the built
   game, stamp, build.log), `dxc/`, `hdd/` (saves), `logs/`, `screenshots/`, `shadercache/`, `settings.toml`.
4. A read-only install falls back to the XDG folders: `$XDG_DATA_HOME/CrimsonSkies` (default `~/.local/share`) and
   `$XDG_CONFIG_HOME/CrimsonSkies` for settings.

"The install" is the driver's own folder. The driver passes it to the game as `CS_APP_DIR` because the built game lives in
`data/gamecode/`, so the game reaches the same answer. The check is `access()` only (nothing is created while deciding).
The manifest's `{data}` is rule 1 under the launcher. The Windows build is already portable (`app::ExeDir()` in
`sdk/runtime/app/main.cpp`: logs, hdd and settings beside the exe) and none of its files changed.
