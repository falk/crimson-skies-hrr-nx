
# Linux release: additional notices

## Microsoft DirectX Shader Compiler (not part of the archive)

https://github.com/microsoft/DirectXShaderCompiler, release v1.8.2505.1 (`linux_dxc_2025_07_14.x86_64.tar.gz`). The
Vulkan renderer compiles the game's shaders with it. The archive does not contain it: the first-start step downloads
it from Microsoft's release on the player's computer, checks its size (12,648,060 bytes) and SHA-256
(`f2213da1fc99dc8778c8823078e16ba97c7f80f86a1d4520ab1adf4b462bc48c`), and unpacks only `lib/libdxcompiler.so` and
`lib/libdxil.so`. DXC is under the LLVM Release License (University of Illinois/NCSA) with Microsoft's own terms
(`LICENSE-LLVM.txt` and `LICENSE-MS.txt` in that release).

## SDL3 (zlib license)

https://libsdl.org. Linked statically into the game's program (the archive carries `recipe/libs/libSDL3.a`); its
license is in `licenses/SDL3-LICENSE.txt`.

## LLVM / clang (not part of the archive)

https://llvm.org, Apache License 2.0 with LLVM exceptions. The player's own `clang` (16 or newer) compiles and links
the game's program; this project does not redistribute it. The runtime object files in `recipe/objs` were built with
clang 19.1.7.

## Vulkan headers, Zydis, toml++

The Vulkan-Headers (Apache-2.0 / MIT), Zydis (MIT) and toml++ (MIT) sources are used in building `crimsonskies`,
the game's runtime objects and `xbe_recomp`; see the notices above and each project's license.
