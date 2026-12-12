<#
.SYNOPSIS
Boots Resident Evil 0 to a new game and captures the first playable room. No human input needed.

.DESCRIPTION
Launches the game with the loader's bot channel on (biorand-debug.ini bot=1) and drives the boot from
the pipe snapshot (\\.\pipe\biorand-re0-bot, wiki Bot-Channel):
  - SkipMovie on the logos and the title movie;
  - Enter on Start Game, the save notice and "Load successful" (read from the title state, never on
    Quit, a Yes/No or an error dialog);
  - NewGame (difficulty) at the main menu: the loader sets the difficulty and starts the game the way
    the Game Setup screen's confirm does, so the menus and the Game Setup screen are skipped;
  - SkipMovie on the opening movie and skippable events until the first room is playable.
Every timeout throws with the last snapshot and the last loader log lines. Each step prints its time.

Falls back to the old screen-pixel path (default keyboard bindings, English UI, 16:9) only when the
loader (dinput8.dll) is missing, the pipe does not open, or the loader is older than #171 (no title
state). -Pixel forces that path. Once the pipe path has started, any failure throws instead.

Both paths assume a Steam profile that already has save data (the main menu reads Load Game / New Game /
Options / Extras). Without it the pipe path stops at the save-data dialog with a message.

biorand-debug.ini is restored afterwards (deleted if this script created it). With -Warp it is deleted
after the warp, as before.

.EXAMPLE
$env:RE0_GAME_DIR = '<game folder>'
./tools/boot-new-game.ps1 -ShotDir <dir> -Close

.EXAMPLE
./tools/boot-new-game.ps1 -Warp tr05:0 -Difficulty Hard -Close   # needs the loader in the game folder

.EXAMPLE
./tools/boot-new-game.ps1 -DryRun   # stop at the main menu; the loader checks NewGame without starting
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
    [ValidateSet('Easy', 'Normal', 'Hard')][string]$Difficulty = 'Normal',
    # Use the screen-pixel path even when the bot channel is available.
    [switch]$Pixel,
    # Pipe path only: at the main menu send NewGame as a dry run, report the result and stop.
    [switch]$DryRun,
    # Pipe path: give up when the first room is not playable after this many seconds.
    [int]$TimeoutSec = 180,
    # Pipe path: give up when the title has not reached the main menu after this many seconds.
    [int]$TitleTimeoutSec = 120,
    # Pipe path: give up when the game does not accept NewGame after this many seconds.
    [int]$NewGameTimeoutSec = 20
)

$ErrorActionPreference = 'Stop'
$clock = [Diagnostics.Stopwatch]::StartNew()
function Note($msg) { Write-Host ("[{0,6:N1}s] {1}" -f $clock.Elapsed.TotalSeconds, $msg) }
function Step($name) {
    $p = Save-Re0Screenshot "boot-$name" -Scale 0.25
    Note "$name -> $p"
}

# Put biorand-debug.ini back the way it was (it is read at launch only). -Warp deletes it, as before.
$ini = $null
$iniTouched = $false
function Restore-DebugIni {
    if (-not $ini) { return }
    if ($Warp) { Clear-Re0Debug; return }
    if (-not $iniTouched) { return }
    if ($null -eq $iniBefore) { Clear-Re0Debug }
    elseif ((Get-Content -LiteralPath $ini -Raw) -ne $iniBefore) {
        Set-Content -LiteralPath $ini -Value $iniBefore -NoNewline -Encoding ascii
    }
}

Import-Module (Join-Path $PSScriptRoot 'Re0Harness.psm1') -Force
if ($GameDir) { $env:RE0_GAME_DIR = $GameDir }
if ($ShotDir) { $env:RE0_SHOT_DIR = $ShotDir }
$game = Get-Re0GameDir
if ($DryRun -and ($Pixel -or $Warp -or $Walk)) { throw '-DryRun stops at the main menu: it cannot be combined with -Pixel, -Warp or -Walk.' }
$ini = Get-Re0DebugIniPath
$iniBefore = if (Test-Path -LiteralPath $ini) { Get-Content -LiteralPath $ini -Raw } else { $null }

