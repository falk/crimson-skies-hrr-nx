# Builds tools/test_store_import.cpp with src/common/store_import.cpp (clang, no game, no SDK) into work\test_store_import.exe.
$root = Split-Path $PSScriptRoot
$out = Join-Path $root 'work\test_store_import.exe'
& 'C:\Program Files\LLVM\bin\clang++.exe' -std=c++20 -O2 -municode -DUNICODE -D_UNICODE -o $out "$root\tools\test_store_import.cpp" "$root\src\common\store_import.cpp" "-I$root\src\common" -lbcrypt -lkernel32 -Wall -Wextra
exit $LASTEXITCODE
