# In-game test harness for Resident Evil 0 HD (Steam app 339340).
#
# Lets an agent launch the game, drive it with keyboard input, capture the
# game window to PNG and read the loader's biorand.log without a human.
#
#   Import-Module ./tools/Re0Harness.psm1
#   $env:RE0_GAME_DIR = '<path to the Resident Evil 0 install>'
#   Start-Re0
#   Send-Re0Key Enter
#   Save-Re0Screenshot title
#   Get-Re0Log -Tail 20
#   Stop-Re0
#
# Configuration (parameters override environment variables):
#   RE0_GAME_DIR   game install folder (contains re0hd.exe)
#   RE0_SHOT_DIR   where screenshots go (default: ./shots)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$script:SteamAppId = 339340
$script:ProcessName = 're0hd'

if (-not ('Re0Harness.Native' -as [type])) {
    # System.Drawing lives in different assemblies depending on the .NET version.
    $refs = 'System.Drawing', 'System.Drawing.Primitives', 'System.Drawing.Common', 'System.Private.Windows.GdiPlus',
        'System.Private.Windows.Core' | Where-Object { try { [void][Reflection.Assembly]::Load($_); $true } catch { $false } }
    Add-Type -ReferencedAssemblies $refs -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;


namespace Re0Harness
{
    public static class Native
    {
        [StructLayout(LayoutKind.Sequential)]
        struct KEYBDINPUT { public ushort wVk; public ushort wScan; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
        [StructLayout(LayoutKind.Sequential)]
        struct MOUSEINPUT { public int dx; public int dy; public uint mouseData; public uint dwFlags; public uint time; public IntPtr dwExtraInfo; }
        [StructLayout(LayoutKind.Explicit)]
        struct INPUTUNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
        [StructLayout(LayoutKind.Sequential)]
        struct INPUT { public uint type; public INPUTUNION u; }
        [StructLayout(LayoutKind.Sequential)]
        public struct RECT { public int Left, Top, Right, Bottom; }
        [StructLayout(LayoutKind.Sequential)]
        struct POINT { public int X, Y; }

        const uint INPUT_KEYBOARD = 1;
        const uint KEYEVENTF_EXTENDEDKEY = 0x1;
        const uint KEYEVENTF_KEYUP = 0x2;
        const uint KEYEVENTF_SCANCODE = 0x8;

        [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint n, INPUT[] inputs, int size);
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hWnd);
        [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hWnd, int cmd);
        [DllImport("user32.dll")] static extern bool BringWindowToTop(IntPtr hWnd);
        [DllImport("user32.dll")] static extern bool IsIconic(IntPtr hWnd);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
        [DllImport("user32.dll")] static extern bool AttachThreadInput(uint a, uint b, bool attach);
        [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
        [DllImport("kernel32.dll")] static extern void Sleep(uint ms);
        [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hWnd, out RECT r);
        [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr hWnd, ref POINT p);
        [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
        [DllImport("user32.dll")] static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);

        static Native() { SetProcessDPIAware(); }

        public static bool IsForeground(IntPtr hWnd) { return GetForegroundWindow() == hWnd; }

        // Windows only lets the foreground process change the foreground window.
        // Tapping Alt and attaching to the foreground thread's input queue lifts that.
        public static bool Focus(IntPtr hWnd)
        {
            if (IsIconic(hWnd)) ShowWindow(hWnd, 9 /* SW_RESTORE */);
            if (GetForegroundWindow() == hWnd) return true;
            uint pid;
            uint fg = GetWindowThreadProcessId(GetForegroundWindow(), out pid);
            uint me = GetCurrentThreadId();
            keybd_event(0x12, 0, 0, UIntPtr.Zero);
            keybd_event(0x12, 0, KEYEVENTF_KEYUP, UIntPtr.Zero);
            bool attached = fg != me && AttachThreadInput(me, fg, true);
            BringWindowToTop(hWnd);
            SetForegroundWindow(hWnd);
            if (attached) AttachThreadInput(me, fg, false);
            Sleep(50);
            return GetForegroundWindow() == hWnd;
        }

        static INPUT Key(ushort scan, bool extended, bool up)
        {
            var i = new INPUT { type = INPUT_KEYBOARD };
            i.u.ki.wScan = scan;
            i.u.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0);
            return i;
        }

        // Sends hardware scan codes, which DirectInput reads (it ignores WM_KEYDOWN).
        public static void KeyDown(ushort scan, bool extended)
        {
            SendInput(1, new[] { Key(scan, extended, false) }, Marshal.SizeOf(typeof(INPUT)));
        }

        public static void KeyUp(ushort scan, bool extended)
        {
            SendInput(1, new[] { Key(scan, extended, true) }, Marshal.SizeOf(typeof(INPUT)));
        }

        public static RECT GetClientScreenRect(IntPtr hWnd)
        {
            RECT r;
            GetClientRect(hWnd, out r);
            var p = new POINT();
            ClientToScreen(hWnd, ref p);
            return new RECT { Left = p.X, Top = p.Y, Right = p.X + r.Right, Bottom = p.Y + r.Bottom };
        }

        // Copies the window's client area from the screen. Works for windowed and
        // borderless D3D9; exclusive fullscreen may come out black.
        public static Bitmap Capture(IntPtr hWnd)
        {
            var r = GetClientScreenRect(hWnd);
            int w = r.Right - r.Left, h = r.Bottom - r.Top;
            if (w <= 0 || h <= 0) throw new InvalidOperationException("Game window has an empty client area (minimised?)");
            var bmp = new Bitmap(w, h, PixelFormat.Format24bppRgb);
            using (var g = Graphics.FromImage(bmp))
                g.CopyFromScreen(r.Left, r.Top, 0, 0, new Size(w, h));
            return bmp;
        }

        // Mean luma (0-255) of a bitmap, sampled on a grid. Handy to detect black/fade screens.
        public static double MeanLuma(Bitmap bmp)
        {
            return MeanLuma(bmp, 0, 0, 1, 1);
        }

        // Brightest luma (0-255) in a region given as fractions (0-1). Highlighted menu text is
        // much brighter than the other rows, so this finds the selected row.
        public static double MaxLuma(Bitmap bmp, double fx0, double fy0, double fx1, double fy1)
        {
            int x0 = (int)(fx0 * bmp.Width), y0 = (int)(fy0 * bmp.Height);
            int x1 = Math.Min(bmp.Width, (int)(fx1 * bmp.Width)), y1 = Math.Min(bmp.Height, (int)(fy1 * bmp.Height));
            int step = Math.Max(1, bmp.Width / 1200);
            double best = 0;
            for (int y = y0; y < y1; y += step)
                for (int x = x0; x < x1; x += step)
                {
                    var c = bmp.GetPixel(x, y);
                    double l = 0.299 * c.R + 0.587 * c.G + 0.114 * c.B;
                    if (l > best) best = l;
                }
            return best;
        }

        // Mean luma of a region given as fractions (0-1) of the width and height.
        public static double MeanLuma(Bitmap bmp, double fx0, double fy0, double fx1, double fy1)
        {
            int x0 = (int)(fx0 * bmp.Width), y0 = (int)(fy0 * bmp.Height);
            int x1 = Math.Min(bmp.Width, (int)(fx1 * bmp.Width)), y1 = Math.Min(bmp.Height, (int)(fy1 * bmp.Height));
            double sum = 0; int n = 0;
            int step = Math.Max(1, Math.Min(x1 - x0, y1 - y0) / 64);
            for (int y = y0; y < y1; y += step)
                for (int x = x0; x < x1; x += step)
                {
                    var c = bmp.GetPixel(x, y);
                    sum += 0.299 * c.R + 0.587 * c.G + 0.114 * c.B;
                    n++;
                }
            return n == 0 ? 0 : sum / n;
        }
    }
}
'@
}

