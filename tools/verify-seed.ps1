<#
.SYNOPSIS
Checks a seed in game: warps through every room with randomized pickups or enemy edits and compares
what the game placed with the seed's spoiler data.

.DESCRIPTION
1. Installs the seed zip into the game folder, optionally with another loader (-Loader), and writes
   biorand-debug.ini with the room list. The game folder must not have a mod installed already
   (no dinput8.dll or mods folder).
2. Boots a new game on Normal (boot-new-game.ps1), warps to the first room and presses F9 for each
   next room. In each room the loader logs the placement records and the live units ("spawn:" lines,
   see the Loader wiki page). If the game crashes or a room never becomes playable, the script takes
   a screenshot, restarts the game and goes on with the next room. Two launches in a row that fail the
   same way abort the run: the report is written with what was checked and the exit code is 2.
   With -DoorSweep (or -DoorSweepOnly), the door sweep bot (tools/bot, see the Bot wiki page) then
   runs in new launches with tank controls (boot-new-game.ps1 -TankControls, bot=1 in
   biorand-debug.ini). When the seed has a start room (start= in its mod.ini, or start.ini in seeds
   made before biorand/re0#147), the first warp and the bot start only after the loader's start warp has landed. While
   the bot exits with 3 (doors left for another launch) and makes progress, the script restarts the
   game and runs it again with --resume, up to -DoorSweepLaunches launches.
3. Compares the log with the spoiler JSON (generate --spoiler-json). Without one, it regenerates it
   from the seed and config in config.json (biorand-re0.json in seeds made before biorand/re0#147) in the zip's
   mod (mods/biorand.zip), and checks that the regenerated
   loctbl.arc is identical to the zip's, so the spoiler belongs to this zip.
4. Writes report.md and report.json (and the loader logs and screenshots) to -OutDir, then
   uninstalls the seed: dinput8.dll, mods\ (with the loader's cache), biorand-debug.ini and
   biorand.log are removed again. The door sweep's door-sweep.md is appended to report.md, and its
   results go under doorSweep in report.json; its files and one loader log per launch are in
   <OutDir>\door-sweep.

Checks per record, addressed as <room>/<index in the room's block of arrange\loctbl0100>:
 * item location: the record holds the spoiler's item id and amount, and its pickup unit gives that
   item and amount. An empty location must be record type 0 and have no unit.
 * enemy edit: the record holds the new type, state and param. A record without a spawn flag must
   have a live unit; with a flag, the unit can be missing because warps skip the story.

.EXAMPLE
$env:RE0_GAME_DIR = '<game folder>'
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -OutDir out/verify-1234

.EXAMPLE
# A beta seed: its zip has the published loader, so use one with the spawn log.
./src/loader/build.ps1
./tools/verify-seed.ps1 -Seed biorand-re0-1234.zip -Loader artifacts/loader/Release/dinput8.dll

.EXAMPLE
# Only the door sweep, on the doors of two rooms (default: the rooms with changed doors).
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -DoorSweepOnly -DoorSweepRooms tr05,tr07
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Seed,
    # Spoiler JSON. Default: <zip name>-spoiler.json next to the zip, else regenerated.
    [string]$Spoiler,
    # dinput8.dll to install instead of the zip's (needs the spawn log: loader from this repo).
    [string]$Loader,
    [string]$GameDir,
    [string]$OutDir,
    # Only these rooms (codes), e.g. for a quick check.
    [string[]]$Rooms,
    # Seconds to wait for a room to become playable after a warp.
    [int]$RoomTimeoutSec = 40,
    # Warp entry per room (default 0). tr0c entry 0 shows a camera without an HD background (black).
    [hashtable]$Entries = @{ tr0c = 1 },
    # Leave the seed installed afterwards.
    [switch]$KeepInstalled,
    # After the room checks, sweep the doors with the bot (tools/bot) and add the results to the report.
    [switch]$DoorSweep,
    # Only the door sweep: no room checks.
    [switch]$DoorSweepOnly,
    # Rooms (codes) whose doors the bot sweeps. Default: the rooms whose doors the seed changed (the
    # spoiler's doors), else the rooms of the room checks.
    [string[]]$DoorSweepRooms,
    # Most game launches for the door sweep. The game restarts when the bot asks for it (exit code 3).
    [int]$DoorSweepLaunches = 6
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'Re0Harness.psm1') -Force
. (Join-Path $PSScriptRoot 'VerifySeedRooms.ps1')
$GameDir = Get-Re0GameDir -GameDir $GameDir
$repo = Resolve-Path (Join-Path $PSScriptRoot '..')
$Seed = (Resolve-Path -LiteralPath $Seed).Path
if ($Loader) { $Loader = (Resolve-Path -LiteralPath $Loader).Path }
$seedName = [IO.Path]::GetFileNameWithoutExtension($Seed)
if (-not $OutDir) { $OutDir = Join-Path (Split-Path $Seed) "verify-$seedName" }
[void](New-Item -ItemType Directory -Force -Path $OutDir)
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path

function Write-Step($text) { Write-Host "[$((Get-Date).ToString('HH:mm:ss'))] $text" }
function Get-Warp($room) { "${room}:$(if ($Entries.ContainsKey($room)) { $Entries[$room] } else { 0 })" }

# --- Spoiler ---------------------------------------------------------------------------------------

Add-Type -AssemblyName System.IO.Compression.FileSystem
function Read-ZipEntry($zip, $name) {
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $e = $z.GetEntry($name)
        if (-not $e) { return $null }
        $ms = [IO.MemoryStream]::new()
        $s = $e.Open(); try { $s.CopyTo($ms) } finally { $s.Dispose() }
        , $ms.ToArray()
    }
    finally { $z.Dispose() }
}

# A file of the mod in a seed zip (mods/biorand.zip holds the seed's files).
function Read-ModEntry($zip, $name) {
    $mod = Read-ZipEntry $zip 'mods/biorand.zip'
    if (-not $mod) { return $null }
    $z = [IO.Compression.ZipArchive]::new([IO.MemoryStream]::new([byte[]]$mod), [IO.Compression.ZipArchiveMode]::Read)
    try {
        $e = $z.GetEntry($name)
        if (-not $e) { return $null }
        $ms = [IO.MemoryStream]::new()
        $s = $e.Open(); try { $s.CopyTo($ms) } finally { $s.Dispose() }
        , $ms.ToArray()
    }
    finally { $z.Dispose() }
}

if (-not $Spoiler) {
    $candidate = Join-Path (Split-Path $Seed) "$seedName-spoiler.json"
    if (Test-Path -LiteralPath $candidate) { $Spoiler = $candidate }
}
# config.json; biorand-re0.json in seeds made before biorand/re0#147.
$metaBytes = Read-ModEntry $Seed 'config.json'
if (-not $metaBytes) { $metaBytes = Read-ModEntry $Seed 'biorand-re0.json' }
if (-not $metaBytes) { throw "The seed's mod has neither config.json nor biorand-re0.json." }
$meta = [Text.Encoding]::UTF8.GetString($metaBytes) | ConvertFrom-Json
if (-not $Spoiler) {
    # Regenerate from the seed and config the zip was made with.
    $work = Join-Path $OutDir 'regenerated'
    [void](New-Item -ItemType Directory -Force -Path $work)
    $config = Join-Path $work 'config.json'
    $meta.config | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $config -Encoding utf8
    $regen = Join-Path $work "biorand-re0-$($meta.seed).zip"
    Write-Step "Regenerating the spoiler for seed $($meta.seed) (zip version $($meta.version))"
    & dotnet run --project (Join-Path $repo 'src/biorand-re0') -c Release -- generate --seed $meta.seed -c $config -i $GameDir -o $regen --spoiler-json | Out-Host
    if ($LASTEXITCODE) { throw 'generate failed' }
    $a = Read-ModEntry $Seed 'nativePC/arc/arrange/loctbl.arc'
    $b = Read-ModEntry $regen 'nativePC/arc/arrange/loctbl.arc'
    if (-not $a -or -not $b -or -not [Linq.Enumerable]::SequenceEqual([byte[]]$a, [byte[]]$b)) {
        throw "The regenerated loctbl.arc differs from the zip's (zip version $($meta.version)). Check out that version, or pass -Spoiler."
    }
    $Spoiler = Join-Path $work "biorand-re0-$($meta.seed)-spoiler.json"
}
$spoilerData = Get-Content -LiteralPath $Spoiler -Raw | ConvertFrom-Json
Write-Step "Spoiler: $Spoiler (seed $($spoilerData.seed), version $($spoilerData.version))"

# Expected records by "<room>/<index>".
$expected = [ordered]@{}
foreach ($i in $spoilerData.items) {
    if ($i.script) { continue }
    $expected["$($i.room)/$($i.index)"] = [pscustomobject]@{
        Key = "$($i.room)/$($i.index)"; Room = $i.room; Kind = 'item'; Location = $i.location; Fixed = $i.fixed
        Empty = $i.empty; Item = [int]$i.item; Count = [int]$i.count; Name = $i.name
    }
}
foreach ($e in $spoilerData.enemies) {
    $expected["$($e.room)/$($e.index)"] = [pscustomobject]@{
        Key = "$($e.room)/$($e.index)"; Room = $e.room; Kind = 'enemy'; Type = [int]$e.newType; State = [int]$e.newState
        Param = [int]$e.newParam; OldType = [int]$e.oldType; Name = $e.name
    }
}
# Rooms with something randomized: a non-fixed item location or an enemy edit. The door sweep takes
# -DoorSweepRooms, else the rooms whose doors the seed changed (VerifySeedRooms.ps1).
$selection = Resolve-VerifySeedRooms -Rooms $Rooms -DoorSweepRooms $DoorSweepRooms -DoorSweep:$DoorSweep -DoorSweepOnly:$DoorSweepOnly `
    -PlacementRooms @($expected.Values | Where-Object { $_.Kind -eq 'enemy' -or -not $_.Fixed } | ForEach-Object Room) `
    -DoorChangeRooms @($spoilerData.doors | Where-Object { $_ } | ForEach-Object room)
$roomList = @($selection.Rooms)
$sweep = $selection.Sweep
$sweepRooms = @($selection.SweepRooms)
if ($roomList) { Write-Step "$($roomList.Count) rooms: $($roomList -join ' ')" }
if ($sweep) { Write-Step "Door sweep: $($sweepRooms.Count) rooms: $($sweepRooms -join ' ')" }
$sweepDir = Join-Path $OutDir 'door-sweep'
$sweepJson = Join-Path $sweepDir 'door-sweep.json'
$sweepExit = $null

# --- Door sweep bot --------------------------------------------------------------------------------

$modIni = Read-ModEntry $Seed 'mod.ini'
$startIni = Read-ModEntry $Seed 'start.ini'
$seedStart = Resolve-SeedStart -ModIni $(if ($modIni) { [Text.Encoding]::UTF8.GetString($modIni) }) `
    -StartIni $(if ($startIni) { [Text.Encoding]::UTF8.GetString($startIni) })
if ($seedStart) { Write-Step "The seed starts in ${seedStart}: each launch waits for the loader's start warp" }

$botDll = $null
if ($sweep) {
    # Built once, before anything is installed: a build error stops here with the compiler output,
    # and every launch runs the same build.
    Write-Step 'Building the door sweep bot (tools/bot/Bot)'
    $buildOutput = & dotnet build (Join-Path $repo 'tools/bot/Bot') -c Release 2>&1
    if ($LASTEXITCODE -ne 0) {
        $buildOutput | Out-Host
        throw "dotnet build of tools/bot/Bot failed (exit code $LASTEXITCODE)."
    }
    $botDll = Join-Path $repo 'tools/bot/Bot/bin/Release/net10.0/BioRand.RE0.Bot.dll'
    if (-not (Test-Path -LiteralPath $botDll)) { throw "The bot build did not produce $botDll." }
}

# --- Install ---------------------------------------------------------------------------------------

# Everything the seed puts in the game folder: the zip's top-level entries (dinput8.dll, mods), the
# debug options and the loader's log. The loader's zip cache is in mods\.cache.
$zipTop = & {
    $z = [IO.Compression.ZipFile]::OpenRead($Seed)
    try { $z.Entries | ForEach-Object { ($_.FullName -split '[\\/]')[0] } } finally { $z.Dispose() }
}
$owned = @(@($zipTop) + 'dinput8.dll', 'mods', 'biorand-debug.ini', 'biorand.log' | Where-Object { $_ } | Sort-Object -Unique)

if (Get-Re0Process) { throw 'The game is running. Close it first.' }
$installed = $owned | Where-Object { Test-Path -LiteralPath (Join-Path $GameDir $_) }
if ($installed) { throw "The game folder already has $($installed -join ', '). Uninstall that first." }

function Uninstall-Seed {
    if (Get-Re0Process) { Stop-Re0 }
    foreach ($name in $owned) {
        $p = Join-Path $GameDir $name
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
    }
}

# --- Walk the rooms --------------------------------------------------------------------------------

$sessions = [Collections.Generic.List[object]]::new()   # one per game launch: its log lines
$events = [Collections.Generic.List[object]]::new()     # crashes, hangs, odd rooms
$visited = @{}                                           # room -> spawn lines

function Save-Log($n) {
    $lines = @(Get-Re0Log)
    $lines | Set-Content -LiteralPath (Join-Path $OutDir "biorand-$n.log") -Encoding utf8
    $sessions.Add($lines)
}

function Add-Event($room, $kind, $text) {
    $shot = $null
    if (Get-Re0Process) { try { $shot = Save-Re0Screenshot "fail-$room-$kind" -Scale 0.5 } catch { } }
    $events.Add([pscustomobject]@{ Room = $room; Kind = $kind; Text = $text; Screenshot = $shot; Resolved = $kind -eq 'black' })
    Write-Step "  ${kind}: $room - $text"
}

# Waits for the next "spawn: end" after log line $skip; returns its room, or $null on timeout.
function Wait-Spawn([int]$skip, [int]$timeoutSec) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Re0Process)) { return $null }
        $m = @(Get-Re0Log) | Select-Object -Skip $skip | Where-Object { $_ -match 'spawn: end (\S+)' } | Select-Object -First 1
        if ($m) { return ([regex]::Match($m, 'spawn: end (\S+)')).Groups[1].Value }
        Start-Sleep -Milliseconds 300
    }
    $null
}

$pending = [Collections.Generic.Queue[string]]::new([string[]]$roomList)
$session = 0
$retried = @{}
$launchResults = [Collections.Generic.List[string]]::new()
$aborted = $null
function Test-LaunchLoop {
    $repeated = Find-RepeatedFailure $launchResults
    if (-not $repeated) { return $false }
    $script:aborted = "two launches in a row failed the same way: $repeated"
    Write-Step "ABORTED, not launching again: $aborted"
    $true
}
# A room that hung or crashed after an F9 warp gets one more try as the first room of a new launch.
function Request-Retry($room) {
    if ($retried.ContainsKey($room)) { return }
    $retried[$room] = $true
    $script:pending = [Collections.Generic.Queue[string]]::new([string[]](@($room) + @($pending)))
    Write-Step "  retrying $room in a new launch"
}
# The harness functions and boot-new-game.ps1 read these; restored afterwards.
$savedEnv = @{ RE0_GAME_DIR = $env:RE0_GAME_DIR; RE0_SHOT_DIR = $env:RE0_SHOT_DIR }
$env:RE0_GAME_DIR = $GameDir
$env:RE0_SHOT_DIR = $OutDir
# Everything from the install on is inside try/finally, so the game folder is restored to vanilla
# on errors and Ctrl-C too.
try {
    Write-Step "Installing $Seed"
    [IO.Compression.ZipFile]::ExtractToDirectory($Seed, $GameDir)
    if ($Loader) { Copy-Item -LiteralPath $Loader -Destination (Join-Path $GameDir 'dinput8.dll') -Force }

    while ($pending.Count -gt 0) {
        if (Test-LaunchLoop) { break }
        $session++
        $first = $pending.Peek()
        $rest = @($pending | Select-Object -Skip 1)
        Write-Step "Launch $session`: $first, then $($rest.Count) rooms with F9"
        [void](Set-Re0Debug -WarpList (@($rest | ForEach-Object { Get-Warp $_ }) + (Get-Warp $first)))
        Add-Content -LiteralPath (Get-Re0DebugIniPath) -Value 'spawn_log=1' -Encoding ascii
        $current = $pending.Dequeue()
        $bootError = $null
        try { & (Join-Path $PSScriptRoot 'boot-new-game.ps1') -Warp (Get-Warp $first) -SeedStart $seedStart | Out-Null }
        catch { $bootError = $_ }
        $log = @(Get-Re0Log)
        $startLanding = if ($seedStart) { Find-SeedStartLanding $log $seedStart } else { $null }
        $landing = if ($startLanding -and $startLanding.Landed -lt 0) { $null }
        else { Find-WarpLanding $log $current $(if ($startLanding) { $startLanding.Landed } else { 0 }) }
        $warped = $landing -and $landing.Warped -ge 0
        if ((-not $bootError -or $warped) -and -not ($log -match 'debug: spawn log')) {
            throw 'The loader has no spawn log (debug: spawn log line missing). Pass -Loader with a loader built from this repo.'
        }
        $got = if ($warped) { Wait-Spawn $landing.Warped $RoomTimeoutSec } else { $null }
        if ($got) {
            $visited[$current] = $got
            if ($bootError) { Add-Event $current 'black' "logged, but the screen stayed dark: $bootError" }
        }
        else {
            $failure = Resolve-LaunchFailure "$bootError"
            $kind = if ($bootError -and -not $warped) { 'harness' } elseif (Get-Re0Process) { 'hang' } else { 'crash' }
            Add-Event $current $kind "$failure`: $(if ($bootError) { $bootError } else { 'no spawn log' })"
            $launchResults.Add($(if ($kind -eq 'harness') { $failure } else { Resolve-LaunchSignature $failure $current }))
            Save-Log $session
            Stop-Re0
            if ($kind -eq 'harness') { Request-Retry $current }
            continue
        }

        $ended = ''
        while ($pending.Count -gt 0) {
            if (-not (Get-Re0Process)) {
                $ended = 'the game exited after the room was logged'
                Add-Event $current 'crash' $ended
                break
            }
            $next = $pending.Peek()
            $skip = @(Get-Re0Log).Count
            $warped = $false
            # F9 only works while the room is being played; retry a few times, skipping events with Esc.
            for ($try = 0; $try -lt 4 -and -not $warped; $try++) {
                if ($try -gt 0) { Send-Re0Key Esc; Start-Sleep -Seconds 2 }
                Send-Re0Key F9
                $deadline = (Get-Date).AddSeconds(5)
                while (-not $warped -and (Get-Date) -lt $deadline) {
                    $warped = [bool](@(Get-Re0Log) | Select-Object -Skip $skip | Where-Object { $_ -match "debug: warp to ${next}:" })
                    if (-not $warped) { Start-Sleep -Milliseconds 300 }
                }
            }
            if (-not $warped) {
                $ended = 'F9 did not warp'
                Add-Event $current 'stuck' "$ended to $next (room not playable?)"
                break
            }
            $current = $pending.Dequeue()
            $got = Wait-Spawn $skip $RoomTimeoutSec
            if (-not $got) {
                if (-not (Get-Re0Process)) {
                    $ended = 'the game exited after the warp'
                    Add-Event $current 'crash' $ended
                }
                else {
                    # A room script may start an event on entry; try to skip it.
                    Send-Re0Key Esc -Count 2
                    $got = Wait-Spawn $skip 15
                    if (-not $got) {
                        $ended = 'room never became playable after the warp'
                        Add-Event $current 'hang' $ended
                    }
                }
                if (-not $got) { Request-Retry $current; break }
            }
            $visited[$current] = $got
            Write-Verbose "$current -> $got"
        }
        $launchResults.Add((Resolve-LaunchSignature $ended $current))
        Save-Log $session
        Stop-Re0
    }

    # --- Door sweep --------------------------------------------------------------------------------

    if ($sweep -and -not $aborted) {
        [void](New-Item -ItemType Directory -Force -Path $sweepDir)
        Remove-Item -LiteralPath $sweepJson -ErrorAction SilentlyContinue
        # Progress between launches: fewer doors left, or fewer never run (a door run for the first time
        # can stay left: it lost the game and gets a second attempt).
        $left = [int]::MaxValue
        $notRun = [int]::MaxValue
        for ($launch = 1; $launch -le $DoorSweepLaunches; $launch++) {
            if (Test-LaunchLoop) { break }
            $session++
            Write-Step "Launch $session`: door sweep ($launch)"
            [void](Set-Re0Debug -Bot)
            $failure = $null
            try {
                & (Join-Path $PSScriptRoot 'boot-new-game.ps1') -TankControls | Out-Null
                if ($seedStart) { Write-Step "  start warp landed in $((Wait-SeedStartLanding $seedStart).Room)" }
            }
            catch {
                $failure = if ("$_" -match 'boot: ') { Resolve-LaunchFailure "$_" } else { "the seed's start warp did not land" }
                Add-Event 'door-sweep' $(if (Get-Re0Process) { 'harness' } else { 'crash' }) "$failure`: $_"
            }
            $launchResults.Add("$failure")
            if ($failure) {
                Save-Log $session
                Stop-Re0
                continue
            }
            $botArgs = @('door-sweep', '--rooms', ($sweepRooms -join ','), '--rooms-dir', (Join-Path $repo 'data/rooms'),
                '--out', $sweepDir, '--resume', $sweepJson)
            if ($Spoiler) { $botArgs += @('--spoiler', $Spoiler) }
            & dotnet $botDll @botArgs | Out-Host
            $sweepExit = $LASTEXITCODE
            @(Get-Re0Log) | Set-Content -LiteralPath (Join-Path $sweepDir "biorand-$launch.log") -Encoding utf8
            Stop-Re0
            # 3: doors are left for another launch (bot --resume). Anything else ends the sweep.
            if ($sweepExit -ne 3 -or -not (Test-Path -LiteralPath $sweepJson)) { break }
            $progress = (Get-Content -LiteralPath $sweepJson -Raw | ConvertFrom-Json).summary
            if ($progress.remaining -ge $left -and $progress.notRun -ge $notRun) {
                Write-Step "  door sweep made no progress ($($progress.remaining) doors left)"
                break
            }
            $left = $progress.remaining
            $notRun = $progress.notRun
            Write-Step "  $left doors left: restarting the game"
        }
    }
}
finally {
    if (Get-Re0Process) { Save-Log $session; Stop-Re0 }
    try {
        if (-not $KeepInstalled) { Uninstall-Seed; Write-Step 'Uninstalled the seed' }
        else { Clear-Re0Debug }
    }
    finally {
        $env:RE0_GAME_DIR = $savedEnv.RE0_GAME_DIR
        $env:RE0_SHOT_DIR = $savedEnv.RE0_SHOT_DIR
    }
}

