# Run only in an isolated game directory, initially free of patch files.
param(
    [Parameter(Mandatory)][string]$GameDir,
    [Parameter(Mandatory)][string]$Save,
    [Parameter(Mandatory)][string]$UserDir,
    [Parameter(Mandatory)][string]$Reference,
    [Parameter(Mandatory)][int[]]$Masks,
    [string]$Python='python',
    [switch]$Audit,
    [switch]$MonitorLoad
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$suite=Join-Path $root '.local/cpu-suite'
$bin=(Resolve-Path -LiteralPath (Join-Path $GameDir 'binaries')).Path
if (!(Test-Path -LiteralPath (Join-Path $bin 'victoria3.exe')) -or
    (Test-Path -LiteralPath (Join-Path $bin 'version.dll')) -or
    (Test-Path -LiteralPath (Join-Path $bin 'V3Performance'))) {
    throw 'Expected a clean isolated game copy'
}
if(!$Masks.Count -or ($Masks | Where-Object {$_ -lt 0 -or $_ -gt 31}) -or
   ($Audit -and ($Masks -contains 0))) {throw 'Invalid trial mask'}
function Test-GameStopped {
    if(Get-Process -Name victoria3 -ErrorAction SilentlyContinue){throw 'Game is still active'}
}
function Remove-TrialPackage([string]$package) {
    Test-GameStopped
    $log=Join-Path $bin 'V3Performance/v3perf_error.log'
    if(Test-Path -LiteralPath $log) {
        Move-Item -LiteralPath $log -Destination (Join-Path $suite ('trial-'+[guid]::NewGuid()+'.log'))
    }
    & (Join-Path $package 'deploy.ps1') -GameDir $bin -Uninstall
}
$opts=@('--game-dir',$GameDir,'--save',$Save,'--user-dir',$UserDir,'--ref',$Reference)
if($Audit){$opts+='--audit'}
if($MonitorLoad){$opts+='--monitor-load'}
$installed=$null
try {
    foreach($mask in $Masks) {
        Test-GameStopped
        $name=if($mask){'candidate'}else{'author'}
        $package=Join-Path $suite $name
        if($package -ne $installed) {
            if($installed){Remove-TrialPackage $installed; $installed=$null}
            & (Join-Path $package 'deploy.ps1') -GameDir $bin
            $installed=$package
        }
        & $Python -B (Join-Path $PSScriptRoot 'cpu_bench.py') @opts --mask $mask
        if($LASTEXITCODE){throw "CPU trial failed on mask $mask"}
    }
} finally {
    if($installed){Remove-TrialPackage $installed}
}
