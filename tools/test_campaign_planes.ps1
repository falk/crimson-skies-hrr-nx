# Builds tools/test_campaign_planes.cpp with the parts of src/common/campaign_*.cpp that need no game (clang, no SDK) into work\test_campaign_planes.exe.
# clang++ from PATH (a Visual Studio "x64 Native Tools" prompt with C++ Clang tools), or LLVM's own install.
$root = Split-Path $PSScriptRoot
$clang = Get-Command clang++ -ErrorAction SilentlyContinue
$clang = if ($clang) { $clang.Source } else { 'C:\Program Files\LLVM\bin\clang++.exe' }
New-Item -ItemType Directory -Force "$root\work" | Out-Null
$flags = '-O2', '-DMINIZ_NO_ZLIB_COMPATIBLE_NAMES', '-DMINIZ_NO_DEFLATE_APIS', '-D_CRT_SECURE_NO_WARNINGS', "-I$root\src\common", "-I$root\third_party\miniz"
& $clang @flags -x c -c -o "$root\work\miniz.o" "$root\third_party\miniz\miniz.c"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$parts = 'build', 'files', 'paint', 'pictures', 'tables' | ForEach-Object { "$root\src\common\campaign_$_.cpp" }
& $clang -std=c++20 @flags -Wall -Wextra -o "$root\work\test_campaign_planes.exe" "$root\tools\test_campaign_planes.cpp" @parts "$root\work\miniz.o"
exit $LASTEXITCODE
