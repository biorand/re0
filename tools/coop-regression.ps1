# Co-op regression suite (16 Dec 2026). Dot-sourced by tools/coop-test.ps1 (needs its helpers); one command:
#
#     $env:RE0_COOP_ROOT = 'F:\re0-coop\p5'; $env:RE0_COOP_PORT = 27390; . .\tools\coop-test.ps1
#     Run-Regression            # every case (~23 min)
#     Run-Regression -Quick     # the key case of each area (<8 min)
#     Run-Regression -Only 'S1.*','S3.live-join'   # a subset (wildcards on case names)
#     Run-Regression -Sessions S5                  # every split with the roles the other way round (~12 min)
#     Run-Regression -Sessions Soak                # 20 minutes under the network simulator ($RegSoakMin)
#
# The key check of every milestone and of the 15/16 Dec 2026 fixes, as named cases with pass/fail and seconds, run in a few
# game sessions that share their setup (the pre-join cases, then Billy's join, the same-room cases, then warps by area):
#   S1 lan      a --host/--join pair: the opening, the spectator before the join, the join, then both playing (watch, swap,
#               menus, doors, room objects, effects, kills, a reconnect, a game over in a menu last: it ends the game)
#   S2 enemies  a fresh joined pair: enemy attack effects, a pin, bosses, a takeover retarget, then splits 3 to 8
#   S3 invite   a lobby=local invite pair: the live join, re-forms (the host and the guest leaving)
#   S4 save     both loaded from the host's slot 16 (ch14, the cable car): the reload after a death, splits 9 to 11, the
#               Queen Leech to the ending
#   S5 swapped  (only with -Sessions S5) splits 1 to 11 with the host playing Billy: S1's pre-join split and join, S2's splits,
#               then S4's from slot 16 after one hold-to-swap
# A case declares the state it needs (prejoin, joined, invite, save); before it the suite checks that state (both games up,
# connected, playable after Settle-All) and sets it up again when a case before broke it, so a failure doesn't fail the rest.
# After each case: the switch-character hold let go, the timer and the simulator off, menus closed, both settled.
#
# Saves: every game of the suite has save_file= (its own copy of data0.bin under <pair>\regression\, copied from the shared
# file at the start) and save_slot_only=19, so no case reads or writes the Steam Cloud's data0.bin.
# Results: a table on screen and <pair>\logs\regression-<stamp>.json / .csv; each session's two enhanced.log files are kept
# beside them (<stamp>-<session>-A.log / -B.log).

$global:RegDir = Join-Path $CoopRoot 'logs'
$global:RegSaveDir = Join-Path $CoopRoot 'regression'

# This pair's [coop] test switches for the suite: the session kind, roles (-Swap: host Billy), the local save files, the effect log.
function Reg-Inis([ValidateSet('lan', 'invite')][string]$Mode = 'lan', [switch]$Swap, [switch]$Fx) {
    foreach ($i in 'A', 'B') {
        $l = @()
        if ($Swap) { $l += if ($i -eq 'A') { 'character=billy' } else { 'character=rebecca' } }
        if ($Mode -eq 'invite') { $l += "lobby=local", "lobby_port=$CoopPort", "lobby_dir=$(LobbyDir)", "name=$i" }
        if (Test-Path "$global:RegSaveDir\data0-$i.bin") { $l += "save_file=$global:RegSaveDir\data0-$i.bin" }
        $l += 'save_slot_only=19'
        if ($Fx) { $l += 'effect_log=1' }
        Set-CoopDebug $i ($l -join "`r`n")
    }
    if ($Swap) { $global:RebI = 'B'; $global:BilI = 'A' } else { $global:RebI = 'A'; $global:BilI = 'B' }
}
# Each instance's own copy of the shared data0.bin (read only; the copies are what the games read and write).
function Reg-CopySaves {
    New-Item -ItemType Directory -Force $global:RegSaveDir | Out-Null
    $f = SaveFile; if (-not $f) { return 'no data0.bin found: the games start without a save file' }
    foreach ($i in 'A', 'B') { Copy-Item $f.FullName "$global:RegSaveDir\data0-$i.bin" -Force }
    "data0.bin copied ($($f.Length) bytes, $($f.LastWriteTime))"
}

# ---- split routes the harness lost (M7 Route-Split4, M6c Route-Split10; re-made from the wiki's recipes) ----------------
# Split 4 (tr00 T2, the train crash) from a joined session: flags as after split 3 with the card used (121 = 1, 113 = 1,
# 108 = 0, 54 = 1, 109 = 0, 170 = 0: sh1e's Demo 30 unseen, or sh1e stays black), both into tr00, $Panel examines the panel
# (282, 0, 53) facing pi; the up-cut puzzle is solved by its result (sUpCut *0xDCBFD0 +0x20 = the waiting thread, its +0x30
# result float written 1.0); Demo 19/20, Movie 7 and sh1e's Demo 30 skipped. Seconds until both play in sh1e, or -1.
function Route-Split4([string]$Panel = 'A', [double]$TimeoutSec = 90) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invincible A 1; Invincible B 1
    Away-Tr00 A; Away-Tr00 B; Stop-Timer
    foreach ($f in @{ 121 = 1; 113 = 1; 108 = 0; 54 = 1; 109 = 0; 170 = 0 }.GetEnumerator()) { Flag A $f.Key $f.Value }
    Start-Sleep -Milliseconds 400; Warp A 0 0; Start-Sleep -Milliseconds 400; Warp B 0 0
    Wait-Room A 0 25 | Out-Null; Wait-Room B 0 25 | Out-Null; Wait-Settled 5 | Out-Null
    $d = (Get-Date).AddSeconds($TimeoutSec); $solved = $false; $pressed = 0
    while ((Get-Date) -lt $d) {
        if ((Room A) -eq 66 -and (Room B) -eq 66 -and (Wait-Settled 0.3)) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        $thr = "$(& $Insp -p $Panel 'u32 [0xDCBFD0]+0x20')" -replace '.*\(0x([0-9A-F]+)\).*', '$1'
        if (-not $solved -and $thr -match '^[0-9A-F]+$' -and [Convert]::ToInt64($thr, 16) -ne 0) {
            Start-Sleep -Milliseconds 500; & $Insp -p $Panel --write write '[[0xDCBFD0]+0x20]+0x30' '0000803F' | Out-Null; $solved = $true; continue
        }
        $sk = $false; try { $sk = Skip-Event } catch {}
        if ($sk) { continue }
        $ph = PhaseNo $Panel
        if (-not $solved -and $ph -eq 1 -and (Room $Panel) -eq 0 -and $pressed -lt 8) { Tp $Panel 282 0 53 180; Start-Sleep -Milliseconds 300; K F 4 $Panel; $pressed++ }
        elseif ($ph -eq 2) { K Enter 4 $Panel }
        Start-Sleep -Milliseconds 300
    }
    -1
}
# Split 10 (pl0f T4, the reunion) after the cable car (Rebecca plays, Billy spectates): Rebecca's player into pl0f (156)
# entry 0, the spectator follows; Movie 31 skipped; TraceOn ends the split. Seconds until both play there, or -1.
function Route-Split10([double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Flag $RebI 258 0; Start-Sleep -Milliseconds 300; MarkBoth; Warp $RebI 156 0
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        $sk = $false; try { $sk = Skip-Event } catch {}
        if ($sk) { continue }
        if ((Room A) -eq 156 -and (Room B) -eq 156 -and (StatusOf $BilI) -notmatch 'spectat' -and (Wait-Settled 0.3)) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        Start-Sleep -Milliseconds 300
    }
    -1
}

