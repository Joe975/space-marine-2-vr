# Prints Test-Sm2HangarPerf's problems for a perf folder and commit, as JSON (tests/test_release_gates.py).
param([string]$PerfDirectory, [string]$Commit)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'utf8.ps1')
. (Join-Path $PSScriptRoot '..\..\scripts\release-gates.ps1')
ConvertTo-Json -InputObject @(Test-Sm2HangarPerf -PerfDirectory $PerfDirectory -Commit $Commit)
