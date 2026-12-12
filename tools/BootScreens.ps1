# Boot screen recognition, dot-sourced by boot-new-game.ps1 and by the tests: pure functions of region
# luma readings, so recorded screens can be tested without the game.

$BootIntroLimitSec = 60
$BootScreenLimitSec = 30
$BootUnknownLimitSec = 10
$BootMenuLimitSec = 180
$BootMaxLoadGameBacks = 2

# Regions as <kind>, x0, y0, x1, y1 (fractions of the client area), measured at 16:9 on 1280x720 captures.
# Line: mean of the brightest row of the strip; Max: brightest pixel; Mean: whole frame below the top 5%.
$BootScreenRegions = [ordered]@{
    Mean            = 'Mean', 0, 0.05, 1, 1
    NoticeFrame     = 'Line', 0.234, 0.200, 0.766, 0.213
    NoticeOk        = 'Max', 0.66, 0.70, 0.71, 0.74
    LoadFrameTop    = 'Line', 0.234, 0.360, 0.766, 0.372
    LoadFrameBottom = 'Line', 0.234, 0.622, 0.766, 0.634
    LoadOk          = 'Max', 0.665, 0.535, 0.71, 0.58
    SetupLine1      = 'Line', 0.10, 0.347, 0.90, 0.357
    SetupLine2      = 'Line', 0.10, 0.521, 0.90, 0.531
    ControlLabel    = 'Max', 0.10, 0.40, 0.28, 0.455
    ControlOriginal = 'Max', 0.70, 0.40, 0.84, 0.455
    Copyright       = 'Max', 0.30, 0.89, 0.70, 0.93
    BelowCopyright  = 'Max', 0.30, 0.94, 0.70, 0.98
    StartGame       = 'Max', 0.43, 0.76, 0.57, 0.81
    Quit            = 'Max', 0.46, 0.82, 0.54, 0.875
    LoadGameHeader  = 'Max', 0.41, 0.08, 0.59, 0.14
    LoadGameBack    = 'Max', 0.71, 0.89, 0.78, 0.925
    LoadGameGap     = 'Max', 0.41, 0.145, 0.47, 0.165
    MenuLoad        = 'Max', 0.396, 0.675, 0.419, 0.692
    MenuEasy        = 'Max', 0.396, 0.706, 0.419, 0.722
    MenuNew         = 'Max', 0.396, 0.736, 0.419, 0.753
    MenuNormal      = 'Max', 0.396, 0.767, 0.419, 0.783
    MenuOptions     = 'Max', 0.396, 0.797, 0.419, 0.814
    MenuHard        = 'Max', 0.396, 0.828, 0.419, 0.844
    MenuExtras      = 'Max', 0.396, 0.858, 0.419, 0.875
}

$BootMenuRows = [ordered]@{
    MenuLoad    = 'main-menu', 0
    MenuNew     = 'main-menu', 1
    MenuOptions = 'main-menu', 2
    MenuExtras  = 'main-menu', 3
    MenuEasy    = 'difficulty', 0
    MenuNormal  = 'difficulty', 1
    MenuHard    = 'difficulty', 2
}

$BootWantedRow = @{ 'title' = 0; 'main-menu' = 1; 'difficulty' = 1 }

function New-BootScreen([string]$Name, [int]$Row = -1) {
    [pscustomobject]@{ Name = $Name; Row = $Row }
}

function Resolve-BootScreen {
    param([Parameter(Mandatory)][Collections.IDictionary]$Luma)
    # Order matters. Dialogs (save notice, Loading content, Load successful) dim the whole frame and sit over
    # the menu backdrop, so they come first; then Game Setup and Load Game, which have their own backdrops;
    # then the logo screens: a main menu or difficulty row lit, else the title with its copyright line.
    $dialog = $Luma.Mean -le 15
    if ($dialog -and $Luma.NoticeFrame -ge 120 -and $Luma.NoticeOk -ge 150) { return New-BootScreen 'notice' }
    if ($dialog -and $Luma.LoadFrameTop -ge 120 -and $Luma.LoadFrameBottom -ge 120) {
        return New-BootScreen $(if ($Luma.LoadOk -ge 150) { 'load-ok' } else { 'loading' })
    }
    if ($Luma.Mean -ge 15 -and $Luma.Mean -le 60 -and $Luma.SetupLine1 -ge 95 -and $Luma.SetupLine2 -ge 95) {
        $row = if ($Luma.ControlLabel -lt 200) { 0 } elseif ($Luma.ControlOriginal -lt 200) { 1 } else { 2 }
        return New-BootScreen 'game-setup' $row
    }
    if ($Luma.LoadGameHeader -ge 200 -and $Luma.LoadGameBack -ge 150 -and $Luma.LoadGameGap -lt 60) { return New-BootScreen 'load-game' }
    $logo = $Luma.LoadOk -ge 180 -and $Luma.BelowCopyright -lt 60 -and $Luma.Mean -le 40
    $lit = @($BootMenuRows.Keys | Where-Object { $Luma[$_] -ge 150 })
    $half = @($BootMenuRows.Keys | Where-Object { $Luma[$_] -ge 100 })
    if ($logo -and $lit.Count -eq 1 -and $half.Count -eq 1 -and $Luma.Copyright -lt 60) {
        $name, $row = $BootMenuRows[$lit[0]]
        return New-BootScreen $name $row
    }
    if ($logo -and $half.Count -eq 0 -and $Luma.Copyright -ge 140 -and $Luma.Copyright -le 215 -and $Luma.Quit -ge 80) {
        $row = if ($Luma.StartGame -ge 150) { 0 } elseif ($Luma.Quit -ge 150) { 1 } else { -1 }
        return New-BootScreen 'title' $row
    }
    New-BootScreen 'unknown'
}

