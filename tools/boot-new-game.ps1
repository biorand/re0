<#
.SYNOPSIS
Boots Resident Evil 0 to a new game on Normal and captures the first playable room. No human input needed.

.DESCRIPTION
Launches the game through Steam, skips the intro, picks Start Game -> New Game -> Normal, accepts the
Game Setup defaults (with -TankControls: Original controls), skips the opening cutscene and saves a
screenshot of the first room (<ShotDir>/first-room.png). With -Warp, the loader then warps to that room and the script waits for it
(<ShotDir>/warp-<room>.png). Each key is sent only on a screen it recognises (BootScreens.ps1), and a
screenshot of every screen is saved for debugging. A failed boot throws "boot: <step>: <reason>".

Assumes the default keyboard bindings, an English UI and a Steam profile that already has save data
(the main menu then reads Load Game / New Game / Options / Extras).

.EXAMPLE
$env:RE0_GAME_DIR = '<game folder>'
./tools/boot-new-game.ps1 -ShotDir <dir> -Close

.EXAMPLE
./tools/boot-new-game.ps1 -Warp tr05:0 -Close   # needs the loader (dinput8.dll) in the game folder

.EXAMPLE
./tools/boot-new-game.ps1 -TankControls   # for the door sweep bot (tools/bot), which steers with tank controls
#>
[CmdletBinding()]
param(
    [string]$GameDir,
    [string]$ShotDir,
    # Close the game when done.
    [switch]$Close,
    # Walk forward briefly at the end to prove the room is playable.
    [switch]$Walk,
    # <room>:<entry>, e.g. tr05:0. Writes biorand-debug.ini so the loader warps there from the first
    # room, waits for the room, and deletes biorand-debug.ini again.
    [string]$Warp,
    [string]$SeedStart,
    # Set Control Type to Original (tank controls) on the Game Setup screen instead of keeping the
    # default. The door sweep bot needs it: it steers by the character's facing.
    [switch]$TankControls
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'Re0Harness.psm1') -Force
. (Join-Path $PSScriptRoot 'BootScreens.ps1')
. (Join-Path $PSScriptRoot 'VerifySeedRooms.ps1')
if ($GameDir) { $env:RE0_GAME_DIR = $GameDir }
if ($ShotDir) { $env:RE0_SHOT_DIR = $ShotDir }
[void](Get-Re0GameDir)

$IntroLimitSec = 60
$ScreenLimitSec = 30
$UnknownLimitSec = 10
$MenuLimitSec = 180
$KeyReactionSec = 5
$MaxLoadGameBacks = 2

$bootStarted = Get-Date
$step = 'launch'
$debugIni = Get-Re0DebugIniPath
$botPipe = (Test-Path -LiteralPath $debugIni) -and [bool](@(Get-Content -LiteralPath $debugIni) -match '^\s*bot\s*=\s*1')

function Get-Elapsed([datetime]$since) { ((Get-Date) - $since).TotalSeconds }
function Write-Boot($text) { Write-Host ('[{0:HH:mm:ss}] boot +{1,5:0.0}s {2}' -f (Get-Date), (Get-Elapsed $bootStarted), $text) }

function Get-GamePhaseNote {
    if (-not $botPipe) { return '' }
    try {
        $snapshot = Get-Re0Snapshot -TimeoutMs 500
        " [GameArea $($snapshot.GameArea), GamePhase $($snapshot.GamePhase)]"
    }
    catch { " [no bot snapshot: $($_.Exception.Message)]" }
}

function Save-Step($name) { Write-Boot "$name$(Get-GamePhaseNote) -> $(Save-Re0Screenshot "boot-$name" -Scale 0.25)" }

function Stop-Boot($reason) {
    if (-not (Get-Re0Process)) { throw "boot: ${step}: the game exited" }
    $shot = try { Save-Re0Screenshot "boot-failed-$step" -Scale 0.5 } catch { "no screenshot: $_" }
    throw "boot: ${step}: $reason ($shot)"
}

function Read-Screen { Resolve-BootScreen (Get-Re0RegionLuma $BootScreenRegions) }

function Read-StableScreen {
    $before = Read-Screen
    Start-Sleep -Milliseconds 150
    $now = Read-Screen
    if ($now.Name -ne $before.Name) { return New-BootScreen 'unknown' }
    if ($now.Row -ne $before.Row) { return New-BootScreen $now.Name }
    $now
}

function Wait-ScreenChange($from) {
    $sent = Get-Date
    while ((Get-Elapsed $sent) -lt $KeyReactionSec) {
        $now = Read-Screen
        if ($now.Name -ne $from.Name) { return }
        if ($now.Row -ge 0 -and $now.Row -ne $from.Row) { return }
        Start-Sleep -Milliseconds 100
    }
    Write-Boot "$($from.Name) did not react within $KeyReactionSec s"
}

function Get-LoadGameOpens { @(@(Get-Re0Log) -match 'ui\\13_save\\tex').Count }

function Get-FrameMean { (Get-Re0RegionLuma @{ Mean = $BootScreenRegions.Mean }).Mean }

function Wait-FrameMean([double]$above, [double]$below, [int]$timeoutSec) {
    $since = Get-Date
    $hits = 0
    while ((Get-Elapsed $since) -lt $timeoutSec) {
        $mean = Get-FrameMean
        $hits = if ($mean -ge $above -and $mean -lt $below) { $hits + 1 } else { 0 }
        if ($hits -ge 2) { return $true }
        Start-Sleep -Milliseconds 200
    }
    $false
}

