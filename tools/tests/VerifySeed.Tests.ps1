BeforeAll {
    # The scripts need the game as soon as they run, so load single functions from their syntax trees.
    function Get-ScriptFunction($script, $name) {
        $ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot "../$script"), [ref]$null, [ref]$null)
        $found = $ast.Find({ param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name }, $true)
        if (-not $found) { throw "$script has no function $name" }
        [scriptblock]::Create($found.Extent.Text)
    }
    . (Get-ScriptFunction 'boot-new-game.ps1' 'Get-DifficultyRow')
    . (Get-ScriptFunction 'verify-seed.ps1' 'Get-LaunchDifficulty')
    . (Get-ScriptFunction 'verify-seed.ps1' 'Get-RecordStatus')
    . (Get-ScriptFunction 'verify-seed.ps1' 'Get-MismatchLines')

    $tables = @{
        Easy   = @{ aa01 = '0:1:10 2:2:1'; aa02 = '1:3:5' }
        Normal = @{ aa01 = '0:1:8 2:2:1'; aa02 = '1:3:5' }
        Hard   = @{ aa01 = '0:1:6 2:2:1'; aa02 = '1:3:5' }
    }
    function Get-LoggedItems([hashtable]$rooms) {
        $items = @{}
        foreach ($room in $rooms.Keys) {
            $items[$room] = @{}
            foreach ($record in -split $rooms[$room]) { $items[$room][[int]($record -split ':')[0]] = $record }
        }
        $items
    }
}

Describe 'Difficulty menu row' {
    It '-Difficulty <name> selects row <row>' -ForEach @(
        @{ name = 'easy'; row = 0 }, @{ name = 'normal'; row = 1 }, @{ name = 'hard'; row = 2 }
        @{ name = 'Easy'; row = 0 }, @{ name = 'Normal'; row = 1 }, @{ name = 'Hard'; row = 2 }
        @{ name = 'EASY'; row = 0 }, @{ name = 'NORMAL'; row = 1 }, @{ name = 'HARD'; row = 2 }
    ) {
        Get-DifficultyRow $name | Should -Be $row
    }
}

Describe 'Launch difficulty' {
    It 'requested <requested>, loaded <actual>' -ForEach @(
        foreach ($r in 'Easy', 'Normal', 'Hard') {
            foreach ($a in 'Easy', 'Normal', 'Hard') { @{ requested = $r; actual = $a } }
        }
    ) {
        $launch = Get-LaunchDifficulty $tables (Get-LoggedItems $tables[$actual]) $requested
        $launch.Confirmed | Should -Be ($requested -eq $actual)
        $launch.Wrong | Should -Be ($requested -ne $actual)
        $launch.Unmatched | Should -HaveCount 0
        if ($requested -ne $actual) { $launch.Text | Should -BeLike "wrong difficulty: aa01 has the items of $actual*" }
    }

    It 'does not confirm Easy when no logged room tells the tables apart' {
        $launch = Get-LaunchDifficulty $tables (Get-LoggedItems @{ aa02 = '1:3:5' }) 'Easy'
        $launch.Confirmed | Should -BeFalse
        $launch.Wrong | Should -BeFalse
        Get-RecordStatus 'ok' 'Easy' $launch | Should -Be 'difficulty not confirmed'
        Get-RecordStatus 'gated' 'Easy' $launch | Should -Be 'difficulty not confirmed'
    }

    It 'counts and names the rooms that match no table' {
        $logged = Get-LoggedItems @{ aa01 = '0:1:10 2:2:1'; aa02 = '1:9:9'; aa03 = '0:4:4' }
        $launch = Get-LaunchDifficulty $tables $logged 'Easy'
        $launch.Unmatched | Should -Be @('aa02', 'aa03')
        $launch.Confirmed | Should -BeTrue
        $launch.Text | Should -Be 'Easy confirmed by the item records (2 room(s) match no table: aa02, aa03)'
    }
}

Describe 'Records of a launch on the wrong difficulty' {
    BeforeAll {
        $launch = Get-LaunchDifficulty $tables (Get-LoggedItems $tables.Normal) 'Hard'
    }

    It 'labels <status> as wrong difficulty, not unconfirmed' -ForEach @(@{ status = 'ok' }, @{ status = 'gated' }) {
        Get-RecordStatus $status 'Hard' $launch | Should -Be 'wrong difficulty'
    }

    It 'labels ok as wrong difficulty when Normal was requested and Easy loaded' {
        $easyOnNormal = Get-LaunchDifficulty $tables (Get-LoggedItems $tables.Easy) 'Normal'
        Get-RecordStatus 'ok' 'Normal' $easyOnNormal | Should -Be 'wrong difficulty'
    }

    It 'keeps <status>' -ForEach @(@{ status = 'mismatch' }, @{ status = 'missing' }) {
        Get-RecordStatus $status 'Hard' $launch | Should -Be $status
    }

    It 'lists the launch under Mismatches' {
        $wrong = $launch | Select-Object @{ Name = 'Launch'; Expression = { 1 } }, Wrong, Text
        $lines = @(Get-MismatchLines @() @($wrong))
        $lines | Should -HaveCount 1
        $lines[0] | Should -BeLike '- Launch 1: wrong difficulty: aa01 has the items of Normal'
    }
}