# The guest's timer minus the host's, in ticks (30 a second), both sampled at the same instants for 1.5 s (Timer-Offset);
# NaN without samples. Two reads one after the other differ by the read's own time (0.3-0.5 s on a loaded machine).
function Reg-TimerSkew { $o = Timer-Offset 1.5 2; if ("$o" -match 'median (-?[\d.]+)') { [double]$Matches[1] } else { [double]::NaN } }
# ---- states -----------------------------------------------------------------------------------------------------------
# $I's controlled and partner units' hide reasons (uCharaBase +0xFC8; 0x100 co-op's park), as two numbers (-1: none).
function Reg-Hide([string]$I) { @(& $Insp -p $I 'u32 [[0xDCBF3C]+0x2C]+0xFC8 ; u32 [[0xDCBF3C]+0x3C]+0xFC8') | % { if ("$_" -match '^\s*(\d+)') { [int64]$Matches[1] } else { -1 } } }
function Reg-Up { [bool]((Proc A) -and (Proc B)) }
function Reg-Bad { @(foreach ($i in 'A', 'B') { if (-not (Proc $i)) { "$i gone" } elseif ($c = Wait-Log $i 'CRASH|GAME ASSERT' 0.01 -Any) { "${i}: $c" } }) }
# Both playing in one session (net connected, the guest's join done, neither spectating unless -Spectating), settled.
# Why not ($global:RegWhy): printed when the suite sets the pair up again.
function Reg-Playable([switch]$Spectating) {
    $global:RegWhy = ''
    if (-not (Reg-Up)) { $global:RegWhy = 'a game is gone'; return $false }
    $a = StateOf A; $b = StateOf B
    if ($a.Net -ne 'connected' -or $b.Net -ne 'connected') { $global:RegWhy = "net A $($a.Net) B $($b.Net)"; return $false }
    if ($Spectating) { $s = StateOf $global:BilI; if ($s.Status -notmatch 'spectat') { $global:RegWhy = "$($global:BilI) '$($s.Status)' (expected spectating)"; return $false } }
    elseif ($b.Coop -notmatch 'join Synced' -or $b.Status -match 'spectating' -or $a.Status -match 'spectating') { $global:RegWhy = "A '$($a.Status)' B '$($b.Status)' $($b.Coop)"; return $false }
    # Reg-Tidy settled both after the case before: settle again only when one isn't in play.
    if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { return $true }
    Settle-All 15 | Out-Null
    if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { return $true }
    $global:RegWhy = "phase A $(PhaseNo A) B $(PhaseNo B)"; $false
}
function Reg-Stop { Stop-Hp; Stop-Both; $global:RegMode = $null }
# A pair at tr07 before the join (the guest spectating): launch, New Game, the opening and caption skipped by vote.
function Reg-SetupPrejoin([switch]$Fx, [switch]$Swap) {
    Reg-Stop; Reg-Inis lan -Fx:$Fx -Swap:$Swap; Start-Pair -BotB | Out-Host
    $r = Test-OpeningSkip
    $global:RegMode = 'lan'; $global:RegOpening = $r
    Invincible A 1; Invincible B 1
    $r
}
function Reg-Join { if ($global:RebI -eq 'A') { Join-Fast2 } else { Join-FastR } }
function Reg-SetupJoined([switch]$Fx, [switch]$Swap) {
    Reg-SetupPrejoin -Fx:$Fx -Swap:$Swap | Out-Null; Reg-Join | Out-Host
    Invincible A 1; Invincible B 1; Hp-Floor; SetHp A 999; SetHp B 999
}
function Reg-SetupInvite {
    Reg-Stop; Reg-Inis invite; Start-Dormant | Out-Host; Wait-Titles 30 | Out-Null
    Link-BA | Out-Null; Host-NewGame | Out-Null; Join-Fast2 | Out-Host
    $global:RegMode = 'invite'; Invincible A 1; Invincible B 1
}
function Reg-SetupSave {
    Reg-Stop; Reg-Inis lan; Start-FromSave | Out-Host
    $global:RegMode = 'save'; Invincible A 1; Invincible B 1; Hp-Floor
    # Swapped roles: the save's host plays Rebecca; one hold-to-swap gives the host Billy.
    if ($global:RegSwap) { $s = Do-Swap A B; $global:RebI = 'B'; $global:BilI = 'A'; Write-Host "[suite] swapped: $($s.Ok) $($s.Sec) s" }
}
# Before a case: the state it needs, set up again if a case before broke it. $Fx: the session wants effect_log.
function Reg-Ensure([string]$Needs) {
    $global:RegWhy = "mode $global:RegMode"
    switch ($Needs) {
        'prejoin' { if ($global:RegMode -ne 'lan' -or -not (Reg-Playable -Spectating)) { Write-Host "[suite] setting up: a pair before the join ($global:RegWhy)"; Reg-SetupPrejoin -Fx:$global:RegFx -Swap:$global:RegSwap | Out-Null } }
        'joined' {
            if ($global:RegMode -eq 'lan' -and (Reg-Playable)) { return }
            if ($global:RegMode -eq 'lan' -and (Reg-Playable -Spectating)) { Write-Host '[suite] Billy joins'; Reg-Join | Out-Host; Invincible A 1; Invincible B 1; Hp-Floor; return }
            Write-Host "[suite] setting up: a joined pair ($global:RegWhy)"; Reg-SetupJoined -Fx:$global:RegFx -Swap:$global:RegSwap
        }
        'invite' { if ($global:RegMode -ne 'invite' -or -not (Reg-Playable)) { Write-Host "[suite] setting up: an invite pair ($global:RegWhy)"; Reg-SetupInvite } }
        'save' { if ($global:RegMode -ne 'save' -or -not (Reg-Playable -Spectating:$global:RegSaveSpect)) { Write-Host "[suite] setting up: slot 16 ($global:RegWhy)"; $global:RegSaveSpect = $false; Reg-SetupSave } }
        default { }
    }
}
# After a case: nothing of it left behind for the next one.
function Reg-Tidy {
    if (-not (Reg-Up)) { return }
    foreach ($i in 'A', 'B') { try { LetGoV $i } catch {}; try { Set-DoorSkip $i ini } catch {} }
    try { Set-SimBoth 0 0 0 } catch {}
    try { Stop-Timer } catch {}
    foreach ($i in 'A', 'B') { try { $l = @(& $Insp -p $i 'phase ; i32 [0xDCBEA8]+0x24'); $ph = if ("$l" -match 'phase (-?\d+)') { [int]$Matches[1] } else { -1 }; if (($l[-1] -replace ' .*', '') -eq '1' -or $ph -in 2, 5, 6, 11) { Close-Any $i 6 | Out-Null } } catch {} }
    try { Settle-All 10 | Out-Null } catch {}
}

