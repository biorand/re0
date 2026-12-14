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
#   RE0_LAUNCHER   optional exe that starts the game instead of steam:// (no Steam client)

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
    Launches the game through Steam (or $env:RE0_LAUNCHER) and waits for its window. Refuses to
    start a second instance.

    .PARAMETER Warp
    <room>:<entry> (e.g. tr05:0). Writes <game>\biorand-debug.ini first, so the loader warps there
    once a new game reaches its first room. Other options already in the file are kept. See Set-Re0Debug.
    #>
    [CmdletBinding()]
    param([int]$TimeoutSec = 120, [int]$SettleSec = 5, [string]$Warp)
    if (Get-Re0Process) { throw 'The game is already running. Stop-Re0 first.' }
    if ($Warp) {
        # Keep any other options already in biorand-debug.ini (Set-Re0Debug), replace only the warp line.
        $ini = Get-Re0DebugIniPath
        if (Test-Path -LiteralPath $ini) {
            $lines = @(Get-Content -LiteralPath $ini | Where-Object { $_ -notmatch '^\s*warp\s*=' }) + "warp=$Warp"
            Set-Content -LiteralPath $ini -Value $lines -Encoding ascii
        }
        else { [void](Set-Re0Debug -Warp $Warp) }
    }
    # RE0_LAUNCHER: an exe that starts the game without the Steam client, e.g. gbe_fork's
    # steamclient_loader_x86.exe (wiki: Workflow, "Without the Steam client"). Default: Steam.
    if ($env:RE0_LAUNCHER) {
        Start-Process -FilePath $env:RE0_LAUNCHER -WorkingDirectory (Split-Path -Parent $env:RE0_LAUNCHER)
    }
    else { Start-Process "steam://rungameid/$script:SteamAppId" }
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
    Join-Path (Get-Re0GameDir $GameDir) 'biorand-debug.ini'
}

function Set-Re0Debug {
    <#
    .SYNOPSIS
    Writes the loader's debug options to <game>\biorand-debug.ini (read when the game starts).

    .DESCRIPTION
    -Warp <room>:<entry> warps once a new game reaches its first room. -WarpList is cycled with F9.
    -Give <item id>[:<count>] puts items in Rebecca's bag in the first room (two-slot items too).
    -BoxItems <item id>[:<count>],... fills the item box in the first room (seeds with a box). -Bot enables the
    named-pipe bot channel (bot=1; off by default). -BotSpeed sets bot_speed (1 or float multiplier).
    Needs the loader (dinput8.dll) in the game folder. Clear-Re0Debug removes the file again.
    #>
    [CmdletBinding()]
    param(
        [string]$Warp,
        [string[]]$WarpList,
        [string[]]$Give,
        [string[]]$BoxItems,
        [int]$WarpDelayMs = 0,
        [switch]$Bot,
        [string]$BotSpeed,
        [string]$GameDir
    )
    $lines = @('# BioRand loader debug options (for tests; delete this file to turn them off)')
    if ($Warp) { $lines += "warp=$Warp" }
    if ($WarpList) { $lines += "warp_list=$($WarpList -join ',')" }
    foreach ($g in $Give) { $lines += "give=$g" }
    if ($BoxItems) { $lines += "box_items=$($BoxItems -join ',')" }
    if ($WarpDelayMs -gt 0) { $lines += "warp_delay_ms=$WarpDelayMs" }
    if ($Bot) { $lines += 'bot=1' }
    if ($BotSpeed) { $lines += "bot_speed=$BotSpeed" }
    $path = Get-Re0DebugIniPath $GameDir
    Set-Content -LiteralPath $path -Value $lines -Encoding ascii
    Write-Verbose "wrote $path"
    $path
}

function Clear-Re0Debug {
    <#
    .SYNOPSIS
    Deletes <game>\biorand-debug.ini.
    #>
    [CmdletBinding()]
    param([string]$GameDir)
    $path = Get-Re0DebugIniPath $GameDir
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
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
    Disconnect-Re0Bot
    $p = Get-Re0Process
    if (-not $p) { return }
    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        Write-Verbose 'Window close timed out; killing the process.'
        $p.Kill()
        [void]$p.WaitForExit(10000)
    }
}

# --- Loader bot named-pipe client (requires biorand-debug.ini bot=1) ------------------------------------