# DirectInput (set 1) scan codes. Extended keys have E0 prefixes.
$script:ScanCodes = @{
    Esc = 0x01; '1' = 0x02; '2' = 0x03; '3' = 0x04; '4' = 0x05; '5' = 0x06; '6' = 0x07; '7' = 0x08; '8' = 0x09; '9' = 0x0A; '0' = 0x0B
    Backspace = 0x0E; Tab = 0x0F
    Q = 0x10; W = 0x11; E = 0x12; R = 0x13; T = 0x14; Y = 0x15; U = 0x16; I = 0x17; O = 0x18; P = 0x19
    Enter = 0x1C; LCtrl = 0x1D
    A = 0x1E; S = 0x1F; D = 0x20; F = 0x21; G = 0x22; H = 0x23; J = 0x24; K = 0x25; L = 0x26
    LShift = 0x2A
    Z = 0x2C; X = 0x2D; C = 0x2E; V = 0x2F; B = 0x30; N = 0x31; M = 0x32
    RShift = 0x36; LAlt = 0x38; Space = 0x39
    F1 = 0x3B; F2 = 0x3C; F3 = 0x3D; F4 = 0x3E; F5 = 0x3F; F6 = 0x40; F7 = 0x41; F8 = 0x42; F9 = 0x43; F10 = 0x44
}
$script:ExtendedScanCodes = @{
    Up = 0x48; Left = 0x4B; Right = 0x4D; Down = 0x50
    Home = 0x47; End = 0x4F; PageUp = 0x49; PageDown = 0x51; Insert = 0x52; Delete = 0x53
    RCtrl = 0x1D; RAlt = 0x38; NumEnter = 0x1C
}

