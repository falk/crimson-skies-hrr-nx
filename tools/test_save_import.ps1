# Builds tools/test_save_import.cpp with src/common/save_import.cpp (clang, no game, no SDK) and runs it.
$root = Split-Path $PSScriptRoot
New-Item -ItemType Directory -Force (Join-Path $root 'work') | Out-Null
$out = Join-Path $root 'work\test_save_import.exe'
& 'C:\Program Files\LLVM\bin\clang++.exe' -std=c++20 -O2 -DUNICODE -D_UNICODE -o $out "$root\tools\test_save_import.cpp" "$root\src\common\save_import.cpp" "-I$root\src\common" -lbcrypt -Wall -Wextra
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $out
exit $LASTEXITCODE
