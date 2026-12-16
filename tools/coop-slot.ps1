# Game slots: several agents share one test pair per PC and take turns, so no more than one pair
# (two games) runs on a PC at once. Dot-source after setting RE0_COOP_ROOT (the shared pair) and before
# launching anything:
#   . .\tools\coop-slot.ps1
#   if (Enter-GameSlot -Agent 'my-branch') { try { <deploy, launch, test, Stop-Both> } finally { Exit-GameSlot -Agent 'my-branch' } }
# Enter-GameSlot waits up to -WaitMin minutes (default 9, so one tool call stays under 10 min) and returns
# $false if the slot is still taken: do code or log work and try again. Hold the slot only while games run
# (one test cycle or one suite run); never hold it while you read code or build. During runs longer than
# 20 min call Update-GameSlot now and then; a lock not touched for -StaleMin minutes (default 45) counts as
# abandoned and is taken over. Get-GameSlot shows who holds it and the queue.
function Get-SlotPaths {
    $root = $env:RE0_COOP_ROOT; if (-not $root) { throw 'Set RE0_COOP_ROOT to the shared pair first' }
    @{ Lock = Join-Path $root 'game-slot.lock'; Queue = Join-Path $root 'game-slot.queue' }
}
function Get-SlotGames { @(Get-Process re0hd -ErrorAction SilentlyContinue | Where-Object { "$($_.Path)" -like "$($env:RE0_COOP_ROOT.TrimEnd('\'))\*" }) }
function Get-GameSlot {
    $p = Get-SlotPaths
    $held = if (Test-Path $p.Lock) { $i = Get-Item $p.Lock; "held by $((Get-Content $p.Lock -Raw).Trim()) (touched $([int]((Get-Date) - $i.LastWriteTime).TotalMinutes) min ago)" } else { 'free' }
    $queue = if (Test-Path $p.Queue) { @(Get-Content $p.Queue | Where-Object { $_ } | ForEach-Object { ($_ -split '\|')[0] }) } else { @() }
    [pscustomobject]@{ Slot = $held; Queue = ($queue -join ', '); Games = (Get-SlotGames).Count }
}
function Enter-GameSlot([Parameter(Mandatory)][string]$Agent, [int]$WaitMin = 9, [int]$StaleMin = 45) {
    $p = Get-SlotPaths; $until = (Get-Date).AddMinutes($WaitMin)
    # A queue file keeps the turns fair: the first agent still waiting goes next.
    $mutex = [Threading.Mutex]::new($false, 'Global\re0-coop-slot-' + ($env:RE0_COOP_ROOT -replace '[\\:]', '_'))
    function Locked([scriptblock]$Body) { [void]$mutex.WaitOne(); try { & $Body } finally { $mutex.ReleaseMutex() } }
    # Queue lines are "agent|ticks", refreshed every 15 s while the agent waits; a line older than a minute is an
    # agent that stopped waiting (it gave up or died) and doesn't hold up the others.
    function Waiting { $now = (Get-Date).Ticks; if (Test-Path $p.Queue) { @(Get-Content $p.Queue | Where-Object { $_ -match '^(.+)\|(\d+)$' -and ($now - [long]$Matches[2]) -lt 600000000 }) } else { @() } }
    function Stamp([bool]$Stay) { $me = "$Agent|$((Get-Date).Ticks)"; $q = @(Waiting); $at = [array]::FindIndex([string[]]$q, [Predicate[string]]{ param($l) $l -like "$Agent|*" }); if (-not $Stay) { $q = @($q | Where-Object { $_ -notlike "$Agent|*" }) } elseif ($at -ge 0) { $q[$at] = $me } else { $q += $me }; Set-Content $p.Queue $q } # keeps its place in the line
    try {
        while ($true) {
            $got = Locked {
                if (Test-Path $p.Lock) {
                    $owner = (Get-Content $p.Lock -Raw).Trim()
                    if ($owner -eq $Agent) { return $true }
                    if (((Get-Date) - (Get-Item $p.Lock).LastWriteTime).TotalMinutes -lt $StaleMin) { return $false }
                    Write-Host "game slot: $owner's lock is stale; taking it over" -ForegroundColor Yellow
                    Remove-Item $p.Lock -Force
                }
                Stamp $true
                $q = @(Waiting)
                if ($q.Count -and $q[0] -notlike "$Agent|*") { return $false }
                if ((Get-SlotGames).Count) { return $false } # the last holder's games are still closing
                Set-Content $p.Lock $Agent; Stamp $false
                $true
            }
            if ($got) { Write-Host "game slot: $Agent holds $env:RE0_COOP_ROOT" -ForegroundColor Green; return $true }
            if ((Get-Date) -ge $until) { Locked { Stamp $false }; Write-Host "game slot: still taken ($((Get-GameSlot).Slot)); queue: $((Get-GameSlot).Queue)" -ForegroundColor Yellow; return $false }
            Start-Sleep -Seconds 15
        }
    }
    finally { $mutex.Dispose() }
}
function Update-GameSlot([Parameter(Mandatory)][string]$Agent) {
    $p = Get-SlotPaths
    if ((Test-Path $p.Lock) -and (Get-Content $p.Lock -Raw).Trim() -eq $Agent) { (Get-Item $p.Lock).LastWriteTime = Get-Date } else { Write-Host "game slot: $Agent doesn't hold it" -ForegroundColor Red }
}
# Close your games (Stop-Both) and restore the inis (Restore-Inis) before this; it refuses while games run.
function Exit-GameSlot([Parameter(Mandatory)][string]$Agent) {
    $p = Get-SlotPaths
    if ((Get-SlotGames).Count) { Write-Host "game slot: games still running under $env:RE0_COOP_ROOT; close them (Stop-Both) first" -ForegroundColor Red; return }
    if ((Test-Path $p.Lock) -and (Get-Content $p.Lock -Raw).Trim() -eq $Agent) { Remove-Item $p.Lock -Force; Write-Host "game slot: released" }

}
