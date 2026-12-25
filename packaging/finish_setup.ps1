# Run once after installing AquaTrack+: gets FFmpeg (to play video) and a
# Python environment with the detector's libraries (about 3 GB with a graphics
# card). Safe to run again; it only adds what is missing.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
try {
    if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
        Write-Host "Installing FFmpeg..."
        winget install --id Gyan.FFmpeg -e --accept-source-agreements --accept-package-agreements
    }
    if (-not (Test-Path ".venv\Scripts\python.exe")) {
        if (-not (Get-Command py -ErrorAction SilentlyContinue)) {
            Write-Host "Installing Python 3.12..."
            winget install --id Python.Python.3.12 -e --accept-source-agreements --accept-package-agreements
            $env:Path = [Environment]::GetEnvironmentVariable("Path", "User") + ";" + $env:Path
        }
        py -3 -m venv .venv
        if ($LASTEXITCODE -ne 0) { throw "Python could not make its environment" }
    }
    $python = ".venv\Scripts\python.exe"
    & $python -m pip install --upgrade pip
    if (Get-Command nvidia-smi -ErrorAction SilentlyContinue) {
        & $python -m pip install torch torchvision --index-url https://download.pytorch.org/whl/cu128
        if ($LASTEXITCODE -ne 0) { throw "PyTorch could not be installed" }
    }
    & $python -m pip install -e .
    if ($LASTEXITCODE -ne 0) { throw "The detector's libraries could not be installed" }
    Write-Host "`nAquaTrack+ is ready. Restart it if it is open."
} catch {
    Write-Host "`nSetup stopped: $_" -ForegroundColor Red
}
if ([Environment]::UserInteractive) { cmd /c pause }
