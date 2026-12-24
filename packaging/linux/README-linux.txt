Crimson Skies: High Road to Revenge - Linux (experimental)
==========================================================

An unofficial native port of the original Xbox game, made by static recompilation. This archive holds no game data
and none of the game's code: the game's program is built on YOUR computer, once, from YOUR copy of the disc.

What you need
  - a 64-bit Linux with glibc 2.35 or newer (Ubuntu 22.04, Debian 12 and newer) and a Vulkan graphics
    driver (Mesa or NVIDIA)
  - clang 16 or newer and your system's C++ development files (gcc cannot build the game):
      Ubuntu 24.04 or newer, Debian 13 or newer:  sudo apt install clang build-essential
      Debian 12:                                  sudo apt install clang-16 build-essential
      Ubuntu 22.04:  its own clang is too old. Install clang 18 from https://apt.llvm.org, then
                     sudo apt install build-essential
      Fedora:                                     sudo dnf install clang gcc-c++
      Arch:                                       sudo pacman -S clang base-devel
    Only clang 19 (Ubuntu 24.04) and clang 18 (Ubuntu 22.04) have been tried. If your clang has another name, start with CXX=/path/to/clang++
  - SteamOS / Steam Deck: this Linux version does not support it yet. Use the Windows version through Proton.
  - curl, tar and sha256sum (on every normal install; used once to fetch Microsoft's shader compiler)
  - about 1 GB of free disk space while it builds, and an internet connection for that first start
  - your own disc image (.iso) of Crimson Skies: High Road to Revenge for the original Xbox, USA retail (MS-033),
    or a folder holding its extracted files with default.xbe

Start it
  1. Unpack the archive anywhere you can write (that is where the game keeps its files, see below).
  2. In a terminal inside the unpacked folder:
         ./crimsonskies --game /path/to/your-disc.iso
  3. The first start takes a few minutes (about half a minute on a fast 16-core PC): it translates the game's code,
     fetches Microsoft's shader compiler (DXC, 12 MB, checked against a fixed checksum), compiles and links. It
     prints "progress" lines as it goes. Every later start goes straight into the game.
  The build is done again by itself when the disc image, the game version or your compiler changes.
  Options for the driver: --rebuild (build again), --build-only (build, do not start). Any other option goes to
  the game: --renderer null|vulkan (vulkan is the default), --audio null|sdl, --seconds N (quit after N seconds).

Picture sharpness
  The game is drawn at the size the picture has in the window, so a bigger (or maximized) window is sharper. If it
  runs slowly, draw it smaller: add --render-percent 75 (or 50) to the start command, or put this line in
  data/settings.toml (make the file if it is not there):
    render_percent = 75
  100 is the default, 67 on a 1280x720 window is about the original 480 lines, above 100 draws bigger and averages
  down. From 20 to 300; the command line wins over the file.

Where files go (portable by default)
  Everything is written in a folder named data beside crimsonskies, so the whole game lives in the folder you
  unpacked and moving or deleting that folder moves or removes it all:
    data/gamecode/   the game's program made on your computer, and build.log
    data/dxc/        the shader compiler
    data/hdd/        the game's saves (hdd/E/UDATA)
    data/logs/       one log per run (send the newest one, and crash.txt if there is one, with a bug report)
    data/screenshots/ pictures taken with F12, data/shadercache/ compiled shaders, data/settings.toml
  If the folder you unpacked into is read only (for example /opt or a system folder), the game falls back to
  ~/.local/share/CrimsonSkies (or $XDG_DATA_HOME/CrimsonSkies) and ~/.config/CrimsonSkies for settings. RecompLauncher
  sets RECOMPLAUNCHER_DATA, which wins over both. A file named portable.txt beside crimsonskies keeps everything
  directly in that folder instead of data/ (no longer needed). Deleting data/gamecode only makes the next start rebuild.

With RecompLauncher
  RecompLauncher (https://recomplauncher.com) installs this archive, runs "Set Up" (the build above, with a progress
  bar), then starts the game. It shows your saves, logs and screenshots folders. The same needs apply: install clang
  first, or Set Up stops and says so.

If something goes wrong
  - "clang is needed" or "cannot build a test program": install what is listed above, then start again. If the
    message says "cannot find -lstdc++", also install libstdc++-NN-dev, NN being your newest gcc (e.g. 12 or 14).
  - "is not a release this version supports": the disc image is not the USA retail game (MS-033).
  - A failed build keeps the compiler's messages in data/gamecode/build.log (or trial.log). Send it with a report:
    it names your system and compiler.
  - Linux support is new. So far it has been tested on one PC (Ubuntu 24.04 and 22.04 under WSL2); real graphics cards,
    sound hardware, SteamOS and other distributions are not yet tested, and it may not work. Please report what
    you find at https://github.com/nacholuver1/Crimson-Skies-High-Road-To-Revenge-Repo/issues with the newest log.
  The Windows-only extras (launcher settings page, AI cutscenes and textures, Store import, VR, stereoscopic 3D)
  are not part of the Linux build yet. See README.txt of the Windows release for the game's features.

Credits and licenses
  AI-assisted: the code, build scripts, debugging and documentation were written by Claude (Anthropic's AI, via
  Claude Code), directed and play-tested by nacholuver1.
  Built on Xbox XBE Recomp by TGP482 (https://github.com/TGP482/XboxXBERecomp), with fixes from its open pull
  requests by maxscipio, paulohenriquesn and yacineolivier-maker. The Linux build is adapted from falk's headless
  Linux harness for this game (https://github.com/falk/crimson-skies-hrr-nx, MIT).
  Shaders are compiled with Microsoft's DirectX Shader Compiler (https://github.com/microsoft/DirectXShaderCompiler,
  LLVM Release License with Microsoft's terms), fetched from Microsoft's own release on your computer and not part
  of this archive. The window, input and sound use SDL3 (https://libsdl.org, zlib license), linked in. The game's
  code is built with your own clang/LLVM (Apache-2.0 with LLVM exceptions).
  Full notices: THIRD_PARTY_NOTICES.txt and the licenses folder.
  Crimson Skies is a trademark of Microsoft; this project is not affiliated with or endorsed by Microsoft.
