$ErrorActionPreference = "Stop"
$env:RUSTUP_HOME = "E:\Rust\rustup"
$env:CARGO_HOME = "E:\Rust\cargo"
$env:CARGO_TARGET_DIR = "E:\Rust\target-deskpulse"
$env:PATH = "E:\Rust\cargo\bin;E:\Rust\w64devkit\bin;$env:PATH"

Push-Location $PSScriptRoot
try {
    & cargo build --release
    if ($LASTEXITCODE -ne 0) { throw "cargo build failed with exit code $LASTEXITCODE" }
    $exe = "E:\Rust\target-deskpulse\release\DeskPulse.exe"
    $destDir = "E:\DeskPulse"
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null
    Stop-Process -Name "DeskPulse","esp32_msp_daemon" -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 350
    Copy-Item -Force $exe (Join-Path $destDir "DeskPulse.exe")
    Copy-Item -Force (Join-Path $PSScriptRoot "assets\deskpulse.ico") (Join-Path $destDir "deskpulse.ico")
    Write-Output "Built & deployed: $destDir\DeskPulse.exe"
} finally {
    Pop-Location
}