# --- Pixel path (fallback) ---------------------------------------------------------------------------

# Menu row regions (x0, y0, x1, y1 as fractions of the client area), measured at 16:9.
$TitleRows = @(@(0.43, 0.76, 0.57, 0.81), @(0.46, 0.82, 0.54, 0.875))               # Start Game, Quit
$MainRows = @(@(0.38, 0.65, 0.56, 0.71), @(0.38, 0.71, 0.56, 0.77),
    @(0.38, 0.77, 0.56, 0.83), @(0.38, 0.83, 0.56, 0.89))                          # Load, New, Options, Extras
$DifficultyRows = @(@(0.38, 0.68, 0.56, 0.74), @(0.38, 0.74, 0.56, 0.80), @(0.38, 0.80, 0.56, 0.86)) # Easy, Normal, Hard
$TitleLogo = @(0.22, 0.38, 0.62, 0.52)
$Copyright = @(0.30, 0.89, 0.70, 0.93)

function Invoke-PixelBoot {
    # Intro logos and movie, then the title. Esc skips the logos and the attract movie.
    # The title is recognised by a bright logo and the copyright line over several frames,
    # plus one menu row standing out (the highlight pulses, so rows are sampled over ~1 s).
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
    Select-Re0MenuRow $MainRows 1 -MinGap 60
    Send-Re0Key Enter

    [void](Wait-Re0Menu $DifficultyRows -MinGap 60 -TimeoutSec 20)
    Step 'difficulty'
    Select-Re0MenuRow $DifficultyRows ([array]::IndexOf(@('Easy', 'Normal', 'Hard'), $Difficulty)) -MinGap 60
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
}

# --- Pipe path ---------------------------------------------------------------------------------------

# SkipMovie (the loader taps Esc) or a 3-frame key tap, at most one per 0.5 s: a tap lasts a few
# frames, a screen change takes longer. A key is repeated on the same title state only after 3 s, so
# an Enter that closed a dialog is not sent again to the menu that follows (0x1F -> 0x20).
function Send-Tap($what, [int]$state = -1) {
    $now = Get-Date
    if (($now - $script:lastTap).TotalMilliseconds -lt 500) { return }
    $key = "$what@$state"
    if ($what -ne 'SkipMovie' -and $key -eq $script:lastTapKey -and ($now - $script:lastTap).TotalMilliseconds -lt 3000) { return }
    $script:lastTap = $now
    $script:lastTapKey = $key
    if ($what -eq 'SkipMovie') {
        $ack = Send-Re0DebugAction SkipMovie -NoThrow
        if ($ack.Status -lt 0) { Write-Verbose "SkipMovie: $($ack.Status) $($ack.Message)" }
    }
    else { [void](Send-Re0Input -Keys $what -TtlFrames 3) }
}

