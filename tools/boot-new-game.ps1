<#
.SYNOPSIS
Boots Resident Evil 0 to a new game on Normal and captures the first playable room. No human input needed.

.DESCRIPTION
Launches the game through Steam, skips the intro, picks Start Game -> New Game -> Normal, accepts the
Game Setup defaults, skips the opening cutscene and saves a screenshot of the first room
(<ShotDir>/first-room.png). With -Warp, the loader then warps to that room and the script waits for it
(<ShotDir>/warp-<room>.png). Each menu step is checked by finding the highlighted row on screen,
and a screenshot of every step is saved for debugging.

Assumes the default keyboard bindings, an English UI and a Steam profile that already has save data
(the main menu then reads Load Game / New Game / Options / Extras).

.EXAMPLE
$env:RE0_GAME_DIR = '<game folder>'
./tools/boot-new-game.ps1 -ShotDir <dir> -Close

.EXAMPLE
./tools/boot-new-game.ps1 -Warp tr05:0 -Close   # needs the loader (dinput8.dll) in the game folder
#>
[CmdletBinding()]
param(
    [string]$GameDir,
    # Co-op: instance folder <RE0_COOP_ROOT>\<Instance> (A, B, ...), started directly next to other
    # instances (with -Arguments '--host ...' / '--join ...', or a [coop] section in its
    # enhanced-debug.ini). See Use-Re0Instance in Re0Harness.psm1.
    [string]$Instance,
    # The game's command line with -Instance, e.g. '--host 127.0.0.1:27350 --name A'.
    [string]$Arguments,
    [string]$ShotDir,
    # Close the game when done.
    [switch]$Close,
    # Walk forward briefly at the end to prove the room is playable.
    [switch]$Walk,
    # <room>:<entry>, e.g. tr05:0. Writes enhanced-debug.ini so the loader warps there from the first
    # room, waits for the room, and deletes enhanced-debug.ini again.
    [string]$Warp,
    # Load save slot N (1-based) through Load Game -> slot -> Continue instead of starting a new
    # game. Only reads the save; the list cursor is expected on slot 1 (checked on the screenshot).
    [int]$LoadSlot
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'Re0Harness.psm1') -Force
if ($GameDir) { $env:RE0_GAME_DIR = $GameDir }
if ($Instance) { Use-Re0Instance -Instance $Instance }
if ($ShotDir) { $env:RE0_SHOT_DIR = $ShotDir }
[void](Get-Re0GameDir)

# Menu row regions (x0, y0, x1, y1 as fractions of the client area), measured at 16:9.
$TitleRows = @(@(0.43, 0.76, 0.57, 0.81), @(0.46, 0.82, 0.54, 0.875))               # Start Game, Quit
$MainRows = @(@(0.38, 0.65, 0.56, 0.71), @(0.38, 0.71, 0.56, 0.77),
    @(0.38, 0.77, 0.56, 0.83), @(0.38, 0.83, 0.56, 0.89))                          # Load, New, Options, Extras
$DifficultyRows = @(@(0.38, 0.68, 0.56, 0.74), @(0.38, 0.74, 0.56, 0.80), @(0.38, 0.80, 0.56, 0.86)) # Easy, Normal, Hard

function Step($name) {
    $p = Save-Re0Screenshot "boot-$name" -Scale 0.25
    Write-Host "[$((Get-Date).ToString('HH:mm:ss'))] $name -> $p"
}

# With -Close, also close the game when a step fails, so the next run can start it again.
trap { if ($Warp) { Clear-Re0Debug }; if ($Close) { Stop-Re0 } break }

if ($Warp -and (Get-Re0Process)) { throw '-Warp needs a fresh start (enhanced-debug.ini is read at launch). Stop-Re0 first.' }
$started = $false
if (-not (Get-Re0Process)) {
    if ($Instance) { Start-Re0 -Instance $Instance -Warp $Warp -Arguments $Arguments | Out-Null }
    else { Start-Re0 -Warp $Warp | Out-Null }
    $started = $true
}
Step 'launched'

# Intro logos and movie, then the title. Esc skips the logos and the attract movie.
# The title is recognised by a bright logo and the copyright line over several frames,
# plus one menu row standing out (the highlight pulses, so rows are sampled over ~1 s).
$TitleLogo = @(0.22, 0.38, 0.62, 0.52)
$Copyright = @(0.30, 0.89, 0.70, 0.93)
function Test-Title {
    for ($i = 0; $i -lt 3; $i++) {
        $l, $c = Get-Re0RowBrightness @($TitleLogo, $Copyright)
        Write-Verbose "title check: logo $l, copyright $c"
        if ($l -lt 235 -or $c -lt 110 -or $c -gt 215) { return $false }
        Start-Sleep -Milliseconds 150
    }
    (Get-Re0HighlightedRow $TitleRows -MinGap 25 -Samples 10) -ge 0
}
$deadline = (Get-Date).AddSeconds(120)
while (-not (Test-Title)) {
    if ((Get-Date) -gt $deadline) { throw 'Title screen not reached.' }
    Send-Re0Key Esc
    Start-Sleep -Seconds 1
}
Step 'title'
Select-Re0MenuRow $TitleRows 0 -MinGap 25 -Samples 10
Send-Re0Key Enter