# ---- cases ------------------------------------------------------------------------------------------------------------
# A case result: pass and a short detail.
function Res([bool]$Pass, [string]$Detail = '') { [pscustomobject]@{ Pass = $Pass; Detail = $Detail } }
function Reg-Text($o) { if ($null -eq $o) { '' } elseif ($o -is [string]) { $o } else { (($o | Format-List | Out-String -Width 400) -split "`r?`n" | ? { $_.Trim() } | % { $_.Trim() -replace '\s+:\s', '=' }) -join '; ' } }
# A game whose frames stand still for 5 s after a case (a hung game thread: its log stops, the other PC takes its enemies
# over): the main thread's stack samples are written beside the results (<stamp>-<case>-<I>-stack.txt).
function Reg-Frozen([string]$Case) {
    $up = @('A', 'B' | ? { Proc $_ }); $f0 = @{}; foreach ($i in $up) { $f0[$i] = FrameNo $i }; Start-Sleep -Milliseconds 250
    foreach ($i in $up) {
        if ((FrameNo $i) -gt $f0[$i]) { continue }
        $ok = $false; for ($k = 0; $k -lt 12 -and -not $ok; $k++) { $ok = FramesMove $i 400 }
        if ($ok) { continue }
        $tid = MainTid $i; $s = @(Thread-Stack $i -Tid $tid -Samples 5)
        $s | Set-Content (Join-Path $global:RegDir ("{0}-{1}-{2}-stack.txt" -f $global:RegStamp, $Case, $i))
        "$i frozen: frames stand still 5 s, main thread $tid at $(($s[0] -replace '^tid \d+: ', '').Substring(0, [math]::Min(220, ($s[0] -replace '^tid \d+: ', '').Length)))"
    }
}function Reg-Case([string]$Name, [string]$Needs, [scriptblock]$Body, [switch]$Full, [string]$Checks = '') {
    if ($global:RegQuick -and $Full) { return }
    if ($global:RegOnly -and -not ($global:RegOnly | ? { $Name -like $_ })) { return }
    $row = [ordered]@{ Case = $Name; Result = 'FAIL'; Sec = $null; Detail = ''; Checks = $Checks }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    try {
        Reg-Ensure $Needs
        $setup = $sw.Elapsed.TotalSeconds; $sw.Restart()
        MarkBoth; $mark = @{} + $global:M14Marks
        $out = & $Body
        $res = @($out | ? { $_ -is [pscustomobject] -and $_.PSObject.Properties['Pass'] -and $_.PSObject.Properties['Detail'] })[-1]
        if (-not $res) { $res = Res $false ("no result: " + (Reg-Text $out)) }
        $global:M14Marks = $mark
        $bad = @(foreach ($i in 'A', 'B') { if (-not (Proc $i)) { "$i gone" } elseif ($c = LogAfter $i 'CRASH|GAME ASSERT' 1) { "${i}: $c" } })
        if (-not $bad) { $bad = @(Reg-Frozen $Name) }
        $row.Result = if ($res.Pass -and -not $bad) { 'pass' } else { 'FAIL' }
        # A crash or an assert: the next case gets a new pair (the per-case check doesn't read the whole logs again).
        if ($bad) { $global:RegMode = $null }
        $row.Detail = (@($res.Detail) + @($bad)) -join ' | '
        if ($setup -gt 1) { $row.Detail = "(setup {0:N0} s) {1}" -f $setup, $row.Detail }
    } catch {
        $row.Detail = "ERROR: $_ (at $($_.InvocationInfo.ScriptLineNumber))"
    }
    $row.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    if ($row.Detail.Length -gt 800) { $row.Detail = $row.Detail.Substring(0, 800) + '...' }
    try { Reg-Tidy } catch {}
    $global:RegRows.Add([pscustomobject]$row)
    # Row by row too, so a runner that dies leaves what it had.
    try { [pscustomobject]$row | Export-Csv "$(Join-Path $global:RegDir "regression-$($global:RegStamp).partial.csv")" -Append -Encoding utf8 } catch {}
    $c = if ($row.Result -eq 'pass') { 'Green' } else { 'Red' }
    Write-Host ("[{0,6:N0} s] {1,-4} {2,-34} {3,6:N1} s  {4}" -f $global:RegClock.Elapsed.TotalSeconds, $row.Result, $Name, $row.Sec, $row.Detail) -ForegroundColor $c
}
# Keeps the session's logs beside the results.
function Reg-KeepLogs([string]$Session) {
    # The loader keeps the last logs as enhanced-prev*.log: every one written since the suite started.
    foreach ($i in 'A', 'B') { Get-ChildItem "$CoopRoot\$i" -Filter 'enhanced*.log' | ? { $_.LastWriteTime -ge $global:RegSessStart } | % { Copy-Item $_.FullName (Join-Path $global:RegDir ("{0}-{1}-{2}-{3}" -f $global:RegStamp, $Session, $i, $_.Name)) -Force } }
}

