# Registers a hidden Scheduled Task that runs pc_stats.py at every user logon.
# Re-running this script is safe — it overwrites the existing task.

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$scriptPath = Join-Path $here "pc_stats.py"
$venvPythonW = Join-Path $here ".venv\Scripts\pythonw.exe"

if (-not (Test-Path $venvPythonW)) {
    Write-Error "Venv not found at $venvPythonW. Run: python -m venv .venv ; .\.venv\Scripts\Activate.ps1 ; pip install -r requirements.txt"
    exit 1
}
if (-not (Test-Path $scriptPath)) {
    Write-Error "pc_stats.py not found at $scriptPath"
    exit 1
}

$taskName = "ESP32 CYD PC Stats"

$action = New-ScheduledTaskAction `
    -Execute $venvPythonW `
    -Argument ('"{0}" --port auto' -f $scriptPath) `
    -WorkingDirectory $here

$trigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
# Wait 15s after logon so USB enumeration finishes before we probe ports.
$trigger.Delay = "PT15S"

$settings = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -StartWhenAvailable `
    -ExecutionTimeLimit (New-TimeSpan -Seconds 0) `
    -RestartCount 999 `
    -RestartInterval (New-TimeSpan -Minutes 1) `
    -MultipleInstances IgnoreNew

$principal = New-ScheduledTaskPrincipal `
    -UserId "$env:USERDOMAIN\$env:USERNAME" `
    -LogonType Interactive `
    -RunLevel Limited

Register-ScheduledTask `
    -TaskName $taskName `
    -Action $action `
    -Trigger $trigger `
    -Settings $settings `
    -Principal $principal `
    -Description "Sends PC stats over serial to the ESP32 CYD dashboard. Auto-detects the board by USB VID/PID." `
    -Force | Out-Null

Write-Host "Registered scheduled task: $taskName"
Write-Host "It will start automatically 15s after each logon, hidden (no console window)."
Write-Host ""
Write-Host "Start it now:    Start-ScheduledTask -TaskName '$taskName'"
Write-Host "Stop it:         Stop-ScheduledTask  -TaskName '$taskName'"
Write-Host "Check status:    Get-ScheduledTaskInfo -TaskName '$taskName'"
Write-Host "Uninstall:       .\uninstall_autostart.ps1"