# A hang or crash is resolved when the room was logged on a retry.
foreach ($e in $events) { if ($e.Kind -in 'hang', 'crash', 'harness' -and $visited.ContainsKey($e.Room) -and $retried.ContainsKey($e.Room)) { $e.Resolved = $true } }

# --- Compare ---------------------------------------------------------------------------------------

$recPattern = '^spawn: rec (?<key>\w+/\d+) table=(?<table>\w+) kind=(?<kind>\w+) slot=\d+ type=0x(?<type>[0-9A-F]+) ' +
    'sub=(?<sub>\d+) amount=(?<amount>\d+) state=0x(?<state>[0-9A-F]+) flag=(?<flag>\d+) act=\d+ disp=\d+ pos=\S+ ' +
    'unit=(?<unit>\d)(?: unit_item=(?<uitem>\d+) unit_amount=(?<uamount>\d+))?(?: unit_state=0x(?<ustate>[0-9A-F]+))?$'
$records = @{}      # key -> parsed record (last seen)
$roomOfBlock = @{}  # room -> spawn block seen
foreach ($lines in $sessions) {
    $block = $null
    foreach ($line in $lines) {
        $text = $line -replace '^\[[^\]]*\]\s*', ''
        if ($text -match '^spawn: begin (\S+)') { $block = $Matches[1]; $roomOfBlock[$block] = $true; continue }
        if ($text -match '^spawn: end') { $block = $null; continue }
        if (-not $block -or -not ($text -match $recPattern) -or $Matches.table -ne 'loc') { continue }
        $records[$Matches.key] = [pscustomobject]@{
            Block = $block; Kind = $Matches.kind; Type = [Convert]::ToInt32($Matches.type, 16); Sub = [int]$Matches.sub
            Amount = [int]$Matches.amount; State = [Convert]::ToInt32($Matches.state, 16); Flag = [int]$Matches.flag
            Unit = $Matches.unit -eq '1'; UnitItem = $Matches.uitem; UnitAmount = $Matches.uamount; UnitState = $Matches.ustate
        }
    }
}

