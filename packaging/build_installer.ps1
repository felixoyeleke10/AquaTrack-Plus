# Builds AquaTrack+ for other computers:
#   dist\AquaTrack-<version>\            a folder that runs as it is
#   dist\AquaTrack-<version>-setup.exe   an installer, if Inno Setup 6 is here
#
#   powershell -ExecutionPolicy Bypass -File packaging\build_installer.ps1
#
# FFmpeg and Python are not included: "Finish setup" on the target computer
# (packaging\finish_setup.ps1) installs them from their own publishers.
param([string]$BuildDir = "build_dist")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
$version = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(AquaTrack VERSION ([\d.]+)').Groups[1].Value
if (-not $version) { throw "No version in CMakeLists.txt" }

$env:BUILD_DIR = $BuildDir
$env:BUILD_TYPE = "Release"
& (Join-Path $root "build_cpp.bat")
if ($LASTEXITCODE -ne 0) { throw "The build failed" }

$target = Join-Path $root "dist\AquaTrack-$version"
if (Test-Path $target) { Remove-Item $target -Recurse -Force -Confirm:$false }
New-Item -ItemType Directory -Force "$target\src" | Out-Null
Copy-Item "$BuildDir\AquaTrack.exe", "$BuildDir\aquatrack-cli.exe" $target
& "C:\Qt\6.7.2\msvc2019_64\bin\windeployqt.exe" --release --no-translations "$target\AquaTrack.exe" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }
# Microsoft's C++ runtime, for computers that do not have it.
$runtime = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT",
    "$env:ProgramFiles\Microsoft Visual Studio\*\*\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory -ErrorAction SilentlyContinue |
    Sort-Object FullName | Select-Object -Last 1
if (-not $runtime) { throw "Microsoft's C++ runtime files were not found beside Visual Studio" }
Copy-Item "$($runtime.FullName)\*.dll" $target
Copy-Item "src\aquatrack" "$target\src\aquatrack" -Recurse
Get-ChildItem "$target\src" -Recurse -Directory -Filter "__pycache__" | Remove-Item -Recurse -Force -Confirm:$false
Copy-Item "pyproject.toml", "README.md", "packaging\finish_setup.ps1" $target
Copy-Item "third_party\phosphor\LICENSE" "$target\LICENSE-phosphor-icons.txt"
Write-Host "Made $target"

$inno = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if ($inno) {
    & $inno "/DVersion=$version" "packaging\AquaTrack.iss"
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed" }
} else {
    Write-Host "Inno Setup 6 is not installed, so no setup.exe was made (winget install JRSoftware.InnoSetup)."
}
