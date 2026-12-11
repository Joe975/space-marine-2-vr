# Tries to reproduce the stereo slowdown seen after a SteamVR standby wake (docs/HANGAR_PERF_2026-12-11.md)
# without anyone in the headset: launch to the hangar with a scripted head, then fire SteamVR triggers
# with pauses between them, writing each one's wall-clock time to markers.txt so the mod log's
# VrSession status lines (session state, per_eye_hz, oldest_pose_age_ms, submit_cpu_ms) can be read
# around it. Closes the game at the end; the launcher removes the mod files.
#
# Usage: standby-probe.ps1 [-Triggers 'event,dashboard'] [-Settle 40] [-After 60]
#   event      send VREvent_EnterStandbyMode (106), wait 20 s, then VREvent_LeaveStandbyMode (107)
#   dashboard  show the SteamVR dashboard for 15 s, then hide it
#   timeout    set power.turnOffScreensTimeout to 1 s for 20 s, then back to its value (real standby
#              needs the proximity sensor uncovered, so this only works with the paper removed)
# Take the session:game-vr lease first. Output: build\drive\standby_probe_<stamp>\.
param([string]$Triggers = 'event,dashboard', [int]$Settle = 40, [int]$After = 60)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
# SteamVR's install folder, from the OpenVR registry file every SteamVR install writes.
$paths = [IO.File]::ReadAllText((Join-Path $env:LOCALAPPDATA 'openvr\openvrpaths.vrpath')) | ConvertFrom-Json
$vrcmd = @($paths.runtime | ForEach-Object { Join-Path $_ 'bin\win64\vrcmd.exe' } | Where-Object { Test-Path $_ })[0]
if (-not $vrcmd) { throw 'vrcmd.exe not found under the SteamVR runtime in openvrpaths.vrpath.' }
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$out = Join-Path $root "build\drive\standby_probe_$stamp"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$markers = Join-Path $out 'markers.txt'
function Mark([string]$what) { $line = "$(Get-Date -Format 'HH:mm:ss') $what"; Add-Content -Path $markers -Value $line; Write-Output $line }
function Vr([string[]]$arguments) { & $vrcmd @arguments 2>&1 | Out-Null }

$tag = "standby_probe_$stamp"
& (Join-Path $PSScriptRoot 'drive-game.ps1') -Launch "-Controls -Gestures -TestDriver -ScriptedHead -Trace -Seconds 1200 -Tag $tag" `
    -Do 'continue,keys:ESC,wait:2,keys:ESC,wait:5' -RequireStereo -OutDir (Join-Path $out 'drive')
if ($LASTEXITCODE -ne 0) { throw "Never reached stereo in the hangar (drive exit $LASTEXITCODE)." }
try {
    Mark 'hangar'; Start-Sleep -Seconds $Settle
    foreach ($trigger in $Triggers.Split(',')) {
        switch ($trigger.Trim()) {
            'event' { Mark 'event enter_standby'; Vr '--send-vrevent', '106'; Start-Sleep 20; Mark 'event leave_standby'; Vr '--send-vrevent', '107' }
            'dashboard' { Mark 'dashboard show'; Vr '--showdashboard'; Start-Sleep 15; Mark 'dashboard hide'; Vr '--hidedashboard' }
            'timeout' {
                $old = ((& $vrcmd --settings-float power.turnOffScreensTimeout) -split '=')[-1]
                Mark "timeout 1 (was $old)"; Vr '--set-settings-float', 'power.turnOffScreensTimeout', '1'; Start-Sleep 20
                Mark "timeout $old"; Vr '--set-settings-float', 'power.turnOffScreensTimeout', $old
            }
            default { throw "unknown trigger '$trigger'" }
        }
        Start-Sleep -Seconds $After; Mark "after $trigger"
    }
} finally {
    Get-Process 'Warhammer 40000 Space Marine 2 - Retail' -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Seconds 40
    $run = Get-ChildItem (Join-Path $root 'build\run') -Directory | Where-Object Name -like "*_$tag" | Sort-Object Name | Select-Object -Last 1
    if ($run) { Set-Content -Path (Join-Path $out 'run.txt') -Value $run.FullName }
    Mark 'done'
}