$results = foreach ($exp in $expected.Values) {
    if ($roomList -notcontains $exp.Room) { continue }
    $r = $records[$exp.Key]
    $status = 'ok'; $notes = @()
    if (-not $r) {
        $status = if ($visited.ContainsKey($exp.Room)) { 'mismatch' } else { 'missing' }
        $notes += if ($status -eq 'missing') { 'room not reached' } else { 'record not in the spawn log' }
    }
    elseif ($exp.Kind -eq 'item' -and $exp.Empty) {
        if ($r.Type -ne 0) { $status = 'mismatch'; $notes += "expected empty (type 0), found type 0x$($r.Type.ToString('X2')) item $($r.Sub)" }
        elseif ($r.Unit) { $status = 'mismatch'; $notes += 'empty location has a unit' }
        else { $notes += 'empty, no pickup' }
    }
    elseif ($exp.Kind -eq 'item') {
        if ($r.Type -ne 0x71 -or $r.Sub -ne $exp.Item -or $r.Amount -ne $exp.Count) {
            $status = 'mismatch'; $notes += "expected item $($exp.Item) x$($exp.Count), found type 0x$($r.Type.ToString('X2')) item $($r.Sub) x$($r.Amount)"
        }
        elseif ($r.Unit) {
            if ($null -eq $r.UnitItem) { $status = 'mismatch'; $notes += 'pickup unit has no item data' }
            elseif ([int]$r.UnitItem -ne $exp.Item -or ([int]$r.UnitAmount -ne $exp.Count -and -not ($exp.Count -eq 65535))) {
                $status = 'mismatch'; $notes += "pickup gives item $($r.UnitItem) x$($r.UnitAmount)"
            }
            else { $notes += 'pickup spawned' }
        }
        elseif ($r.Flag -ne 0) { $status = 'gated'; $notes += "not spawned: needs flag $($r.Flag)" }
        else { $status = 'mismatch'; $notes += 'no pickup unit although the record has no spawn flag' }
    }
    else {
        if ($r.Type -ne $exp.Type -or $r.State -ne $exp.State -or $r.Amount -ne $exp.Param) {
            $status = 'mismatch'
            $notes += "expected type 0x$($exp.Type.ToString('X2')) state 0x$($exp.State.ToString('X2')) param $($exp.Param), found type 0x$($r.Type.ToString('X2')) state 0x$($r.State.ToString('X2')) param $($r.Amount)"
        }
        elseif ($r.Unit) { $notes += 'enemy spawned' + $(if ($r.UnitState) { " (state 0x$($r.UnitState))" }) }
        elseif ($r.Flag -ne 0) { $status = 'gated'; $notes += "not spawned: needs flag $($r.Flag)" }
        else { $status = 'mismatch'; $notes += 'no enemy unit although the record has no spawn flag' }
    }
    [pscustomobject]@{
        Key = $exp.Key; Room = $exp.Room; Kind = $exp.Kind
        Expected = if ($exp.Kind -eq 'enemy') { "$($exp.Name) (0x$($exp.Type.ToString('X2')))" } elseif ($exp.Empty) { '(empty)' } else { "$($exp.Name) x$($exp.Count)" }
        Status = $status; Notes = $notes -join '; '
    }
}

