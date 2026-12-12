# Room selection and seed start of verify-seed.ps1, dot-sourced by it and by the tests.

# The seed's start room (<room>:<entry>), read as the loader reads it (room.cpp LoadStartConfig): start=
# in mod.ini (biorand/re0#147), or in start.ini only when the seed has no mod.ini. $null: no start room,
# a new game stays in tr07. Pass $null for a file the seed does not have.
function Resolve-SeedStart {
    param($ModIni, $StartIni)
    $text = if ($null -ne $ModIni) { $ModIni } else { $StartIni }
    if (-not $text) { return $null }
    $m = [regex]::Match($text, '(?mi)^[ \t]*start=[ \t]*(\w+:\d+)')
    if ($m.Success) { $m.Groups[1].Value } else { $null }
}

function Resolve-VerifySeedRooms {
    param(
        [string[]]$PlacementRooms,
        [string[]]$Rooms,
        [string[]]$DoorChangeRooms,
        [string[]]$DoorSweepRooms,
        [switch]$DoorSweep,
        [switch]$DoorSweepOnly
    )
    $roomList = @($PlacementRooms | Where-Object { $_ } | Sort-Object -Unique)
    if ($Rooms) { $roomList = @($roomList | Where-Object { $Rooms -contains $_ }) }
    $sweep = [bool]($DoorSweep -or $DoorSweepOnly)
    $changed = @($DoorChangeRooms | Where-Object { $_ } | Sort-Object -Unique)
    $sweepRooms = if ($DoorSweepRooms) { @($DoorSweepRooms) }
    elseif ($changed) { $changed }
    else { @($roomList) }
    if ($DoorSweepOnly) { $roomList = @() }
    if (-not $roomList -and -not $sweep) { throw 'No rooms to check.' }
    if ($sweep -and -not $sweepRooms) { throw 'No rooms for the door sweep: pass -DoorSweepRooms.' }
    [pscustomobject]@{ Rooms = @($roomList); Sweep = $sweep; SweepRooms = @($sweepRooms) }
}

function Find-LogLine {
    param([string[]]$Log, [string]$Pattern, [int]$From = 0)
    for ($i = $From; $i -lt $Log.Count; $i++) { if ($Log[$i] -match $Pattern) { return $i } }
    -1
}

function Find-WarpLanding {
    param([string[]]$Log, [string]$Room, [int]$From = 0)
    $rooms = @([regex]::Escape($Room))
    $warped = Find-LogLine $Log "debug: warp to $($rooms[0]):\d+" $From
    if ($warped -lt 0) { return [pscustomobject]@{ Warped = -1; Landed = -1; Room = $null } }
    if ($Log[$warped] -match '\(variant (\w+)\)') { $rooms += [regex]::Escape($Matches[1]) }
    $landed = Find-LogLine $Log "\broom=($($rooms -join '|'))$" ($warped + 1)
    $code = if ($landed -ge 0 -and $Log[$landed] -match '\broom=(\w+)$') { $Matches[1] }
    [pscustomobject]@{ Warped = $warped; Landed = $landed; Room = $code }
}

function Find-SeedStartLanding {
    param([string[]]$Log, [string]$SeedStart)
    $room = ($SeedStart -split ':')[0]
    $start = Find-LogLine $Log "start: (?:new game, solo, )?warping to $([regex]::Escape($room)):\d+"
    if ($start -lt 0) { return [pscustomobject]@{ Warped = -1; Landed = -1; Room = $null } }
    Find-WarpLanding $Log $room $start
}

function Find-LoggedSeedStart {
    param([string[]]$Log)
    $i = Find-LogLine $Log 'start: a new game starts in \w+:\d+'
    if ($i -ge 0 -and $Log[$i] -match 'starts in (\w+:\d+)') { $Matches[1] } else { $null }
}

function Wait-WarpLanding {
    param([Parameter(Mandatory)][scriptblock]$Find, [string]$What, [int]$WarpTimeoutSec, [int]$LandTimeoutSec)
    $deadline = (Get-Date).AddSeconds($WarpTimeoutSec)
    $warped = $false
    while ($true) {
        $landing = & $Find @(Get-Re0Log)
        if ($landing.Landed -ge 0) { return $landing }
        if (-not (Get-Re0Process)) { throw "the game exited before $What landed" }
        if (-not $warped -and $landing.Warped -ge 0) {
            $warped = $true
            $deadline = (Get-Date).AddSeconds($LandTimeoutSec)
        }
        if ((Get-Date) -gt $deadline) {
            throw $(if ($warped) { "$What did not land within $LandTimeoutSec s" } else { "$What was not logged within $WarpTimeoutSec s" })
        }
        Start-Sleep -Milliseconds 500
    }
}

function Wait-SeedStartLanding {
    param([Parameter(Mandatory)][string]$SeedStart)
    Wait-WarpLanding { param($log) Find-SeedStartLanding $log $SeedStart } "the seed's start warp to $SeedStart" 90 60
}

function Wait-RequestedWarpLanding {
    param([Parameter(Mandatory)][string]$Warp, [int]$From = 0)
    $room = ($Warp -split ':')[0]
    Wait-WarpLanding { param($log) Find-WarpLanding $log $room $From } "the requested warp to $Warp" 30 60
}

function Resolve-LaunchFailure {
    param([string]$Message)
    if ($Message -match 'boot: ([\w-]+):') { "boot step '$($Matches[1])' failed" } else { 'first warp of a launch failed' }
}

# What the circuit breaker compares between launches. A failure in a room names the room: failures in two
# different rooms are two problems, not a loop. Boot and harness failures say nothing about a room.
function Resolve-LaunchSignature {
    param([string]$Failure, [string]$Room)
    if (-not $Failure -or -not $Room -or $Failure -match '^boot step') { return $Failure }
    "$Failure [$Room]"
}

function Find-RepeatedFailure {
    param([string[]]$Launches)
    if ($Launches.Count -lt 2) { return $null }
    $last = $Launches[-1]
    if ($last -and $last -eq $Launches[-2]) { $last } else { $null }
}