# S1: one --host/--join pair, from the title to a game over.
function Reg-S1 {
    $global:RegFx = $true
    Reg-Case 'S1.opening-skip' '' -Checks 'M19: New Game, the opening and the start caption skipped by both votes; both in tr07' {
        $r = Reg-SetupPrejoin -Fx
        Res ($r.Decided -ne 'no' -and $r.A -match 'phase 1 main' -and $r.B -match 'phase 1 main' -and $r.A -match 'tr07|tr1f') "decided $($r.Decided) s, tr07 at $($r.Tr07) s; again A $($r.AgainA) B $($r.AgainB)"
    }
    Reg-Case 'S1.spectating-label' prejoin -Checks 'swap: "Spectating A" on the guest before the join, pulsing half to full' {
        $p = LabelPulse B 2800; Res ($p.Label -match '^Spectating' -and ($p.Max - $p.Min) -ge 0.15 -and $p.Min -ge 0.45 -and $p.Max -le 1.01) "'$($p.Label)' alpha $($p.Min)..$($p.Max)"
    }
    Reg-Case 'S1.swap-refused-spectating' prejoin -Full -Checks 'swap: refused before the join (a player is spectating)' {
        $r = Refuse-Swap 'spectating' B 2 -Also A; Res $r.Ok "refusal $($r.Refusal) (expect 2) '$($r.Log)'"
    }
    Reg-Case 'S1.spectator-freeze' prejoin -Full -Checks 'spectator: the host''s inventory / map / pause stop the spectator''s view; it plays on after' {
        $rows = @(Test-SpectatorFreeze A B)
        Res (@($rows | ? { -not ($_.SpectatorStill -and $_.Hold -and $_.AnimatesAfter) }).Count -eq 0 -and $rows.Count -eq 3) (($rows | % { "$($_.Case): still $($_.SpectatorStill) hold $($_.Hold) after $($_.AnimatesAfter)" }) -join '; ')
    }
    Reg-Case 'S1.spectator-keys' prejoin -Checks 'spectator: C / Q / F open nothing; pad Start opens and closes the pause menu' {
        $r = Test-SpectatorKeys B
        Res ($r.C -eq 1 -and $r.Q -eq 1 -and $r.F -eq 1 -and $r.StartOpens -eq 1 -and $r.StartCloses -and $r.HeldBack -gt 0) (Reg-Text $r)
    }
    Reg-Case 'S1.spectator-follow' prejoin -Full -Checks 'doors: the spectator starts the host''s door within 0.5 s (tr07 -> tr06)' {
        $r = Test-SpectatorFollow always; Res $r.Pass "skew $($r.Skew) s, rooms $($r.RoomA)/$($r.RoomB)"
    }
    Reg-Case 'S1.story-npc' prejoin -Checks 'cutscenes: after Demo 2 Billy stands in tr08 on both PCs (not parked)' {
        $r = Test-StoryNpc
        $pos = { param($l) if ($l -match 'pos \((-?\d+),(-?\d+),(-?\d+)\)') { @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3]) } }
        $a = & $pos $r.A; $b = & $pos $r.B
        Res ($a -and $b -and $b[1] -gt -1000 -and [math]::Abs($a[0] - $b[0]) + [math]::Abs($a[2] - $b[2]) -lt 60) "A ($($a -join ',')) B ($($b -join ',')); $($r.BLog -replace '^.*coop: ', '')"
    }
    Reg-Case 'S1.join' prejoin -Checks 'M6/M15: Billy''s join in tr0f (Movie 4, Demo 26 skipped); both play in tr21, B controls Billy' {
        $j = Join-Fast2; Invincible A 1; Invincible B 1; Hp-Floor
        $w = Who B; Res ($j -match 'A room \S+ phase 1' -and $j -match 'B room \S+ phase 1' -and $w.Ctrl -eq 'Billy') "$j; B plays $($w.Ctrl)"
    }
    Reg-Case 'S1.agree' joined -Checks 'M2: flags, bags, rooms, HP, positions agree; no new mismatch' {
        $d = @(Check-Agree 6 1); Res ($d.Count -eq 0) ($d -join '; ')
    }
    Reg-Case 'S1.watch' joined -Checks 'spectator: V watches the other player in the room; own character still; V again gives it back' {
        $r = Test-Watch B A; Res ($r.Target -eq 1 -and $r.TargetAfter -eq 0 -and $r.OwnMoved -lt 10 -and $r.PhaseAfterC -eq 1) (Reg-Text $r)
    }
    Reg-Case 'S1.swap' joined -Checks 'swap: hold V on both: characters swap; swap back' {
        $a = Do-Swap A B; $c = Ctl2; $b = Do-Swap B A; $c2 = Ctl2
        Res ($a.Ok -and $b.Ok -and $c[0].Plays -eq 'Billy' -and $c2[0].Plays -eq 'Rebecca') "swap $($a.Ok) $($a.Sec) s (A $($c[0].Plays)), back $($b.Ok) $($b.Sec) s (A $($c2[0].Plays))"
    }
    Reg-Case 'S1.swap-resync' joined -Full -Checks 'swap (protocol 17): after a swap the guest''s resync keeps its new character' {
        $a = Do-Swap A B; $r = Test-SwapResync; $b = Do-Swap B A
        Res ($a.Ok -and $r.Ok -and $b.Ok) "swap $($a.Ok); resync $($r.Ok) ($($r.Before) -> $($r.After), $($r.Sec) s); back $($b.Ok)"
    }
    Reg-Case 'S1.swap-waits-menu' joined -Full -Checks 'swap: the other player in the inventory: no box, the swap waits and happens once it closes (17 Dec 2026)' {
        $r = Wait-Swap 'menu (B in the inventory)' { Open-Inv B | Out-Null } { Close-Menu B | Out-Null }
        Res $r.Ok "swaps while open $($r.SwapsWhileBusy), boxes '$($r.Boxes)', swap $($r.SwapAfterClearSec) s after the close; $($r.Waits)"
    }
    Reg-Case 'S1.menu-inventory' joined -Checks 'M16/menus: the guest''s inventory runs while the host walks; the menu player doesn''t move' {
        # A short walk restarts B's idle timer (a turn doesn't): after ~25-60 s without walking, Billy's idle motion (0x020C) walks ~35 units, and the map doesn't pause it in co-op.
        Warp-Both 33 A | Out-Null; K W 4 B; Start-Sleep -Milliseconds 300; Tp B 7739 250 130; Tp A 7221 250 161 -90; Start-Sleep -Milliseconds 500
        $r = PhaseCase B 'inventory' { param($M) Open-Inv $M }
        Res ($r.Opened -and $r.Moved -lt 8 -and $r.PuppetMoved -gt 20 -and $r.Mask -match '^0x0+>0x0+$' -and $r.Closed -and -not $r.Bad) (Reg-Text $r)
    }
    Reg-Case 'S1.menu-pause' joined -Full -Checks 'menus: the pause menu runs under the menu rule (no freeze, no backlog), W does nothing' {
        $r = PauseCase A 'pause'; Res ($r.Opened -and $r.MovedByW -lt 8 -and $r.Closed -and $r.Inbox -le 3 -and -not $r.Bad) (Reg-Text $r)
    }
    Reg-Case 'S1.pause-esc' joined -Checks 'pause menu (PR #188 in co-op): Esc opens it on the guest; it runs (no pause mode) and closes' {
        $r = Open-PauseEsc B; $m = PauseModes B; $c = Close-Pause B
        Res ($r -match 'pause 1 gui 3' -and $m -eq '0x00000000' -and $c) "$r; modes $m; closed $c"
    }
    Reg-Case 'S1.pause-options' joined -Full -Checks 'pause menu: its Options row opens the list on the host while the game runs; Back and close' {
        $r = Open-PauseOptions A; $m = PauseModes A; Start-Sleep -Milliseconds 400; [void](OptListCur A 7); K Enter 8 A
        $back = Wait-LoaderTest A 'opt 0' 8; $c = Close-Pause A
        Res ($r -match 'opt 2' -and $m -eq '0x00000000' -and $back -notmatch 'TIMEOUT' -and $c) "$r; modes $m; back: $back; closed $c"
    }
    Reg-Case 'S1.menu-map-take' joined -Full -Checks 'menus/items: the other player drops and takes an item while the map runs; bags equal, no push' {
        # A short walk restarts B's idle timer (a turn doesn't): after ~25-60 s without walking, Billy's idle motion (0x020C) walks ~35 units, and the map doesn't pause it in co-op.
        Warp-Both 33 A | Out-Null; K W 4 B; Start-Sleep -Milliseconds 300; Tp B 7739 250 130; Tp A 7221 250 161 -90; Start-Sleep -Milliseconds 500
        $r = MenuCase map B 'other takes' $global:MenuActTake; Res ($r.Opened -and $r.Note -match '^item screen True' -and $r.Moved -lt 8 -and $r.BagsEq -and $r.Closed -and -not $r.Bad) (Reg-Text $r)
    }
    Reg-Case 'S1.item-screen' joined -Checks 'menus: tr03''s herb item screen with Action and W held: no crash (0x60905F), no movement' {
        Warp-Both 3 A | Out-Null; Settle-All 10 | Out-Null; $r = Take-Case A 1946 300 0 'tr03 herb'
        Res ($r.Opened -and $r.MovedInMenu -lt 8 -and $r.Up -eq 'True/True' -and $r.PhaseAfter -eq 1) (Reg-Text $r)
    }
    Reg-Case 'S1.typewriter-message' joined -Full -Checks 'menus 2: a typewriter''s message runs while the other player walks' {
        Warp-Both 4 A | Out-Null
        $r = PhaseCase A 'typewriter' { param($M) Open-Typewriter $M -NoWarp }
        Res ($r.Opened -and $r.Moved -lt 8 -and $r.PuppetMoved -gt 20 -and $r.Closed -and -not $r.Bad) (Reg-Text $r)
    }
    Reg-Case 'S1.typewriter-save' joined -Full -Checks 'sessions: the guest saves at tr04''s typewriter (slot 19 of its own file); ribbons 2 -> 1 on both PCs' {
        $r = Test-Typewriter B
        Res ($r.Saved -match 'saves at a typewriter|saved' -and $r.Header -eq 'file header unchanged' -and $r.After -match 'B: 1 / A: 1') "$($r.Before) -> $($r.After); $($r.Header); $($r.Saved)"
    }
    Reg-Case 'S1.door-together' joined -Checks 'doors: both press the tr1f west door at once: both through it, skew = press skew' {
        Warp-Both 7 A | Out-Null; $r = Test-DoorTogether both; Res ($null -ne $r.Skew -and [math]::Abs($r.Skew) -le 0.6 -and $r.RoomA -in 6, 30 -and $r.RoomB -in 6, 30) (Reg-Text $r)
    }
    Reg-Case 'S1.puppet-fade' joined -Full -Checks 'doors: the other player fades out at its door and in when it comes back' {
        Warp-Both 7 A | Out-Null; $r = Test-PuppetFade A B; Res ($r.OutSteps -ge 3 -and $r.InSteps -ge 3) "out $($r.OutSteps) steps, in $($r.InSteps) steps"
    }
    Reg-Case 'S1.sliding-door' joined -Full -Checks 'doors: tr15''s sliding door opens and shuts on both PCs (each player, both, apart)' {
        Setup-Tr15; $rows = @(Test-SlidingDoor); Res (@($rows | ? { -not $_.Pass }).Count -eq 0 -and $rows.Count -eq 4) (($rows | % { "$($_.Case): $($_.Pass)" }) -join '; ')
    }
    Reg-Case 'S1.live-power' joined -Full -Checks 'doors: the power from the roof swaps the other player''s kitchen (tr22 -> tr15) in place' {
        $r = Test-LivePower; Res $r.Pass "$($r.Before) -> $($r.After) in $($r.SwapSec) s, door z $($r.DoorZ)"
    }
    Reg-Case 'S1.solo-skip' joined -Full -Checks 'cutscenes: a cutscene one player watches alone is skipped by that player''s Esc' {
        $r = Test-SoloSkip B; Res ($r.Event -match '^1[0-3]:' -and $r.SkipToEnd -lt 3 -and $r.OtherPressed -eq 0) (Reg-Text $r)
    }
    Reg-Case 'S1.warp-trigger' joined -Full -Checks 'M6/mixed door skip: tr06 T8 fired during the other player''s load is replayed; Movie 2 once on both' {
        # The PC whose load ends first runs T8 (not always the one warped first): one runs it, the other replays it.
        $r = Test-WarpTrigger A 0.3
        $own = @(foreach ($i in 'A', 'B') { LogAfter $i 'trigger tr06 T8 .* runs here' 10 }).Count
        $rep = @(foreach ($i in 'A', 'B') { LogAfter $i "replayed from the other player|other player's trigger tr06 T8|replay of tr06 T8" 10 | ? { $_ -match 'tr06 T8' } }).Count
        Res ($own -eq 1 -and $rep -ge 1 -and $r.Movie2First -and $r.Movie2Late -and -not $r.Over) "T8 run $own, replayed $rep; $(Reg-Text $r)"
    }
    Reg-Case 'S1.trigger-stall' joined -Full -Checks 'open items day: each PC frozen 1.5 s while tr06 T8 restarts every frame: no new run of T8 sent' {
        $r = Test-TriggerStall 1500; Res ($r.Runs -eq 0 -and $r.Replays -eq 0) (Reg-Text $r)
    }
    Reg-Case 'S1.object-action' joined -Full -Checks 'world: pl0b T3''s turning wall (an Action) turns on the other PC too' {
        # The wall carries its runner into pl13 (where the object reads elsewhere): the check is the other PC's wall turning.
        $rows = @(Test-ObjAction 152 3 @(125) A @{ 240 = 0 } -Via 33)
        Res (@($rows | ? { $_.Other -eq $_.Before }).Count -eq 0 -and $rows.Count -gt 0) (($rows | % { "obj $($_.Obj): $($_.Before) -> $($_.After), other $($_.Other) ($($_.OtherSeen) states seen)" }) -join '; ')
    }
    Reg-Case 'S1.shots-effects' joined -Checks 'effects: the guest''s SMG burst: the host''s puppet draws the same flashes; team shot counts equal; the guest walks with it' {
        # Wear equips as the inventory does (Open items day, the SMG walk): the SMG goes where the bag has room.
        Warp-Both 33 A | Out-Null; Wear B 11 | Out-Null; Start-Sleep 0.5; MarkBoth
        Burst B 1200; Start-Sleep 1.5
        # The SMG's flash (0x5053C8) is spawned on the weapon's unit ('other' in effect_log) on both PCs.
        $cnt = { param($i) $n = 0; FxCount $i | ? { $_ -match '^0x5053C8 \w+ x(\d+)' } | % { $n += [int]$Matches[1] }; $n }
        # The puppet's burst starts a little later and ends with the owner's: it can draw up to 2 flashes fewer (14 against 14-16 over 15 runs).
        $own = & $cnt B; $pup = & $cnt A; $ca = Counts A; $cb = Counts B
        # The guest walks with the SMG in hand (open floor, ~300 units in 0.8 s): the old test wear equipped it before its
        # resource was loaded, without its motion lists, and the guest couldn't walk.
        Tp B 7739 250 130 0; Start-Sleep 0.4; $walk = Moved B 800; $wpn = (Insp B players | Select-String '^controlled').Line -replace '.* weapon (\d+).*', '$1'
        Res ($own -gt 0 -and [math]::Abs($own - $pup) -le 2 -and $ca.Shots -eq $cb.Shots -and $walk -gt 100) "flashes B $own / puppet on A $pup; shots A $($ca.Shots) B $($cb.Shots); B walked $walk with weapon $wpn"
    }
    Reg-Case 'S1.kills' joined -Full -Checks 'M5: tr1e''s zombies at HP 1, shot by the guest: dead on both PCs' {
        Warp-Both 30 A | Out-Null; Prep-Fight A | Out-Null; $k = Kill-All B 20; Start-Sleep 2
        $la = @(Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -in 1, 2 }).Count; $lb = @(Enemies B | ? { $_.Hp -gt 0 -and $_.Routine -in 1, 2 }).Count
        Res ($la -eq 0 -and $lb -eq 0) "$k; live A $la B $lb; kills A $(Kills A) B $(Kills B)"
    }
    Reg-Case 'S1.reconnect' joined -Checks 'M13: the link cut 10+ s while idle: both play on alone, reconnect, agree' {
        # In open floor (tr21): after the kills case B stood against tr1e's west wall, where W and S both stay put.
        Warp-Both 33 A | Out-Null; Tp B 7739 250 130; Tp A 7221 250 161; $r = Test-Drop Idle B Cut; Res $r.Pass "plays on $($r.PlaysOn); rejoin $($r.Rejoin); agree $($r.Agree); $($r.Notes)"
    }
    Reg-Case 'S1.guest-quits' joined -Full -Checks 'M13/M19: the guest quits apart; the host plays on; the guest rejoins; agree' {
        $r = Test-Drop DiffRooms B Quit; Res $r.Pass "plays on $($r.PlaysOn); rejoin $($r.Rejoin); agree $($r.Agree)"
    }
    Reg-Case 'S1.gameover-in-menu' joined -Full -Checks 'menus/M7: the guest dies while the host''s inventory runs: game over on both' {
        # GameOverInMenu's test hit needs a live enemy in the room; the loader's own game over (LoaderTest 1) doesn't.
        Warp-Both 33 A | Out-Null; Hp-Floor 0 0 0 0 -NoStruggle; Invincible B 0; $o = Open-Inv A; Start-Sleep -Milliseconds 300; $how = "$(MenuOf A) modes $(PauseModes A)"
        [void](LoaderTest B 1); $sw = [Diagnostics.Stopwatch]::StartNew(); $at = @{}
        while ($sw.Elapsed.TotalSeconds -lt 20 -and $at.Count -lt 2) { foreach ($i in 'A', 'B') { if (-not $at.ContainsKey($i) -and ((PhaseNo $i) -eq 14 -or (AreaOf $i) -eq 'title')) { $at[$i] = [math]::Round($sw.Elapsed.TotalSeconds, 1) } }; Start-Sleep -Milliseconds 100 }
        Res ($o -and $at.Count -eq 2) "inventory $o ($how); game over A $($at['A']) s B $($at['B']) s"
    }
    Reg-KeepLogs S1
}