function Invoke-BootMenus {
    $since = Get-Date
    $screenName = 'unknown'
    $titleSeen = $false
    $fallbackSent = $false
    $loadGameBacks = 0
    $loadGameOpens = Get-LoadGameOpens
    while ($true) {
        $screen = Read-StableScreen
        $opens = Get-LoadGameOpens
        if ($opens -gt $loadGameOpens -and $screen.Name -eq 'unknown') { $screen = New-BootScreen 'load-game' }
        $loadGameOpens = $opens
        if ($screen.Name -ne $screenName) {
            $screenName = $screen.Name
            $since = Get-Date
            $fallbackSent = $false
            if ($screenName -ne 'unknown') {
                $script:step = $screenName
                $titleSeen = $titleSeen -or $screenName -eq 'title'
                Save-Step $screenName
            }
        }
        if ((Get-Elapsed $bootStarted) -gt $MenuLimitSec) { Stop-Boot "the menus took longer than $MenuLimitSec s" }
        if ($screenName -eq 'unknown' -and -not $titleSeen) {
            $script:step = 'intro'
            if ((Get-Elapsed $since) -gt $IntroLimitSec) { Stop-Boot "no title screen within $IntroLimitSec s" }
            Send-Re0Key Esc
            Start-Sleep -Milliseconds 600
            continue
        }
        if ((Get-Elapsed $since) -gt $ScreenLimitSec) { Stop-Boot "the $screenName screen lasted longer than $ScreenLimitSec s" }
        if ($screenName -eq 'unknown') {
            if (-not $fallbackSent -and (Get-Elapsed $since) -gt $UnknownLimitSec) {
                Save-Step 'unknown'
                Send-Re0Key Enter
                $fallbackSent = $true
                Write-Boot 'unknown screen, pressed Enter'
            }
            continue
        }
        $key = Resolve-BootKey $screen -TankControls:$TankControls
        if (-not $key) { continue }
        if ($screenName -eq 'load-game' -and ++$loadGameBacks -gt $MaxLoadGameBacks) {
            Stop-Boot "the Load Game screen came back after $MaxLoadGameBacks x Esc"
        }
        Write-Boot "$screenName row $($screen.Row): $key"
        Send-Re0Key $key -DelayMs 100
        Wait-ScreenChange $screen
        if ($screenName -eq 'game-setup' -and $key -eq 'Enter' -and (Read-Screen).Name -ne 'game-setup') { return }
    }
}

function Skip-Opening {
    $script:step = 'opening'
    if (-not (Wait-FrameMean 3 15 20)) { Stop-Boot 'the opening did not start within 20 s' }
    for ($try = 1; $try -le 3; $try++) {
        Send-Re0Key Esc
        Write-Boot "opening: Esc ($try)"
        if (Wait-FrameMean 0 2 4) { Save-Step 'skip-opening'; return }
    }
    Stop-Boot 'Esc did not skip the opening'
}

function Wait-FirstRoom {
    $script:step = 'first-room'
    if (Test-Path -LiteralPath (Get-Re0LogPath)) {
        try { Write-Boot "first room: $(Wait-Re0Room -TimeoutSec 60)" } catch { Stop-Boot $_ }
    }
    if (-not (Wait-FrameMean 12 256 60)) { Stop-Boot 'the first room stayed dark for 60 s' }
    Write-Boot "First room$(Get-GamePhaseNote): $(Save-Re0Screenshot 'first-room' -Scale 0.5)"
}

function Wait-RequestedWarp {
    $script:step = 'start-warp'
    $from = 0
    $start = if ($SeedStart) { $SeedStart } else { Find-LoggedSeedStart @(Get-Re0Log) }
    if ($start) {
        try { $landing = Wait-SeedStartLanding $start } catch { Stop-Boot $_ }
        Write-Boot "start warp landed in $($landing.Room)"
        $from = $landing.Landed
    }
    $script:step = 'warp'
    try { $landing = Wait-RequestedWarpLanding $Warp $from } catch { Stop-Boot $_ }
    Clear-Re0Debug
    Start-Sleep -Seconds 2
    [void](Wait-Re0Brightness -Threshold 15 -TimeoutSec 30)
    Write-Boot "Warped to $($landing.Room): $(Save-Re0Screenshot "warp-$($landing.Room)" -Scale 0.5)"
}

trap { if ($Warp) { Clear-Re0Debug }; if ($Close) { Stop-Re0 } break }

if ($Warp -and (Get-Re0Process)) { throw '-Warp needs a fresh start (biorand-debug.ini is read at launch). Stop-Re0 first.' }
if (-not (Get-Re0Process)) {
    try { Start-Re0 -Warp $Warp | Out-Null } catch { throw "boot: ${step}: $_" }
}
Reset-Re0Interference
Save-Step 'launched'
try {
    Invoke-BootMenus
    Skip-Opening
    Wait-FirstRoom
}
catch {
    if (Get-Re0Process) { throw }
    Stop-Boot 'the game exited'
}
if ($Warp) { Wait-RequestedWarp }
$interference = Get-Re0Interference
Write-Boot "done; outside input: $($interference.OutsideInputs), focus lost: $($interference.FocusLosses)"

if ($Walk) {
    Send-Re0Key W -HoldMs 1500
    Start-Sleep -Seconds 1
    Write-Host "After walking: $(Save-Re0Screenshot 'first-room-walk' -Scale 0.5)"
}

if ($Close) { Stop-Re0 }
