# Pester 5+ tests for the bot-channel boot (#171): snapshot TitleInfo parsing, the title decision table,
# biorand-debug.ini merging, and boot-new-game.ps1 driven against a fake game (no game, no pipe).
#   Invoke-Pester ./tools/tests

BeforeAll {
    $script:Tools = Split-Path -Parent $PSScriptRoot
    Import-Module (Join-Path $Tools 'Re0Harness.psm1') -Force

    function New-SnapshotBytes([int]$Size, [int]$Area = 3, [int[]]$Title) {
        $b = [byte[]]::new($Size)
        [Buffer]::BlockCopy([BitConverter]::GetBytes([int]$Area), 0, $b, 16, 4)
        if ($Title) {
            for ($i = 0; $i -lt 4; $i++) { [Buffer]::BlockCopy([BitConverter]::GetBytes([int]$Title[$i]), 0, $b, 3564 + 4 * $i, 4) }
            $b[3564 + 16] = [byte]$Title[4]
        }
        , $b
    }

    function New-Snap([int]$Area = 3, [string]$Screen = 'None', [int]$State = -1, [int]$Cursor = -1, [bool]$Present = $true) {
        [pscustomobject]@{
            GameArea = $Area
            Title = [pscustomobject]@{ Present = $Present; Screen = $Screen; State = $State; Cursor = $Cursor }
        }
    }
}

Describe 'ConvertFrom-Re0Snapshot TitleInfo' {
    It 'reads TitleInfo from a 3584-byte snapshot' {
        $s = ConvertFrom-Re0Snapshot -Bytes (New-SnapshotBytes 3584 -Title @(6, 0x20, 1, 2, 2))
        $s.GameArea | Should -Be 3
        $s.Title.Present | Should -BeTrue
        $s.Title.Screen | Should -Be 'MainMenu'
        $s.Title.State | Should -Be 0x20
        $s.Title.Cursor | Should -Be 1
        $s.Title.Difficulty | Should -Be 2
        $s.Title.NewGameResult | Should -Be 'Started'
    }
    It 'accepts a 3564-byte snapshot from a loader before #171, without TitleInfo' {
        $s = ConvertFrom-Re0Snapshot -Bytes (New-SnapshotBytes 3564)
        $s.Title.Present | Should -BeFalse
        $s.Title.State | Should -Be -1
        $s.Title.Screen | Should -Be 'None'
    }
    It 'rejects a snapshot shorter than 3564 bytes' {
        { ConvertFrom-Re0Snapshot -Bytes (New-SnapshotBytes 3500) } | Should -Throw '*length*'
    }
    It 'formats a one-line dump with the title state' {
        $s = ConvertFrom-Re0Snapshot -Bytes (New-SnapshotBytes 3584 -Title @(7, 0x22, 2, 1, 1))
        Format-Re0Snapshot $s | Should -BeLike '*area=Title*title=Difficulty/0x22 cursor=2 difficulty=1 newGame=Queued*'
    }
}