# S2: enemies and bosses, then the splits a joined session can reach (3, 5, 6, 7, 8).
function Reg-S2 {
    $global:RegFx = $true
    Reg-Case 'S2.cerberus-effects' joined -Checks 'enemies 4: the Cerberus''s bite on the guest: the owner''s attack effects played on the guest' {
        $out = Test-Pin B A -Sec 15 -Code tr09
        $played = @(LogAfter B "owner's (attack effect|spawn)" 1000).Count
        Res ($played -gt 0 -and "$($out | Select -First 1)" -match 'asserts 0/0') "$($out | Select -First 1); attack effects played on B: $played"
    }
    Reg-Case 'S2.hunter-pin' joined -Full -Checks 'enemies 3/4: the Hunter''s claws on the guest (owner A); struggles, freed, no assert' {
        $out = Test-Pin B A -Sec 20 -Code dm0a -Types 0x2F
        Res ("$($out | Select -First 1)" -match '(\d+) episode' -and [int]$Matches[1] -gt 0 -and "$($out | Select -First 1)" -match 'asserts 0/0') "$($out | Select -First 1)"
    }
    Reg-Case 'S2.stinger' joined -Full -Checks 'bosses: the Stinger (tr0b) fought, killed by the guest; dead on both, no crash' {
        $slot = Start-BossFight Stinger | Select -Last 1
        $f = Finish-Boss A 0x31; Start-Sleep 3; try { Skip-All 20 1 | Out-Null } catch {}
        $da = @(Ens A | ? { $_.Type -eq 0x31 -and $_.Hp -gt 0 }).Count; $db = @(Ens B | ? { $_.Type -eq 0x31 -and $_.Hp -gt 0 }).Count
        Res ($null -ne $slot -and $da -eq 0 -and $db -eq 0) "slot $slot; $f; live A $da B $db"
    }
    Reg-Case 'S2.tyrant-retarget' joined -Full -Checks 'enemies 4: the owner walks out of the Proto-Tyrant 2 fight; the other PC takes it over, retargeted' {
        Start-BossFight ProtoTyrant2 | Out-Null; $out = @(Retarget-Walk 0x38)
        # The stayer takes the boss's room over (one unit or more), not some earlier room's empty hand-off.
        $t = "$($out -match 'took over' | Select -First 1)"; if ($t -notmatch 'took over: \S+: [1-9]') { $t = "$t (no unit) mark B $($global:M14Marks['B'])" }
        Res ($t -match 'took over: \S+: [1-9]' -and "$($out[-1])" -match 'crashes none') (@($out | Select -First 2) + $t -join ' / ')
    }
    Reg-Case 'S2.bats' joined -Full -Checks 'enemies 4: the Infected Bat''s small bats wake on both PCs' {
        Start-BossFight GiantBat | Out-Null; $o = AiOwner; $gb = Ens $o | ? Type -eq 0x3C | Select -First 1
        if ($gb) { & $Insp -p $o --write write "0x$($gb.Unit)+0x1030" (Hex32 250) | Out-Null }
        $w = @(Watch-Bats 14 1000); $hit = @($w | ? { $_ -match 'B [1-8] awake' })
        Finish-Boss $o 0x3C | Out-Null; Start-Sleep 1; try { Skip-All 15 1 | Out-Null } catch {}
        Res ($hit.Count -gt 0) "$($w | Select -Last 1)"
    }
    Reg-SplitCases S2
    Reg-KeepLogs S2
}
# Splits 3 to 8 from a joined pair ($P: the session, for the case names).
function Reg-SplitCases([string]$P) {
    Reg-Case "$P.split3" joined -Checks 'M8 split 3: tr00''s choice, Demo 13, the brake''s timer on both PCs within 6 ticks (0.2 s, sampled together)' {
        $s = Route-Split3; Start-Sleep 1.5; $ta = TimerTicks A; $tb = TimerTicks B; $sk = Reg-TimerSkew; $st = "A '$(StatusOf A)' B '$(StatusOf B)'"
        Stop-Timer; try { Away-Tr00 A; Away-Tr00 B; Reset-Tr00 } catch {}
        Res ($s -ge 0 -and $ta -gt 0 -and $tb -gt 0 -and [math]::Abs($sk) -le 6) ("{0} s; timers {1:N0} / {2:N0}, guest - host {3:N2} ticks; {4}" -f $s, $ta, $tb, $sk, $st)
    }
    Reg-Case "$P.split4" joined -Full -Checks 'M7/M8 split 4: tr00''s panel solved; Demo 19, Movie 7, sh1e''s Demo 30; both play in sh1e, the timer stopped on both' {
        $s = Route-Split4 A; $ta = TimerTicks A; $tb = TimerTicks B
        Res ($s -ge 0 -and $ta -lt 0 -and $tb -lt 0 -and (StatusOf A) -notmatch 'spectat' -and (StatusOf B) -notmatch 'spectat') ("{0} s; timers {1} / {2}; A '{3}' B '{4}'" -f $s, $ta, $tb, (StatusOf A), (StatusOf B))
    }
    Reg-Case "$P.split5-6" joined -Full -Checks 'M9 splits 5-6: the winch and the key (Rebecca spectates, Billy fights the Centurion), its death rejoins them' {
        $r5 = Route-Split5; $sp = (StatusOf $RebI) -match 'spectat'; $r6 = Route-Split6
        $back = (Wait-Log A 'Rebecca play, Billy play \(split 6' 0.01 -Any) -and (Wait-Log B 'Rebecca play, Billy play \(split 6' 0.01 -Any)
        Res ($sp -and $back) "$r5 | $r6"
    }
    # The fall starts with the players apart (the puppet parked): the watched Billy is shown on the spectator's PC and,
    # after the rescue, no unit on either PC keeps co-op's park hide (reason 8, 0x100) (review P1, 16 Dec 2026).
    Reg-Case "$P.split7-8" joined -Full -Checks 'M8 splits 7-8: the dm02 panel and the fall (Billy''s timed run, Rebecca spectates, the watched Billy shown), the rescue in dm05 (no unit hidden)' {
        $r7 = Route-Fall; $sp = [bool](Wait-Log $RebI 'is out of play: spectating' 0.01 -Any); $t = TimerTicks $BilI
        $watched = (Reg-Hide $RebI)[0]
        $r8 = Route-Rescue; $back = (StatusOf $RebI) -notmatch 'spectat' -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1
        Start-Sleep 1; $hid = @(foreach ($i in 'A', 'B') { Reg-Hide $i }) | ? { $_ -ge 0 -and ($_ -band 0x100) }
        Stop-Timer; Res ($sp -and $t -gt 0 -and $back -and -not ($watched -band 0x100) -and $hid.Count -eq 0) ("$r7 | $r8 | watched hide 0x{0:X}, parked-hidden after {1} | A '$(StatusOf A)' B '$(StatusOf B)'" -f $watched, $hid.Count)
    }
    # Open items day (16 Dec 2026): a guest that rejoined mid-fall came back with no character of its own (the host's join
    # capture lost that player's place before 83b8994): it played the other character with no partner, and sh1d T8's
    # EventProc 28 (getSub()->getScene) crashed it at 0x526490 after Demo 38. In S5 the guest is the fall's spectator.
    Reg-Case "$P.split7-rejoin" joined -Full -Checks 'M8 split 7 + rejoin: the guest restarts mid-fall and rejoins; after the rescue both PCs have both characters' {
        Rearm-Fall; $r7 = Route-Fall; $j = Rejoin-BLan 97 90; Start-Sleep 2; $mid = Both-Units
        $r8 = Route-Rescue; Start-Sleep 1; $end = Both-Units
        Stop-Timer; Res ($j -ge 0 -and $mid.Ok -and $end.Ok -and (StatusOf $RebI) -notmatch 'spectat') "$r7 | rejoin $j s; $($mid.Text) | $r8 | $($end.Text)"
    }
}