if (-not ('Re0Harness.BotPipe' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.IO.Pipes;
using System.Threading;

namespace Re0Harness
{
    public static class BotPipe
    {
        public const string PipeName = "biorand-re0-bot";
        public const uint Magic = 0x544F4252u;
        public const ushort Version = 1;
        public const int SnapshotSize = 3584; // 3564 before TitleInfo (#171); see $script:BotLegacySnapshotSize
        public const int AckSize = 80;

        private static readonly object _sync = new object();
        private static NamedPipeClientStream _session;
        private static uint _seq = 1;

        public static bool IsConnected
        {
            get
            {
                lock (_sync)
                    return _session != null && _session.IsConnected;
            }
        }

        public static void Connect(int timeoutMs)
        {
            lock (_sync)
            {
                if (_session != null)
                {
                    if (_session.IsConnected)
                        return;
                    _session.Dispose();
                    _session = null;
                }
                var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut);
                try
                {
                    pipe.Connect(timeoutMs);
                    _session = pipe;
                }
                catch
                {
                    pipe.Dispose();
                    throw;
                }
            }
        }

        public static void Disconnect()
        {
            lock (_sync)
            {
                if (_session != null)
                {
                    _session.Dispose();
                    _session = null;
                }
            }
        }

        public static byte[] Request(ushort msgType, byte[] payload, int timeoutMs, out ushort replyType, int holdMs)
        {
            lock (_sync)
            {
                if (_session != null && _session.IsConnected)
                {
                    try
                    {
                        byte[] reply = Exchange(_session, msgType, payload, out replyType);
                        if (holdMs > 0)
                            Thread.Sleep(holdMs);
                        return reply;
                    }
                    catch
                    {
                        _session.Dispose();
                        _session = null;
                        throw;
                    }
                }
            }

            using (var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut))
            {
                pipe.Connect(timeoutMs);
                byte[] reply = Exchange(pipe, msgType, payload, out replyType);
                if (holdMs > 0)
                    Thread.Sleep(holdMs);
                return reply;
            }
        }

        private static byte[] Exchange(NamedPipeClientStream pipe, ushort msgType, byte[] payload, out ushort replyType)
        {
            uint payloadLen = payload == null ? 0u : (uint)payload.Length;
            uint seq = _seq++;
            var hdr = new byte[16];
            Buffer.BlockCopy(BitConverter.GetBytes(Magic), 0, hdr, 0, 4);
            Buffer.BlockCopy(BitConverter.GetBytes(Version), 0, hdr, 4, 2);
            Buffer.BlockCopy(BitConverter.GetBytes(msgType), 0, hdr, 6, 2);
            Buffer.BlockCopy(BitConverter.GetBytes(seq), 0, hdr, 8, 4);
            Buffer.BlockCopy(BitConverter.GetBytes(payloadLen), 0, hdr, 12, 4);
            pipe.Write(hdr, 0, hdr.Length);
            if (payloadLen > 0)
                pipe.Write(payload, 0, payload.Length);
            pipe.Flush();

            var rh = ReadExact(pipe, 16);
            uint rMagic = BitConverter.ToUInt32(rh, 0);
            ushort rVer = BitConverter.ToUInt16(rh, 4);
            replyType = BitConverter.ToUInt16(rh, 6);
            uint rSize = BitConverter.ToUInt32(rh, 12);
            if (rMagic != Magic || rVer != Version)
                throw new InvalidDataException("Invalid bot reply header.");
            if (rSize > 1048576)
                throw new InvalidDataException("Bot reply payload too large.");
            return rSize > 0 ? ReadExact(pipe, (int)rSize) : new byte[0];
        }

        private static byte[] ReadExact(Stream stream, int count)
        {
            var buf = new byte[count];
            int offset = 0;
            while (offset < count)
            {
                int n = stream.Read(buf, offset, count - offset);
                if (n <= 0)
                    throw new EndOfStreamException("Bot pipe closed.");
                offset += n;
            }
            return buf;
        }
    }
}
'@
}

function Connect-Re0Bot {
    <#
    .SYNOPSIS
    Opens a persistent session to \\.\pipe\biorand-re0-bot reused by Get-Re0Snapshot, Send-Re0Input, and Send-Re0DebugAction.
    .DESCRIPTION
    Because the loader clears injected bot input on pipe disconnect as an anti-stick safeguard,
    keep a session open with Connect-Re0Bot (or pass Send-Re0Input -HoldMs) when holding inputs across frames.
    #>
    [CmdletBinding()]
    param([int]$TimeoutMs = 5000)
    [Re0Harness.BotPipe]::Connect($TimeoutMs)
}

function Disconnect-Re0Bot {
    <#
    .SYNOPSIS
    Closes the persistent \\.\pipe\biorand-re0-bot session (which clears any active injected input on the server).
    #>
    [CmdletBinding()]
    param()
    [Re0Harness.BotPipe]::Disconnect()
}

$script:BotDikMap = @{
    'Escape' = 0x01; 'Esc' = 0x01
    '1' = 0x02; '2' = 0x03; '3' = 0x04; '4' = 0x05; '5' = 0x06
    'Tab' = 0x0F
    'Q' = 0x10; 'W' = 0x11; 'E' = 0x12; 'R' = 0x13; 'I' = 0x17
    'Return' = 0x1C; 'Enter' = 0x1C
    'Ctrl' = 0x1D; 'LControl' = 0x1D; 'Control' = 0x1D
    'A' = 0x1E; 'S' = 0x1F; 'D' = 0x20; 'F' = 0x21
    'Shift' = 0x2A; 'LShift' = 0x2A
    'Z' = 0x2C; 'X' = 0x2D; 'C' = 0x2E; 'V' = 0x2F; 'M' = 0x32
    'RShift' = 0x36; 'Space' = 0x39
    'Up' = 0xC8; 'Left' = 0xCB; 'Right' = 0xCD; 'Down' = 0xD0
}