Describe 'Get-Re0TitleBootStep' {
    It '<Name> -> <Step>' -ForEach @(
        @{ Name = 'startup'; Snap = { New-Snap -Area 1 }; Step = 'Wait' }
        @{ Name = 'logos'; Snap = { New-Snap -Area 2 }; Step = 'SkipMovie' }
        @{ Name = 'in game'; Snap = { New-Snap -Area 5 }; Step = 'Fail' }
        @{ Name = 'loader before #171'; Snap = { New-Snap -Present $false }; Step = 'Fail' }
        @{ Name = 'no title GUI yet'; Snap = { New-Snap }; Step = 'Wait' }
        @{ Name = 'title movie'; Snap = { New-Snap -Screen Intro -State 5 }; Step = 'SkipMovie' }
        @{ Name = 'title fading in'; Snap = { New-Snap -Screen PressStart -State 6 }; Step = 'Wait' }
        @{ Name = 'Start Game highlighted'; Snap = { New-Snap -Screen PressStart -State 7 -Cursor 0 }; Step = 'Enter' }
        @{ Name = 'Quit highlighted'; Snap = { New-Snap -Screen PressStart -State 7 -Cursor 1 }; Step = 'Up' }
        @{ Name = 'Start Game / Quit unknown'; Snap = { New-Snap -Screen PressStart -State 7 -Cursor -1 }; Step = 'Wait' }
        @{ Name = 'save notice'; Snap = { New-Snap -Screen Notice -State 0x10 }; Step = 'Enter' }
        @{ Name = 'notice closing'; Snap = { New-Snap -Screen Notice -State 0x12 }; Step = 'Wait' }
        @{ Name = 'reading the save file'; Snap = { New-Snap -Screen LoadDialog -State 0x14 }; Step = 'Wait' }
        @{ Name = 'save-data dialog'; Snap = { New-Snap -Screen LoadDialog -State 0x15 }; Step = 'Fail' }
        @{ Name = 'Load successful open for 1.5 s'; Snap = { New-Snap -Screen MainMenu -State 0x1F }; Age = 1500; Step = 'Enter' }
        @{ Name = 'Load successful just seen'; Snap = { New-Snap -Screen MainMenu -State 0x1F }; Age = 0; Step = 'Wait' }
        @{ Name = '0x1F for one frame (back from a menu)'; Snap = { New-Snap -Screen MainMenu -State 0x1F }; Age = 16; Step = 'Wait' }
        @{ Name = '0x1F just under 1 s'; Snap = { New-Snap -Screen MainMenu -State 0x1F }; Age = 999; Step = 'Wait' }
        @{ Name = 'main menu'; Snap = { New-Snap -Screen MainMenu -State 0x20 -Cursor 0 }; Step = 'NewGame' }
        @{ Name = 'difficulty opening'; Snap = { New-Snap -Screen Difficulty -State 0x21 }; Step = 'Wait' }
        @{ Name = 'difficulty menu'; Snap = { New-Snap -Screen Difficulty -State 0x22 -Cursor 1 }; Step = 'NewGame' }
        @{ Name = 'Load Game'; Snap = { New-Snap -Screen LoadGame -State 0x23 }; Step = 'Fail' }
        @{ Name = 'Game Setup'; Snap = { New-Snap -Screen GameSetup -State 0x31 }; Step = 'Fail' }
        @{ Name = 'unclassified'; Snap = { New-Snap -Screen Unknown -State 0x0A }; Step = 'Wait' }
    ) {
        (Get-Re0TitleBootStep (& $Snap) -StateAgeMs ([int]$Age)).Step | Should -Be $Step
    }
}

Describe 'Set-Re0DebugOption' {
    BeforeEach {
        $env:RE0_GAME_DIR = Join-Path $TestDrive ([guid]::NewGuid())
        New-Item -ItemType Directory $env:RE0_GAME_DIR | Out-Null
        Set-Content (Join-Path $env:RE0_GAME_DIR 're0hd.exe') 'x'
        $ini = Join-Path $env:RE0_GAME_DIR 'biorand-debug.ini'
    }
    It 'creates the file and says so' {
        Set-Re0DebugOption -Name bot -Value 1 | Should -BeTrue
        Get-Content $ini | Should -Contain 'bot=1'
    }
    It 'replaces only its own key and keeps the others' {
        Set-Content $ini @('warp_list=tr05:0,tr06:0', 'bot=0', 'spawn_log=1')
        Set-Re0DebugOption -Name bot -Value 1 | Should -BeFalse
        $lines = Get-Content $ini
        $lines | Should -Contain 'warp_list=tr05:0,tr06:0'
        $lines | Should -Contain 'spawn_log=1'
        @($lines | Where-Object { $_ -match '^bot=' }) | Should -Be @('bot=1')
    }
}