function Get-Re0GameDir {
    [CmdletBinding()]
    param([string]$GameDir)
    if (-not $GameDir) { $GameDir = $env:RE0_GAME_DIR }
    if (-not $GameDir) { throw 'Set RE0_GAME_DIR (or pass -GameDir) to the Resident Evil 0 install folder.' }
    if (-not (Test-Path -LiteralPath (Join-Path $GameDir 're0hd.exe'))) { throw "re0hd.exe not found in '$GameDir'." }
    (Resolve-Path -LiteralPath $GameDir).Path
}

function Get-Re0Process {
    Get-Process -Name $script:ProcessName -ErrorAction SilentlyContinue | Select-Object -First 1
}

function Get-Re0Window {
    $p = Get-Re0Process
    if (-not $p) { throw 'Game is not running.' }
    $p.Refresh()
    if ($p.MainWindowHandle -eq [IntPtr]::Zero) { throw 'Game has no main window yet.' }
    $p.MainWindowHandle
}

function Start-Re0 {
    <#
    .SYNOPSIS
    Launches the game through Steam and waits for its window. Refuses to start a second instance.

    .PARAMETER Warp
    <room>:<entry> (e.g. tr05:0). Writes <game>\biorand\debug.ini first, so the loader warps there
    once a new game reaches its first room. Other options already in debug.ini are kept. See Set-Re0Debug.
    #>
    [CmdletBinding()]
    param([int]$TimeoutSec = 120, [int]$SettleSec = 5, [string]$Warp)
    if (Get-Re0Process) { throw 'The game is already running. Stop-Re0 first.' }
    if ($Warp) {
        # Keep any other options already in debug.ini (Set-Re0Debug), replace only the warp line.
        $ini = Get-Re0DebugIniPath
        if (Test-Path -LiteralPath $ini) {
            $lines = @(Get-Content -LiteralPath $ini | Where-Object { $_ -notmatch '^\s*warp\s*=' }) + "warp=$Warp"
            Set-Content -LiteralPath $ini -Value $lines -Encoding ascii
        }
        else { [void](Set-Re0Debug -Warp $Warp) }
    }
    Start-Process "steam://rungameid/$script:SteamAppId"
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
        $p = Get-Re0Process
        if ($p) {
            $p.Refresh()
            if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
                Start-Sleep -Seconds $SettleSec
                Write-Verbose "re0hd pid $($p.Id), window 0x$($p.MainWindowHandle.ToString('X'))"
                return $p
            }
        }
    }
    throw "Game window did not appear within $TimeoutSec s."
}

function Get-Re0DebugIniPath {
    param([string]$GameDir)
    Join-Path (Get-Re0GameDir $GameDir) 'biorand\debug.ini'
}

