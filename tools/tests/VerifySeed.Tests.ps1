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
    . (Get-ScriptFunction 'verify-seed.ps1' 'Read-DifficultyTables')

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

Describe 'Difficulty tables read from loctbl.arc' {
    BeforeAll {
        # A loc2 table: room count at +8, then per room its id, record count and 32-byte records.
        function New-Loc2([object[]]$rooms) {
            $ms = [IO.MemoryStream]::new()
            $w = [IO.BinaryWriter]::new($ms)
            $w.Write([Text.Encoding]::ASCII.GetBytes('loc2'))
            $w.Write([uint32]0)
            $w.Write([uint32]$rooms.Count)
            foreach ($room in $rooms) {
                $w.Write([uint16]$room.Id)
                $w.Write([uint16]$room.Records.Count)
                foreach ($record in $room.Records) {
                    $bytes = [byte[]]::new(32)
                    $bytes[0] = $record.Type
                    $bytes[1] = $record.Item
                    [BitConverter]::GetBytes([uint16]$record.Amount).CopyTo($bytes, 6)
                    $w.Write($bytes)
                }
            }
            $w.Flush()
            $ms.ToArray()
        }

        # An ARC: 8-byte header with the entry count at +6, 80-byte entries (name, size at +68,
        # offset at +76), then the zlib-compressed files.
        function New-Arc([Collections.Specialized.OrderedDictionary]$files) {
            $header = [byte[]]::new(8 + 80 * $files.Count)
            [Text.Encoding]::ASCII.GetBytes('ARC').CopyTo($header, 0)
            [BitConverter]::GetBytes([uint16]$files.Count).CopyTo($header, 6)
            $body = [IO.MemoryStream]::new()
            $i = 0
            foreach ($name in $files.Keys) {
                $packed = [IO.MemoryStream]::new()
                $zlib = [IO.Compression.ZLibStream]::new($packed, [IO.Compression.CompressionLevel]::Optimal)
                $zlib.Write($files[$name], 0, $files[$name].Length)
                $zlib.Dispose()
                $data = $packed.ToArray()
                $o = 8 + 80 * $i
                [Text.Encoding]::ASCII.GetBytes($name).CopyTo($header, $o)
                [BitConverter]::GetBytes([int]$data.Length).CopyTo($header, $o + 68)
                [BitConverter]::GetBytes([int]$files[$name].Length).CopyTo($header, $o + 72)
                [BitConverter]::GetBytes([int]($header.Length + $body.Length)).CopyTo($header, $o + 76)
                $body.Write($data, 0, $data.Length)
                $i++
            }
            [byte[]]($header + $body.ToArray())
        }

        function New-Table([int]$tr00Amount) {
            New-Loc2 @(
                # tr00: item, enemy, item. The enemy is skipped but keeps its index.
                @{ Id = 0; Records = @(
                        @{ Type = 0x71; Item = 5; Amount = $tr00Amount }
                        @{ Type = 0x01; Item = 0; Amount = 3 }
                        @{ Type = 0x71; Item = 7; Amount = 1 }) }
                @{ Id = 48; Records = @(@{ Type = 0x71; Item = 3; Amount = 1 }) }       # sh0c
                @{ Id = 89; Records = @(@{ Type = 0x71; Item = 42; Amount = 300 }) }   # dm03
                @{ Id = 109; Records = @(@{ Type = 0x01; Item = 0; Amount = 0 }) }      # ch0a: no items
                @{ Id = 137; Records = @(@{ Type = 0x71; Item = 9; Amount = 2 }) }      # bt05
                @{ Id = 157; Records = @(@{ Type = 0x71; Item = 11; Amount = 4 }) }     # pl10
            )
        }

        $files = [ordered]@{
            'arrange\loctbl0000' = New-Table 15
            'arrange\loctbl0100' = New-Table 10
            'arrange\loctbl0200' = New-Table 5
            'arrange\loctbl0300' = New-Table 99
        }
        $arcTables = Read-DifficultyTables (New-Arc $files)
    }

    It 'reads loctbl0000, 0100 and 0200 as Easy, Normal and Hard' {
        @($arcTables.Keys | Sort-Object) | Should -Be @('Easy', 'Hard', 'Normal')
    }

    It 'names <difficulty> rooms by their room codes' -ForEach @(
        @{ difficulty = 'Easy' }, @{ difficulty = 'Normal' }, @{ difficulty = 'Hard' }
    ) {
        @($arcTables[$difficulty].Keys | Sort-Object) | Should -Be @('bt05', 'ch0a', 'dm03', 'pl10', 'sh0c', 'tr00')
    }

    It 'lists <difficulty> item records as index:item:amount' -ForEach @(
        @{ difficulty = 'Easy'; tr00 = '0:5:15 2:7:1' }
        @{ difficulty = 'Normal'; tr00 = '0:5:10 2:7:1' }
        @{ difficulty = 'Hard'; tr00 = '0:5:5 2:7:1' }
    ) {
        $arcTables[$difficulty].tr00 | Should -Be $tr00
        $arcTables[$difficulty].sh0c | Should -Be '0:3:1'
        $arcTables[$difficulty].dm03 | Should -Be '0:42:300'
        $arcTables[$difficulty].ch0a | Should -Be ''
        $arcTables[$difficulty].bt05 | Should -Be '0:9:2'
        $arcTables[$difficulty].pl10 | Should -Be '0:11:4'
    }
}
