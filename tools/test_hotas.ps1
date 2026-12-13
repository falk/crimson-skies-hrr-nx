# Builds and runs tools/test_hotas.cpp (flight stick mapper + virtual SDL joysticks). Needs a configured release build
# (out\build\release, for SDL3 and toml++); no hardware, no game.
$root = Split-Path $PSScriptRoot
$b = Join-Path $root 'out\build\release'
$out = Join-Path $root 'work\test_hotas.exe'
& 'C:\Program Files\LLVM\bin\clang++.exe' -std=c++20 -O1 -o $out "$root\tools\test_hotas.cpp" `
    "-I$root\tools\test_stubs" "-I$root\sdk\runtime" "-I$b\_deps\sdl3-src\include" "-I$b\_deps\tomlplusplus-src\include" `
    "$b\_deps\sdl3-build\SDL3-static.lib" -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion `
    -lsetupapi -lshell32 -ladvapi32 -lcfgmgr32 -Wno-deprecated-declarations
if ($LASTEXITCODE -ne 0) { exit 1 }
& $out
exit $LASTEXITCODE