function Set-Re0Debug {
    <#
    .SYNOPSIS
    Writes the loader's debug options to <game>\biorand\debug.ini (read when the game starts).

    .DESCRIPTION
    -Warp <room>:<entry> warps once a new game reaches its first room. -WarpList is cycled with F9.
    -Give <item id>[:<count>] puts items in Rebecca's bag in the first room. Needs the loader
    (dinput8.dll) in the game folder. Clear-Re0Debug removes the file again.
    #>
    [CmdletBinding()]
    param([string]$Warp, [string[]]$WarpList, [string[]]$Give, [int]$WarpDelayMs = 0, [string]$GameDir)
    $lines = @('# BioRand loader debug options (for tests; delete this file to turn them off)')
    if ($Warp) { $lines += "warp=$Warp" }
    if ($WarpList) { $lines += "warp_list=$($WarpList -join ',')" }
    foreach ($g in $Give) { $lines += "give=$g" }
    if ($WarpDelayMs -gt 0) { $lines += "warp_delay_ms=$WarpDelayMs" }
    $path = Get-Re0DebugIniPath $GameDir
    [void](New-Item -ItemType Directory -Force -Path (Split-Path $path))
    Set-Content -LiteralPath $path -Value $lines -Encoding ascii
    Write-Verbose "wrote $path"
    $path
}

function Clear-Re0Debug {
    <#
    .SYNOPSIS
    Deletes <game>\biorand\debug.ini, and the biorand folder if that leaves it empty.
    #>
    [CmdletBinding()]
    param([string]$GameDir)
    $path = Get-Re0DebugIniPath $GameDir
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
    $dir = Split-Path $path
    if ((Test-Path -LiteralPath $dir) -and -not (Get-ChildItem -LiteralPath $dir -Force)) { Remove-Item -LiteralPath $dir }
}

function Set-Re0Focus {
    [CmdletBinding()]
    param()
    $h = Get-Re0Window
    for ($i = 0; $i -lt 5; $i++) {
        if ([Re0Harness.Native]::Focus($h)) { return }
        Start-Sleep -Milliseconds 200
    }
    throw 'Could not bring the game window to the foreground.'
}

function Send-Re0Key {
    <#
    .SYNOPSIS
    Presses keys in the game with hardware scan codes (SendInput).
    .EXAMPLE
    Send-Re0Key Enter
    Send-Re0Key Down -Count 2 -DelayMs 300
    Send-Re0Key Up -HoldMs 2000   # walk forward for 2 s
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)][string[]]$Key,
        [int]$Count = 1,
        [int]$HoldMs = 100,
        [int]$DelayMs = 400
    )
    Set-Re0Focus
    for ($n = 0; $n -lt $Count; $n++) {
        foreach ($k in $Key) {
            $ext = $script:ExtendedScanCodes.ContainsKey($k)
            if ($ext) { $sc = $script:ExtendedScanCodes[$k] }
            elseif ($script:ScanCodes.ContainsKey($k)) { $sc = $script:ScanCodes[$k] }
            else { throw "Unknown key '$k'." }
            # Always release the key, even if the script is interrupted while holding it.
            [Re0Harness.Native]::KeyDown([uint16]$sc, $ext)
            try { Start-Sleep -Milliseconds $HoldMs }
            finally { [Re0Harness.Native]::KeyUp([uint16]$sc, $ext) }
            Start-Sleep -Milliseconds $DelayMs
        }
    }
}

function Get-Re0ShotDir {
    param([string]$OutDir)
    if (-not $OutDir) { $OutDir = $env:RE0_SHOT_DIR }
    if (-not $OutDir) { $OutDir = Join-Path (Get-Location) 'shots' }
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $OutDir
}

function Save-Re0Screenshot {
    <#
    .SYNOPSIS
    Captures the game window's client area to <OutDir>/<Name>.png and returns the path.
    The window must be visible (it is focused first).
    #>
    [CmdletBinding()]
    param(
        [Parameter(Position = 0)][string]$Name,
        [string]$OutDir,
        # Output scale, e.g. 0.5 for half size. Smaller images are cheaper for an agent to look at.
        [double]$Scale = 0.5
    )
    $dir = Get-Re0ShotDir $OutDir
    if (-not $Name) { $Name = Get-Date -Format 'yyyyMMdd-HHmmss-fff' }
    Set-Re0Focus
    Start-Sleep -Milliseconds 100
    $bmp = [Re0Harness.Native]::Capture((Get-Re0Window))
    try {
        if ($Scale -ne 1) {
            $w = [Math]::Max(1, [int]($bmp.Width * $Scale)); $h = [Math]::Max(1, [int]($bmp.Height * $Scale))
            $small = [System.Drawing.Bitmap]::new($bmp, $w, $h)
            $bmp.Dispose()
            $bmp = $small
        }
        $path = Join-Path $dir "$Name.png"
        $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
        $path
    }
    finally { $bmp.Dispose() }
}

