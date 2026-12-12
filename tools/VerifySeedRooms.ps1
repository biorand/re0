# Room selection and seed start of verify-seed.ps1, dot-sourced by it and by the tests.

# The loader's log line for the last warp of a new game's start sequence (src/loader/src/room.cpp
# OnStartRoom): "start: new game, solo, warping to <room>:<entry>" (Solo), or "start: warping to
# <room>:<entry>" after pl0f:0. "start: new game, warping to pl0f:0 ..." is the first step and does not match.
$SeedStartWarpPattern = 'start: (?:new game, solo, )?warping to (\w+):\d+'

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
