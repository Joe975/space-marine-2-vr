# Builds the mod DLL (dxgi.dll) of one commit for a controlled A/B, with the same toolchain and
# configuration as the main checkout's build\mod (Ninja, RelWithDebInfo, MSVC from vcvars64), so arms
# differ only by source. Used by docs/validation/avarax-cpu-ab-2026-12-20.md.
#
#   scripts\ab-build-arm.ps1 -Source G:\work\...\src-master -BuildDir G:\work\...\build-master
#
# -Source is a worktree of the commit (git worktree add --detach <dir> <commit>). Third-party sources
# come from the main checkout's build\mod\_deps (no network); refs\vrframework-core from the main checkout.
# Prints the DLL path and SHA-256 and writes arm.json beside it.
param(
    [Parameter(Mandatory)][string]$Source,
    [Parameter(Mandatory)][string]$BuildDir,
    [string]$MainCheckout = (Split-Path $PSScriptRoot -Parent),
    [string]$Config = 'RelWithDebInfo',
    [int]$Jobs = 8
)
$ErrorActionPreference = 'Stop'
$deps = Join-Path $MainCheckout 'build\mod\_deps'
$framework = Join-Path $MainCheckout 'refs\vrframework-core'
foreach ($p in @($Source, $deps, $framework)) { if (-not (Test-Path -LiteralPath $p)) { throw "Missing $p" } }
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) { throw "Missing $vcvars" }
$cacheArgs = @("-DCMAKE_BUILD_TYPE=$Config", "-DVRFRAMEWORK_DIR=$($framework -replace '\\','/')",
    '-DFETCHCONTENT_FULLY_DISCONNECTED=ON', '-DBUILD_TESTING=OFF', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5')
Get-ChildItem -LiteralPath $deps -Directory -Filter '*-src' | ForEach-Object {
    $name = ($_.Name -replace '-src$', '').ToUpperInvariant()
    $cacheArgs += "-DFETCHCONTENT_SOURCE_DIR_$name=$($_.FullName -replace '\\','/')"
}
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$configure = "cmake -S `"$Source`" -B `"$BuildDir`" -G Ninja $($cacheArgs -join ' ')"
$build = "cmake --build `"$BuildDir`" --target sm2vr -j $Jobs"
# Redirect inside cmd: PowerShell 5.1 with ErrorActionPreference Stop turns any native stderr line
# (vcvars prints one about vswhere) into a terminating error.
# DirectXTK's shader step runs `cmake -E env ... CompileShaders.cmd` in the shader folder, and CMake 4.4
# no longer finds a .cmd in the working directory ("no such file or directory"), so the folder goes on
# PATH. Both libraries name their script CompileShaders.cmd, hence two passes: DirectXTK first with its
# folder, then everything else with DirectXTK12's.
# Each step gets a new log file: mspdbsrv.exe inherits the redirected handle and keeps it open, so
# appending to (or rewriting) an earlier log fails with "being used by another process".
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
function Invoke-Step([string]$step, [string]$command, [string]$shaderDir) {
    $stepLog = Join-Path $BuildDir "build-$stamp-$step.log"
    $basePath = $env:PATH
    if ($shaderDir) { $env:PATH = (Join-Path $deps "$shaderDir-src\Src\Shaders") + ';' + $basePath }
    try { & cmd.exe /c "(call `"$vcvars`" && $command) > `"$stepLog`" 2>&1"; $code = $LASTEXITCODE } finally { $env:PATH = $basePath }
    if ($code -ne 0) { Get-Content -LiteralPath $stepLog -Tail 40; throw "$step failed ($code); see $stepLog" }
}
Invoke-Step 'configure' $configure ''
Invoke-Step 'directxtk' "cmake --build `"$BuildDir`" --target DirectXTK -j $Jobs" 'directxtk'
Invoke-Step 'build' $build 'directxtk12'
$dll = Join-Path $BuildDir 'bin\dxgi.dll'
# .NET directly: Get-FileHash isn't loaded in every host (Microsoft.PowerShell.Utility may not autoload).
$sha = [Security.Cryptography.SHA256]::Create(); $stream = [IO.File]::OpenRead($dll)
try { $hash = -join ($sha.ComputeHash($stream) | ForEach-Object { $_.ToString('X2') }) } finally { $stream.Dispose(); $sha.Dispose() }
$commit = (& git -C $Source rev-parse HEAD).Trim()
[ordered]@{ commit = $commit; source = $Source; dll = $dll; sha256 = $hash; config = $Config
    built_utc = (Get-Date).ToUniversalTime().ToString('o') } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $BuildDir 'arm.json') -Encoding utf8
"$commit $hash $dll"