function Get-Re0Brightness {
    <#
    .SYNOPSIS
    Mean luma (0-255) of the game window right now, or of a region of it. Below ~5 means a black or fading screen.
    .PARAMETER Region
    Optional x0, y0, x1, y1 as fractions (0-1) of the client area, e.g. 0.44, 0.76, 0.56, 0.81.
    #>
    param([double[]]$Region = @(0, 0, 1, 1))
    Set-Re0Focus
    $bmp = [Re0Harness.Native]::Capture((Get-Re0Window))
    try { [Re0Harness.Native]::MeanLuma($bmp, $Region[0], $Region[1], $Region[2], $Region[3]) } finally { $bmp.Dispose() }
}

function Get-Re0RowBrightness {
    <#
    .SYNOPSIS
    Returns the brightest luma in each region. Each region is x0, y0, x1, y1 as fractions (0-1)
    of the client area. With -Samples, takes that many frames ~100 ms apart and returns the
    per-region maximum (menu highlights in this game pulse, so one frame is not enough).
    #>
    param([Parameter(Mandatory)][object[]]$Rows, [int]$Samples = 1)
    Set-Re0Focus
    $h = Get-Re0Window
    $best = New-Object double[] $Rows.Count
    for ($s = 0; $s -lt $Samples; $s++) {
        if ($s -gt 0) { Start-Sleep -Milliseconds 100 }
        $bmp = [Re0Harness.Native]::Capture($h)
        try {
            for ($i = 0; $i -lt $Rows.Count; $i++) {
                $r = $Rows[$i]
                $v = [Re0Harness.Native]::MaxLuma($bmp, $r[0], $r[1], $r[2], $r[3])
                if ($v -gt $best[$i]) { $best[$i] = $v }
            }
        }
        finally { $bmp.Dispose() }
    }
    $best
}

function Get-Re0HighlightedRow {
    <#
    .SYNOPSIS
    Returns the index of the highlighted menu row, or -1 if no row stands out by at least -MinGap.
    #>
    param([Parameter(Mandatory)][object[]]$Rows, [double]$MinGap = 20, [int]$Samples = 1)
    $l = [double[]]@(Get-Re0RowBrightness $Rows -Samples $Samples)
    $sorted = @($l | Sort-Object -Descending)
    if ($sorted.Count -lt 2 -or ($sorted[0] - $sorted[1]) -lt $MinGap) { return -1 }
    [array]::IndexOf($l, $sorted[0])
}

function Wait-Re0Menu {
    <#
    .SYNOPSIS
    Waits until a menu with the given rows is shown (one row clearly highlighted twice in a row).
    #>
    param([Parameter(Mandatory)][object[]]$Rows, [double]$MinGap = 20, [int]$Samples = 1, [int]$TimeoutSec = 60)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $last = -1
    while ((Get-Date) -lt $deadline) {
        $i = Get-Re0HighlightedRow $Rows -MinGap $MinGap -Samples $Samples
        if ($i -ge 0 -and $i -eq $last) { return $i }
        $last = $i
        Start-Sleep -Milliseconds 300
    }
    throw "Menu did not appear within $TimeoutSec s."
}

function Select-Re0MenuRow {
    <#
    .SYNOPSIS
    Moves the menu cursor (Up/Down) until row -Index is highlighted.
    #>
    param([Parameter(Mandatory)][object[]]$Rows, [Parameter(Mandatory)][int]$Index, [double]$MinGap = 20, [int]$Samples = 1)
    for ($try = 0; $try -lt 2 * $Rows.Count + 2; $try++) {
        $cur = Get-Re0HighlightedRow $Rows -MinGap $MinGap -Samples $Samples
        Write-Verbose "menu row $cur (want $Index)"
        if ($cur -eq $Index) { return }
        if ($cur -lt 0) { Start-Sleep -Milliseconds 300; continue }
        Send-Re0Key ($(if ($cur -lt $Index) { 'Down' } else { 'Up' })) -DelayMs 300
    }
    throw "Could not select menu row $Index."
}