# --- Door sweep report -----------------------------------------------------------------------------

$doorReport = $null
if ($sweep) {
    if (Test-Path -LiteralPath $sweepJson) { $doorReport = Get-Content -LiteralPath $sweepJson -Raw | ConvertFrom-Json }
    elseif (-not ($events | Where-Object Room -eq 'door-sweep')) { Add-Event 'door-sweep' 'error' "the bot wrote no report (exit code $sweepExit)" }
}

$variants = foreach ($room in $visited.Keys) { if ($visited[$room] -ne $room) { "$room -> $($visited[$room])" } }
$summary = [ordered]@{
    seed = $spoilerData.seed; version = $meta.version; rooms = $roomList.Count
    roomsReached = $visited.Count; launches = $sessions.Count
    checked = @($results).Count
    ok = @($results | Where-Object Status -eq 'ok').Count
    gated = @($results | Where-Object Status -eq 'gated').Count
    mismatch = @($results | Where-Object Status -eq 'mismatch').Count
    missing = @($results | Where-Object Status -eq 'missing').Count
    emptyChecked = @($results | Where-Object { $_.Expected -eq '(empty)' -and $_.Status -eq 'ok' }).Count
    enemiesSpawned = @($results | Where-Object { $_.Kind -eq 'enemy' -and $_.Notes -like 'enemy spawned*' }).Count
    events = @($events | Where-Object { -not $_.Resolved }).Count
    aborted = $aborted
    doorsSwept = if ($doorReport) { $doorReport.summary.doors } else { 0 }
    doorsPassed = if ($doorReport) { $doorReport.summary.pass } else { 0 }
    # Broken doors, plus one for a sweep that ended aborted.
    doorFailures = if ($doorReport) { $doorReport.summary.failures + [int][bool]$doorReport.summary.aborted } else { 0 }
    # Doors still waiting for a launch when -DoorSweepLaunches ran out or a launch made no progress.
    doorsLeft = if ($doorReport) { $doorReport.summary.remaining } else { 0 }
}
[ordered]@{ summary = $summary; events = $events; variants = @($variants); results = @($results); doorSweep = $doorReport } |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $OutDir 'report.json') -Encoding utf8

