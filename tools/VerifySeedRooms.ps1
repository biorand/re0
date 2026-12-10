# Room selection of verify-seed.ps1, dot-sourced by it and by the tests.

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