# Snapshot fields are only appended. Loaders before #171 send 3564 bytes and no TitleInfo.
$script:BotLegacySnapshotSize = 3564
$script:BotTitleOffset = 3564
$script:BotTitleSize = 20
$script:BotTitleScreens = @('None', 'Unknown', 'Intro', 'PressStart', 'Notice', 'LoadDialog', 'MainMenu',
    'Difficulty', 'GameSetup', 'LoadGame', 'Options', 'Extras', 'Exit', 'Starting')
$script:BotNewGameResults = @('None', 'Queued', 'Started', 'DryRunOk', 'Failed')
$script:BotGameAreas = @('Unknown', 'Startup', 'Logo', 'Title', 'InGameStart', 'Game', 'Result', 'Credit',
    'StaffRoll', 'LeechHunterStartup', 'LeechHunterTitle')

function ConvertFrom-Re0Ack {
    <#
    .SYNOPSIS
    Decodes an ack reply. Throws on an error status unless -NoThrow (then the caller checks .Status:
    -1 InvalidRequest, -2 QueueFull, -3 NotReady, -4 Rejected, -5 InternalError).
    #>
    param([ushort]$ReplyType, [byte[]]$Bytes, [switch]$NoThrow)
    if ($Bytes.Length -ne [Re0Harness.BotPipe]::AckSize) {
        throw "Unexpected bot ack payload length: $($Bytes.Length)"
    }
    $status = [BitConverter]::ToInt32($Bytes, 0)
    $frame = [BitConverter]::ToUInt32($Bytes, 4)
    $actionId = [BitConverter]::ToUInt32($Bytes, 8)
    $rawMsg = $Bytes[16..79]
    $nul = [Array]::IndexOf($rawMsg, [byte]0)
    $msgLen = if ($nul -lt 0) { 64 } else { $nul }
    $msg = [System.Text.Encoding]::UTF8.GetString($rawMsg, 0, $msgLen)
    if (($ReplyType -eq 0x80FF -or $status -lt 0) -and -not $NoThrow) {
        throw "Bot error (status=$status): $msg"
    }
    [pscustomobject]@{
        Status = $status
        FrameNumber = $frame
        ActionId = $actionId
        Message = $msg
    }
}