function Wait-Re0Brightness {
    <#
    .SYNOPSIS
    Waits until the screen is brighter (or, with -Dark, darker) than a threshold.
    #>
    [CmdletBinding()]
    param([double]$Threshold = 10, [switch]$Dark, [int]$TimeoutSec = 60)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $b = $null
    while ((Get-Date) -lt $deadline) {
        $b = Get-Re0Brightness
        if ($Dark) { if ($b -lt $Threshold) { return $b } }
        elseif ($b -gt $Threshold) { return $b }
        Start-Sleep -Milliseconds 250
    }
    throw "Brightness did not cross $Threshold within $TimeoutSec s (last $b)."
}

function Get-Re0LogPath {
    param([string]$GameDir)
    Join-Path (Get-Re0GameDir $GameDir) 'biorand.log'
}

function Get-Re0Log {
    <#
    .SYNOPSIS
    Returns the loader log (biorand.log in the game folder), optionally only the last N lines.
    #>
    [CmdletBinding()]
    param([int]$Tail = 0, [string]$GameDir)
    $path = Get-Re0LogPath $GameDir
    if (-not (Test-Path -LiteralPath $path)) { return @() }
    # The loader keeps the file open for writing; read with FileShare.ReadWrite.
    $fs = [System.IO.File]::Open($path, 'Open', 'Read', 'ReadWrite, Delete')
    try {
        $sr = [System.IO.StreamReader]::new($fs)
        $lines = $sr.ReadToEnd() -split "`r?`n" | Where-Object { $_ -ne '' }
    }
    finally { $fs.Dispose() }
    if ($Tail -gt 0) { $lines | Select-Object -Last $Tail } else { $lines }
}

function Wait-Re0Log {
    <#
    .SYNOPSIS
    Waits for a log line matching a regex and returns it.
    #>
    [CmdletBinding()]
    param([Parameter(Mandatory)][string]$Pattern, [int]$TimeoutSec = 60, [string]$GameDir)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $m = Get-Re0Log -GameDir $GameDir | Where-Object { $_ -match $Pattern } | Select-Object -First 1
        if ($m) { return $m }
        Start-Sleep -Milliseconds 500
    }
    throw "No log line matched '$Pattern' within $TimeoutSec s."
}

function Wait-Re0Room {
    <#
    .SYNOPSIS
    Waits until the loader logs that a room is playable ("room=<code>") and returns the room code.

    .PARAMETER Room
    Room code to wait for (e.g. tr05). Default: any room.

    .PARAMETER Skip
    Ignore the first N log lines (e.g. the count before an action), so an earlier visit does not match.
    #>
    [CmdletBinding()]
    param([string]$Room, [int]$Skip = 0, [int]$TimeoutSec = 60, [string]$GameDir)
    $pattern = if ($Room) { "\broom=$([regex]::Escape($Room))$" } else { '\broom=(\w+)$' }
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $m = Get-Re0Log -GameDir $GameDir | Select-Object -Skip $Skip | Where-Object { $_ -match '\broom=(\w+)$' -and $_ -match $pattern } |
            Select-Object -First 1
        if ($m) { return ([regex]::Match($m, '\broom=(\w+)$')).Groups[1].Value }
        Start-Sleep -Milliseconds 500
    }
    throw "No room=$Room line within $TimeoutSec s."
}

function Stop-Re0 {
    <#
    .SYNOPSIS
    Closes the game: asks the window to close, then kills the process if it is still running.
    #>
    [CmdletBinding()]
    param([int]$TimeoutSec = 15)
    $p = Get-Re0Process
    if (-not $p) { return }
    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        Write-Verbose 'Window close timed out; killing the process.'
        $p.Kill()
        [void]$p.WaitForExit(10000)
    }
}

Export-ModuleMember -Function Get-Re0GameDir, Get-Re0Process, Get-Re0Window, Start-Re0, Set-Re0Focus, Send-Re0Key,
    Save-Re0Screenshot, Get-Re0Brightness, Wait-Re0Brightness, Get-Re0RowBrightness, Get-Re0HighlightedRow,
    Wait-Re0Menu, Select-Re0MenuRow, Get-Re0LogPath, Get-Re0Log, Wait-Re0Log, Wait-Re0Room, Stop-Re0,
    Get-Re0DebugIniPath, Set-Re0Debug, Clear-Re0Debug