Describe 'boot-new-game.ps1 against a fake game' {
    BeforeAll {
        # A copy of the harness with the game, the pipe and the screen replaced by a scripted title
        # state machine. Functions defined after the real ones replace them inside the module, so
        # Wait-Re0Snapshot (real) polls the fake Get-Re0Snapshot.
        $fake = @'

$script:G = $null
function Reset-FakeGame([hashtable]$Options = @{}) {
    $script:G = @{
        Running = $false; Area = 2; State = -1; Cursor = 1; Phase = 0; Flags = 0; Frame = 100
        Result = 'None'; Present = $true; Pipe = $true; Rejects = 1; FailNewGame = $false
        AfterLoad = $null; MenuDelay = 0; MenuOpening = 0; StaleNext = $false; OldResult = 'None'; DryRun = $false
        Race = 0; BackIn = 0; Flash1F = 0; BlockAtNewGame = $false
        Log = [System.Collections.Generic.List[string]]::new()
        Events = [System.Collections.Generic.List[string]]::new()
    }
    foreach ($k in $Options.Keys) { $script:G[$k] = $Options[$k] }
}
function Get-FakeGame { $script:G }
function Get-Re0Process { if ($script:G.Running) { [pscustomobject]@{ Id = 1 } } }
function Start-Re0 { param([string]$Warp) $script:G.Events.Add("start ini=$((Get-Content (Get-Re0DebugIniPath)) -join '|')"); $script:G.Running = $true }
function Stop-Re0 { $script:G.Events.Add('stop'); $script:G.Running = $false }
function Save-Re0Screenshot { param($Name, $Scale) "shot-$Name" }
function Get-Re0RowBrightness { throw 'PIXEL PATH' }
function Get-Re0Log { param([int]$Tail) @('bot: named pipe ready', 'itembox: new game, box emptied') + @($script:G.Log) }
function Connect-Re0Bot { param($TimeoutMs) if (-not $script:G.Pipe) { throw 'no pipe' } }
function Disconnect-Re0Bot {
    $script:G.Events.Add('disconnect')
    if ($env:FAKE_EVENTS_FILE) { Add-Content -LiteralPath $env:FAKE_EVENTS_FILE 'disconnect' }
}
function Get-FakeScreen([int]$s) {
    if ($s -lt 0) { 'None' } elseif ($s -le 5) { 'Intro' } elseif ($s -le 7) { 'PressStart' } elseif ($s -le 0x12) { 'Notice' }
    elseif ($s -le 0x1E) { 'LoadDialog' } elseif ($s -le 0x20) { 'MainMenu' } elseif ($s -le 0x22) { 'Difficulty' } else { 'Unknown' }
}
function Get-Re0Snapshot {
    param([uint32]$AfterFrame, [int]$TimeoutMs)
    $g = $script:G
    # The pipe can hand out the snapshot published just before the request, with the old result.
    if ($g.StaleNext) {
        $g.StaleNext = $false
        return [pscustomobject]@{
            FrameNumber = $g.Frame; GameArea = 3; GamePhase = 0; PendingPhase = -1; SceneCode = ''; SnapshotFlags = 0
            Ui = [pscustomobject]@{ MovieActive = $false; EventActive = $false; EventSkippable = $false; MessagePhase = 0 }
            Title = [pscustomobject]@{ Present = $true; Screen = 'MainMenu'; State = 0x20; Cursor = 0; Difficulty = -1; NewGameResult = $g.OldResult }
        }
    }
    $g.Frame += 10
    if ($g.MenuOpening -gt 0) { if (--$g.MenuOpening -eq 0) { $g.State = 0x20; $g.Cursor = 0 } }
    if ($g.BackIn -gt 0) { if (--$g.BackIn -eq 0) { $g.State = 0x20; $g.Cursor = 0 } }
    # Coming back to the title: 0x1F lasts a few snapshots (under 1 s), then the main menu is up on its own.
    if ($g.Flash1F -gt 0 -and $g.State -eq 0x1F) { if (--$g.Flash1F -eq 0) { $g.State = 0x20; $g.Cursor = 0 } }
    # States the game leaves on its own.
    switch ($g.State) {
        4 { if ($g.Area -eq 3) { $g.State = 5 } }
        { $_ -in 0x13, 0x14, 0x19 } { $g.State = @{ 0x13 = 0x14; 0x14 = 0x19; 0x19 = 0x1A }[$g.State] }
        0x1A { $g.State = $g.AfterLoad }
    }
    if ($g.Result -eq 'Queued') {
        if ($g.Race -gt 0) {
            # The title moved 0x20 -> 0x21 between the pipe's check and the game thread, which refused.
            $g.Race--; $g.Result = 'Failed'; $g.State = 0x21; $g.BackIn = 3
            $g.Log.Add('bot: action #7 NewGame difficulty=1 flags=0: Failed (title is not at the main menu or difficulty menu)')
        }
        elseif ($g.FailNewGame) { $g.Result = 'Failed' }
        elseif ($g.DryRun) { $g.Result = 'DryRunOk' }
        else { $g.Result = 'Started'; $g.Area = 4; $g.Phase = 12; $g.State = -1 }
    }
    [pscustomobject]@{
        FrameNumber = $g.Frame; GameArea = $g.Area; GamePhase = $g.Phase; PendingPhase = -1; SceneCode = ''
        SnapshotFlags = $g.Flags
        Ui = [pscustomobject]@{ MovieActive = $g.Phase -eq 12; EventActive = $false; EventSkippable = $false; MessagePhase = 0 }
        Title = [pscustomobject]@{
            Present = $g.Present; Screen = (Get-FakeScreen $g.State); State = $g.State; Cursor = $g.Cursor
            Difficulty = -1; NewGameResult = $g.Result
        }
    }
}
function Send-Re0Input {
    param([string[]]$Keys, [int]$TtlFrames)
    $g = $script:G
    $k = $Keys[0]
    $g.Events.Add("key $k@0x$('{0:X}' -f $g.State)")
    if ($g.State -eq 7 -and $k -eq 'Up') { $g.Cursor = 0 }
    elseif ($g.State -eq 7 -and $k -eq 'Enter' -and $g.Cursor -eq 0) { $g.State = 0x0D }
    elseif ($g.State -eq 0x0D -and $k -eq 'Enter') { $g.State = 0x13 }
    elseif ($g.State -eq 0x1F -and $k -eq 'Enter') {
        if ($g.MenuDelay) { if (-not $g.MenuOpening) { $g.MenuOpening = $g.MenuDelay } }
        else { $g.State = 0x20; $g.Cursor = 0 }
    }
    [pscustomobject]@{ Status = 0; FrameNumber = $g.Frame; ActionId = 0; Message = '' }
}
function Send-Re0DebugAction {
    param([string]$Action, [switch]$NoThrow, [int]$I0, [int]$I1)
    $g = $script:G
    $g.Events.Add("$Action $I0 $I1@0x$('{0:X}' -f $g.State)")
    $ack = { param($st, $m) [pscustomobject]@{ Status = $st; FrameNumber = $g.Frame; ActionId = 7; Message = $m } }
    if ($Action -eq 'SkipMovie') {
        if ($g.Area -eq 2) { $g.Area = 3; $g.State = 4; return & $ack 0 '' }
        if ($g.Area -eq 3 -and $g.State -in 4, 5) { $g.State = 7; return & $ack 0 '' }
        if ($g.Area -eq 4 -and $g.Phase -eq 12) { $g.Area = 5; $g.Phase = 0; $g.Flags = 0x10; return & $ack 0 '' }
        return & $ack -4 'nothing to skip'
    }
    if ($Action -eq 'NewGame') {
        if ($g.BlockAtNewGame) { $global:FakeReady.Set(); Start-Sleep -Seconds 60 }
        if ($g.State -notin 0x20, 0x22) { return & $ack -4 'not at the title main menu' }
        if ($g.Rejects -gt 0) { $g.Rejects--; return & $ack -4 'busy' }
        $g.OldResult = $g.Result; $g.StaleNext = $true
        $g.Result = 'Queued'; $g.DryRun = $I1 -band 1
        return & $ack 0 ''
    }
    throw "unexpected action $Action"
}
# A separate runspace (the Ctrl-C test) loads this module afresh and takes its game options from the environment.
if ($env:FAKE_GAME_OPTS) { Reset-FakeGame (ConvertFrom-Json $env:FAKE_GAME_OPTS -AsHashtable) }
'@
        $script:Fixture = Join-Path $TestDrive 'tools'
        New-Item -ItemType Directory $Fixture | Out-Null
        Copy-Item (Join-Path $Tools 'boot-new-game.ps1') $Fixture
        Set-Content (Join-Path $Fixture 'Re0Harness.psm1') ((Get-Content (Join-Path $Tools 'Re0Harness.psm1') -Raw) + $fake +
            "`nExport-ModuleMember -Function Reset-FakeGame, Get-FakeGame, Get-Re0GameDir, Get-Re0Process, Start-Re0, Set-Re0Focus, Send-Re0Key,
    Save-Re0Screenshot, Get-Re0Brightness, Wait-Re0Brightness, Get-Re0RowBrightness, Get-Re0HighlightedRow,
    Wait-Re0Menu, Select-Re0MenuRow, Get-Re0LogPath, Get-Re0Log, Wait-Re0Log, Wait-Re0Room, Stop-Re0,
    Get-Re0DebugIniPath, Set-Re0Debug, Set-Re0DebugOption, Clear-Re0Debug, Connect-Re0Bot, Disconnect-Re0Bot,
    Get-Re0Snapshot, Format-Re0Snapshot, Wait-Re0Snapshot, Get-Re0TitleBootStep, Send-Re0Input, Send-Re0DebugAction`n")
        $script:Boot = Join-Path $Fixture 'boot-new-game.ps1'

        # The boot script re-imports the harness with -Force; Reset-FakeGame runs once it is loaded.
        function Invoke-Boot([hashtable]$Game = @{}, [hashtable]$BootArgs = @{}) {
            $script:Game = $Game
            $script:Out = [System.Collections.Generic.List[string]]::new()
            Import-Module (Join-Path $Fixture 'Re0Harness.psm1') -Force
            Reset-FakeGame $Game
            # Keep the fake game across the script's own Import-Module -Force.
            $state = Get-FakeGame
            Mock -CommandName Import-Module -MockWith { }
            # Short timeouts: a broken script fails in seconds, not after the real 120 s / 180 s.
            $bootParams = @{ TitleTimeoutSec = 10; NewGameTimeoutSec = 5; TimeoutSec = 10 }
            foreach ($k in $BootArgs.Keys) { $bootParams[$k] = $BootArgs[$k] }
            try {
                & $Boot -ShotDir $TestDrive @bootParams 6>&1 | ForEach-Object { $script:Out.Add("$_") }
            }
            finally { $script:Events = @($state.Events) }
        }
    }
    BeforeEach {
        $env:RE0_GAME_DIR = Join-Path $TestDrive ([guid]::NewGuid())
        New-Item -ItemType Directory $env:RE0_GAME_DIR | Out-Null
        Set-Content (Join-Path $env:RE0_GAME_DIR 're0hd.exe') 'x'
        Set-Content (Join-Path $env:RE0_GAME_DIR 'dinput8.dll') 'x'
        $script:Ini = Join-Path $env:RE0_GAME_DIR 'biorand-debug.ini'
    }

    It 'boots over the pipe: skips movies, walks the title screens, sends NewGame and waits for the room' {
        Invoke-Boot -Game @{ AfterLoad = 0x1F } -BootArgs @{ Difficulty = 'Hard' }
        $Events[0] | Should -Be 'start ini=# BioRand loader debug options (for tests; delete this file to turn them off)|bot=1'
        $keys = @($Events | Where-Object { $_ -like 'key *' -or $_ -like 'NewGame *' } | Select-Object -Unique)
        $keys | Should -Be @('key Up@0x7', 'key Enter@0x7', 'key Enter@0xD', 'key Enter@0x1F', 'NewGame 2 0@0x20')
        @($Events | Where-Object { $_ -like 'NewGame *' }).Count | Should -Be 2   # one Rejected retry
        $Events | Should -Contain 'SkipMovie 0 0@0xFFFFFFFF'                         # the opening movie
        ($Out -join "`n") | Should -BeLike '*first room playable*'
        Test-Path $Ini | Should -BeFalse
    }
    It 'restores a biorand-debug.ini it did not create' {
        Set-Content $Ini 'spawn_log=1' -NoNewline
        Invoke-Boot -Game @{ AfterLoad = 0x20 }
        $Events[0] | Should -BeLike 'start ini=spawn_log=1|bot=1'
        Get-Content $Ini -Raw | Should -Be 'spawn_log=1'
    }
    It 'falls back to pixels when the loader is older than #171' {
        { Invoke-Boot -Game @{ Present = $false } } | Should -Throw '*PIXEL PATH*'
        ($Out -join "`n") | Should -BeLike '*older than #171*'
    }
    It 'falls back to pixels without dinput8.dll' {
        Remove-Item (Join-Path $env:RE0_GAME_DIR 'dinput8.dll')
        { Invoke-Boot } | Should -Throw '*PIXEL PATH*'
        $Events | Where-Object { $_ -like 'SkipMovie*' } | Should -BeNullOrEmpty
    }
    It 'stops at a save-data dialog instead of answering it' {
        { Invoke-Boot -Game @{ AfterLoad = 0x15 } } | Should -Throw '*save-data dialog*'
        Test-Path $Ini | Should -BeFalse
    }
    It 'ignores a NewGame result left from an earlier request' {
        Invoke-Boot -Game @{ AfterLoad = 0x20; Rejects = 0; Result = 'Failed' }
        ($Out -join "`n") | Should -BeLike '*NewGame: Started*'
    }
    It 'sends one Enter to "Load successful" while the main menu takes 2 s to open' {
        Invoke-Boot -Game @{ AfterLoad = 0x1F; Rejects = 0; MenuDelay = 20 }
        @($Events | Where-Object { $_ -like 'key Enter@0x1F' }).Count | Should -Be 1
        $Events | Should -Contain 'NewGame 1 0@0x20'
    }
    It 'fails instead of falling back to pixels when the game thread refuses NewGame' {
        { Invoke-Boot -Game @{ AfterLoad = 0x20; FailNewGame = $true } } | Should -Throw '*NewGame failed in the game thread*'
    }
    It 'does not press Enter when 0x1F lasts one frame (coming back to the title)' {
        Invoke-Boot -Game @{ AfterLoad = 0x1F; Rejects = 0; Flash1F = 5 }
        $Events | Should -Not -Contain 'key Enter@0x1F'
        $Events | Should -Contain 'NewGame 1 0@0x20'
    }
    It 'retries NewGame once when the game thread loses the 0x20 -> 0x21 race' {
        Invoke-Boot -Game @{ AfterLoad = 0x20; Rejects = 0; Race = 1 }
        @($Events | Where-Object { $_ -like 'NewGame *' }).Count | Should -Be 2
        ($Out -join "`n") | Should -BeLike '*NewGame: Started*'
        ($Out -join "`n") | Should -BeLike '*first room playable*'
    }
    It 'fails when the race happens twice' {
        { Invoke-Boot -Game @{ AfterLoad = 0x20; Rejects = 0; Race = 2 } } | Should -Throw '*NewGame failed in the game thread*'
        @($Events | Where-Object { $_ -like 'NewGame *' }).Count | Should -Be 2
    }
    It 'restores biorand-debug.ini and disconnects when the run is stopped (Ctrl-C)' {
        # Ctrl-C raises PipelineStoppedException, which a trap does not see but try/finally does. Run the
        # script in its own runspace, block it in NewGame, and stop it the way Ctrl-C does.
        $ready = [System.Threading.ManualResetEventSlim]::new($false)
        $env:FAKE_GAME_OPTS = @{ AfterLoad = 0x20; Rejects = 0; BlockAtNewGame = $true } | ConvertTo-Json
        $env:FAKE_EVENTS_FILE = Join-Path $TestDrive 'stop-events.txt'
        $ps = [powershell]::Create()
        try {
            $ps.Runspace.SessionStateProxy.SetVariable('FakeReady', $ready)
            $ps.Runspace.SessionStateProxy.SetVariable('global:FakeReady', $ready)
            [void]$ps.AddScript({ param($boot, $shots) & $boot -ShotDir $shots -TitleTimeoutSec 10 -NewGameTimeoutSec 5 *>&1 | Out-Null }).
            AddArgument($Boot).AddArgument($TestDrive)
            $run = $ps.BeginInvoke()
            $ready.Wait(30000) | Should -BeTrue
            Get-Content $Ini -Raw | Should -BeLike '*bot=1*'    # the script set it, the game is "running"
            $ps.Stop()
            $ps.EndInvoke($run) 2>$null
        }
        catch [System.Management.Automation.MethodInvocationException] { }   # EndInvoke of a stopped pipeline
        finally {
            $ps.Dispose()
            $env:FAKE_GAME_OPTS = $null
        }
        Test-Path $Ini | Should -BeFalse
        Get-Content $env:FAKE_EVENTS_FILE | Should -Contain 'disconnect'
        $env:FAKE_EVENTS_FILE = $null
    }
    It 'times out at the title in seconds, with the last snapshot' {
        $t = Get-Date
        { Invoke-Boot -Game @{ AfterLoad = 0x0A } -BootArgs @{ TitleTimeoutSec = 2 } } | Should -Throw '*title main menu*'
        ((Get-Date) - $t).TotalSeconds | Should -BeLessThan 15
    }
    It '-DryRun stops at the main menu' {
        Invoke-Boot -Game @{ AfterLoad = 0x20; Rejects = 0 } -BootArgs @{ DryRun = $true; Close = $true }
        $Events | Should -Contain 'NewGame 1 1@0x20'
        $Events[-1] | Should -Be 'stop'
        ($Out -join "`n") | Should -BeLike '*NewGame: DryRunOk*'
        ($Out -join "`n") | Should -Not -BeLike '*First room*'
    }
}
