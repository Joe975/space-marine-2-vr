# Controlled, interleaved A/B of mod DLL builds in one level (docs/validation/avarax-cpu-ab-2026-12-20.md).
# Each entry of -Order is one game launch with that arm's DLL; every launch uses the same launcher,
# flags, save (drive-game.ps1 'continue') and scripted windows, so arms differ only by DLL. Unprofiled:
# no -PerfCampaign/-Profile/-PerformanceProbes; the external companion records PresentMon and
# nvidia-smi, and ab-cpu-sampler.ps1 records game cores and other host CPU at 1 Hz.
#
#   scripts\ab-clean-runner.ps1 -OutDir G:\work\sm2-vr\clean-ab-20261220\run `
#       -Arm 'master=G:\...\build-master\bin\dxgi.dll','p05=G:\...\build-p05\bin\dxgi.dll' `
#       -Order master,p05,master,p05
#
# Hold session:game-vr, gpu:0 and checkout:sm2-vr:main while it runs: it swaps the main checkout's
# build\mod\bin\dxgi.dll (backed up and restored at the end, also after a failure). Leave the keyboard
# and mouse alone: the menus and windows need the game in front. Then:
#   .venv\Scripts\python.exe scripts\ab_clean_summary.py <OutDir>
param(
    [Parameter(Mandatory)][string]$OutDir,
    [Parameter(Mandatory)][string[]]$Arm,
    [Parameter(Mandatory)][string[]]$Order,
    [string]$Launch = '-Controls -Gestures -TestDriver -ScriptedHead -Turn Smooth -Trace -RenderResolution Quality -Antialiasing DLSS -Seconds 900',
    [string[]]$Window = @('walk=config\test_driver\perf_walk_turn.json', 'vista=config\test_driver\perf_avarax_vista.json', 'walk=config\test_driver\perf_walk_turn.json'),
    [int]$SettleSeconds = 15,
    [int]$GapSeconds = 5,
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$python = Join-Path $repo '.venv\Scripts\python.exe'
$driver = Join-Path $PSScriptRoot 'vr_test_driver.py'
$modDll = Join-Path $repo 'build\mod\bin\dxgi.dll'
$exe = 'Warhammer 40000 Space Marine 2 - Retail'
. (Join-Path $PSScriptRoot 'game-keys.ps1')

# powershell.exe -File passes a list as one comma-joined string: split it here.
$Arm = @($Arm | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Order = @($Order | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Window = @($Window | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
# Arms: name=path or name=path|extra launch switches (added to -Launch for that arm only, e.g. to
# configure one control: 'vq=G:\...\dxgi.dll|-VideoQualityPreset native'); each DLL must exist.
# Windows: scenario=script path.
$dlls = [ordered]@{}; $extra = @{}
foreach ($a in $Arm) {
    $name, $spec = $a -split '=', 2
    $path, $more = "$spec" -split '\|', 2
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { throw "Arm $a`: DLL missing" }
    if ($more -match '(^|\s)-(Tag|PerfCampaign|Profile|PerformanceProbes|AutoContinue|DirectLaunch)\b') { throw "Arm $name`: extra switches must not set -Tag or profiling/menu switches" }
    $dlls[$name] = (Resolve-Path -LiteralPath $path).Path; $extra[$name] = "$more".Trim()
}
foreach ($o in $Order) { if (-not $dlls.Contains($o)) { throw "Order names unknown arm $o" } }
$windows = foreach ($w in $Window) {
    $scenario, $path = $w -split '=', 2
    if (-not [IO.Path]::IsPathRooted($path)) { $path = Join-Path $repo $path }
    if (-not (Test-Path -LiteralPath $path)) { throw "Window script missing: $path" }
    [pscustomobject]@{ scenario = $scenario; script = $path }
}
if ($Launch -match '(^|\s)-(Tag|PerfCampaign|Profile|PerformanceProbes|AutoContinue|DirectLaunch)\b') { throw '-Launch must not set -Tag or profiling/menu switches; the runner adds the tag.' }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$runnerLog = Join-Path $OutDir 'runner.log'
function Log([string]$text) { $line = "[$(Get-Date -Format 'HH:mm:ss.fff')] $text"; Write-Host $line; Add-Content -LiteralPath $runnerLog -Value $line -Encoding utf8 }
function Sha([string]$path) {
    $sha = [Security.Cryptography.SHA256]::Create(); $stream = [IO.File]::OpenRead($path)
    try { -join ($sha.ComputeHash($stream) | ForEach-Object { $_.ToString('X2') }) } finally { $stream.Dispose(); $sha.Dispose() }
}
function GameRunning { [bool](Get-Process -Name $exe -ErrorAction SilentlyContinue) }
# Child Windows PowerShell 5.1 processes inherit PSModulePath. A session started from PowerShell 7 or an
# agent runtime lists their Modules folders first, and 5.1 then fails to load Microsoft.PowerShell.Utility
# (Get-FileHash "not recognized" inside run-modded.ps1). Keep only the Windows PowerShell folders.
$env:PSModulePath = (@($env:PSModulePath -split ';' | Where-Object { $_ -and $_ -notmatch '\\PowerShell\\Modules\\?$' -and $_ -notmatch 'WindowsApps' })) -join ';'
# Runs a script in a child powershell.exe, output to $log, and returns its exit code. Start-Process
# rather than &: a child's stderr line would be a terminating error here (ErrorActionPreference Stop).
# Not -Wait: that also waits for descendants, and drive-game.ps1 -Launch leaves the game's launcher
# running. Reading Handle first keeps ExitCode available after the exit.
function Invoke-PsFile([string]$log, [string]$file, [string[]]$arguments) {
    $list = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$file`"") + @($arguments | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } })
    $p = Start-Process powershell.exe -ArgumentList $list -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $null = $p.Handle
    $p.WaitForExit()
    return $p.ExitCode
}
function Invoke-Driver([string[]]$arguments) {
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try { $text = & $python $driver @arguments 2>$null; if ($LASTEXITCODE -eq 0 -and $text) { ($text -join "`n") | ConvertFrom-Json } } catch { $null } finally { $ErrorActionPreference = $old }
}

Log "runner pid=$PID order=$($Order -join ',') launch='$Launch'"
foreach ($k in $dlls.Keys) { Log "arm $k dll=$($dlls[$k]) sha256=$(Sha $dlls[$k]) extra='$($extra[$k])'" }
if ($DryRun) { Log 'dry run: arguments valid'; return }
if (GameRunning) { throw 'The game is already running; not starting (another session may own it).' }

$backup = Join-Path $OutDir 'main-checkout-dxgi.dll.bak'
if (Test-Path -LiteralPath $modDll) { Copy-Item -LiteralPath $modDll -Destination $backup -Force; Log "backed up $modDll sha256=$(Sha $backup)" }
$csvPath = Join-Path $OutDir 'windows.csv'
$rows = New-Object System.Collections.Generic.List[object]
if (Test-Path -LiteralPath $csvPath) { Import-Csv -LiteralPath $csvPath | ForEach-Object { $rows.Add($_) } }

function Stop-Launch([int]$gamePid, [string]$dir, [string]$gameBin) {
    if ($gamePid -and (Get-Process -Id $gamePid -ErrorAction SilentlyContinue)) {
        $code = Invoke-PsFile (Join-Path $dir 'close.log') (Join-Path $PSScriptRoot 'drive-game.ps1') @('-GamePid', "$gamePid", '-Do', 'wait:1', '-Close', '-OutDir', (Join-Path $dir 'close'))
        Log "close exit=$code"
    }
    # The launcher removes dxgi.dll from the game folder once the game has gone; wait for that so the
    # next launch's launcher doesn't refuse a modified folder.
    $installed = if ($gameBin) { Join-Path $gameBin 'dxgi.dll' } else { '' }
    $until = (Get-Date).AddSeconds(240)
    while ((Get-Date) -lt $until -and ((GameRunning) -or ($installed -and (Test-Path -LiteralPath $installed)))) { Start-Sleep -Seconds 2 }
    if (GameRunning) { Log 'WARNING: game still running after close' }
    elseif ($installed -and (Test-Path -LiteralPath $installed)) { Log "WARNING: $installed still installed" }
}

try {
    $index = 0
    foreach ($name in $Order) {
        $index++
        $launchName = '{0:D2}_{1}' -f $index, $name
        $tag = 'cleanab_{0}_{1}' -f $launchName, (Get-Date -Format 'HHmmss')
        $dir = Join-Path $OutDir $launchName
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        Copy-Item -LiteralPath $dlls[$name] -Destination $modDll -Force
        $hash = Sha $modDll
        if ($hash -ne (Sha $dlls[$name])) { throw "DLL copy mismatch for $name" }
        Log "=== launch $launchName arm=$name sha256=$hash tag=$tag"
        $stop = Join-Path $dir 'sampler.stop'
        $sampler = Start-Process powershell.exe -WindowStyle Hidden -PassThru -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
            "`"$(Join-Path $PSScriptRoot 'ab-cpu-sampler.ps1')`"", '-Output', "`"$(Join-Path $dir 'cpu.csv')`"", '-StopFile', "`"$stop`"")
        Log "sampler pid=$($sampler.Id)"
        $gamePid = 0; $driveExit = -1; $gameBin = ''
        for ($attempt = 1; $attempt -le 2 -and $driveExit -ne 0; $attempt++) {
            # The companion attaches to the next game process that starts, so one per attempt.
            $companion = Start-Process powershell.exe -WindowStyle Hidden -PassThru -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                "`"$(Join-Path $PSScriptRoot 'perf-campaign-companion.ps1')`"", '-OutputDirectory', "`"$dir`"", '-SampleHz', '0')
            Log "attempt $attempt companion pid=$($companion.Id)"
            $drive = Join-Path $dir "drive$attempt"
            $driveExit = Invoke-PsFile (Join-Path $dir "drive$attempt.log") (Join-Path $PSScriptRoot 'drive-game.ps1') @('-Launch', "$Launch $($extra[$name]) -Tag $tag".Replace('  ', ' '), '-Do', 'continue', '-RequireStereo', '-OutDir', $drive)
            $text = Get-Content -LiteralPath (Join-Path $drive 'launcher.txt') -Raw -ErrorAction SilentlyContinue
            $m = [regex]::Match([string]$text, 'owned game: pid=(\d+)'); $gamePid = if ($m.Success) { [int]$m.Groups[1].Value } else { 0 }
            if ($gamePid -and -not $gameBin) { try { $gameBin = Split-Path (Get-Process -Id $gamePid).Path } catch {} }
            Log "drive attempt $attempt exit=$driveExit game pid=$gamePid bin=$gameBin"
            if ($driveExit -ne 0) {
                Stop-Launch $gamePid $dir $gameBin
                if (-not $companion.HasExited) { Stop-Process -Id $companion.Id -Force -ErrorAction SilentlyContinue }  # still waiting for a game
                if ($attempt -eq 1) { $tag += 'r' }
            }
        }
        if ($driveExit -ne 0) { Log "launch $launchName failed; skipping"; New-Item -ItemType File -Path $stop -Force | Out-Null; continue }
        $runDir = Get-ChildItem -LiteralPath (Join-Path $repo 'build\run') -Directory -Filter "*_$tag" | Sort-Object Name | Select-Object -Last 1
        $modLog = if ($runDir) { Join-Path $runDir.FullName 'sm2vr.log' } else { '' }
        Log "mod log $modLog installed sha256=$(try { Sha (Join-Path $gameBin 'dxgi.dll') } catch { 'unknown' })"
        Start-Sleep -Seconds $SettleSeconds
        $w = 0
        foreach ($win in $windows) {
            $w++
            $focused = Set-Sm2GameForeground -GamePid $gamePid
            $anchorQpc = [Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency
            $anchorLocal = Get-Date -Format 'HH:mm:ss.fff'
            $queued = Invoke-Driver @('run', $win.script)
            $start = Get-Date -Format 'HH:mm:ss.fff'
            $state = if ($queued) { 'timeout' } else { 'not_queued' }; $err = ''
            $until = (Get-Date).AddSeconds($(if ($queued) { 60 } else { 0 }))
            while ((Get-Date) -lt $until) {
                Start-Sleep -Milliseconds 500
                $st = Invoke-Driver @('status'); if (-not $st) { continue }
                if ($st.id -eq $queued.id -and $st.state -notin @('idle', 'preroll', 'running')) { $state = $st.state; $err = $st.error; break }
                if (-not (Get-Process -Id $gamePid -ErrorAction SilentlyContinue)) { $state = 'game_exited'; break }
            }
            $end = Get-Date -Format 'HH:mm:ss.fff'
            $label = '{0}_{1}{2}' -f $launchName, $win.scenario, $w
            Log "window $label state=$state err=$err focused=$focused ($start..$end)"
            $rows.Add([pscustomobject][ordered]@{ launch = $launchName; arm = $name; extra = $extra[$name]; sha256 = $hash; tag = $tag; label = $label; scenario = $win.scenario
                start_local = $start; end_local = $end; driver_state = $state; driver_error = $err; focused = $focused; req_id = $queued.id
                mod_log = $modLog; presentmon = (Join-Path $dir 'presentmon.csv'); gpu_csv = (Join-Path $dir 'gpu.csv'); cpu_csv = (Join-Path $dir 'cpu.csv')
                anchor_qpc_ms = $anchorQpc; anchor_local = $anchorLocal })
            $rows | Export-Csv -LiteralPath $csvPath -NoTypeInformation -Encoding utf8
            if ($state -eq 'game_exited') { break }
            Start-Sleep -Seconds $GapSeconds
        }
        Log "closing $launchName"
        Stop-Launch $gamePid $dir $gameBin
        New-Item -ItemType File -Path $stop -Force | Out-Null
        if ($runDir) { Copy-Item -LiteralPath $modLog -Destination (Join-Path $dir 'sm2vr.log') -ErrorAction SilentlyContinue }
    }
    Log 'DONE'
}
finally {
    if (Test-Path -LiteralPath $backup) { Copy-Item -LiteralPath $backup -Destination $modDll -Force; Log "restored $modDll sha256=$(Sha $modDll)" }
    Get-ChildItem -LiteralPath $OutDir -Directory | ForEach-Object { New-Item -ItemType File -Path (Join-Path $_.FullName 'sampler.stop') -Force | Out-Null }
}