# S3: an invite (lobby=local) session: the live join and re-formed sessions.
function Reg-S3 {
    $global:RegFx = $false
    Reg-Case 'S3.invite-join' invite -Checks 'invites: linked at the title, a New Game, Billy''s join' { Res (Reg-Playable) "$(WhoLine A) | $(WhoLine B)" }
    Reg-Case 'S3.live-join' invite -Checks 'sessions 2 (protocol 19): the guest quits and is invited back; the host plays on (walks) during its load' {
        $r = Test-LiveJoin Walk -Rejoin; Res ($r.Joined -and $r.HostFrozen -lt 0.5 -and $r.HostMoved -gt 100 -and $r.Agree -eq 'ok') (Reg-Text $r)
    }
    Reg-Case 'S3.reform-host-killed' invite -Full -Checks 'sessions: the host crashes; the guest keeps its character and hosts; the old host joins back' {
        $r = Test-Reform A Kill; Res $r.Pass "stayer $($r.Stayer), joiner $($r.Joiner), join $($r.Join) s; $($r.Notes)"
    }
    Reg-Case 'S3.reform-apart' invite -Full -Checks 'sessions: the guest crashes in another room; the stayer reloads with the partner where it was; rejoin' {
        $r = Test-Reform B Kill -Apart; Res $r.Pass "reload $($r.Reload) s, stayer $($r.Stayer), joiner $($r.Joiner); $($r.Notes)"
    }
    Reg-KeepLogs S3
}