# Save-icon notice -> "Loading content" -> "Load successful" -> main menu.
# Dialogs dim the logo behind them; each one is dismissed with a single Enter once its OK prompt shows.
$NoticeOk = @(0.66, 0.70, 0.71, 0.74)
$LoadOk = @(0.665, 0.535, 0.71, 0.58)
$deadline = (Get-Date).AddSeconds(60)
$pressedNotice = $false; $pressedLoad = $false
while ($true) {
    if ((Get-Date) -gt $deadline) { throw 'Main menu not reached.' }
    Start-Sleep -Milliseconds 500
    $logoL, $nok, $lok = Get-Re0RowBrightness @($TitleLogo, $NoticeOk, $LoadOk)
    if ($logoL -gt 235 -and (Get-Re0HighlightedRow $MainRows -MinGap 60) -ge 0) { break }
    if ($logoL -lt 120 -and $nok -gt 150 -and -not $pressedNotice) {
        Step 'notice'; Send-Re0Key Enter; $pressedNotice = $true
    }
    elseif ($logoL -lt 220 -and $lok -gt 150 -and -not $pressedLoad) {
        Step 'load-ok'; Send-Re0Key Enter; $pressedLoad = $true
    }
}
Step 'main-menu'
if ($LoadSlot -gt 0) {
    Select-Re0MenuRow $MainRows 0 -MinGap 60
    Send-Re0Key Enter
    # The list ignores keys while it opens, and needs ~600 ms between presses.
    Start-Sleep -Seconds 7
    Step 'load-list'
    if ($LoadSlot -gt 1) { Send-Re0Key Down -Count ($LoadSlot - 1) -DelayMs 600 }
    Start-Sleep -Seconds 1
    Step "load-slot$LoadSlot"
    Send-Re0Key Enter
    # "Loading content" (the save is read), then Continue / Restart / Back with Continue selected.
    Start-Sleep -Seconds 8
    Step 'load-continue'
    Send-Re0Key Enter   # Continue (the first row)
    $room = Wait-Re0Room -TimeoutSec 60
    Start-Sleep -Seconds 2
    Write-Host "Loaded slot $LoadSlot`: $room $(Save-Re0Screenshot "load-slot$LoadSlot-room" -Scale 0.5)"
    if ($Close) { Stop-Re0 }
    return
}
Select-Re0MenuRow $MainRows 1 -MinGap 60
Send-Re0Key Enter

[void](Wait-Re0Menu $DifficultyRows -MinGap 60 -TimeoutSec 20)
Step 'difficulty'
Select-Re0MenuRow $DifficultyRows 1 -MinGap 60
Send-Re0Key Enter

# Game Setup (display, control type, subtitles): keep the defaults.
Start-Sleep -Seconds 3
Step 'game-setup'
Send-Re0Key Enter

# Opening text and cutscene: Esc skips them.
Start-Sleep -Seconds 4
Send-Re0Key Esc
Step 'skip-opening'

# "The door to safety is shut..." caption, then the first room fades in.
Start-Sleep -Seconds 12
[void](Wait-Re0Brightness -Threshold 15 -TimeoutSec 30)
$shot = Save-Re0Screenshot 'first-room' -Scale 0.5
Write-Host "First room: $shot"

if ($Warp) {
    $line = Wait-Re0Log 'debug: warp to \w+:\d+' -TimeoutSec 30
    $target = ([regex]::Match($line, 'warp to (\w+):')).Groups[1].Value
    # Only a room=<target> line after the warp counts.
    $skip = [array]::IndexOf(@(Get-Re0Log), $line)
    $room = Wait-Re0Room $target -Skip $skip -TimeoutSec 60
    Clear-Re0Debug
    Start-Sleep -Seconds 2
    [void](Wait-Re0Brightness -Threshold 15 -TimeoutSec 30)
    Write-Host "Warped to $room`: $(Save-Re0Screenshot "warp-$room" -Scale 0.5)"
}

if ($Walk) {
    Send-Re0Key W -HoldMs 1500
    Start-Sleep -Seconds 1
    Write-Host "After walking: $(Save-Re0Screenshot 'first-room-walk' -Scale 0.5)"
}

if ($Close) { Stop-Re0 }