function ConvertFrom-Re0Snapshot {
    param([byte[]]$Bytes)
    if ($Bytes.Length -lt $script:BotLegacySnapshotSize) {
        throw "Unexpected snapshot payload length: $($Bytes.Length)"
    }
    $readAscii = {
        param([int]$off, [int]$cap)
        $slice = $Bytes[$off..($off + $cap - 1)]
        $nul = [Array]::IndexOf($slice, [byte]0)
        $len = if ($nul -lt 0) { $cap } else { $nul }
        [System.Text.Encoding]::UTF8.GetString($slice, 0, $len)
    }
    $readUnit = {
        param([int]$off)
        [pscustomobject]@{
            Present = $Bytes[$off] -ne 0
            Controlled = $Bytes[$off + 1] -ne 0
            Poisoned = $Bytes[$off + 2] -ne 0
            Dying = $Bytes[$off + 3] -ne 0
            CharId = [BitConverter]::ToInt32($Bytes, $off + 4)
            Hp = [BitConverter]::ToInt32($Bytes, $off + 8)
            MaxHp = [BitConverter]::ToInt32($Bytes, $off + 12)
            ArrangeSlot = [BitConverter]::ToInt32($Bytes, $off + 16)
            UnitFlags = [BitConverter]::ToUInt32($Bytes, $off + 20)
            PosX = [BitConverter]::ToSingle($Bytes, $off + 24)
            PosY = [BitConverter]::ToSingle($Bytes, $off + 28)
            PosZ = [BitConverter]::ToSingle($Bytes, $off + 32)
            Yaw = [BitConverter]::ToSingle($Bytes, $off + 36)
            RoomId = [BitConverter]::ToInt32($Bytes, $off + 40)
            CameraCut = [BitConverter]::ToInt32($Bytes, $off + 44)
            StatusMask = [BitConverter]::ToUInt32($Bytes, $off + 48)
        }
    }
    $readBag = {
        param([int]$off)
        $slots = for ($i = 0; $i -lt 6; $i++) {
            $so = $off + 4 + ($i * 8)
            [pscustomobject]@{
                ItemId = [BitConverter]::ToInt32($Bytes, $so)
                Count = [BitConverter]::ToInt32($Bytes, $so + 4)
            }
        }
        [pscustomobject]@{
            OwnerCharId = [BitConverter]::ToInt32($Bytes, $off)
            Slots = $slots
            PersonalId = [BitConverter]::ToInt32($Bytes, $off + 52)
            PersonalCount = [BitConverter]::ToInt32($Bytes, $off + 56)
            EquippedSlot = [BitConverter]::ToInt32($Bytes, $off + 60)
            Valid = ([BitConverter]::ToUInt32($Bytes, $off + 64)) -ne 0
        }
    }

    $flagWords = [uint32[]]::new(71)
    for ($i = 0; $i -lt 71; $i++) {
        $flagWords[$i] = [BitConverter]::ToUInt32($Bytes, 400 + ($i * 4))
    }
    $charaCount = [Math]::Min([BitConverter]::ToUInt32($Bytes, 64), 48u)
    $charas = for ($i = 0; $i -lt $charaCount; $i++) {
        $co = 684 + ($i * 36)
        [pscustomobject]@{
            SlotIndex = [BitConverter]::ToInt16($Bytes, $co)
            Valid = $Bytes[$co + 2] -ne 0
            IsPlayer = $Bytes[$co + 3] -ne 0
            CharId = [BitConverter]::ToInt32($Bytes, $co + 4)
            State = [BitConverter]::ToInt32($Bytes, $co + 8)
            Hp = [BitConverter]::ToInt32($Bytes, $co + 12)
            PosX = [BitConverter]::ToSingle($Bytes, $co + 16)
            PosY = [BitConverter]::ToSingle($Bytes, $co + 20)
            PosZ = [BitConverter]::ToSingle($Bytes, $co + 24)
            Yaw = [BitConverter]::ToSingle($Bytes, $co + 28)
            Flags = [BitConverter]::ToUInt32($Bytes, $co + 32)
        }
    }
    $pickupCount = [Math]::Min([BitConverter]::ToUInt32($Bytes, 68), 32u)
    $pickups = for ($i = 0; $i -lt $pickupCount; $i++) {
        $po = 2412 + ($i * 36)
        [pscustomobject]@{
            SlotIndex = [BitConverter]::ToInt16($Bytes, $po)
            Valid = $Bytes[$po + 2] -ne 0
            HasWorldPos = $Bytes[$po + 3] -ne 0
            ItemId = [BitConverter]::ToInt32($Bytes, $po + 4)
            Amount = [BitConverter]::ToInt32($Bytes, $po + 8)
            RoomId = [BitConverter]::ToInt32($Bytes, $po + 12)
            CameraCut = [BitConverter]::ToInt32($Bytes, $po + 16)
            PutFlags = [BitConverter]::ToUInt32($Bytes, $po + 20)
            PosX = [BitConverter]::ToSingle($Bytes, $po + 24)
            PosY = [BitConverter]::ToSingle($Bytes, $po + 28)
            PosZ = [BitConverter]::ToSingle($Bytes, $po + 32)
        }
    }

    $uiOff = 336
    $ui = [pscustomobject]@{
        SubMenuMode = [BitConverter]::ToInt32($Bytes, $uiOff)
        MessagePhase = [BitConverter]::ToInt32($Bytes, $uiOff + 4)
        MessageGroup = [BitConverter]::ToInt32($Bytes, $uiOff + 8)
        MessageId = [BitConverter]::ToInt32($Bytes, $uiOff + 12)
        ChoiceType = [BitConverter]::ToInt32($Bytes, $uiOff + 16)
        ChoiceCount = [BitConverter]::ToInt32($Bytes, $uiOff + 20)
        ChoiceCursor = [BitConverter]::ToInt32($Bytes, $uiOff + 24)
        InventoryCursor = [BitConverter]::ToInt32($Bytes, $uiOff + 28)
        PartnerCursor = [BitConverter]::ToInt32($Bytes, $uiOff + 32)
        SaveOp = [BitConverter]::ToInt32($Bytes, $uiOff + 36)
        SaveSlot = [BitConverter]::ToInt32($Bytes, $uiOff + 40)
        FadeColor = [BitConverter]::ToUInt32($Bytes, $uiOff + 44)
        MessageVisible = $Bytes[$uiOff + 48] -ne 0
        RequestChoice = $Bytes[$uiOff + 49] -ne 0
        OnPersonal = $Bytes[$uiOff + 50] -ne 0
        PartnerOnPersonal = $Bytes[$uiOff + 51] -ne 0
        InventoryOpen = $Bytes[$uiOff + 52] -ne 0
        MapOpen = $Bytes[$uiOff + 53] -ne 0
        FileOpen = $Bytes[$uiOff + 54] -ne 0
        PauseOpen = $Bytes[$uiOff + 55] -ne 0
        SaveBusy = $Bytes[$uiOff + 56] -ne 0
        DoorActive = $Bytes[$uiOff + 57] -ne 0
        MovieActive = $Bytes[$uiOff + 58] -ne 0
        EventActive = $Bytes[$uiOff + 59] -ne 0
        EventSkippable = $Bytes[$uiOff + 60] -ne 0
        DeadActive = $Bytes[$uiOff + 61] -ne 0
        FadeDone = $Bytes[$uiOff + 62] -ne 0
    }

    # TitleInfo (#171). Older loaders: Screen 'None', State -1, no NewGame support.
    $title = [pscustomobject]@{ Present = $false; Screen = 'None'; ScreenId = 0; State = -1; Cursor = -1; Difficulty = -1; NewGameResult = 'None' }
    if ($Bytes.Length -ge $script:BotTitleOffset + $script:BotTitleSize) {
        $t = $script:BotTitleOffset
        $screenId = [BitConverter]::ToInt32($Bytes, $t)
        $resultId = [int]$Bytes[$t + 16]
        $title = [pscustomobject]@{
            Present = $true
            Screen = if ($screenId -ge 0 -and $screenId -lt $script:BotTitleScreens.Count) { $script:BotTitleScreens[$screenId] } else { "$screenId" }
            ScreenId = $screenId
            State = [BitConverter]::ToInt32($Bytes, $t + 4)
            Cursor = [BitConverter]::ToInt32($Bytes, $t + 8)
            Difficulty = [BitConverter]::ToInt32($Bytes, $t + 12)
            NewGameResult = if ($resultId -lt $script:BotNewGameResults.Count) { $script:BotNewGameResults[$resultId] } else { "$resultId" }
        }
    }

    [pscustomobject]@{
        Version = [BitConverter]::ToUInt32($Bytes, 0)
        FrameNumber = [BitConverter]::ToUInt32($Bytes, 4)
        TickMs = [BitConverter]::ToUInt32($Bytes, 8)
        SnapshotFlags = [BitConverter]::ToUInt32($Bytes, 12)
        GameArea = [BitConverter]::ToInt32($Bytes, 16)
        GamePhase = [BitConverter]::ToInt32($Bytes, 20)
        RoomPhaseState = [BitConverter]::ToInt32($Bytes, 24)
        PendingPhase = [BitConverter]::ToInt32($Bytes, 28)
        StageIndex = [BitConverter]::ToInt32($Bytes, 32)
        RoomId = [BitConverter]::ToInt32($Bytes, 36)
        LoadedRoomId = [BitConverter]::ToInt32($Bytes, 40)
        EntryIndex = [BitConverter]::ToInt32($Bytes, 44)
        CameraCut = [BitConverter]::ToInt32($Bytes, 48)
        ControlledChar = [BitConverter]::ToInt32($Bytes, 52)
        TeamMode = [BitConverter]::ToInt32($Bytes, 56)
        SpeedMultiplier = [BitConverter]::ToSingle($Bytes, 60)
        CharaCount = [BitConverter]::ToUInt32($Bytes, 64)
        PickupCount = [BitConverter]::ToUInt32($Bytes, 68)
        InputTtlRemaining = [BitConverter]::ToUInt32($Bytes, 72)
        BaseRoomId = [BitConverter]::ToInt32($Bytes, 76)
        SceneCode = (& $readAscii 80 8)
        Rebecca = (& $readUnit 88)
        Billy = (& $readUnit 144)
        RebeccaBag = (& $readBag 200)
        BillyBag = (& $readBag 268)
        Ui = $ui
        FlagWords = $flagWords
        Charas = @($charas)
        Pickups = @($pickups)
        Title = $title
    }
}