# boot-new-game.ps1's menu loop, with its inputs injected so tests can drive it with a fake clock and screens.
# $Io: Now (seconds since the boot started), ReadScreen, PeekScreen, LoadGameOpens, SetStep {name}, Shot {name},
# Note {text}, Fail {reason} (throws), Send {key}, SkipIntro, Press {key, screen} (sends, waits for a reaction).
function Invoke-BootMenuLoop {
    param([Parameter(Mandatory)][hashtable]$Io, [switch]$TankControls)
    $since = & $Io.Now
    $screenName = 'unknown'
    $titleSeen = $false
    $fallbackSent = $false
    $loadGameBacks = 0
    $loadGameOpens = & $Io.LoadGameOpens
    # The Load Game screen opened (its textures were loaded) and no recognised screen has shown since:
    # a read during its fade-in still counts as the Load Game screen.
    $loadGamePending = $false
    while ($true) {
        $screen = & $Io.ReadScreen
        $opens = & $Io.LoadGameOpens
        if ($screen.Name -ne 'unknown') { $loadGamePending = $false }
        if ($opens -gt $loadGameOpens) { $loadGamePending = $true }
        $loadGameOpens = $opens
        if ($screen.Name -eq 'unknown' -and $loadGamePending) {
            $screen = New-BootScreen 'load-game'
            $loadGamePending = $false
        }
        if ($screen.Name -ne $screenName) {
            $screenName = $screen.Name
            $since = & $Io.Now
            $fallbackSent = $false
            if ($screenName -ne 'unknown') {
                & $Io.SetStep $screenName
                $titleSeen = $titleSeen -or $screenName -eq 'title'
                & $Io.Shot $screenName
            }
        }
        if ((& $Io.Now) -gt $BootMenuLimitSec) { & $Io.Fail "the menus took longer than $BootMenuLimitSec s" }
        if ($screenName -eq 'unknown' -and -not $titleSeen) {
            & $Io.SetStep 'intro'
            if (((& $Io.Now) - $since) -gt $BootIntroLimitSec) { & $Io.Fail "no title screen within $BootIntroLimitSec s" }
            & $Io.SkipIntro
            continue
        }
        if (((& $Io.Now) - $since) -gt $BootScreenLimitSec) { & $Io.Fail "the $screenName screen lasted longer than $BootScreenLimitSec s" }
        if ($screenName -eq 'unknown') {
            if (-not $fallbackSent -and ((& $Io.Now) - $since) -gt $BootUnknownLimitSec) {
                & $Io.Shot 'unknown'
                & $Io.Send 'Enter'
                $fallbackSent = $true
                & $Io.Note 'unknown screen, pressed Enter'
            }
            continue
        }
        $key = Resolve-BootKey $screen -TankControls:$TankControls
        if (-not $key) { continue }
        if ($screenName -eq 'load-game' -and ++$loadGameBacks -gt $BootMaxLoadGameBacks) {
            & $Io.Fail "the Load Game screen came back after $BootMaxLoadGameBacks x Esc"
        }
        & $Io.Note "$screenName row $($screen.Row): $key"
        & $Io.Press $key $screen
        if ($screenName -eq 'game-setup' -and $key -eq 'Enter' -and (& $Io.PeekScreen).Name -ne 'game-setup') { return }
    }
}

# A boot error from the harness (capture, foreground) has no step: name it, so it counts as a boot failure.
function Format-BootError {
    param([string]$Step, [string]$Message)
    if ($Message -match '^boot: ') { $Message } else { "boot: ${Step}: $Message" }
}

function Resolve-BootKey {
    param([Parameter(Mandatory)]$Screen, [switch]$TankControls)
    switch ($Screen.Name) {
        { $_ -in 'notice', 'load-ok' } { return 'Enter' }
        'load-game' { return 'Esc' }
        'game-setup' {
            # An unknown row (the highlight pulsing between reads) gets no key, like the menus.
            if ($Screen.Row -lt 0) { return $null }
            if (-not $TankControls -or $Screen.Row -eq 2) { return 'Enter' }
            return $(if ($Screen.Row -eq 0) { 'Down' } else { 'Right' })
        }
        { $BootWantedRow.ContainsKey($_) } {
            if ($Screen.Row -lt 0) { return $null }
            $want = $BootWantedRow[$Screen.Name]
            return $(if ($Screen.Row -eq $want) { 'Enter' } elseif ($Screen.Row -lt $want) { 'Down' } else { 'Up' })
        }
    }
    $null
}