# Returns $true when the boot ran over the pipe, $false (before any input is sent) when the caller
# should fall back to pixels. Any later failure throws: a pixel boot would start from an unknown screen.
function Invoke-PipeBoot {
    if (-not (Test-Path -LiteralPath (Join-Path $game 'dinput8.dll'))) {
        Note 'no loader (dinput8.dll) in the game folder: pixel path'
        return $false
    }
    # The pipe opens with the loader, before the window: a few seconds is plenty after Start-Re0.
    $connected = $false
    $deadline = (Get-Date).AddSeconds(15)
    while (-not $connected -and (Get-Date) -lt $deadline) {
        try { Connect-Re0Bot -TimeoutMs 1000; $connected = $true } catch { Start-Sleep -Milliseconds 250 }
    }
    if (-not $connected) {
        $ready = @(Get-Re0Log) -match 'bot: named pipe .* ready'
        Note "bot pipe did not open (log says ready: $([bool]$ready)): pixel path"
        return $false
    }
    $snap = Get-Re0Snapshot
    if (-not $snap.Title.Present) {
        Disconnect-Re0Bot
        Note 'loader is older than #171 (no title state in the snapshot): pixel path'
        return $false
    }
    Note "bot pipe connected: $(Format-Re0Snapshot $snap)"

    # Title: walk the screens before the main menu, then NewGame.
    $difficultyId = [array]::IndexOf(@('Easy', 'Normal', 'Hard'), $Difficulty)
    $script:lastTap = [DateTime]::MinValue
    $script:lastTapKey = ''
    $script:lastStep = ''
    $script:stateSeen = $null
    $script:stateSince = Get-Date
    [void](Wait-Re0Snapshot -Name 'the title main menu (title state 0x20 or 0x22)' -TimeoutSec $TitleTimeoutSec -Until {
        param($s)
        $s.GameArea -eq 3 -and $s.Title.State -in 0x20, 0x22
    } -Every {
        param($s)
        if ($s.Title.State -ne $script:stateSeen) { $script:stateSeen = $s.Title.State; $script:stateSince = Get-Date }
        $next = Get-Re0TitleBootStep $s -StateAgeMs ([int]((Get-Date) - $script:stateSince).TotalMilliseconds)
        $key = "$($next.Step): $($next.Reason)"
        if ($key -ne $script:lastStep) { Note "$key ($(Format-Re0Snapshot $s))"; $script:lastStep = $key }
        if ($next.Step -eq 'Fail') { throw "Boot stopped: $($next.Reason)`n  snapshot: $(Format-Re0Snapshot $s)" }
        if ($next.Step -in 'SkipMovie', 'Enter', 'Up') { Send-Tap $next.Step $s.Title.State }
    })
    Step 'main-menu'

    # NewGame. Rejected (-4) means the state moved on between the snapshot and the request: retry.
    $flags = if ($DryRun) { 1 } else { 0 }
    # The pipe thread admits NewGame from a snapshot up to a frame old, so the title can move 0x20 -> 0x21
    # before the game thread runs it, and the game thread then refuses ("title is not at the main menu").
    # That race gets one retry, once the title is back at 0x20/0x22. Any other refusal throws.
    $done = $null
    foreach ($attempt in 1, 2) {
        $deadline = (Get-Date).AddSeconds($NewGameTimeoutSec)
        $ack = $null
        while ($null -eq $ack) {
            if ((Get-Date) -gt $deadline) { throw "NewGame was not accepted within $NewGameTimeoutSec s.`n  snapshot: $(Format-Re0Snapshot (Get-Re0Snapshot))" }
            $a = Send-Re0DebugAction NewGame -I0 $difficultyId -I1 $flags -NoThrow
            if ($a.Status -ge 0) { $ack = $a }
            elseif ($a.Status -eq -4) { Note "NewGame rejected: $($a.Message); retrying"; Start-Sleep -Milliseconds 300 }
            elseif ($a.Status -in -2, -3) { Start-Sleep -Milliseconds 300 }
            else { throw "NewGame failed (status $($a.Status)): $($a.Message)" }
        }
        Note "NewGame $Difficulty$(if ($DryRun) { ' (dry run)' }) queued as action #$($ack.ActionId)"
        # The latest snapshot can predate the request and still hold an older result: skip two frames.
        $after = $ack.FrameNumber + 1
        $done = Wait-Re0Snapshot -Name 'the NewGame result' -TimeoutSec $NewGameTimeoutSec -Until {
            param($s)
            $s.FrameNumber -gt $after -and $s.Title.NewGameResult -in 'Started', 'DryRunOk', 'Failed'
        }
        if ($done.Title.NewGameResult -ne 'Failed') { break }
        $why = @(Get-Re0Log -Tail 20) -match 'NewGame' | Select-Object -Last 1
        if ($attempt -eq 1 -and "$why" -match 'title is not at the main menu') {
            Note "NewGame lost a state race ($why); waiting for the main menu and trying once more"
            [void](Wait-Re0Snapshot -Name 'the title main menu after a refused NewGame' -TimeoutSec $NewGameTimeoutSec -Until {
                param($s)
                $s.GameArea -eq 3 -and $s.Title.State -in 0x20, 0x22
            })
            continue
        }
        throw "NewGame failed in the game thread: $why`n  snapshot: $(Format-Re0Snapshot $done)"
    }
    Note "NewGame: $($done.Title.NewGameResult)"
    if ($DryRun) {
        Note "dry run done at the main menu: $(Format-Re0Snapshot $done)"
        return $true
    }

    # Opening movie and events: SkipMovie until the first room has been playable, unpaused, for 30 frames.
    $script:playableSince = 0
    $room = Wait-Re0Snapshot -Name 'the first playable room' -TimeoutSec $TimeoutSec -PollMs 200 -Until {
        param($s)
        $ok = $s.GameArea -in 4, 5 -and ($s.SnapshotFlags -band 0x10) -and -not ($s.SnapshotFlags -band 0x60)
        if (-not $ok) { $script:playableSince = 0; return $false }
        if ($script:playableSince -eq 0) { $script:playableSince = $s.FrameNumber }
        ($s.FrameNumber - $script:playableSince) -ge 30
    } -Every {
        param($s)
        $key = "area=$($s.GameArea) phase=$($s.GamePhase) event=$([int]$s.Ui.EventActive)"
        if ($key -ne $script:lastStep) { Note (Format-Re0Snapshot $s); $script:lastStep = $key }
        if ($s.GameArea -in 4, 5 -and ($s.GamePhase -eq 12 -or ($s.Ui.EventActive -and $s.Ui.EventSkippable))) {
            Send-Tap 'SkipMovie'
        }
    }
    $log = @(Get-Re0Log) -match 'itembox: new game'
    Note "first room playable: $(Format-Re0Snapshot $room)$(if (-not $log) { ' (no "itembox: new game" log line)' })"
    return $true
}