function Format-Re0Snapshot {
    <#
    .SYNOPSIS
    One line with the fields a boot or a hang is diagnosed from: area, phase, room, flags, title state, UI.
    #>
    param([Parameter(Mandatory)]$Snapshot)
    $s = $Snapshot
    $area = if ($s.GameArea -ge 0 -and $s.GameArea -lt $script:BotGameAreas.Count) { $script:BotGameAreas[$s.GameArea] } else { "$($s.GameArea)" }
    $flags = @(
        if ($s.SnapshotFlags -band 0x10) { 'playable' }
        if ($s.SnapshotFlags -band 0x20) { 'loading' }
        if ($s.SnapshotFlags -band 0x40) { 'paused' }
        if ($s.SnapshotFlags -band 0x80) { 'input' }
    ) -join ','
    $t = $s.Title
    $ui = $s.Ui
    "frame=$($s.FrameNumber) area=$area phase=$($s.GamePhase) pending=$($s.PendingPhase) room=$($s.SceneCode) flags=[$flags] " +
    "title=$($t.Screen)/0x$('{0:X}' -f $t.State) cursor=$($t.Cursor) difficulty=$($t.Difficulty) newGame=$($t.NewGameResult) " +
    "movie=$([int]$ui.MovieActive) event=$([int]$ui.EventActive)/$([int]$ui.EventSkippable) message=$($ui.MessagePhase)"
}