# S4: from the host's slot 16 (ch14, the cable car, read from this pair's copy of data0.bin).
function Reg-S4 {
    $global:RegFx = $false
    Reg-Case 'S4.load-in-step' save -Checks 'M19/M2: the host''s Load Game (slot 16); the guest follows; both play in ch14 and agree' {
        $d = @(Check-Agree 4 1); Res ((Room A) -gt 0 -and $d.Count -eq 0) "A $(Phase A) | B $(Phase B); $($d -join '; ')"
    }
    Reg-Case 'S4.death-reload' save -Checks 'pause-death (protocol 22): the guest dies; the host reloads its slot 16, the guest follows; both play, agree' {
        $r = Reload-Case B; Invincible A 1; Invincible B 1; Hp-Floor
        Res ($r -match 'agree \[\]' -and $r -match 'hard resync 0' -and $r -match 'asserts 0' -and (Room A) -gt 0) $r
    }
    Reg-SaveCases S4
    Reg-KeepLogs S4
}
# Split 9 (the cable car) to the ending, from slot 16 ($P: the session).
function Reg-SaveCases([string]$P) {
    Reg-Case "$P.cable-car" save -Full -Checks 'splits night split 9: the cable car; Billy''s PC spectates Rebecca' {
        $r = Route-CableCar; $global:RegSaveSpect = $true
        Res ([bool](Wait-Log $BilI 'is out of play: spectating' 0.01 -Any)) "$r; B '$(StatusOf B)'"
    }
    Reg-Case "$P.split10" save -Full -Checks 'M6c split 10: Rebecca into pl0f, Movie 31 skipped; the spectator plays again (flag 258 on both)' {
        $s = Route-Split10; $global:RegSaveSpect = $false
        Res ($s -ge 0 -and "$(& $Insp -p A 'flags 258')" -match '= 1' -and "$(& $Insp -p B 'flags 258')" -match '= 1') "$s s; A '$(StatusOf A)' B '$(StatusOf B)'"
    }
    Reg-Case "$P.split11" save -Checks 'M10 split 11: the guest first into pl18 (Movie 34 skipped), then the host; the leech''s timer on both within 6 ticks' {
        $global:RegSaveSpect = $false; $r = Route-Split11 B; $ta = TimerTicks A; $tb = TimerTicks B; $sk = Reg-TimerSkew
        Res ((Room A) -eq 165 -and (Room B) -eq 165 -and $ta -gt 0 -and $tb -gt 0 -and [math]::Abs($sk) -le 6) ("$r; guest - host {0:N2} ticks" -f $sk)
    }
    Reg-Case "$P.queen-leech2" save -Checks 'M10: the Queen Leech shot to HP 1 by the guest: Demo 124 on both, the valve phase (flag 377)' {
        if ((Room A) -ne 165) { Route-Split11 B | Out-Null }
        $r = End-QueenLeech2 B A; Res ($r -match 'flag 377 A .*= 1.* B .*= 1') $r
    }
    Reg-Case "$P.valves-ending" save -Full -Checks 'M10/M11: the four valves turned by Rebecca, the movies skipped, the staff roll on both' {
        $r = @(Turn-Valves $RebI); Res ((PhaseNo A) -eq 16 -and (PhaseNo B) -eq 16) ($r[-1])
    }
}
# S5 (not in the default run): splits 1 to 11 with the roles the other way round (the host plays Billy, the guest Rebecca):
# a --host/--join pair with character=, Rebecca's Demo 2 and Billy's join (Join-FastR), splits 3 to 8; then slot 16
# loaded and one hold-to-swap (the host takes Billy), split 9 to the ending.
function Reg-S5 {
    $global:RegFx = $false; $global:RegSwap = $true
    try {
        Reg-Case 'S5.opening-skip' '' -Checks 'M19 with the host Billy: the opening skipped, both in tr07, the host spectating' {
            $r = Reg-SetupPrejoin -Swap; Res ($r.A -match 'phase 1 main' -and $r.B -match 'phase 1 main' -and (StatusOf A) -match 'spectat') "decided $($r.Decided) s; A '$(StatusOf A)'"
        }
        Reg-Case 'S5.split1' prejoin -Checks 'split 1 (host Billy): Demo 2 on Rebecca''s PC (the guest); Billy stands in tr08 on both' {
            $r = Test-StoryNpc
            $pos = { param($l) if ($l -match 'pos \((-?\d+),(-?\d+),(-?\d+)\)') { @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3]) } }
            $a = & $pos $r.A; $b = & $pos $r.B
            Res ($a -and $b -and $a[1] -gt -1000 -and $b[1] -gt -1000 -and [math]::Abs($a[0] - $b[0]) + [math]::Abs($a[2] - $b[2]) -lt 60) "A ($($a -join ',')) B ($($b -join ','))"
        }
        Reg-Case 'S5.join' prejoin -Checks 'split 2 (host Billy): Billy''s join in tr0f; both play, the host controls Billy' {
            $j = Join-FastR; Invincible A 1; Invincible B 1; Hp-Floor
            $w = Who A; Res ($j -match 'A room \S+ phase 1' -and $j -match 'B room \S+ phase 1' -and $w.Ctrl -eq 'Billy') "$j; A plays $($w.Ctrl)"
        }
        Reg-SplitCases S5
        $global:RegMode = $null
        Reg-SaveCases S5
    } finally { $global:RegSwap = $false; $global:RebI = 'A'; $global:BilI = 'B' }
    Reg-KeepLogs S5
}

