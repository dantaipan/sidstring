# Builds SIDstring for Windows (x64): the standalone app (with ASIO) and the VST3, in an installer
# made with Inno Setup: dist\SIDstring-<version>-Setup.exe. Unsigned for now. Adapted from SIDwire's.
#
# Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake, and Inno Setup 6.
# Configuring downloads Steinberg's ASIO SDK (see CMakeLists.txt).
# Run from anywhere:   powershell -ExecutionPolicy Bypass -File tools\make_release_windows.ps1
#
# The version is the CMake project version (CMakeLists.txt). Attach the installer to the GitHub
# release v<version>, next to the macOS disk image (the Windows CI job does this on a v* tag).

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..")
Set-Location $root

$version = (Select-String -Path "CMakeLists.txt" -Pattern 'project\(SIDstring VERSION ([0-9.]+)').Matches[0].Groups[1].Value
foreach ($sub in @("external\JUCE\CMakeLists.txt", "external\sidwire\cpp\core\CMakeLists.txt")) {
    if (-not (Test-Path $sub)) { throw "$sub is missing: git submodule update --init --recursive" }
}

$iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    foreach ($dir in @("${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6", "$env:LOCALAPPDATA\Programs\Inno Setup 6")) {
        if (Test-Path "$dir\ISCC.exe") { $iscc = "$dir\ISCC.exe"; break }
    }
}
if (-not $iscc) { throw "Inno Setup 6 not found (winget install JRSoftware.InnoSetup)" }

Write-Host "== Building SIDstring $version (Windows x64)"
cmake --preset win-dist | Out-Null
if ($LASTEXITCODE) { throw "configure failed" }
cmake --build --preset win-dist --parallel
if ($LASTEXITCODE) { throw "build failed" }

$artefacts = Join-Path $root "build\win-dist\plugin\SidString_artefacts\Release"
foreach ($f in @("Standalone\SIDstring.exe", "VST3\SIDstring.vst3")) {
    if (-not (Test-Path (Join-Path $artefacts $f))) { throw "missing $f in $artefacts" }
}

Write-Host "== Installer"
$out = Join-Path $root "dist"
New-Item -ItemType Directory -Force $out | Out-Null
& $iscc /Q "/DAppVersion=$version" "/DArtefacts=$artefacts" "/DOutDir=$out" "tools\windows\sidstring.iss"
if ($LASTEXITCODE) { throw "iscc failed" }

$setup = Join-Path $out "SIDstring-$version-Setup.exe"
$sha = (Get-FileHash -Algorithm SHA256 $setup).Hash.ToLower()
Write-Host "== Done: $setup"
Write-Host "SHA-256: $sha"
