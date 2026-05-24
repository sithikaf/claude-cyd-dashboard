# Removes the ESP32 CYD PC Stats scheduled task.

$ErrorActionPreference = "Stop"
$taskName = "ESP32 CYD PC Stats"

if (Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue) {
    Stop-ScheduledTask  -TaskName $taskName -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
    Write-Host "Removed scheduled task: $taskName"
} else {
    Write-Host "No scheduled task named '$taskName' found."
}