function Get-Re0TitleBootStep {
    <#
    .SYNOPSIS
    What a boot does next on this snapshot, from the title state (wiki Bot-Channel, title state table):
    SkipMovie, Enter, Up, Wait, NewGame or Fail. Never Enter on Quit, a Yes/No or an error dialog,
    and never Esc on a menu.

    .OUTPUTS
    [pscustomobject] @{ Step; Reason }
    #>
    param(
        [Parameter(Mandatory)]$Snapshot,
        # How long the title has been in this state (the caller tracks it); only 0x1F uses it.
        [int]$StateAgeMs = 0
    )
    $t = $Snapshot.Title
    $step = { param($s, $r) [pscustomobject]@{ Step = $s; Reason = $r } }
    switch ($Snapshot.GameArea) {
        2 { return & $step 'SkipMovie' 'logos' }                          # Logo
        3 { }                                                              # Title: below
        { $_ -in 4, 5 } { return & $step 'Fail' 'the game area is already in game' }
        default { return & $step 'Wait' "area $($Snapshot.GameArea)" }  # Startup, Unknown
    }
    if (-not $t.Present) { return & $step 'Fail' 'the loader sends no TitleInfo (built before #171)' }
    $state = $t.State
    if ($state -eq 0x20 -or $state -eq 0x22) { return & $step 'NewGame' "title state 0x$('{0:X}' -f $state)" }
    switch ($t.Screen) {
        'None' { return & $step 'Wait' 'no title GUI yet' }
        'Intro' { return & $step 'SkipMovie' 'title movie' }
        'PressStart' {
            if ($state -ne 0x07) { return & $step 'Wait' 'title fading in' }
            if ($t.Cursor -eq 0) { return & $step 'Enter' 'Start Game' }
            if ($t.Cursor -eq 1) { return & $step 'Up' 'Quit is highlighted' }
            return & $step 'Wait' 'Start Game / Quit cursor unknown'
        }
        # 0x08..0x10: after Start Game and the save notice (OK only). 0x11/0x12: wait.
        'Notice' {
            if ($state -le 0x10) { return & $step 'Enter' 'save notice' }
            return & $step 'Wait' "notice state 0x$('{0:X}' -f $state)"
        }
        # 0x13/0x14 read the file (op 6), 0x19/0x1A read slot data (op 5): wait. The rest are no-save-data,
        # error and Yes/No dialogs: a person has to decide.
        'LoadDialog' {
            if ($state -in 0x13, 0x14, 0x19, 0x1A) { return & $step 'Wait' 'reading the save file' }
            return & $step 'Fail' "save-data dialog (title state 0x$('{0:X}' -f $state)): start the game once by hand"
        }
        # 0x1F: main menu opening with the "Load successful" dialog (OK only), which waits for the player.
        # Coming back to the title from a menu passes through 0x1F for one frame with no dialog open, and
        # an Enter there confirms whatever the cursor is on: press only after 0x1F has lasted 1 s.
        # 0x20 handled above.
        'MainMenu' {
            if ($StateAgeMs -lt 1000) { return & $step 'Wait' 'title state 0x1F is younger than 1 s (a Load successful dialog stays open; a menu return does not)' }
            return & $step 'Enter' 'Load successful'
        }
        'Difficulty' { return & $step 'Wait' 'difficulty menu opening' }
        'Unknown' { return & $step 'Wait' "unclassified title state 0x$('{0:X}' -f $state)" }
        default { return & $step 'Fail' "unexpected title screen $($t.Screen) (state 0x$('{0:X}' -f $state))" }
    }
}

function Wait-Re0Snapshot {
    <#
    .SYNOPSIS
    Polls snapshots until -Until returns true for one, and returns that snapshot. -Every runs on each
    snapshot that does not match (for example to send SkipMovie). On timeout it throws with the last
    snapshot (Format-Re0Snapshot) and the last loader log lines, so a hang is diagnosable from the error.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][scriptblock]$Until,
        [scriptblock]$Every,
        [int]$TimeoutSec = 60,
        [int]$PollMs = 100
    )
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $last = $null
    while ((Get-Date) -lt $deadline) {
        $last = Get-Re0Snapshot
        if (& $Until $last) { return $last }
        if ($Every) { & $Every $last }
        Start-Sleep -Milliseconds $PollMs
    }
    $dump = if ($last) { Format-Re0Snapshot $last } else { 'no snapshot' }
    $log = @(Get-Re0Log -Tail 8) -join "`n    "
    throw "Timed out after $TimeoutSec s waiting for: $Name`n  last snapshot: $dump`n  loader log:`n    $log"
}

function Set-Re0DebugOption {
    <#
    .SYNOPSIS
    Sets one key=value line in <game>\biorand-debug.ini and keeps every other line (Set-Re0Debug
    rewrites the whole file). Creates the file if needed. Returns $true if the file was created.
    #>
    [CmdletBinding()]
    param([Parameter(Mandatory)][string]$Name, [Parameter(Mandatory)][string]$Value, [string]$GameDir)
    $ini = Get-Re0DebugIniPath $GameDir
    $created = -not (Test-Path -LiteralPath $ini)
    $lines = if ($created) { @('# BioRand loader debug options (for tests; delete this file to turn them off)') }
    else { @(Get-Content -LiteralPath $ini | Where-Object { $_ -notmatch "^\s*$([regex]::Escape($Name))\s*=" }) }
    Set-Content -LiteralPath $ini -Value (@($lines) + "$Name=$Value") -Encoding ascii
    $created
}

