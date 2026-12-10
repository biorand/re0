<#
.SYNOPSIS
Checks a seed in game: warps through every room with randomized pickups or enemy edits and compares
what the game placed with the seed's spoiler data.

.DESCRIPTION
1. Installs the seed zip into the game folder, optionally with another loader (-Loader), and writes
   biorand-debug.ini with the room list. The game folder must not have a mod installed already
   (no dinput8.dll or mods folder).
2. Boots a new game on -Difficulty (boot-new-game.ps1), warps to the first room and presses F9 for each
   next room. In each room the loader logs the placement records and the live units ("spawn:" lines,
   see the Loader wiki page). If the game crashes or a room never becomes playable, the script takes
   a screenshot, restarts the game and goes on with the next room.
3. Compares the log with the spoiler JSON (generate --spoiler-json). Without one, it regenerates it
   from the seed and config in biorand-re0.json in the zip's mod (mods/biorand.zip), and checks that the regenerated
   loctbl.arc is identical to the zip's, so the spoiler belongs to this zip.
4. Writes report.md and report.json (and the loader logs and screenshots) to -OutDir, then
   uninstalls the seed: dinput8.dll, mods\ (with the loader's cache), biorand-debug.ini and
   biorand.log are removed again.

Checks per record, addressed as <room>/<index in the room's block of the difficulty's table>:
 * item location (Normal only): the record holds the spoiler's item id and amount, and its pickup unit
   gives that item and amount. An empty location must be record type 0 and have no unit.
 * enemy edit: the record holds the new type, state and param. A record without a spawn flag must
   have a live unit; with a flag, the unit can be missing because warps skip the story.
 * enemy added or removed by Enemy Count (Normal only): an added record holds the spoiler's type,
   state and param, has no spawn flag and has a live unit. A removed record is type 0 and has no unit.
   On Easy and Hard, a removed record is checked as the enemy edit in its easyHard field; without
   that field it keeps its vanilla enemy there and is not checked.

Each launch's difficulty is checked by comparing the logged item records with the Easy, Normal and
Hard tables in the zip. The script fails if a launch loaded another difficulty's table, and reports
that launch's matching records as "wrong difficulty". On Easy and Hard, records from a launch where no
room tells the tables apart are reported as "difficulty not confirmed" instead of ok, and the script
fails too. Rooms whose logged items match none of the three tables are listed per launch.

.EXAMPLE
$env:RE0_GAME_DIR = '<game folder>'
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -OutDir out/verify-1234

.EXAMPLE
# Enemy records on Hard.
./tools/verify-seed.ps1 -Seed out/biorand-re0-1234.zip -Difficulty Hard -OutDir out/verify-1234-hard

.EXAMPLE
# A beta seed: its zip has the published loader, so use one with the spawn log.
./src/loader/build.ps1
./tools/verify-seed.ps1 -Seed biorand-re0-1234.zip -Loader artifacts/loader/Release/dinput8.dll
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Seed,
    [string]$Spoiler,
    [string]$Loader,
    [string]$GameDir,
    [string]$OutDir,
    [string[]]$Rooms,
    [int]$RoomTimeoutSec = 40,
    [hashtable]$Entries = @{ tr0c = 1 },
    # Leave the seed installed afterwards.
    [switch]$KeepInstalled,
    # Difficulty of the new game: Easy, Normal (default) or Hard. Item locations are only randomized
    # on Normal, so on Easy and Hard only the enemy records are checked.
    [ValidateSet('Easy', 'Normal', 'Hard')][string]$Difficulty = 'Normal'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'Re0Harness.psm1') -Force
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
$meta = [Text.Encoding]::UTF8.GetString((Read-ModEntry $Seed 'biorand-re0.json')) | ConvertFrom-Json
if (-not $Spoiler) {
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

# The item records (type 0x71) of each room in loctbl0000/0100/0200, as "index:item:amount". The game
# loads only the table of the difficulty picked, so these show which one a launch is really on.
# ARC and loc2 layouts: Executable wiki page.
function Read-DifficultyTables([byte[]]$arc) {
    $tables = @{}
    for ($i = 0; $i -lt [BitConverter]::ToUInt16($arc, 6); $i++) {
        $o = 8 + 80 * $i
        $name = [Text.Encoding]::ASCII.GetString($arc, $o, 64).TrimEnd([char]0)
        if ($name -notmatch '^arrange\\loctbl0([012])00$') { continue }
        $difficultyName = @('Easy', 'Normal', 'Hard')[[int]$Matches[1]]
        $packed = [IO.MemoryStream]::new($arc, [BitConverter]::ToInt32($arc, $o + 76), [BitConverter]::ToInt32($arc, $o + 68))
        $unpacked = [IO.MemoryStream]::new()
        $zlib = [IO.Compression.ZLibStream]::new($packed, [IO.Compression.CompressionMode]::Decompress)
        try { $zlib.CopyTo($unpacked) } finally { $zlib.Dispose() }
        $data = $unpacked.ToArray()
        $rooms = @{}
        $p = 12
        for ($r = 0; $r -lt [BitConverter]::ToUInt32($data, 8); $r++) {
            $id = [BitConverter]::ToUInt16($data, $p)
            $count = [BitConverter]::ToUInt16($data, $p + 2)
            $p += 4
            $items = for ($k = 0; $k -lt $count; $k++) {
                if ($data[$p] -eq 0x71) { "${k}:$($data[$p + 1]):$([BitConverter]::ToUInt16($data, $p + 6))" }
                $p += 32
            }
            # Room index to code, as in RoomIds.cs.
            $stage = @(@('pl', 141), @('bt', 132), @('ch', 99), @('dm', 86), @('sh', 36), @('tr', 0)) |
                Where-Object { $id -ge $_[1] } | Select-Object -First 1
            $rooms['{0}{1:x2}' -f $stage[0], ($id - $stage[1])] = @($items) -join ' '
        }
        $tables[$difficultyName] = $rooms
    }
    $tables
}
$locTbl = Read-ModEntry $Seed 'nativePC/arc/arrange/loctbl.arc'
$tables = if ($locTbl) { Read-DifficultyTables $locTbl } else { @{} }

# $items: room code -> @{ record index = "index:item:amount" } for the item records one launch logged.
function Get-LaunchDifficulty($tables, $items, [string]$difficulty) {
    $candidates = @('Easy', 'Normal', 'Hard')
    $wrong = @()
    $unmatched = @()
    foreach ($room in $items.Keys | Sort-Object) {
        $logged = @($items[$room].Keys | Sort-Object | ForEach-Object { $items[$room][$_] }) -join ' '
        $match = @($tables.Keys | Where-Object { [string]$tables[$_][$room] -eq $logged } | Sort-Object)
        if (-not $match) { $unmatched += $room; continue }
        $candidates = @($candidates | Where-Object { $match -contains $_ })
        if ($match -notcontains $difficulty) { $wrong += "$room has the items of $($match -join ' or ')" }
    }
    $confirmed = -not $wrong -and $candidates.Count -eq 1
    $text = if ($wrong) { "wrong difficulty: $($wrong -join '; ')" }
    elseif ($confirmed) { "$difficulty confirmed by the item records" }
    else { 'difficulty not confirmed: no logged room tells the tables apart' }
    if ($unmatched) { $text += " ($($unmatched.Count) room(s) match no table: $($unmatched -join ', '))" }
    [pscustomobject]@{ Confirmed = $confirmed; Wrong = [bool]$wrong; Unmatched = $unmatched; Text = $text }
}

# Easy and Hard share the enemy records, so a match alone does not confirm the difficulty.
function Get-RecordStatus([string]$status, [string]$difficulty, $launch) {
    if ($status -notin 'ok', 'gated') { return $status }
    if ($launch.Wrong) { return 'wrong difficulty' }
    if ($difficulty -ne 'Normal' -and -not $launch.Confirmed) { return 'difficulty not confirmed' }
    $status
}

function Get-MismatchLines($results, $launches) {
    foreach ($l in $launches | Where-Object Wrong) { "- Launch $($l.Launch): $($l.Text)" }
    foreach ($b in $results | Where-Object { $_.Status -in 'mismatch', 'missing' }) {
        "- ``$($b.Key)`` ($($b.Kind)) expected $($b.Expected): **$($b.Status)**, $($b.Notes)"
    }
}

# Enemy Count only edits the Normal table.
function Get-ExpectedRecords($spoilerData, [string]$difficulty) {
    $expected = [ordered]@{}
    foreach ($i in $spoilerData.items) {
        if ($i.script -or $difficulty -ne 'Normal') { continue }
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
    if ($difficulty -ne 'Normal') {
        foreach ($e in @($spoilerData.enemyCount.removed | Where-Object { $_ })) {
            # Without easyHard, Easy and Hard keep the vanilla record.
            $type, $state, $param, $name = if ($e.easyHard) {
                $e.easyHard.newType, $e.easyHard.newState, $e.easyHard.newParam, $e.easyHard.name
            }
            else { $e.oldType, $e.oldState, $e.oldParam, $e.name }
            $expected["$($e.room)/$($e.index)"] = [pscustomobject]@{
                Key = "$($e.room)/$($e.index)"; Room = $e.room; Kind = 'enemy'; Type = [int]$type; State = [int]$state
                Param = [int]$param; OldType = [int]$e.oldType; Name = $name
            }
        }
    }
    else {
        foreach ($e in @($spoilerData.enemyCount.removed | Where-Object { $_ })) {
            $expected["$($e.room)/$($e.index)"] = [pscustomobject]@{
                Key = "$($e.room)/$($e.index)"; Room = $e.room; Kind = 'removed'; OldType = [int]$e.oldType; Name = $e.name
            }
        }
        foreach ($e in @($spoilerData.enemyCount.added | Where-Object { $_ })) {
            $expected["$($e.room)/$($e.index)"] = [pscustomobject]@{
                Key = "$($e.room)/$($e.index)"; Room = $e.room; Kind = 'added'; Type = [int]$e.type; State = [int]$e.state
                Param = [int]$e.param; Name = $e.name
            }
        }
    }
    $expected
}
$expected = Get-ExpectedRecords $spoilerData $Difficulty
$roomList = @($expected.Values | Where-Object { $_.Kind -ne 'item' -or -not $_.Fixed } | ForEach-Object Room |
        Sort-Object -Unique)
if ($Rooms) { $roomList = @($roomList | Where-Object { $Rooms -contains $_ }) }
if (-not $roomList) { throw 'No rooms to check.' }
Write-Step "$($roomList.Count) rooms: $($roomList -join ' ')"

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

$sessions = [Collections.Generic.List[object]]::new()
$events = [Collections.Generic.List[object]]::new()
$visited = @{}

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
function Request-Retry($room) {
    if ($retried.ContainsKey($room)) { return }
    $retried[$room] = $true
    $script:pending = [Collections.Generic.Queue[string]]::new([string[]](@($room) + @($pending)))
    Write-Step "  retrying $room in a new launch"
}
$savedEnv = @{ RE0_GAME_DIR = $env:RE0_GAME_DIR; RE0_SHOT_DIR = $env:RE0_SHOT_DIR }
$env:RE0_GAME_DIR = $GameDir
$env:RE0_SHOT_DIR = $OutDir
try {
    Write-Step "Installing $Seed"
    [IO.Compression.ZipFile]::ExtractToDirectory($Seed, $GameDir)
    if ($Loader) { Copy-Item -LiteralPath $Loader -Destination (Join-Path $GameDir 'dinput8.dll') -Force }

    while ($pending.Count -gt 0) {
        $session++
        $first = $pending.Peek()
        $rest = @($pending | Select-Object -Skip 1)
        Write-Step "Launch $session`: $first, then $($rest.Count) rooms with F9"
        [void](Set-Re0Debug -WarpList (@($rest | ForEach-Object { Get-Warp $_ }) + (Get-Warp $first)))
        Add-Content -LiteralPath (Get-Re0DebugIniPath) -Value 'spawn_log=1' -Encoding ascii
        $current = $pending.Dequeue()
        $bootError = $null
        try { & (Join-Path $PSScriptRoot 'boot-new-game.ps1') -Warp (Get-Warp $first) -Difficulty $Difficulty | Out-Null }
        catch { $bootError = $_ }
        if (-not (@(Get-Re0Log) -match 'debug: spawn log')) {
            throw 'The loader has no spawn log (debug: spawn log line missing). Pass -Loader with a loader built from this repo.'
        }
        $warpLine = @(Get-Re0Log) | Where-Object { $_ -match "debug: warp to ${current}:" } | Select-Object -First 1
        $got = if ($warpLine) { Wait-Spawn ([array]::IndexOf(@(Get-Re0Log), $warpLine)) $RoomTimeoutSec } else { $null }
        if ($got) {
            $visited[$current] = $got
            if ($bootError) { Add-Event $current 'black' "logged, but the screen stayed dark: $bootError" }
        }
        else {
            $kind = if (Get-Re0Process) { 'hang' } else { 'crash' }
            Add-Event $current $kind "first warp of a launch failed: $(if ($bootError) { $bootError } else { 'no spawn log' })"
            Save-Log $session
            Stop-Re0
            continue
        }

        while ($pending.Count -gt 0) {
            if (-not (Get-Re0Process)) { Add-Event $current 'crash' 'the game exited after the room was logged'; break }
            $next = $pending.Peek()
            $skip = @(Get-Re0Log).Count
            $warped = $false
            for ($try = 0; $try -lt 4 -and -not $warped; $try++) {
                if ($try -gt 0) { Send-Re0Key Esc; Start-Sleep -Seconds 2 }
                Send-Re0Key F9
                $deadline = (Get-Date).AddSeconds(5)
                while (-not $warped -and (Get-Date) -lt $deadline) {
                    $warped = [bool](@(Get-Re0Log) | Select-Object -Skip $skip | Where-Object { $_ -match "debug: warp to ${next}:" })
                    if (-not $warped) { Start-Sleep -Milliseconds 300 }
                }
            }
            if (-not $warped) { Add-Event $current 'stuck' "F9 did not warp to $next (room not playable?)"; break }
            $current = $pending.Dequeue()
            $got = Wait-Spawn $skip $RoomTimeoutSec
            if (-not $got) {
                if (-not (Get-Re0Process)) { Add-Event $current 'crash' 'the game exited after the warp' }
                else {
                    Send-Re0Key Esc -Count 2
                    $got = Wait-Spawn $skip 15
                    if (-not $got) { Add-Event $current 'hang' 'room never became playable after the warp' }
                }
                if (-not $got) { Request-Retry $current; break }
            }
            $visited[$current] = $got
            Write-Verbose "$current -> $got"
        }
        Save-Log $session
        Stop-Re0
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

foreach ($e in $events) { if ($e.Kind -in 'hang', 'crash' -and $visited.ContainsKey($e.Room) -and $retried.ContainsKey($e.Room)) { $e.Resolved = $true } }

$recPattern = '^spawn: rec (?<key>\w+/\d+) table=(?<table>\w+) kind=(?<kind>\w+) slot=\d+ type=0x(?<type>[0-9A-F]+) ' +
    'sub=(?<sub>\d+) amount=(?<amount>\d+) state=0x(?<state>[0-9A-F]+) flag=(?<flag>\d+) act=\d+ disp=\d+ pos=\S+ ' +
    'unit=(?<unit>\d)(?: unit_item=(?<uitem>\d+) unit_amount=(?<uamount>\d+))?(?: unit_state=0x(?<ustate>[0-9A-F]+))?$'
$records = @{}
$roomOfBlock = @{}
$launches = @(for ($n = 0; $n -lt $sessions.Count; $n++) {
    $block = $null
    $items = @{}
    foreach ($line in $sessions[$n]) {
        $text = $line -replace '^\[[^\]]*\]\s*', ''
        if ($text -match '^spawn: begin (\S+)') {
            $block = $Matches[1]; $roomOfBlock[$block] = $true
            $truncated = $text -match ' truncated$'
            continue
        }
        if ($text -match '^spawn: end') { $block = $null; continue }
        if (-not $block -or -not ($text -match $recPattern) -or $Matches.table -ne 'loc') { continue }
        $records[$Matches.key] = [pscustomobject]@{
            Launch = $n; Block = $block; Kind = $Matches.kind; Type = [Convert]::ToInt32($Matches.type, 16); Sub = [int]$Matches.sub
            Amount = [int]$Matches.amount; State = [Convert]::ToInt32($Matches.state, 16); Flag = [int]$Matches.flag
            Unit = $Matches.unit -eq '1'; UnitItem = $Matches.uitem; UnitAmount = $Matches.uamount; UnitState = $Matches.ustate
        }
        if ($truncated) { continue }
        $room, $index = $Matches.key -split '/'
        if (-not $items.ContainsKey($room)) { $items[$room] = @{} }
        if ($records[$Matches.key].Type -eq 0x71) { $items[$room][[int]$index] = "${index}:$($Matches.sub):$($Matches.amount)" }
    }

    Get-LaunchDifficulty $tables $items $Difficulty |
        Select-Object @{ Name = 'Launch'; Expression = { $n + 1 } }, Confirmed, Wrong, Unmatched, Text
})
$wrongLaunches = @($launches | Where-Object Wrong)
foreach ($l in $launches) { Write-Step "Launch $($l.Launch): $($l.Text)" }

$results = foreach ($exp in $expected.Values) {
    if ($roomList -notcontains $exp.Room) { continue }
    $r = $records[$exp.Key]
    $status = 'ok'; $notes = @()
    if (-not $r) {
        $status = if ($visited.ContainsKey($exp.Room)) { 'mismatch' } else { 'missing' }
        $notes += if ($status -eq 'missing') { 'room not reached' } else { 'record not in the spawn log' }
    }
    elseif ($exp.Kind -eq 'removed') {
        if ($r.Type -ne 0) { $status = 'mismatch'; $notes += "expected removed (type 0), found type 0x$($r.Type.ToString('X2'))" }
        elseif ($r.Unit) { $status = 'mismatch'; $notes += 'removed enemy has a unit' }
        else { $notes += 'removed, no unit' }
    }
    elseif ($exp.Kind -eq 'added') {
        if ($r.Type -ne $exp.Type -or $r.State -ne $exp.State -or $r.Amount -ne $exp.Param) {
            $status = 'mismatch'
            $notes += "expected type 0x$($exp.Type.ToString('X2')) state 0x$($exp.State.ToString('X2')) param $($exp.Param), found type 0x$($r.Type.ToString('X2')) state 0x$($r.State.ToString('X2')) param $($r.Amount)"
        }
        elseif ($r.Flag -ne 0) { $status = 'mismatch'; $notes += "added enemy has spawn flag $($r.Flag)" }
        elseif ($r.Unit) { $notes += 'added enemy spawned' + $(if ($r.UnitState) { " (state 0x$($r.UnitState))" }) }
        else { $status = 'mismatch'; $notes += 'no unit for the added enemy' }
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
    if ($r) { $status = Get-RecordStatus $status $Difficulty $launches[$r.Launch] }
    [pscustomobject]@{
        Key = $exp.Key; Room = $exp.Room; Kind = $exp.Kind
        Expected = if ($exp.Kind -in 'enemy', 'added') { "$($exp.Name) (0x$($exp.Type.ToString('X2')))" } elseif ($exp.Kind -eq 'removed') { "(removed $($exp.Name))" } elseif ($exp.Empty) { '(empty)' } else { "$($exp.Name) x$($exp.Count)" }
        Status = $status; Notes = $notes -join '; '
    }
}

$variants = foreach ($room in $visited.Keys) { if ($visited[$room] -ne $room) { "$room -> $($visited[$room])" } }
$summary = [ordered]@{
    seed = $spoilerData.seed; version = $meta.version; difficulty = $Difficulty; rooms = $roomList.Count
    roomsReached = $visited.Count; launches = $sessions.Count
    checked = @($results).Count
    ok = @($results | Where-Object Status -eq 'ok').Count
    gated = @($results | Where-Object Status -eq 'gated').Count
    mismatch = @($results | Where-Object Status -eq 'mismatch').Count
    missing = @($results | Where-Object Status -eq 'missing').Count
    unconfirmed = @($results | Where-Object Status -eq 'difficulty not confirmed').Count
    wrongDifficulty = @($results | Where-Object Status -eq 'wrong difficulty').Count
    wrongDifficultyLaunches = $wrongLaunches.Count
    emptyChecked = @($results | Where-Object { $_.Expected -eq '(empty)' -and $_.Status -eq 'ok' }).Count
    enemiesSpawned = @($results | Where-Object { $_.Kind -eq 'enemy' -and $_.Notes -like 'enemy spawned*' }).Count
    addedSpawned = @($results | Where-Object { $_.Kind -eq 'added' -and $_.Notes -like 'added enemy spawned*' }).Count
    addedExpected = @($results | Where-Object Kind -eq 'added').Count
    removedChecked = @($results | Where-Object { $_.Kind -eq 'removed' -and $_.Status -eq 'ok' }).Count
    removedExpected = @($results | Where-Object Kind -eq 'removed').Count
    events = @($events | Where-Object { -not $_.Resolved }).Count
}
[ordered]@{ summary = $summary; launches = @($launches); events = $events; variants = @($variants); results = @($results) } |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $OutDir 'report.json') -Encoding utf8

$md = [Collections.Generic.List[string]]::new()
$md.Add("# Seed $($summary.seed) in-game check ($Difficulty)")
$md.Add('')
$md.Add("Version $($summary.version). $($summary.roomsReached)/$($summary.rooms) rooms reached in $($summary.launches) launch(es). " +
    "$($summary.checked) records: $($summary.ok) ok, $($summary.gated) gated by a story flag, $($summary.mismatch) mismatched, $($summary.missing) missing. " +
    "Empty locations checked: $($summary.emptyChecked). Swapped enemies spawned: $($summary.enemiesSpawned). " +
    "Added enemies spawned: $($summary.addedSpawned)/$($summary.addedExpected). Removed enemies gone: $($summary.removedChecked)/$($summary.removedExpected).")
if ($wrongLaunches) {
    $md.Add(''); $md.Add("**Wrong difficulty: $Difficulty was requested, but the game loaded another table ($($summary.wrongDifficulty) records affected).**")
}
if ($summary.unconfirmed) {
    $md.Add(''); $md.Add("**$($summary.unconfirmed) records: difficulty not confirmed.**")
}
$md.Add(''); $md.Add('## Difficulty per launch'); $md.Add('')
foreach ($l in $launches) { $md.Add("- Launch $($l.Launch): $($l.Text)") }
if ($events) {
    $md.Add(''); $md.Add('## Crashes, hangs and stuck rooms'); $md.Add('')
    foreach ($e in $events) {
        $md.Add("- ``$($e.Room)`` $($e.Kind): $($e.Text)" + $(if ($e.Screenshot) { " ($([IO.Path]::GetFileName($e.Screenshot)))" }) +
            $(if ($e.Resolved -and $e.Kind -ne 'black') { ' - logged on a retry' } elseif ($e.Resolved) { ' (note only)' }))
    }
}
if ($variants) { $md.Add(''); $md.Add("Room variants loaded: $($variants -join ', ')") }
$bad = @(Get-MismatchLines $results $launches)
$md.Add(''); $md.Add('## Mismatches'); $md.Add('')
if ($bad) { $md.AddRange([string[]]$bad) }
else { $md.Add('None.') }
$md.Add(''); $md.Add('## All records'); $md.Add('')
$md.Add('| Record | Kind | Spoiler | Status | Game |'); $md.Add('|---|---|---|---|---|')
foreach ($r in $results) { $md.Add("| ``$($r.Key)`` | $($r.Kind) | $($r.Expected) | $($r.Status) | $($r.Notes) |") }
$md | Set-Content -LiteralPath (Join-Path $OutDir 'report.md') -Encoding utf8

Write-Step "Report: $(Join-Path $OutDir 'report.md')"
[pscustomobject]$summary
if ($summary.mismatch -or $summary.missing -or $summary.events -or $summary.unconfirmed -or $wrongLaunches) { exit 1 }