$md = [Collections.Generic.List[string]]::new()
$md.Add("# Seed $($summary.seed) in-game check")
$md.Add('')
$md.Add("Version $($summary.version). $($summary.roomsReached)/$($summary.rooms) rooms reached in $($summary.launches) launch(es). " +
    "$($summary.checked) records: $($summary.ok) ok, $($summary.gated) gated by a story flag, $($summary.mismatch) mismatched, $($summary.missing) missing. " +
    "Empty locations checked: $($summary.emptyChecked). Swapped enemies spawned: $($summary.enemiesSpawned).")
if ($aborted) { $md.Add(''); $md.Add("**Aborted**: $aborted.") }
if ($events) {
    $md.Add(''); $md.Add('## Crashes, hangs and stuck rooms'); $md.Add('')
    foreach ($e in $events) {
        $md.Add("- ``$($e.Room)`` $($e.Kind): $($e.Text)" + $(if ($e.Screenshot) { " ($([IO.Path]::GetFileName($e.Screenshot)))" }) +
            $(if ($e.Resolved -and $e.Kind -ne 'black') { ' - logged on a retry' } elseif ($e.Resolved) { ' (note only)' }))
    }
}
if ($variants) { $md.Add(''); $md.Add("Room variants loaded: $($variants -join ', ')") }
$bad = @($results | Where-Object { $_.Status -in 'mismatch', 'missing' })
$md.Add(''); $md.Add('## Mismatches'); $md.Add('')
if ($bad) { foreach ($b in $bad) { $md.Add("- ``$($b.Key)`` ($($b.Kind)) expected $($b.Expected): **$($b.Status)**, $($b.Notes)") } }
else { $md.Add('None.') }
$md.Add(''); $md.Add('## All records'); $md.Add('')
$md.Add('| Record | Kind | Spoiler | Status | Game |'); $md.Add('|---|---|---|---|---|')
foreach ($r in $results) { $md.Add("| ``$($r.Key)`` | $($r.Kind) | $($r.Expected) | $($r.Status) | $($r.Notes) |") }
# The bot's own report (door-sweep.md) follows as its own section.
if ($doorReport) {
    $md.Add('')
    foreach ($line in (Get-Content -LiteralPath (Join-Path $sweepDir 'door-sweep.md'))) { $md.Add($line) }
}
$md | Set-Content -LiteralPath (Join-Path $OutDir 'report.md') -Encoding utf8

Write-Step "Report: $(Join-Path $OutDir 'report.md')"
[pscustomobject]$summary
if ($aborted) {
    Write-Step "ABORTED: $aborted"
    exit 2
}
if ($summary.mismatch -or $summary.missing -or $summary.events -or $summary.doorFailures -or $summary.doorsLeft) { exit 1 }