function Get-Re0Snapshot {
    <#
    .SYNOPSIS
    Reads the current frame snapshot from \\.\pipe\biorand-re0-bot, or waits for a newer frame.
    #>
    [CmdletBinding()]
    param(
        [uint32]$AfterFrame = 0,
        [int]$TimeoutMs = 2000
    )
    [ushort]$rt = 0
    if ($AfterFrame -gt 0) {
        $req = [byte[]]::new(8)
        [Buffer]::BlockCopy([BitConverter]::GetBytes($AfterFrame), 0, $req, 0, 4)
        [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]$TimeoutMs), 0, $req, 4, 4)
        $bytes = [Re0Harness.BotPipe]::Request(3, $req, $TimeoutMs + 1000, [ref]$rt, 0)
        if ($rt -ne 0x8002) {
            [void](ConvertFrom-Re0Ack -ReplyType $rt -Bytes $bytes)
            return $null
        }
        return ConvertFrom-Re0Snapshot -Bytes $bytes
    }
    $bytes = [Re0Harness.BotPipe]::Request(2, $null, $TimeoutMs, [ref]$rt, 0)
    ConvertFrom-Re0Snapshot -Bytes $bytes
}

function Send-Re0Input {
    <#
    .SYNOPSIS
    Sends virtual DirectInput keyboard and/or XInput controller state to \\.\pipe\biorand-re0-bot.
    .DESCRIPTION
    Because the server clears injected inputs immediately on pipe disconnect as an anti-stick guarantee,
    call Connect-Re0Bot first for a persistent session or pass -HoldMs to keep the pipe open for that duration.
    Keyboard input (-Keys) is the primary recommended path; virtual XInput pad 0 also attaches when BotInput Pad flags are sent.
    #>
    [CmdletBinding()]
    param(
        [string[]]$Keys,
        [uint16]$PadButtons = 0,
        [byte]$LeftTrigger = 0,
        [byte]$RightTrigger = 0,
        [int16]$ThumbLX = 0,
        [int16]$ThumbLY = 0,
        [int16]$ThumbRX = 0,
        [int16]$ThumbRY = 0,
        [int]$TtlFrames = 4,
        [int]$HoldMs = 0,
        [switch]$UsePad,
        [switch]$SuppressHuman,
        [switch]$Clear,
        [int]$TimeoutMs = 2000
    )
    [ushort]$rt = 0
    if ($Clear) {
        $bytes = [Re0Harness.BotPipe]::Request(5, $null, $TimeoutMs, [ref]$rt, 0)
        return ConvertFrom-Re0Ack -ReplyType $rt -Bytes $bytes
    }
    if ($HoldMs -le 0 -and -not [Re0Harness.BotPipe]::IsConnected) {
        Write-Warning 'No persistent bot session is open (call Connect-Re0Bot first or pass -HoldMs): input will clear immediately when this transient pipe connection closes.'
    }
    if ($HoldMs -gt 0 -and -not $PSBoundParameters.ContainsKey('TtlFrames')) {
        $TtlFrames = [Math]::Min(300, [Math]::Max(4, [int][Math]::Ceiling($HoldMs * 60.0 / 1000.0) + 4))
    }
    $cmd = [byte[]]::new(280)
    [uint32]$flags = 0
    if ($Keys -and $Keys.Count -gt 0) { $flags = $flags -bor 1 }
    if ($UsePad -or $PadButtons -ne 0 -or $LeftTrigger -ne 0 -or $RightTrigger -ne 0 -or
        $ThumbLX -ne 0 -or $ThumbLY -ne 0 -or $ThumbRX -ne 0 -or $ThumbRY -ne 0) {
        $flags = $flags -bor 2
    }
    if ($SuppressHuman) { $flags = $flags -bor 4 }
    if ($flags -eq 0) { $flags = 1 }

    [Buffer]::BlockCopy([BitConverter]::GetBytes($flags), 0, $cmd, 0, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]$TtlFrames), 0, $cmd, 4, 4)
    foreach ($k in $Keys) {
        if ($script:BotDikMap.ContainsKey($k)) {
            $cmd[8 + $script:BotDikMap[$k]] = 0x80
        }
        elseif ($k -match '^0x([0-9A-Fa-f]+)$' -or $k -match '^(\d+)$') {
            $code = [Convert]::ToInt32($k, $(if ($k.StartsWith('0x', 'OrdinalIgnoreCase')) { 16 } else { 10 }))
            if ($code -lt 0 -or $code -gt 255) { throw "Invalid DIK code: $k" }
            $cmd[8 + $code] = 0x80
        }
        else {
            throw "Unknown key name '$k' (use Up/Down/Left/Right/Return/Space/W/A/S/D/Shift/Ctrl/X/C or 0x..)."
        }
    }
    [Buffer]::BlockCopy([BitConverter]::GetBytes($PadButtons), 0, $cmd, 264, 2)
    $cmd[266] = $LeftTrigger
    $cmd[267] = $RightTrigger
    [Buffer]::BlockCopy([BitConverter]::GetBytes($ThumbLX), 0, $cmd, 268, 2)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($ThumbLY), 0, $cmd, 270, 2)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($ThumbRX), 0, $cmd, 272, 2)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($ThumbRY), 0, $cmd, 274, 2)

    $bytes = [Re0Harness.BotPipe]::Request(4, $cmd, $TimeoutMs, [ref]$rt, $HoldMs)
    ConvertFrom-Re0Ack -ReplyType $rt -Bytes $bytes
}

