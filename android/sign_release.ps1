# Signs the release APK with your own key. Run it yourself: it asks for the key's password, which is never stored.
#   powershell -ExecutionPolicy Bypass -File android\sign_release.ps1
# Needs JAVA_HOME and ANDROID_SDK, or an env_local.ps1 in the work folder (the folder holding the clone, or CS_WORK).
# The very first time, add -NewKey to make the key. BACK UP the key file and remember the password: without both, no update can ever be
# installed over the app (players would have to uninstall it and lose their saves).
param([switch]$NewKey, [string]$Name = 'Crimson Skies Recomp builder')
$ErrorActionPreference = 'Stop'
$root = if ($env:CS_WORK) { $env:CS_WORK } else { Split-Path (Split-Path $PSScriptRoot) }
if (Test-Path "$root\env_local.ps1") { . "$root\env_local.ps1" }
$sdk = if ($env:ANDROID_SDK) { $env:ANDROID_SDK } else { $env:ANDROID_HOME }
if (-not $env:JAVA_HOME -or -not $sdk) { throw "Set JAVA_HOME and ANDROID_SDK (or put them in $root\env_local.ps1)" }
$keytool = "$env:JAVA_HOME\bin\keytool.exe"
$tools = if ($env:CS_BUILD_TOOLS) { $env:CS_BUILD_TOOLS } else { '37.0.0' }
$signer = "$sdk\build-tools\$tools\apksigner.bat"
$key = "$root\keys\crimsonskies-release.jks"
$in = "$root\apk\CrimsonSkies-release-unsigned.apk"
$out = "$root\apk\CrimsonSkies-Android-arm64.apk"

if (-not (Test-Path $in)) { throw "No unsigned APK: build it first (build_apk.sh release)" }
if ($NewKey -and (Test-Path $key)) { throw "A key already exists: run without -NewKey ($key)" }
if (-not (Test-Path $key)) {
    # a new key by accident would sign an app that cannot update the one players have
    if (-not $NewKey) { throw "The signing key is missing ($key). Restore your backup. Only for the very first release: add -NewKey" }
    New-Item -ItemType Directory -Force (Split-Path $key) | Out-Null
    Write-Host "Making your signing key. Choose a password (6 or more characters) and write it down."
    & $keytool -genkeypair -keystore $key -alias crimsonskies -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=$Name"
    if ($LASTEXITCODE -ne 0) { throw "The key was not made" }
}
& $signer sign --ks $key --ks-key-alias crimsonskies --out $out $in
if ($LASTEXITCODE -ne 0) { throw "Signing failed" }
& $signer verify $out
if ($LASTEXITCODE -ne 0) { throw "The signed APK did not verify" }
Write-Host ""
Write-Host "Signed: $out"
Write-Host "Back up this key file somewhere off this PC: $key"
