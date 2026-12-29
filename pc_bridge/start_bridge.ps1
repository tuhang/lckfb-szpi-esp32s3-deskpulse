$ErrorActionPreference = "Stop"
$py = "E:\PlatformIO\venv\Scripts\python.exe"
$script = Join-Path $PSScriptRoot "bridge.py"
& $py -u $script