function Send-Re0DebugAction {
    <#
    .SYNOPSIS
    Queues a test-setup debug action on \\.\pipe\biorand-re0-bot (requires biorand-debug.ini bot=1).
    .DESCRIPTION
    Note: Teleport writes raw world coordinates (F0=X, F1=Y, F2=Z) with no floor/collision snapping;
    callers must supply a valid walkable floor position so the unit does not fall below room geometry.
    NewGame (I0 = difficulty 0 Easy / 1 Normal / 2 Hard, I1 = 1 for a dry run) is accepted only at the title
    main menu or difficulty menu (snapshot Title.State 0x20 / 0x22). SkipMovie taps Esc once while the logos,
    the title movie, a movie or a skippable event play. Both reply Rejected (-4) otherwise.
    With -NoThrow an error status is returned in .Status instead of thrown.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][ValidateSet(
            'WarpRoom', 'Teleport', 'GiveItem', 'SetBagSlot', 'EquipSlot', 'ClearBag',
            'SetFlag', 'SaveSlot', 'LoadSlot', 'SwitchCharacter', 'SetHp', 'SetInvincible',
            'SetTeamMode', 'SetSpeedMultiplier', 'OpenItemBox', 'NewGame', 'SkipMovie'
        )][string]$Action,
        [switch]$NoThrow,
        [uint32]$Flags = 0,
        [int]$I0 = 0,
        [int]$I1 = 0,
        [int]$I2 = 0,
        [int]$I3 = 0,
        [single]$F0 = 0,
        [single]$F1 = 0,
        [single]$F2 = 0,
        [single]$F3 = 0,
        [int]$TimeoutMs = 2000
    )
    $kinds = @{
        'WarpRoom' = 1; 'Teleport' = 2; 'GiveItem' = 3; 'SetBagSlot' = 4; 'EquipSlot' = 5; 'ClearBag' = 6
        'SetFlag' = 7; 'SaveSlot' = 8; 'LoadSlot' = 9; 'SwitchCharacter' = 10; 'SetHp' = 11
        'SetInvincible' = 12; 'SetTeamMode' = 13; 'SetSpeedMultiplier' = 14; 'OpenItemBox' = 16
        'NewGame' = 17; 'SkipMovie' = 18
    }
    $act = [byte[]]::new(48)
    [Buffer]::BlockCopy([BitConverter]::GetBytes([uint32]$kinds[$Action]), 0, $act, 0, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($Flags), 0, $act, 4, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($I0), 0, $act, 8, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($I1), 0, $act, 12, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($I2), 0, $act, 16, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($I3), 0, $act, 20, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($F0), 0, $act, 24, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($F1), 0, $act, 28, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($F2), 0, $act, 32, 4)
    [Buffer]::BlockCopy([BitConverter]::GetBytes($F3), 0, $act, 36, 4)
    [ushort]$rt = 0
    $bytes = [Re0Harness.BotPipe]::Request(6, $act, $TimeoutMs, [ref]$rt, 0)
    ConvertFrom-Re0Ack -ReplyType $rt -Bytes $bytes -NoThrow:$NoThrow
}

Export-ModuleMember -Function Get-Re0GameDir, Get-Re0Process, Get-Re0Window, Start-Re0, Set-Re0Focus, Send-Re0Key,
    Save-Re0Screenshot, Get-Re0Brightness, Wait-Re0Brightness, Get-Re0RowBrightness, Get-Re0HighlightedRow,
    Wait-Re0Menu, Select-Re0MenuRow, Get-Re0LogPath, Get-Re0Log, Wait-Re0Log, Wait-Re0Room, Stop-Re0,
    Get-Re0DebugIniPath, Set-Re0Debug, Set-Re0DebugOption, Clear-Re0Debug, Connect-Re0Bot, Disconnect-Re0Bot,
    Get-Re0Snapshot, Format-Re0Snapshot, Wait-Re0Snapshot, Get-Re0TitleBootStep, Send-Re0Input, Send-Re0DebugAction,
    ConvertFrom-Re0Snapshot
