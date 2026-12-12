$BootScreenRegions = [ordered]@{
    Mean            = 'Mean', 0, 0.05, 1, 1
    NoticeFrame     = 'Line', 0.234, 0.200, 0.766, 0.213
    NoticeOk        = 'Max', 0.66, 0.70, 0.71, 0.74
    LoadFrameTop    = 'Line', 0.234, 0.360, 0.766, 0.372
    LoadFrameBottom = 'Line', 0.234, 0.622, 0.766, 0.634
    LoadOk          = 'Max', 0.665, 0.535, 0.71, 0.58
    SetupLine1      = 'Line', 0.10, 0.347, 0.90, 0.357
    SetupLine2      = 'Line', 0.10, 0.521, 0.90, 0.531
    ControlLabel    = 'Max', 0.10, 0.40, 0.28, 0.455
    ControlOriginal = 'Max', 0.70, 0.40, 0.84, 0.455
    Copyright       = 'Max', 0.30, 0.89, 0.70, 0.93
    BelowCopyright  = 'Max', 0.30, 0.94, 0.70, 0.98
    StartGame       = 'Max', 0.43, 0.76, 0.57, 0.81
    Quit            = 'Max', 0.46, 0.82, 0.54, 0.875
    LoadGameHeader  = 'Max', 0.41, 0.08, 0.59, 0.14
    LoadGameBack    = 'Max', 0.71, 0.89, 0.78, 0.925
    LoadGameGap     = 'Max', 0.41, 0.145, 0.47, 0.165
    MenuLoad        = 'Max', 0.396, 0.675, 0.419, 0.692
    MenuEasy        = 'Max', 0.396, 0.706, 0.419, 0.722
    MenuNew         = 'Max', 0.396, 0.736, 0.419, 0.753
    MenuNormal      = 'Max', 0.396, 0.767, 0.419, 0.783
    MenuOptions     = 'Max', 0.396, 0.797, 0.419, 0.814
    MenuHard        = 'Max', 0.396, 0.828, 0.419, 0.844
    MenuExtras      = 'Max', 0.396, 0.858, 0.419, 0.875
}

$BootMenuRows = [ordered]@{
    MenuLoad    = 'main-menu', 0
    MenuNew     = 'main-menu', 1
    MenuOptions = 'main-menu', 2
    MenuExtras  = 'main-menu', 3
    MenuEasy    = 'difficulty', 0
    MenuNormal  = 'difficulty', 1
    MenuHard    = 'difficulty', 2
}

$BootWantedRow = @{ 'title' = 0; 'main-menu' = 1; 'difficulty' = 1 }

function New-BootScreen([string]$Name, [int]$Row = -1) {
    [pscustomobject]@{ Name = $Name; Row = $Row }
}

function Resolve-BootScreen {
    param([Parameter(Mandatory)][Collections.IDictionary]$Luma)
    $dialog = $Luma.Mean -le 15
    if ($dialog -and $Luma.NoticeFrame -ge 120 -and $Luma.NoticeOk -ge 150) { return New-BootScreen 'notice' }
    if ($dialog -and $Luma.LoadFrameTop -ge 120 -and $Luma.LoadFrameBottom -ge 120) {
        return New-BootScreen $(if ($Luma.LoadOk -ge 150) { 'load-ok' } else { 'loading' })
    }
    if ($Luma.Mean -ge 15 -and $Luma.Mean -le 60 -and $Luma.SetupLine1 -ge 95 -and $Luma.SetupLine2 -ge 95) {
        $row = if ($Luma.ControlLabel -lt 200) { 0 } elseif ($Luma.ControlOriginal -lt 200) { 1 } else { 2 }
        return New-BootScreen 'game-setup' $row
    }
    if ($Luma.LoadGameHeader -ge 200 -and $Luma.LoadGameBack -ge 150 -and $Luma.LoadGameGap -lt 60) { return New-BootScreen 'load-game' }
    $logo = $Luma.LoadOk -ge 180 -and $Luma.BelowCopyright -lt 60 -and $Luma.Mean -le 40
    $lit = @($BootMenuRows.Keys | Where-Object { $Luma[$_] -ge 150 })
    $half = @($BootMenuRows.Keys | Where-Object { $Luma[$_] -ge 100 })
    if ($logo -and $lit.Count -eq 1 -and $half.Count -eq 1 -and $Luma.Copyright -lt 60) {
        $name, $row = $BootMenuRows[$lit[0]]
        return New-BootScreen $name $row
    }
    if ($logo -and $half.Count -eq 0 -and $Luma.Copyright -ge 140 -and $Luma.Copyright -le 215 -and $Luma.Quit -ge 80) {
        $row = if ($Luma.StartGame -ge 150) { 0 } elseif ($Luma.Quit -ge 150) { 1 } else { -1 }
        return New-BootScreen 'title' $row
    }
    New-BootScreen 'unknown'
}

function Resolve-BootKey {
    param([Parameter(Mandatory)]$Screen, [switch]$TankControls)
    switch ($Screen.Name) {
        { $_ -in 'notice', 'load-ok' } { return 'Enter' }
        'load-game' { return 'Esc' }
        'game-setup' {
            if (-not $TankControls -or $Screen.Row -eq 2) { return 'Enter' }
            return $(if ($Screen.Row -eq 0) { 'Down' } else { 'Right' })
        }
        { $BootWantedRow.ContainsKey($_) } {
            if ($Screen.Row -lt 0) { return $null }
            $want = $BootWantedRow[$Screen.Name]
            return $(if ($Screen.Row -eq $want) { 'Enter' } elseif ($Screen.Row -lt $want) { 'Down' } else { 'Up' })
        }
    }
    $null
}
