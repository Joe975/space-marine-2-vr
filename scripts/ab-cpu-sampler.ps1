# 1 Hz CPU sampler for scripts/ab-clean-runner.ps1. Writes <Output> as CSV:
#   time,total_pct,game_cores,other_pct
# total_pct is whole-machine CPU (GetSystemTimes), game_cores the game process's CPU seconds per wall
# second (0 when it isn't running), other_pct the machine CPU % not used by the game, which is what
# shows contention from other jobs. Stops when -StopFile exists or after -MaxSeconds.
param([Parameter(Mandatory)][string]$Output, [Parameter(Mandatory)][string]$StopFile, [int]$MaxSeconds = 3600)
$ErrorActionPreference = 'Stop'
Add-Type -Namespace Sm2Ab -Name Cpu -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern bool GetSystemTimes(out long idle, out long kernel, out long user);
'@
$exe = 'Warhammer 40000 Space Marine 2 - Retail'
$cores = [Environment]::ProcessorCount
'time,total_pct,game_cores,other_pct' | Set-Content -LiteralPath $Output -Encoding ascii
$idle = 0L; $kernel = 0L; $user = 0L
[void][Sm2Ab.Cpu]::GetSystemTimes([ref]$idle, [ref]$kernel, [ref]$user)
$clock = [Diagnostics.Stopwatch]::StartNew(); $last = 0.0
$game = $null; $gameCpu = 0.0
$deadline = (Get-Date).AddSeconds($MaxSeconds)
while (-not (Test-Path -LiteralPath $StopFile) -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 1000
    $i = 0L; $k = 0L; $u = 0L
    [void][Sm2Ab.Cpu]::GetSystemTimes([ref]$i, [ref]$k, [ref]$u)
    $busy = ($k - $kernel) + ($u - $user) - ($i - $idle); $all = ($k - $kernel) + ($u - $user)  # kernel includes idle
    $idle = $i; $kernel = $k; $user = $u
    $now = $clock.Elapsed.TotalSeconds; $dt = $now - $last; $last = $now
    $total = if ($all -gt 0) { 100.0 * $busy / $all } else { 0.0 }
    if (-not $game -or $game.HasExited) {
        $game = Get-Process -Name $exe -ErrorAction SilentlyContinue | Select-Object -First 1
        $gameCpu = if ($game) { $game.TotalProcessorTime.TotalSeconds } else { 0.0 }
        $gameCores = 0.0
    } else {
        $game.Refresh(); $cpu = $game.TotalProcessorTime.TotalSeconds
        $gameCores = ($cpu - $gameCpu) / $dt; $gameCpu = $cpu
    }
    $other = [Math]::Max(0.0, $total - 100.0 * $gameCores / $cores)
    '{0},{1:F1},{2:F3},{3:F1}' -f (Get-Date -Format 'HH:mm:ss.fff'), $total, $gameCores, $other | Add-Content -LiteralPath $Output -Encoding ascii
}
