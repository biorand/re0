<#
.SYNOPSIS
A long-lived game session for item box screen layout work (biorand/re0#160).

.DESCRIPTION
-Start: installs a seed and the worktree's loader, turns the typewriter item box on (enhanced-debug.ini
item_box=typewriter), boots a new game (boot-new-game.ps1), warps to tr04, fills the box (-BoxItems), opens
the item box (bot debug action OpenItemBox) and puts the cursor in the box window.
The game keeps running. tweak.ps1 then changes the layout through <game>\enhanced-itembox-layout.ini (read by
the loader while the game runs) and takes a shot: about 2 seconds a round trip.

-Stop: closes the game, removes what -Start installed and restores the save file it backed up.

.EXAMPLE
./tools/itembox-layout/session.ps1 -Start -Seed biorand-re0-160.zip
./tools/itembox-layout/tweak.ps1 -Name shot1
./tools/itembox-layout/session.ps1 -Stop
#>
[CmdletBinding()]
param(
    [switch]$Start,
    [switch]$Stop,
    # A generated seed (zip) with the RE1 list view (the default): its files are installed in the game folder.
    [string]$Seed,
    [string[]]$BoxItems = @('3:15', '40:150', '55:1', '6:7', '96:1', '11:300', '43:1', '47:1', '65:1'),
    [string]$GameDir = $env:RE0_GAME_DIR,
    # Where shots go; default artifacts/itembox-layout.
    [string]$OutDir,
    # The save file to back up on -Start and restore on -Stop (default: gbe_fork's).
    [string]$SaveFile = "$env:APPDATA\GSE Saves\339340\remote\data0.bin"
)
$ErrorActionPreference = 'Stop'
$Repo = Resolve-Path "$PSScriptRoot\..\.."
if (-not $GameDir) { throw 'Set RE0_GAME_DIR or pass -GameDir.' }
if (-not $OutDir) { $OutDir = Join-Path $Repo 'artifacts\itembox-layout' }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$env:RE0_GAME_DIR = $GameDir
$env:RE0_SHOT_DIR = $OutDir
$backup = Join-Path $OutDir 'save-backup.bin'
Import-Module "$Repo\tools\Re0Harness.psm1" -Force

if ($Stop) {
    Stop-Re0
    Start-Sleep 3
    Copy-Item "$GameDir\enhanced.log" "$OutDir\last.log" -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force "$GameDir\mods", "$GameDir\dinput8.dll", "$GameDir\enhanced.log", "$GameDir\enhanced-debug.ini",
        "$GameDir\enhanced-itembox-layout.ini" -ErrorAction SilentlyContinue
    if (Test-Path $backup) { Copy-Item $backup $SaveFile -Force; Remove-Item $backup; 'save restored' }
    'stopped'
    return
}
if (-not $Start) { throw 'Pass -Start or -Stop.' }
if (-not $Seed) { throw 'Pass -Seed (a generated seed zip with the RE1 list view).' }
if (Test-Path $backup) { throw "$backup exists: a session is running or was not stopped (-Stop restores the save)." }
if (Test-Path $SaveFile) { Copy-Item $SaveFile $backup }
Expand-Archive -Force $Seed $GameDir
Copy-Item "$Repo\artifacts\loader\Release\dinput8.dll" "$GameDir\dinput8.dll" -Force
# The item box is the loader's Enhanced option, not the seed's: turn it on for this session only.
Set-Re0Debug -Bot -BoxItems $BoxItems -ItemBox Typewriter | Out-Null
& "$Repo\tools\boot-new-game.ps1" -Warp 'tr04:0' | Select-Object -Last 1
Connect-Re0Bot | Out-Null
Send-Re0DebugAction OpenItemBox | Out-Null
foreach ($i in 1..20) {
    if (Select-String -Path "$GameDir\enhanced.log" -Pattern 'itembox: opened' -Quiet) { break }
    Start-Sleep -Milliseconds 250
}
Start-Sleep 2
# From the bag's second slot: Right, Return (its commands), Down x4 (Item box), Return: the box window.
foreach ($k in @('Right', 'Return', 'Down', 'Down', 'Down', 'Down', 'Return')) {
    Send-Re0Input -Keys $k -HoldMs 100 | Out-Null
    Start-Sleep -Milliseconds 800
}
Disconnect-Re0Bot | Out-Null
'session ready'
