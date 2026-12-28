# Builds tools/test_xbe_merge.cpp with src/common/xbe_merge.cpp (clang, no game, no SDK) into work\test_xbe_merge.exe.
# clang++ from PATH (a Visual Studio "x64 Native Tools" prompt with C++ Clang tools), or LLVM's own install.
$root = Split-Path $PSScriptRoot
$clang = Get-Command clang++ -ErrorAction SilentlyContinue
$clang = if ($clang) { $clang.Source } else { 'C:\Program Files\LLVM\bin\clang++.exe' }
New-Item -ItemType Directory -Force "$root\work" | Out-Null
& $clang -std=c++20 -O2 -o "$root\work\test_xbe_merge.exe" "$root\tools\test_xbe_merge.cpp" "$root\src\common\xbe_merge.cpp" "-I$root\src\common" -lbcrypt -Wall -Wextra
exit $LASTEXITCODE
