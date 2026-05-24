# Launches the PC stats agent. Activates .venv if present, then runs pc_stats.py.

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $here

$venvActivate = Join-Path $here ".venv\Scripts\Activate.ps1"
if (Test-Path $venvActivate) {
    . $venvActivate
}

$port = if ($env:ESP_PORT) { $env:ESP_PORT } else { "COM15" }
$baud = if ($env:ESP_BAUD) { $env:ESP_BAUD } else { "115200" }

python pc_stats.py --port $port --baud $baud