# Soak (only with -Sessions Soak): Test-Soak under the simulator (75 +- 25 ms, 2 % loss) for $global:RegSoakMin minutes (20):
# rounds of a fight in tr1e, pickups in tr07 and doors (both players move between rooms), a resync every third round; then
# both PCs' health lines: private memory and handles first/last/peak, the net queues' and the simulator's peaks.
$global:RegSoakMin = 20
function Reg-Soak {
    $global:RegFx = $false
    Reg-Case 'Soak.simulator' joined -Checks 'M13: rounds of fights, pickups, doors and resyncs under 75+-25 ms / 2 % loss; no crash, states agree, no memory or handle growth' {
        $s = Test-Soak $global:RegSoakMin 75 25 2
        $bad = @($s.Rounds | ? { $_.Error -or $_.Crash -or $_.Diff -or "$($_.Pickups)" -match 'FAIL' })
        $parts = foreach ($i in 'A', 'B') {
            $h = @($s.Health | ? I -eq $i); if (-not $h) { "${i}: no health lines"; continue }
            $mem = $h | Measure-Object PrivMB -Maximum; $hd = $h | Measure-Object Handles -Maximum
            $q = ($h | % { if ($_.Rest -match 'queued \d+ peak (\d+)') { [int]$Matches[1] } else { 0 } } | Measure-Object -Maximum).Maximum
            [pscustomobject]@{ I = $i; Mem0 = $h[0].PrivMB; Mem1 = $h[-1].PrivMB; MemMax = $mem.Maximum; H0 = $h[0].Handles; H1 = $h[-1].Handles; HMax = $hd.Maximum
                InPeak = ($h | Measure-Object InPeak -Maximum).Maximum; OutPeak = ($h | Measure-Object OutPeak -Maximum).Maximum; SimPeak = $q; Samples = $h.Count }
        }
        $grow = @($parts | ? { $_ -is [pscustomobject] -and ($_.Mem1 - $_.Mem0 -gt 150 -or $_.H1 - $_.H0 -gt 200) })
        $txt = ($parts | % { if ($_ -is [string]) { $_ } else { "{0}: private {1}->{2} MB (peak {3}), handles {4}->{5} (peak {6}), net in peak {7} out peak {8}, sim queue peak {9}, {10} samples" -f $_.I, $_.Mem0, $_.Mem1, $_.MemMax, $_.H0, $_.H1, $_.HMax, $_.InPeak, $_.OutPeak, $_.SimPeak, $_.Samples } }) -join ' | '
        Res ($s.Rounds.Count -gt 0 -and -not $bad -and -not $grow -and @($parts | ? { $_ -is [string] }).Count -eq 0) ("{0} rounds in {1} min, {2} bad ({3}); {4}" -f $s.Rounds.Count, $s.Minutes, $bad.Count, (($bad | % { "round $($_.Round): $($_.Error)$($_.Crash)$($_.Diff)$(if ("$($_.Pickups)" -match 'FAIL') { $_.Pickups })" }) -join '; '), $txt)
    }
    Reg-KeepLogs Soak
}
# The suite. -Quick: the key case of each area only. -Only: case name patterns. -Sessions: which sessions (S1..S4).
function Run-Regression([switch]$Quick, [string[]]$Only = @(), [string[]]$Sessions = @('S1', 'S2', 'S3', 'S4'), [switch]$NoDeploy, [switch]$KeepGames) {
    $global:RegQuick = [bool]$Quick; $global:RegOnly = $Only; $global:RegSwap = $false; $global:RegRows = [Collections.Generic.List[object]]::new()
    $global:RegStamp = Get-Date -Format 'yyyyMMdd-HHmmss'; $global:RegClock = [Diagnostics.Stopwatch]::StartNew(); $global:RegStart = Get-Date; $global:RegMode = $null
    New-Item -ItemType Directory -Force $global:RegDir | Out-Null
    if (UserGame) { Write-Host '[suite] note: the user''s game is running (not touched)' }
    $head = "$(git -C $repo rev-parse --short HEAD) $(git -C $repo log -1 --format=%s)"
    Write-Host "[suite] $(if ($Quick) { 'quick' } else { 'full' }) run, $head, pair $CoopRoot port $CoopPort"
    Reg-Stop; if (-not $NoDeploy) { Deploy }
    Write-Host "[suite] $(Reg-CopySaves)"
    try {
        foreach ($s in $Sessions) {
            if ($Only -and -not ($Only | ? { $_ -like "$s*" -or "$s.x" -like $_ })) { continue }
            Write-Host "[suite] ---- $s ----"; $global:RegSessStart = Get-Date; & "Reg-$s"
        }
    } finally {
        if (-not $KeepGames) { Reg-Stop; Restore-Inis }
        $sec = [math]::Round($global:RegClock.Elapsed.TotalSeconds)
        $rows = $global:RegRows
        $base = Join-Path $global:RegDir "regression-$($global:RegStamp)"
        $sum = [pscustomobject]@{ Head = $head; Quick = [bool]$Quick; Seconds = $sec; Passed = @($rows | ? Result -eq 'pass').Count; Failed = @($rows | ? Result -ne 'pass').Count; Cases = $rows }
        $sum | ConvertTo-Json -Depth 4 | Set-Content "$base.json" -Encoding utf8
        $rows | Export-Csv "$base.csv" -Encoding utf8
        $rows | Format-Table Case, Result, Sec, Detail -AutoSize -Wrap | Out-String -Width 220 | Out-Host
        Write-Host ("[suite] {0} passed, {1} failed, {2} s ({3:N1} min); {4}.json / .csv" -f $sum.Passed, $sum.Failed, $sec, ($sec / 60), $base)
    }
}
