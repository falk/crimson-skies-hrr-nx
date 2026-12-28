# Packs the player download: dist\CrimsonSkiesRecomp-<version>-win64.zip
# Contents: CrimsonSkies.exe, the Visual C++ runtime, Microsoft's shader compiler (d3dcompiler_47.dll), compiler\
# (the recompiler, Clang and LLD that build the game's
# code on the player's PC at first start, from their own default.xbe), an empty assets\ folder, README.txt and
# licenses\. Never any game data or generated code: compiler\work\ stays out, and a guard refuses game files.
#
# The version is CMakeLists.txt's project(VERSION): the exe shows it and its updater compares it with GitHub's latest
# release, so bump it there first. The zip's name and folder must stay CrimsonSkiesRecomp-<version>-win64: the updater
# looks for the release file ending in -win64.zip and the folder holding CrimsonSkies.exe.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 [-Version 1.9.0] [-NoBuild]
param(
    [string]$Version,
    [switch]$NoBuild
)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$cmakeVersion = [regex]::Match((Get-Content (Join-Path $root "CMakeLists.txt") -Raw), 'project\(crimsonskies VERSION ([0-9.]+)').Groups[1].Value
if (-not $cmakeVersion) { throw "no project(crimsonskies VERSION x.y.z) in CMakeLists.txt" }
if (-not $Version) { $Version = $cmakeVersion }
if ($Version -ne $cmakeVersion) { throw "-Version $Version differs from CMakeLists.txt's ${cmakeVersion}: bump it there (the exe reports it)" }
$bin = Join-Path $root "out\build\release"
$name = "CrimsonSkiesRecomp-$Version-win64"
$dist = Join-Path $root "dist"
$stage = Join-Path $dist $name
$zip = Join-Path $dist "$name.zip"

# third-party licence texts: licenses\MANIFEST.tsv names them; checked before anything is built or removed
$licSrc = Join-Path $root "licenses"
$rows = @(Get-Content (Join-Path $licSrc "MANIFEST.tsv") | Where-Object { $_ -and -not $_.StartsWith('#') } |
    ForEach-Object { , ($_ -split "`t") })
$listed = @($rows | ForEach-Object { $_[1] }) + "MANIFEST.tsv"
$unlisted = @(Get-ChildItem $licSrc -File | Where-Object { $_.Name -notin $listed })
if ($unlisted) { throw "licenses\ files not in MANIFEST.tsv: $($unlisted.Name -join ', ')" }
$winTexts = @($rows | Where-Object { $_[0].Contains('w') } | ForEach-Object { $_[1] })
$missing = @($winTexts | Where-Object { -not (Test-Path (Join-Path $licSrc $_)) })
if ($missing) { throw "licence texts missing from licenses\: $($missing -join ', ')" }

