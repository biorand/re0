<#
.SYNOPSIS
One layout round trip in a running session (session.ps1 -Start): about 2 seconds.

.DESCRIPTION
Copies -Layout to <game>\enhanced-itembox-layout.ini (the loader reads it again within 10 frames when it
changes), presses -Keys through the bot channel, takes a full-size shot <OutDir>\<Name>.png and, with
-Reference, writes <Name>-cmp.png next to it (compare.py: the shot with RE1HD's layout drawn over it, next
to the reference).

The layout file has key=v1,v2,... lines; a key left out keeps the loader's default (Tune in
src/loader/src/enhanced/itemboxscreen.cpp, where every key is listed). Example: sheet=248,128,512,380
#>
[CmdletBinding()]
param(
    [string]$Name = 'shot',
    [string]$Layout,
    [string[]]$Keys = @(),
    # A screenshot of RE1HD's item box screen to compare with.
    [string]$Reference,
    [string]$GameDir = $env:RE0_GAME_DIR,
    [string]$OutDir
)
$ErrorActionPreference = 'Stop'
$sw = [Diagnostics.Stopwatch]::StartNew()
$Repo = Resolve-Path "$PSScriptRoot\..\.."
if (-not $GameDir) { throw 'Set RE0_GAME_DIR or pass -GameDir.' }
if (-not $OutDir) { $OutDir = Join-Path $Repo 'artifacts\itembox-layout' }
$env:RE0_GAME_DIR = $GameDir
$env:RE0_SHOT_DIR = $OutDir
Import-Module "$Repo\tools\Re0Harness.psm1" -Force
$ini = "$GameDir\enhanced-itembox-layout.ini"
if ($Layout) { Copy-Item $Layout $ini -Force }
elseif (-not (Test-Path $ini)) { Set-Content $ini '# defaults' }
if ($Keys.Count) {
    Connect-Re0Bot | Out-Null
    foreach ($k in $Keys) { Send-Re0Input -Keys $k -HoldMs 100 | Out-Null; Start-Sleep -Milliseconds 350 }
    Disconnect-Re0Bot | Out-Null
}
Start-Sleep -Milliseconds 500
$shot = Save-Re0Screenshot $Name -Scale 1
if ($Reference) { python "$PSScriptRoot\compare.py" $shot (Join-Path $OutDir "$Name-cmp.png") $Reference }
"$shot ($([math]::Round($sw.Elapsed.TotalSeconds, 1)) s)"
