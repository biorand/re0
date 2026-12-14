<#
.SYNOPSIS
Creates game folders for co-op testing (issue #139) and starts them with a co-op session.

.DESCRIPTION
Each instance folder gets copies of re0hd.exe, steam_api.dll, steam_appid.txt (339340), the loader
dinput8.dll, and nativePC as a junction to the game install, so the install itself stays vanilla.
Nothing else is written: the session comes from the command line (-Start passes --host / --join), and
with it the loader lets several game processes run on one PC. Test switches go in a [coop] section of
the instance's enhanced-debug.ini (see the wiki's Co-op page).

Two players on one PC (localhost), the default:
    ./tools/coop/setup-coop.ps1 -GameDir 'F:\games\steamapps\common\Resident Evil 0' -Root F:\re0-coop
    ./tools/coop/setup-coop.ps1 -Root F:\re0-coop -Start     # host (A): --host 127.0.0.1:27350 --name A
                                                             # guest (B): --join 127.0.0.1:27350 --name B

Two PCs on a LAN: run on each PC with -Instances A (host, with -Lan so it listens on all interfaces;
Windows Firewall asks once to allow re0hd.exe) or -Instances B -Peer <host IP>.

.PARAMETER GameDir
The Resident Evil 0 install (read only). Default: $env:RE0_GAME_DIR.
.PARAMETER Root
Where the instance folders go. Must be on the same volume as GameDir for the junction to be cheap
(a junction works across volumes too, it just points there).
.PARAMETER Loader
The dinput8.dll to install. Default: artifacts/loader/Release/dinput8.dll (./src/loader/build.ps1).
.PARAMETER Instances
Which instance folders to create: A is the host (Rebecca), B the guest (Billy).
.PARAMETER Peer
The host's address for the guest (-Start). Default 127.0.0.1.
.PARAMETER Port
The host's port (-Start). Default 27350.
.PARAMETER Lan
-Start: the host listens on 0.0.0.0 instead of 127.0.0.1.
.PARAMETER Start
Launch the instances that exist under Root (host first) instead of setting them up.
#>
[CmdletBinding()]
param(
    [string]$GameDir = $env:RE0_GAME_DIR,
    [Parameter(Mandatory)][string]$Root,
    [string]$Loader,
    [ValidateSet('A', 'B')][string[]]$Instances = @('A', 'B'),
    [string]$Peer = '127.0.0.1',
    [int]$Port = 27350,
    [switch]$Lan,
    [switch]$Start
)

$ErrorActionPreference = 'Stop'
$repo = Resolve-Path (Join-Path $PSScriptRoot '../..')

if ($Start) {
    foreach ($n in $Instances) {
        $dir = Join-Path $Root $n
        if (-not (Test-Path (Join-Path $dir 're0hd.exe'))) { throw "No instance in $dir; run without -Start first." }
        $bind = if ($Lan) { '0.0.0.0' } else { '127.0.0.1' }
        $cmd = if ($n -eq 'A') { "--host ${bind}:$Port --name A" } else { "--join ${Peer}:$Port --name B" }
        Start-Process (Join-Path $dir 're0hd.exe') -ArgumentList $cmd -WorkingDirectory $dir | Out-Null
        Write-Host "Started $n ($dir): $cmd"
        Start-Sleep -Seconds 8
    }
    return
}

if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir 're0hd.exe'))) { throw 'Set -GameDir (or RE0_GAME_DIR) to the Resident Evil 0 install.' }
if (-not $Loader) { $Loader = Join-Path $repo 'artifacts/loader/Release/dinput8.dll' }
if (-not (Test-Path $Loader)) { throw "Loader not found: $Loader (build it with ./src/loader/build.ps1)." }
if (Get-Process re0hd -ErrorAction SilentlyContinue) { throw 'Close the game first (re0hd.exe is running).' }

foreach ($n in $Instances) {
    $dir = Join-Path $Root $n
    New-Item -ItemType Directory -Force $dir | Out-Null
    $native = Join-Path $dir 'nativePC'
    if (-not (Test-Path $native)) { New-Item -ItemType Junction -Path $native -Target (Join-Path $GameDir 'nativePC') | Out-Null }
    Copy-Item (Join-Path $GameDir 're0hd.exe'), (Join-Path $GameDir 'steam_api.dll') $dir -Force
    Set-Content (Join-Path $dir 'steam_appid.txt') '339340' -NoNewline
    Copy-Item $Loader (Join-Path $dir 'dinput8.dll') -Force
    Write-Host "Instance $n ready: $dir"
}
Write-Host 'Start them with -Start (the host first); the guest joins the host''s game from its title screen.'