if (-not $NoBuild) {
    $env:CI = "1"  # build.bat: no prompts
    cmd /c "`"$(Join-Path $root 'build.bat')`""
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
}

# the Visual C++ runtime the executables import, beside them, so a fresh Windows needs nothing more
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory | Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw "Visual C++ runtime not found: install Visual Studio with the C++ workload" }

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
if (Test-Path $zip) { Remove-Item -Force $zip }
New-Item -ItemType Directory -Force $stage, (Join-Path $stage "assets"), (Join-Path $stage "compiler") | Out-Null

Copy-Item (Join-Path $bin "CrimsonSkies.exe") $stage
# Microsoft's shader compiler from the Windows SDK's redistributable folder, beside the exe: Proton/Wine (Steam Deck,
# Linux) loads it before its own d3dcompiler_47, which fails on the renderer's shaders and leaves the screen black
$d3dc = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\Redist\D3D\x64\d3dcompiler_47.dll" -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $d3dc) { throw "d3dcompiler_47.dll not found in the Windows SDK's Redist\D3D\x64: install the Windows SDK" }
Copy-Item $d3dc.FullName $stage
# the Khronos OpenXR loader (Apache-2.0, built from the release-1.1.65 tag; the game loads it only when VR is asked for)
$xrl = Join-Path $bin "openxr_loader.dll"
if (-not (Test-Path $xrl)) { throw "openxr_loader.dll not found beside the built exe" }
Copy-Item $xrl $stage
foreach ($dll in "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll") {
    Copy-Item (Join-Path $crt.FullName $dll) $stage
    Copy-Item (Join-Path $crt.FullName $dll) (Join-Path $stage "compiler")  # xbe_recomp.exe looks beside itself
}
$compiler = Join-Path $bin "compiler"
foreach ($item in "xbe_recomp.exe", "clang.exe", "lld-link.exe", "LLVM-LICENSE.txt", "CrimsonSkies.lib", "config", "include", "xdk") {
    Copy-Item (Join-Path $compiler $item) (Join-Path $stage "compiler") -Recurse
}
Copy-Item (Join-Path $root "release\README.txt") $stage
# RecompLauncher's setup and settings: read from the release, next to CrimsonSkies.exe
Copy-Item (Join-Path $root "recomplauncher.json") $stage
Set-Content -Path (Join-Path $stage "assets\PUT YOUR GAME HERE.txt") -Encoding ascii -Value @(
    "Optional: put your own Crimson Skies: High Road to Revenge (Xbox, USA) disc image (.iso) or the extracted disc",
    "files (default.xbe beside its folders) here. Or pick your game in the launcher's Game row instead. See README.txt.")

# licenses: this project, the SDK and the notices, then every third-party text MANIFEST.tsv lists for Windows
$lic = Join-Path $stage "licenses"
New-Item -ItemType Directory -Force $lic | Out-Null
Copy-Item (Join-Path $root "LICENSE") (Join-Path $lic "crimson-skies-recomp.txt")
Copy-Item (Join-Path $root "THIRD_PARTY_NOTICES.md") $lic
Copy-Item (Join-Path $root "sdk\runtime\third_party\openxr\LICENSE") (Join-Path $lic "openxr.txt")
Copy-Item (Join-Path $root "sdk\LICENSE") (Join-Path $lic "xboxxberecomp.txt")
Copy-Item (Join-Path $root "sdk\THIRD_PARTY.txt") (Join-Path $lic "xboxxberecomp-third-party.txt")
foreach ($f in $winTexts) { Copy-Item (Join-Path $licSrc $f) $lic }
# the texts are tied to versions: stop when what the build used differs from the committed copy
function Get-Text($path) { (Get-Content -Raw -LiteralPath $path).Replace("`r`n", "`n").TrimEnd() }
$deps = Join-Path $bin "_deps"
foreach ($d in @(@("zydis-src\LICENSE", "zydis.txt"), @("zydis-src\dependencies\zycore\LICENSE", "zycore.txt"),
                 @("tomlplusplus-src\LICENSE", "tomlplusplus.txt"), @("imgui-src\LICENSE.txt", "dear-imgui.txt"),
                 @("sdl3-src\LICENSE.txt", "sdl3.txt"), @("..\compiler\LLVM-LICENSE.txt", "llvm.txt"))) {
    if ((Get-Text (Join-Path $deps $d[0])) -cne (Get-Text (Join-Path $licSrc $d[1]))) {
        throw "licenses\$($d[1]) differs from the build's $($d[0]): update licenses\ and MANIFEST.tsv" }
}
$clang = (& (Join-Path $compiler "clang.exe") --version | Select-Object -First 1)
if ($clang -notmatch 'version 23\.1\.6\b') { throw "compiler is '$clang', licenses\ covers LLVM 23.1.6: update the texts and this check" }

# guard: nothing from the game, no generated code, no player files
$bad = Get-ChildItem $stage -Recurse -File | Where-Object {
    # .mp4/.png: AI cutscenes and textures, made from the game on a player's PC, are never shipped
    $_.Extension -in '.xbe', '.iso', '.xiso', '.bik', '.xmv', '.zip', '.bin', '.xbx', '.dll', '.mp4', '.png' -and
    $_.Name -notin 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'd3dcompiler_47.dll', 'openxr_loader.dll' -or
    $_.Name -eq 'settings.toml' -or $_.FullName -like '*\work\*' -or $_.FullName -like '*\generated\*' -or
    $_.Name -like 'x86_recomp*'
}
if ($bad) { throw "game, generated or player files in the release: $($bad.FullName -join ', ')" }

# Not Compress-Archive: Windows PowerShell 5.1 writes backslashes into entry names, so on Linux every
# file extracts as one file named "folder\file" (issue #21). Entry names here use "/" as the zip spec says.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
if (Test-Path $zip) { Remove-Item $zip -Force }
$zipTmp = "$zip.tmp"  # a failed run never leaves a half-written release zip
if (Test-Path $zipTmp) { Remove-Item $zipTmp -Force }
$stageItem = Get-Item $stage
$base = $stageItem.Parent.FullName.TrimEnd('\') + '\'
$za = [System.IO.Compression.ZipFile]::Open($zipTmp, 'Create')
try {
    $files = @(Get-ChildItem $stage -Recurse -File)
    foreach ($f in $files) {
        $entry = $f.FullName.Substring($base.Length).Replace('\', '/')
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $f.FullName, $entry, 'Optimal')
    }
    # empty folders (none today: assets\ holds a placeholder file) need their own entry, with a trailing "/"
    foreach ($d in Get-ChildItem $stage -Recurse -Directory) {
        if (-not (Get-ChildItem -LiteralPath $d.FullName | Select-Object -First 1)) {
            [void]$za.CreateEntry($d.FullName.Substring($base.Length).Replace('\', '/') + '/')
        }
    }
} finally { $za.Dispose() }
# assert: no backslash in any entry name
$za = [System.IO.Compression.ZipFile]::OpenRead($zipTmp)
try {
    $badNames = @($za.Entries | Where-Object { $_.FullName.Contains('\') })
    $fileEntries = @($za.Entries | Where-Object { -not $_.FullName.EndsWith('/') }).Count
} finally { $za.Dispose() }
if ($badNames.Count) { throw "zip entries with backslashes: $($badNames.Count)" }
if ($fileEntries -ne $files.Count) { throw "zip holds $fileEntries files, staging has $($files.Count)" }
Move-Item $zipTmp $zip
$size = [math]::Round((Get-Item $zip).Length / 1MB, 1)
"Release: $zip ($size MB)"