# --- Main --------------------------------------------------------------------------------------------

if ($Warp -and (Get-Re0Process)) { throw '-Warp needs a fresh start (biorand-debug.ini is read at launch). Stop-Re0 first.' }
# try/finally, not trap: Ctrl-C (PipelineStoppedException) skips a trap but runs finally, and the ini
# must not keep bot=1 / warp= after an interrupted run.
try {
if (-not (Get-Re0Process)) {
    if (-not $Pixel) { $iniTouched = $true; [void](Set-Re0DebugOption -Name bot -Value 1) }
    Start-Re0 -Warp $Warp | Out-Null
}
Step 'launched'

$viaPipe = if ($Pixel) { $false } else { Invoke-PipeBoot }
if (-not $viaPipe) {
    if ($DryRun) { throw '-DryRun needs the bot channel, which is not available.' }
    Invoke-PixelBoot
}
if ($DryRun) { return }
$shot = Save-Re0Screenshot 'first-room' -Scale 0.5
Note "First room: $shot"

if ($Warp) {
    $line = Wait-Re0Log 'debug: warp to \w+:\d+' -TimeoutSec 30
    $target = ([regex]::Match($line, 'warp to (\w+):')).Groups[1].Value
    # Only a room=<target> line after the warp counts.
    $skip = [array]::IndexOf(@(Get-Re0Log), $line)
    $room = Wait-Re0Room $target -Skip $skip -TimeoutSec 60
    Start-Sleep -Seconds 2
    [void](Wait-Re0Brightness -Threshold 15 -TimeoutSec 30)
    Note "Warped to $room`: $(Save-Re0Screenshot "warp-$room" -Scale 0.5)"
}
Restore-DebugIni

if ($Walk) {
    Send-Re0Key W -HoldMs 1500
    Start-Sleep -Seconds 1
    Note "After walking: $(Save-Re0Screenshot 'first-room-walk' -Scale 0.5)"
}

}
finally {
    try { Disconnect-Re0Bot } catch { }
    Restore-DebugIni
    if ($Close) { Stop-Re0 }
}
