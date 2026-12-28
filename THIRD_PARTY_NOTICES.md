# Third-party notices

## Xbox XBE Recomp

The Switch port includes the modified SDK directly under `sdk/`, imported from revision
`d218938455902a904dbb8a7e0e706d2d54a66802` and kept in step with the fork below, last with its revision
`f460935c152595092737400d9346cc23a1770444`. See the [MIT license](sdk/LICENSE) and
[SDK notices](sdk/THIRD_PARTY.txt).

https://github.com/TGP482/XboxXBERecomp — MIT License, Copyright (c) 2026 TGP482. The recompiler and the runtime
(kernel, Direct3D 8 on Direct3D 12, DirectSound on XAudio2, input) this port is built on. This project uses a fork,
[nacholuver1/XboxXBERecomp](https://github.com/nacholuver1/XboxXBERecomp) (branch `crimson-skies`), which stays
under the SDK's license and carries:

- **XDK 5659 signatures and layout** from upstream pull request
  [#27](https://github.com/TGP482/XboxXBERecomp/pull/27) by maxscipio, read from this game's retail executable.
- **Visibility test results when polled without a present** from upstream pull request
  [#25](https://github.com/TGP482/XboxXBERecomp/pull/25) by paulohenriquesn (Ratatouille port).
- **`Busy` submits the batch in progress** from upstream pull request
  [#5](https://github.com/TGP482/XboxXBERecomp/pull/5) by yacineolivier-maker (Conker: Live & Reloaded port).
- **Stereoscopic 3D** (each eye drawn from its own camera; side by side, over under and LeiaSR outputs; the 3D
  keys, settings and launcher rows) by victoria4dx, from pull request
  [#1](https://github.com/nacholuver1/XboxXBERecomp/pull/1) on the fork and
  [#22](https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo/pull/22) here. Experimental and off by default.
- **OpenXR headset output** (experimental; the headset's two eyes, head look, HUD in view; the VR settings) written
  for this port, using the Khronos OpenXR headers (release-1.1.65, Apache-2.0, copyright The Khronos Group Inc.) and
  `openxr_loader.dll`, the Khronos OpenXR loader built from the same tag, which ships beside the exe. Requested by
  toiletduk (issue [#23](https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo/issues/23)).
- Fixes made for this game: setjmp continuations, empty directory masks, DirectSound position notifications and
  rolloff, texture refills between draws and texture-lock waits, the shadow sampler border in reversed depth,
  critical sections on host state, FXAA, supersampling, video upscaling, FSR 1 upscaling and sharpening, a 4:3
  original-aspect setting, a game_path setting, trigger rumble and logging switches.

## AMD FidelityFX Super Resolution 1

https://github.com/GPUOpen-Effects/FidelityFX-FSR — MIT License. The runtime's `fsr` upscaling (EASU) and
`sharpening` (RCAS) are a pixel-shader port of the FP32 path of `ffx_fsr1.h`.

> Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
> documentation files (the "Software"), to deal in the Software without restriction, including without limitation
> the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
> permit persons to whom the Software is furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of
> the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
> THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
> TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## Components in the downloads

The full licence texts are in the download's `licenses` folder (in the Android app: its licences screen).

| Component | Where | License | Text |
|---|---|---|---|
| [Zydis](https://github.com/zyantific/zydis) 4.1.1 and Zycore | all | MIT | `zydis.txt`, `zycore.txt` |
| [toml++](https://github.com/marzer/tomlplusplus) 3.4.0, with Bjoern Hoehrmann's UTF-8 decoder | all | MIT | `tomlplusplus*.txt` |
| [SDL](https://github.com/libsdl-org/SDL) 3.4.16 | all | zlib | `sdl3.txt` |
| Code inside SDL: hidapi, yuv2rgb, fdlibm, qsort, stb_image, miniz, SDL_gfx rotation, DirectX, OpenGL and Khronos headers; on Linux also Wayland protocols and an X11 table | all | BSD, MIT, zlib, Apache-2.0, public domain | `sdl3-bundled*.txt` |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) 1.4.304 | all | Apache-2.0 / MIT | `vulkan-headers.txt` |
| [DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler) 1.8.2505.1 interface headers (no DXC binary is shipped) | all | LLVM (NCSA) / MIT | `dxc-headers.txt` |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.91.0, with stb and the ProggyClean font | Windows | MIT / public domain | `dear-imgui.txt`, `stb-in-imgui.txt`, `proggyclean-font.txt` |
| [miniz](https://github.com/richgel999/miniz) 3.0.2 | Windows, Linux, Android | MIT | `miniz.txt` |
| [OpenXR loader](https://github.com/KhronosGroup/OpenXR-SDK) 1.1.65, with JsonCpp | Windows | Apache-2.0; MIT / public domain | `openxr.txt`, `jsoncpp.txt` |
| [LLVM](https://llvm.org) Clang and LLD 23.1.6, shipped in `compiler\` to build the game's code on the player's PC | Windows | Apache-2.0 with LLVM exceptions | `llvm.txt` |
| Inside them: BLAKE3, OpenBSD regex, xxHash, ConvertUTF, MD5, SipHash, rpmalloc | Windows, Android | Apache-2.0 / CC0, BSD, Unicode, public domain | `llvm-bundled.txt` |
| zlib and Zstandard, inside Clang, LLD and Zig | Windows, Android | zlib; BSD | `zlib.txt`, `zstd.txt` |
| libxml2 2.9.12, inside LLD | Windows | MIT | `libxml2.txt` |
| Microsoft Visual C++ runtime (`msvcp140.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`) | Windows | Visual Studio redistributable | `microsoft-visual-cpp.txt` |
| Microsoft shader compiler (`d3dcompiler_47.dll`) | Windows | Windows SDK redistributable | `microsoft-windows-sdk-*.rtf` |

The Android app also builds in glslang 16.6.0, SPIRV-Tools, SPIRV-Headers, [Zig](https://ziglang.org) 0.17.1 (with musl
and libc++); their texts are in the app. FFmpeg and Real-ESRGAN, used for the optional AI cutscenes and textures, are
not part of any download: the player's PC fetches them from their publishers when the player asks for that step.

## LeiaSR (Simulated Reality) SDK interfaces

The `leiasr` output (`sdk/runtime/gpu/leiasr.cpp`) talks to the LeiaSR runtime that comes with the display maker's
software (Acer SpatialLabs, Samsung Odyssey 3D). Nothing of the runtime is included or linked: it is loaded from
its own installation only when that output is chosen. To call it, `leiasr.cpp` declares the few interfaces it uses
(`IDX12Weaver1`, `IWeaverBase1`, `IDisplay`, `IDisplayManager`), with their functions in the runtime's order, and
looks up five exported functions by their decorated names. Both come from the Simulated Reality SDK 1.34.10:

- The declarations were written from its headers (`include/sr/weaver/dx12weaver.h`, `IWeaverBase.h`,
  `management/srcontext.h`, `utility/commoninterfaces.h`, `world/display/display.h`). They were read from the
  copy of the SDK in [bo3b/SR-lib](https://github.com/bo3b/SR-lib) (`SR-SDK-1.34.10`). Only the declarations
  were retyped, cut to what is used; no SDK code or binaries are in this project.
- The export names were read from the installed runtime's DLLs (`SimulatedRealityCore.dll`,
  `SimulatedRealityDirectX.dll`, `SimulatedRealityDisplays.dll`) with Microsoft's `dumpbin`.

The SDK's `License.txt` grants these terms:

> Simulated Reality SDK
>
> Copyright 2025, Leia, Inc.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
> documentation files (the "Software"), to deal in the Software without restriction, including without limitation
> the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
> permit persons to whom the Software is furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of
> the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
> THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
> TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

The SDK folder also holds an `EULA.rtf`, a "Commercial License Agreement" from Leia, Inc. (28 January 2025) for the
Simulated Reality software. The runtime itself stays under the terms it was installed with.

## darkuni's recomp menus

The launcher (`src/common/launcher.cpp`) follows the layout and behaviour of the menus in
[darkuni/outrun-arcade-recomp](https://github.com/darkuni/outrun-arcade-recomp), by way of the Blitz recomps'
launcher.

```
MIT License

Copyright (c) 2026 darkuni

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Dear ImGui example code

The launcher's window and Direct3D 11 device setup follow Dear ImGui's `example_win32_directx11` (MIT License,
Copyright (c) 2014-2024 Omar Cornut; see `licenses/dear-imgui.txt`).

## SMAA

The Switch build's anti-aliasing uses SMAA (https://github.com/iryoku/smaa): `switch/deko3d/smaa/` holds its
`SMAA.hlsl`, `AreaTex.h` and `SearchTex.h` unchanged, and `smaa_src.h`, the shader as C++ text.

```
Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)

Permission is hereby granted, free of charge, to any person obtaining a copy
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software. As clarification, there is no
requirement that the copyright notice and permission be included in binary
distributions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## miniz 3.0.2

The updater and the AI-cutscene setup unpack zips with [miniz](https://github.com/richgel999/miniz) (MIT,
Copyright 2013-2014 RAD Game Tools and Valve Software, Copyright 2010-2014 Rich Geldreich and Tenacious Software
LLC), vendored in `third_party/miniz/` with its LICENSE file.

## falk/crimson-skies-hrr-nx (MIT)

The Linux headless build (`sdk/runtime/linux/`, `sdk/runtime/compat/`, the POSIX branches in `sdk/runtime/kernel/`) is
adapted from falk's headless Linux harness in https://github.com/falk/crimson-skies-hrr-nx (MIT, "Copyright (c) 2026
nacholuver1" in its LICENSE, a fork of this project): the Winsock and DXGI compatibility headers, the null renderer
and audio, and the memory, thread and disc ideas. Ported onto this project's newer sources, not copied over.

## Projects studied (no code taken)

These informed the work; nothing was copied from them unless listed above.

- **Shagg88/SkyRoad** (MIT, https://gitlab.com/shagg88/skyroad): `draw_distance` (the level far clip read at 0x47C50, scaled after) and the view-box widening (0x7AEB0) follow its `src/common/draw_distance.cpp` and `view_cull.cpp`. Ideas and addresses only; the code is our own, and the addresses were checked against this build.
- **crazyriddler/xbased**: its 60 and 120 fps patches for this game describe the frame gate (period at 0x2C8368,
  loads at 0x1308D9 / 0x130B23) and the dropped milliseconds at 0x12FBCD. The unlock here is written from that
  description as hooks.
- **xemu** issue [#2902](https://github.com/xemu-project/xemu/issues/2902) and abaire's fix
  [#2965](https://github.com/xemu-project/xemu/pull/2965): the menu text drawn through one CPU-written surface.
  Also issues [#2772](https://github.com/xemu-project/xemu/issues/2772) and
  [#147](https://github.com/xemu-project/xemu/issues/147).
- **Cxbx-Reloaded's [XbSymbolDatabase](https://github.com/Cxbx-Reloaded/XbSymbolDatabase)** (MIT): used during
  research to check the XDK function addresses; not part of the build.
- **saironbusatto/CrimsonSkiesRecomp** and **sp00nznet/crimsonskies-recomp** (MIT): earlier recomps of this game on
  another toolkit, whose notes were checked against this build.
- **CrownParkComputing/xbox-recomp-suite**: its XDK 5659 layout (from Grabbed by the Ghoulies) confirmed the
  device offsets.
- **maxscipio/SlopAssault** (no license; read only): its notes on MechAssault pointed to the setjmp and lighting
  issues on this toolkit.

Crimson Skies and Crimson Skies: High Road to Revenge are trademarks of Microsoft. This project is not affiliated
with or endorsed by Microsoft, and contains none of the game's data or code.
