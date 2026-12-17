# Co-op test harness (dot-source): . <repo>\tools\coop-test.ps1
# Drives two local instances: F:\re0-coop\A (host) and F:\re0-coop\B (guest), each with bot=1 in
# enhanced-debug.ini and nativePC as a junction into the real install. Only processes under
# F:\re0-coop\ are ever touched. Built up over Co-op M14-M16 (see the wiki's Co-op page, "Test harness").
#
# Typical cycle:  Build loader -> Deploy -> Setup-Tr07 (launch to both in tr07, ~13 s)
#                 -> Join-Fast2 (Billy joined, ~27 s; Join-Fast is the old Esc-based one) -> test -> Stop-Both
# State: Insp A '<cmd>' / Both '<cmd>' (re0-inspect), Phase, Room, Wait-Log, Wait-Room.
# Cutscenes: Skip-Event (bot action 6, direct skip through the co-op path), never wait them out.
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$ShotDir = Join-Path $repo 'artifacts\coop-shots'
New-Item -ItemType Directory -Force $ShotDir | Out-Null
$Insp = Join-Path $repo 'artifacts\re0-inspect\re0-inspect.exe'
function Build-Insp { & (Join-Path $repo 'tools\re0-inspect.ps1') -Build | Out-Null }
if (-not (Test-Path $Insp)) { Build-Insp }

# ==== M14: launch, title navigation, logs, bot input, screenshots ===================================
# Launches: the session on the command line (--host / --join), test switches in enhanced-debug.ini's [coop].
# The user may be at the PC: nothing here takes the keyboard focus. A (host) is driven through its bot's
# DirectInput injection (keys only, no bot actions); B (guest) has no bot at all. Screenshots use
# PrintWindow (no focus, works when covered). Only processes under F:\re0-coop\ are ever stopped.
# A second pair: set RE0_COOP_ROOT to a folder under F:\re0-coop (e.g. F:\re0-coop\p2, with A and B in it) and
# RE0_COOP_PORT (e.g. 27360) before dot-sourcing; the bot pipes then get the folder's name in them.
$CoopRoot = if ($env:RE0_COOP_ROOT) { $env:RE0_COOP_ROOT.TrimEnd('\') } else { 'F:\re0-coop' }
# Another PC: any folder that holds instance folders but isn't a game install itself (e.g. D:\re0-test\coop).
if ($CoopRoot -ne 'F:\re0-coop' -and $CoopRoot -notlike 'F:\re0-coop\*' -and
    ((-not (Test-Path $CoopRoot -PathType Container)) -or (Test-Path "$CoopRoot\re0hd.exe"))) { throw "RE0_COOP_ROOT must be F:\re0-coop, a folder under it, or a folder of instance folders" }
# Only processes under this folder are ever stopped, suspended or killed.
$CoopSafe = if ($CoopRoot -like 'F:\re0-coop*') { 'F:\re0-coop\*' } else { "$CoopRoot\*" }
$env:RE0_COOP_ROOT = $CoopRoot
$CoopTag = if ($CoopRoot -eq 'F:\re0-coop') { '' } else { (Split-Path $CoopRoot -Leaf) + '-' }
$CoopPort = if ($env:RE0_COOP_PORT) { [int]$env:RE0_COOP_PORT } else { 27350 }
Import-Module (Join-Path $repo 'tools\Re0Harness.psm1') -Force
New-Item -ItemType Directory -Force $ShotDir | Out-Null
Add-Type -AssemblyName System.Drawing
if (-not ('M14.Win' -as [type])) {
    $refs = 'System.Drawing', 'System.Drawing.Primitives', 'System.Drawing.Common', 'System.Private.Windows.GdiPlus',
        'System.Private.Windows.Core' | Where-Object { try { [void][Reflection.Assembly]::Load($_); $true } catch { $false } }
    Add-Type -ReferencedAssemblies $refs -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
namespace M14 {
public static class Win {
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    // To the bottom of the Z order without activating it (the user's windows stay on top).
    public static void ToTop(IntPtr h) { SetWindowPos(h, IntPtr.Zero, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010); SetWindowPos(h, new IntPtr(-1), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010); SetWindowPos(h, new IntPtr(-2), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010); }
    public static void ToBottom(IntPtr h) { SetWindowPos(h, new IntPtr(1), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010); }
    public static void MoveNoActivate(IntPtr h, int x, int y) { SetWindowPos(h, new IntPtr(1), x, y, 0, 0, 0x0001 | 0x0010); }
    public static Bitmap Capture(IntPtr h) {
        RECT w; GetWindowRect(h, out w); RECT c; GetClientRect(h, out c);
        var p = new POINT(); ClientToScreen(h, ref p);
        int ww = w.R - w.L, wh = w.B - w.T;
        var full = new Bitmap(ww, wh, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(full)) { var dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); }
        int ox = p.X - w.L, oy = p.Y - w.T;
        var rect = new Rectangle(ox, oy, Math.Min(c.R, ww - ox), Math.Min(c.B, wh - oy));
        var client = full.Clone(rect, PixelFormat.Format24bppRgb); full.Dispose(); return client;
    }
}}
'@
}
# Per-process audio output level (Windows' session peak meter, what the volume mixer shows): tells whether
# a game makes any sound at all, without listening (#176: does the join freeze stop the sound?).
if (-not ('M14.Audio' -as [type])) {
    Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
namespace M14 {
[ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDeviceEnumerator { [PreserveSig] int EnumAudioEndpoints(int flow, int mask, out IMMDeviceCollection c); }
[ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDeviceCollection { [PreserveSig] int GetCount(out int n); [PreserveSig] int Item(int i, out IMMDevice d); }
[ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMMDevice { [PreserveSig] int Activate(ref Guid iid, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionManager2 { int R0(); int R1(); [PreserveSig] int GetSessionEnumerator(out IAudioSessionEnumerator e); }
[ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionEnumerator { [PreserveSig] int GetCount(out int n); [PreserveSig] int GetSession(int i, [MarshalAs(UnmanagedType.IUnknown)] out object s); }
[ComImport, Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioSessionControl2 { int R0(); int R1(); int R2(); int R3(); int R4(); int R5(); int R6(); int R7(); int R8(); int R9(); int R10();
    [PreserveSig] int GetProcessId(out uint pid); }
[ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioMeterInformation { [PreserveSig] int GetPeakValue(out float v); }
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class MMDeviceEnumerator { }
public static class Audio {
    // The highest session peak (0..1) of process `pid` over all active output devices; -1 = no session.
    public static float Peak(uint pid) {
        float best = -1;
        var en = (IMMDeviceEnumerator)new MMDeviceEnumerator();
        IMMDeviceCollection devs; if (en.EnumAudioEndpoints(0, 1, out devs) != 0) return best;
        int nd; devs.GetCount(out nd);
        var iid = typeof(IAudioSessionManager2).GUID;
        for (int d = 0; d < nd; d++) {
            IMMDevice dev; if (devs.Item(d, out dev) != 0) continue;
            object o; if (dev.Activate(ref iid, 23, IntPtr.Zero, out o) != 0) continue;
            IAudioSessionEnumerator se; if (((IAudioSessionManager2)o).GetSessionEnumerator(out se) != 0) continue;
            int ns; se.GetCount(out ns);
            for (int i = 0; i < ns; i++) {
                object s; if (se.GetSession(i, out s) != 0) continue;
                uint p; if (((IAudioSessionControl2)s).GetProcessId(out p) != 0 || p != pid) continue;
                float v; if (((IAudioMeterInformation)s).GetPeakValue(out v) == 0 && v > best) best = v;
            }
        }
        return best;
    }
}}
'@
}

# This pair's game $I. The process found is kept while it runs (Get-Process over every pair's games on the machine took
# ~0.3 s a call); callers that read its window Refresh() it.
$global:ProcCache = @{}
function Proc([string]$I) {
    $k = "$CoopRoot\$I\re0hd.exe"; $p = $global:ProcCache[$k]
    if ($p) { try { if (-not $p.HasExited) { return $p } } catch {} }
    $p = Get-Process re0hd -ErrorAction SilentlyContinue | ?{ try { $_.Path -eq $k } catch { $false } } | Select-Object -First 1
    $global:ProcCache[$k] = $p; $p
}
function Hwnd([string]$I) { $p = Proc $I; if (-not $p) { throw "$I not running" }; $p.Refresh(); $p.MainWindowHandle }
function UserGame { Get-Process re0hd -ErrorAction SilentlyContinue | ?{ "$($_.Path)" -notlike $CoopSafe } }

# Starts instance $I's re0hd.exe. A PC with a Steam emulator (gbe_fork's ColdClientLoader, D:\re0-test on
# ted-inspiron) has a copy of the loader per instance in <root>\steam-<I>: its ini is pointed at the instance and
# its command line, and the loader starts the game.
# The loader appends every run to one enhanced.log. The harness reads each launch's log on its own, so it moves the
# log aside before each launch, keeping the last five as enhanced-prev.log .. enhanced-prev5.log (test pairs only).
function Rotate-InstanceLog([string]$Dir) {
    if (-not (Test-Path "$Dir\enhanced.log")) { return }
    for ($n = 5; $n -ge 2; $n--) { $from = if ($n -eq 2) { "$Dir\enhanced-prev.log" } else { "$Dir\enhanced-prev$($n - 1).log" }; if (Test-Path $from) { Move-Item $from "$Dir\enhanced-prev$n.log" -Force } }
    Move-Item "$Dir\enhanced.log" "$Dir\enhanced-prev.log" -Force
}
function Start-GameExe([string]$I, [string]$CmdArgs = '') {
    $dir = "$CoopRoot\$I"; Rotate-InstanceLog $dir; $cc = "$CoopRoot\steam-$I\steamclient_loader_x86.exe"
    if (Test-Path $cc) {
        $ini = "$CoopRoot\steam-$I\ColdClientLoader.ini"
        $text = (Get-Content $ini -Raw) -replace '(?m)^Exe=[^\r\n]*', "Exe=$dir\re0hd.exe" -replace '(?m)^ExeRunDir=[^\r\n]*', "ExeRunDir=$dir" -replace '(?m)^ExeCommandLine=[^\r\n]*', "ExeCommandLine=$CmdArgs"
        [IO.File]::WriteAllText($ini, $text)
        Start-Process -FilePath $cc -WorkingDirectory (Split-Path $cc) | Out-Null
    }
    elseif ($CmdArgs) { Start-Process -FilePath "$dir\re0hd.exe" -ArgumentList $CmdArgs -WorkingDirectory $dir | Out-Null }
    else { Start-Process -FilePath "$dir\re0hd.exe" -WorkingDirectory $dir | Out-Null }
}
function Deploy { foreach ($i in 'A', 'B') { if (Proc $i) { throw "$i is running" }; Copy-Item "$repo\artifacts\loader\Release\dinput8.dll" "$CoopRoot\$i\dinput8.dll" -Force } }

# enhanced-debug.ini per instance, written whole from three parts: the bot lines (bot=1, bot_pipe; Set-Bot $I $false
# drops them: B in a plain launch), extra debug lines (Set-DebugLine) and the co-op test switches, its [coop] section
# (Set-CoopDebug: net_*, lobby=local, sync=, ...). None of them: no file. A session always comes from the
# command line (--host / --join); there is no other co-op file. Restore-DebugIni: the bot-only file again (36 bytes).
# The parts are read back from the files when this script is dot-sourced, so they survive a new shell.
$global:DebugBot = @{}; $global:DebugExtra = @{}; $global:DebugCoop = @{}
foreach ($i in 'A', 'B') {
    $p = "$CoopRoot\$i\enhanced-debug.ini"; $text = if (Test-Path $p) { Get-Content $p -Raw } else { '' }
    $head, $coop = "$text" -split '(?mi)^\s*\[coop\]\s*$', 2
    $global:DebugBot[$i] = $head -match '(?m)^\s*bot\s*=\s*1'
    $global:DebugExtra[$i] = (@($head -split '\r?\n' | ?{ $_.Trim() -and $_ -notmatch '^\s*bot(_pipe)?\s*=' }) -join "`r`n")
    $global:DebugCoop[$i] = (@("$coop" -split '\r?\n' | ?{ $_.Trim() }) -join "`r`n")
    if (-not (Test-Path $p)) { $global:DebugBot[$i] = $false }
}function Write-DebugIni([string]$I) {
    $p = "$CoopRoot\$I\enhanced-debug.ini"; $text = ''
    if ($global:DebugBot[$I]) { $text += "bot=1`r`nbot_pipe=re0-enhanced-bot-$CoopTag$I`r`n" }
    foreach ($k in 0, 1) {
        $lines = @("$((($global:DebugExtra[$I]), ($global:DebugCoop[$I] + "`r`n" + $global:CoopKeep))[$k])" -split '\r?\n' | ?{ $_.Trim() })
        if ($lines.Count -eq 0) { continue }
        if ($k -eq 1) { $text += "[coop]`r`n" }
        $text += ($lines -join "`r`n") + "`r`n"
    }
    if ($text) { [IO.File]::WriteAllText($p, $text) } elseif (Test-Path $p) { Remove-Item $p }
}
function Set-Bot([string]$I, [bool]$On) { $global:DebugBot[$I] = $On; Write-DebugIni $I }
# $I's co-op test switches: lines of enhanced-debug.ini's [coop] section ('' = none).
function Set-CoopDebug([string]$I, [string]$Body) { $global:DebugCoop[$I] = $Body; Write-DebugIni $I }
# [coop] lines for both instances that Set-Roles / Set-CoopDebug keep (Set-CoopKeep 'effect_log=1'); Restore-Inis drops them.
if ($null -eq $global:CoopKeep) { $global:CoopKeep = '' }
function Set-CoopKeep([string]$Body) { $global:CoopKeep = $Body; Write-DebugIni A; Write-DebugIni B }
function Restore-DebugIni([string]$I) { $global:DebugBot[$I] = $true; $global:DebugExtra[$I] = ''; $global:DebugCoop[$I] = ''; $global:CoopKeep = ''; Write-DebugIni $I }
# Plain: the bot on A only (keys), none on B. Restore-Inis: both bot-only again.
function Set-Plain { Set-Bot A $true; Set-Bot B $false }
function Restore-Inis { Restore-DebugIni A; Restore-DebugIni B }
# The M13 simulator (impair.h) on both: net_delay / net_jitter in their enhanced-debug.ini [coop] (the command line gives the roles).
function Set-SimIni([int]$Delay = 20, [int]$Jitter = 5) { foreach ($i in 'A','B') { Set-CoopDebug $i "net_delay=$Delay`r`nnet_jitter=$Jitter" } }
function Clear-SimIni { foreach ($i in 'A','B') { Set-CoopDebug $i '' } }

function Start-I([string]$I, [string]$CmdArgs) {
    if (Proc $I) { throw "$I already running" }
    try { Use-Re0Instance -Instance $I; Disconnect-Re0Bot } catch {} # a session of the game before (it quit or was killed)
    $dir = "$CoopRoot\$I"
    if (Test-Path "$dir\enhanced.log") { Move-Item "$dir\enhanced.log" "$dir\enhanced-prev.log" -Force }
    Start-GameExe $I $CmdArgs
    for ($t = 0; $t -lt 120; $t++) { Start-Sleep -Milliseconds 500; $p = Proc $I; if ($p) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break } } }
    Start-Sleep 2
    $h = Hwnd $I
    [M14.Win]::MoveNoActivate($h, $(if ($I -eq 'A') { 0 } else { 1940 }), 0)
}
function Start-Both([string]$HostArgs = "--host 127.0.0.1:$CoopPort --name A", [string]$GuestArgs = "--join 127.0.0.1:$CoopPort --name B") {
    if (-not (UserGame)) { Write-Host 'note: the user game is not running' }
    Start-I A $HostArgs; Start-Sleep 6; Start-I B $GuestArgs
}
function Stop-I([string]$I) {
    $p = Proc $I; if (-not $p) { return }
    if ($p.Path -notlike $CoopSafe) { throw 'refusing' }
    # Every instance's bot session is closed: a restarted game's first call on a kept session failed ("Pipe is broken").
    try { Use-Re0Instance -Instance $I; Disconnect-Re0Bot } catch {}
    [void]$p.CloseMainWindow(); if (-not $p.WaitForExit(15000)) { $p.Kill(); [void]$p.WaitForExit(10000) }
}
function Stop-Both { Stop-I B; Stop-I A }

function Shot([string]$I, [string]$Name, [double]$Scale = 0.5) {
    [M14.Win]::ToTop((Hwnd $I))
    for ($try = 0; $try -lt 8; $try++) {
        Start-Sleep -Milliseconds 150; $bmp = [Re0Harness.Native]::Capture((Hwnd $I)); $sum = 0
        for ($y = 0; $y -lt $bmp.Height; $y += [int]($bmp.Height / 24)) { for ($x = 0; $x -lt $bmp.Width; $x += [int]($bmp.Width / 24)) { $c = $bmp.GetPixel($x, $y); $sum += $c.R + $c.G + $c.B } }
        if ($sum -gt 0) { break }; $bmp.Dispose(); Start-Sleep -Milliseconds 400
    }
    if ($sum -eq 0) { $bmp = [Re0Harness.Native]::Capture((Hwnd $I)) }
    try {
        $w = [int]($bmp.Width * $Scale); $h = [int]($bmp.Height * $Scale); $s = [System.Drawing.Bitmap]::new($bmp, $w, $h)
        $path = "$ShotDir\$Name-$I.jpg"; $s.Save($path, [System.Drawing.Imaging.ImageFormat]::Jpeg); $s.Dispose(); $path
    } finally { $bmp.Dispose() }
}
function Shot2([string]$Name) {
    $a = Shot A $Name; $b = Shot B $Name
    $ia = [System.Drawing.Image]::FromFile($a); $ib = [System.Drawing.Image]::FromFile($b)
    $bmp = [System.Drawing.Bitmap]::new($ia.Width + $ib.Width + 8, [Math]::Max($ia.Height, $ib.Height))
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.Clear([System.Drawing.Color]::Black)
    $g.DrawImage($ia, 0, 0, $ia.Width, $ia.Height); $g.DrawImage($ib, $ia.Width + 8, 0, $ib.Width, $ib.Height)
    $out = "$ShotDir\$Name.jpg"; $bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Jpeg)
    $g.Dispose(); $bmp.Dispose(); $ia.Dispose(); $ib.Dispose(); $out
}

# Keys on A through its bot (DirectInput state, no focus needed).
function Bot([string]$I = 'A') { Use-Re0Instance -Instance $I; Connect-Re0Bot | Out-Null }
function K([string[]]$Keys, [int]$Frames = 6, [string]$I = 'A') { Bot $I; Send-Re0Input -Keys $Keys -TtlFrames $Frames | Out-Null; Start-Sleep -Milliseconds ([int]($Frames * 17 + 250)) }
function Hold([string[]]$Keys, [int]$Ms, [string]$I = 'A') { Bot $I; Send-Re0Input -Keys $Keys -TtlFrames ([int]($Ms * 60 / 1000)) | Out-Null; Start-Sleep -Milliseconds ($Ms + 100) }
function Snap([string]$I = 'A') { Bot $I; Get-Re0Snapshot }

function Log([string]$I, [int]$N = 30, [string]$Match = 'coop') { Get-Content "$CoopRoot\$I\enhanced.log" -Tail 6000 | Select-String $Match | Select-Object -Last $N | % Line }
function Key-Log([string]$I, [int]$N = 40) { Log $I $N 'coop: (sync: (session|connected|going|loading|borrowed|join)|story: (on|off|roles|event|Demo|Movie|direct|.*died|GameOver|.*skip|Esc|holding)|game over|net (connected|disconn|timed|listening|connecting))|ASSERT|CRASH|room=|area' }

# --- M14 speed-ups -----------------------------------------------------------------------------------
# Lines of <inst>'s log after a mark (the line count when Mark was taken).
$global:M14Marks = @{}
function Mark([string]$I) { $p = "$CoopRoot\$I\enhanced.log"; $global:M14Marks[$I] = if (Test-Path $p) { (Get-Content $p -ReadCount 0).Count } else { 0 } }
function MarkBoth { Mark A; Mark B }
# Polls every 200 ms; returns the first matching line after the mark (or after -From lines), $null on timeout.
function Wait-Log([string]$I, [string]$Re, [double]$TimeoutSec = 60, [switch]$Any) {
    $p = "$CoopRoot\$I\enhanced.log"; $from = if ($Any) { 0 } elseif ($global:M14Marks.ContainsKey($I)) { $global:M14Marks[$I] } else { 0 }
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if (Test-Path $p) {
            $lines = Get-Content $p -ReadCount 0
            for ($k = $from; $k -lt $lines.Count; $k++) { if ($lines[$k] -match $Re) { return $lines[$k] } }
        }
        Start-Sleep -Milliseconds 200
    }
    $null
}
function Wait-Both([string]$Re, [double]$TimeoutSec = 60) { $a = Wait-Log A $Re $TimeoutSec; $b = Wait-Log B $Re $TimeoutSec; @($a, $b) }
function Has-Bot([string]$I) { $p = "$CoopRoot\$I\enhanced-debug.ini"; (Test-Path $p) -and ((Get-Content $p -Raw) -match '(?m)^\s*bot\s*=\s*1') }
# Esc on every PC with a bot until the log shows <EndRe> (default: an event ended / skipped) on A.
function Skip([string]$EndRe = 'story: (event \d+ (ended|skipped)|.*skipped by vote)|room=', [double]$TimeoutSec = 30) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec); Mark A
    while ((Get-Date) -lt $deadline) {
        foreach ($i in 'A','B') { if ((Proc $i) -and (Has-Bot $i)) { Bot $i; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null } }
        if (Wait-Log A $EndRe 0.6) { return $true }
    }
    $false
}
function Speed([double]$X, [string[]]$Insts = @('A','B')) { foreach ($i in $Insts) { if (Has-Bot $i) { Bot $i; Send-Re0DebugAction -Action SetSpeedMultiplier -F0 $X | Out-Null } } }

# Both at once, side by side; returns when both are connected. -Plain: no bot on B (and A keys only).
function Start-Pair([string]$HostArgs = "--host 127.0.0.1:$CoopPort --name A", [string]$GuestArgs = "--join 127.0.0.1:$CoopPort --name B", [switch]$BotB) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Set-Bot A $true; Set-Bot B ([bool]$BotB)
    foreach ($i in 'A','B') { $d = "$CoopRoot\$i"; if (Proc $i) { throw "$i already running" }; if (Test-Path "$d\enhanced.log") { Move-Item "$d\enhanced.log" "$d\enhanced-prev.log" -Force } }
    $global:M14Marks = @{ A = 0; B = 0 }
    Start-GameExe A $HostArgs
    Start-GameExe B $GuestArgs
    foreach ($i in 'A','B') { for ($t = 0; $t -lt 240; $t++) { $p = Proc $i; if ($p) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break } }; Start-Sleep -Milliseconds 250 } }
    [M14.Win]::MoveNoActivate((Hwnd A), 0, 0); [M14.Win]::MoveNoActivate((Hwnd B), 1300, 0)
    [M14.Win]::ToTop((Hwnd A)); [M14.Win]::ToTop((Hwnd B))
    $a = Wait-Log A 'coop: net connected|net: connected' 60; $b = Wait-Log B 'coop: net connected|net: connected' 60
    "Start-Pair: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, [bool]$a, [bool]$b
}
function Stop-Pair { Stop-Both }

# The attract movie / logos -> the title -> main menu (keys through A's bot; checks the log for the save load).
function Title-NewGame([string]$I = 'A', [switch]$SkipOpening) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Bot $I
    for ($k = 0; $k -lt 40; $k++) { $s = Get-Re0Snapshot; if ($s.GameArea -ne 0 -and $k -gt 2) { break }; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 500 }
    K Esc 4 $I; K Enter 4 $I; Start-Sleep -Milliseconds 1500; K Enter 4 $I   # Start Game, save-icon notice
    Start-Sleep 3; K Enter 4 $I                                         # "Load successful"
    Start-Sleep 2; K Down 4 $I; K Enter 4 $I                            # New Game
    Start-Sleep 2; K Enter 4 $I                                         # Normal
    Start-Sleep 2; K Enter 4 $I                                         # Game Setup defaults
    "Title-NewGame: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}

# This PC's controlled character (CharId 0 Rebecca, 1 Billy): the first player unit is Rebecca on both PCs (on the guest,
# the host's puppet), so WalkTo on B steered by Rebecca's position and yaw.
function Me([string]$I = 'A') { $ctl = if ((PlayersXZ $I).controlled.Name -eq 'Billy') { 1 } else { 0 }; (Snap $I).Charas | ?{ $_.IsPlayer -and $_.CharId -eq $ctl } | select -First 1 }
function Norm([double]$a) { while ($a -gt [math]::PI) { $a -= 2 * [math]::PI }; while ($a -lt -[math]::PI) { $a += 2 * [math]::PI }; $a }
# Tank controls: A/D turn (A = +yaw), W forward; forward = (sin yaw, cos yaw) in x/z.
function WalkTo([double]$X, [double]$Z, [double]$Near = 60, [string]$I = 'A', [int]$MaxSteps = 40) {
    for ($n = 0; $n -lt $MaxSteps; $n++) {
        $p = Me $I; $dx = $X - $p.PosX; $dz = $Z - $p.PosZ; $d = [math]::Sqrt($dx * $dx + $dz * $dz)
        if ($d -lt $Near) { return "at $([int]$p.PosX),$([int]$p.PosZ)" }
        $want = [math]::Atan2($dx, $dz); $diff = Norm ($want - $p.Yaw)
        if ([math]::Abs($diff) -gt 0.25) { Hold $(if ($diff -gt 0) { 'A' } else { 'D' }) ([int]([math]::Min(900, [math]::Abs($diff) * 650))) $I }
        else { Hold W ([int]([math]::Min(900, $d * 2.2))) $I }
    }
    "gave up at $([int]$p.PosX),$([int]$p.PosZ)"
}
function St([string]$I = 'A') { $s = Snap $I; $p = $s.Charas | ?{ $_.IsPlayer } | select -First 1; "room $($s.RoomId) phase $($s.GamePhase) area $($s.GameArea) hp $($p.Hp) pos $([int]$p.PosX),$([int]$p.PosZ) yaw $([math]::Round($p.Yaw,2)) | " + (($s.Charas | ?{ -not $_.IsPlayer -and $_.CharId -ne 0 } | % { "z$($_.SlotIndex) st$($_.State) hp$($_.Hp) $([int]$_.PosX),$([int]$_.PosZ)" }) -join '; ') }

# --- re0-inspect (tools/re0-inspect, ReadProcessMemory) --------------------------------------------
function Insp([string]$I, [Parameter(ValueFromRemainingArguments)][string[]]$Cmd) { & $Insp -p $I @Cmd }
function Wh([string]$I = 'A') { & $Insp -p $I where }
# (TitleState: the one below, with the menu; an older copy without it was left here by a merge)
function AreaOf([string]$I) { (& $Insp -p $I area) -replace '^area ', '' }
function Wait-Area([string]$I, [string]$Area, [double]$TimeoutSec = 60) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { if ((AreaOf $I) -eq $Area) { return $true }; Start-Sleep -Milliseconds 150 }; $false }
function TitleState([string]$I) { $l = & $Insp -p $I title; if ($l -match 'state 0x([0-9A-F]+) menu (-?\d+) cursor (-?\d+)') { [pscustomobject]@{ State = [Convert]::ToInt32($Matches[1], 16); Menu = [int]$Matches[2]; Cursor = [int]$Matches[3] } } else { $null } }
# Closed loop: reads the title state and cursor, presses one key, reads again; returns once the area
# leaves the title (the new game starts). Keys through $I's bot.
function Goto-NewGame([string]$I = 'A', [int]$Difficulty = 1, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Bot $I; $trace = @(); $last = ''
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $area = AreaOf $I
        if ($area -eq 'ingamestart' -or $area -eq 'game') { "Goto-NewGame ${I}: {0:N1} s, {1} [{2}]" -f $sw.Elapsed.TotalSeconds, $area, ($trace -join ' '); return $true }
        $t = TitleState $I
        if (-not $t) { Start-Sleep -Milliseconds 150; continue }
        $key = switch ($t.State) {
            0x20 { if ($t.Menu -lt 1) { 'Down' } elseif ($t.Menu -gt 1) { 'Up' } else { 'Enter' } }
            0x22 { if ($t.Cursor -lt $Difficulty) { 'Down' } elseif ($t.Cursor -gt $Difficulty) { 'Up' } else { 'Enter' } }
            { $_ -lt 0x7 } { 'Esc' }
            default { 'Enter' }
        }
        $c = '{0:X}' -f $t.State; if ($c -ne $last) { $trace += $c; $last = $c }
        $before = "$($t.State)/$($t.Menu)/$($t.Cursor)"
        Send-Re0Input -Keys $key -TtlFrames 3 | Out-Null
        for ($w = 0; $w -lt 10; $w++) { Start-Sleep -Milliseconds 100; $n = TitleState $I; if (-not $n -or "$($n.State)/$($n.Menu)/$($n.Cursor)" -ne $before) { break } }
    }
    "Goto-NewGame ${I}: timed out [{0}]" -f ($trace -join ' '); $false
}
# tr07 (new game start) -> tr06 west door, by keys on A. Returns when A is in tr06.
function Route-Tr06([string]$I = 'A') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $I
    WalkTo 5420 190 40 $I | Out-Null; WalkTo 5100 190 50 $I | Out-Null; WalkTo 4720 175 40 $I | Out-Null
    for ($k = 0; $k -lt 6; $k++) {
        $p = Me $I; $diff = Norm (-1.5708 - $p.Yaw); if ([math]::Abs($diff) -gt 0.12) { Hold $(if ($diff -gt 0) { 'A' } else { 'D' }) ([int]([math]::Abs($diff) * 650)) $I }
        K F 6 $I; if (Wait-Log $I 'room=tr06' 2.5) { return "Route-Tr06: {0:N1} s" -f $sw.Elapsed.TotalSeconds }
        $s = Snap $I; if ($s.GamePhase -ne 1) { K Enter 6 $I }; Hold W 250 $I
    }
    "Route-Tr06: failed"
}
# Fights: Rebecca invincible on the host (local; the bot's SetInvincible = the debug menu's Invincible), the
# room's live enemies at HP 1 on the AI owner (inspector --write), so each dies from one real shot.
function Enemies([string]$I) { Insp $I enemies | % { if ($_ -match '^#(\d+)\s+type 0x([0-9A-F]+) .* routine (\d+)/(\d+)/(\d+) state (-?\d+) hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\).*unit 0x([0-9A-F]+)') { [pscustomobject]@{ Slot = [int]$Matches[1]; Type = [Convert]::ToInt32($Matches[2], 16); Routine = [int]$Matches[3]; Sub = [int]$Matches[4]; Hp = [int]$Matches[7]; X = [int]$Matches[8]; Z = [int]$Matches[10]; Unit = $Matches[11] } } } | ? { $_.Type -ne 0 } }
function Invincible([string]$I = 'A', [int]$On = 1) { Bot $I; Send-Re0DebugAction -Action SetInvincible -I0 $On | Out-Null }
function Prep-Fight([string]$Owner = 'A') {
    Invincible $Owner 1
    foreach ($e in (Enemies $Owner | ? { $_.Hp -gt 1 })) {
        & $Insp -p $Owner --write write "0x$($e.Unit)+0x1030" 01000000 | Out-Null
    }
    Enemies $Owner | ft Slot, Type, Routine, Sub, Hp, X, Z -AutoSize | Out-String
}
function Kill-All([string]$I = 'A', [int]$MaxShots = 20) {
    for ($n = 0; $n -lt $MaxShots; $n++) {
        $live = @(Enemies $I | ? { $_.Hp -gt 0 -and $_.Routine -in 1, 2 })
        if ($live.Count -eq 0) { return "Kill-All: done after $n shot(s)" }
        Bot $I; Send-Re0Fire -Count 1 -AimMs 450 -BetweenMs 300
    }
    "Kill-All: $(@(Enemies $I | ? { $_.Hp -gt 0 -and $_.Routine -in 1, 2 }).Count) left"
}
# The guest while the last enemy dies: enemies, event, threads every $EveryMs.
function Watch-Guest([string]$I = 'B', [int]$Sec = 12, [int]$EveryMs = 500) {
    $d = (Get-Date).AddSeconds($Sec)
    while ((Get-Date) -lt $d) { "--- {0:HH:mm:ss.f}" -f (Get-Date); Insp $I phase; Insp $I enemies | ? { $_ -notmatch 'type 0x00' }; Insp $I threads; Start-Sleep -Milliseconds $EveryMs }
}

# ==== M15: tr07 setup, Billy's join, zone teleports, state checks ===================================
# Builds on coop-m14.ps1 (Start-Pair, Goto-NewGame, Wait-Log, Skip, ...). M15 adds a one-call setup to
# tr07 and to Billy's join, zone teleports from data/rooms/*.json, and state checks via re0-inspect.
# Only processes under F:\re0-coop\ are touched.
New-Item -ItemType Directory -Force $ShotDir | Out-Null
if (-not (Test-Path $Insp)) { & "$repo\tools\re0-inspect.ps1" -Build | Out-Null }

# World position of a zone's centre (data/rooms/<room>.json: local + translation).
$global:RoomJson = @{}
function Zone([string]$Room, [int]$Index) {
    if (-not $global:RoomJson.ContainsKey($Room)) { $global:RoomJson[$Room] = Get-Content "$repo\data\rooms\$Room.json" -Raw | ConvertFrom-Json }
    $d = $global:RoomJson[$Room]; $z = $d.zones | ? { $_.index -eq $Index }
    [pscustomobject]@{ X = $z.center[0] + $d.translation[0]; Y = $z.bounds.min[1] + 10 + $d.translation[1]; Z = $z.center[2] + $d.translation[2]; RoomId = $d.roomId }
}
function Act([string]$I, [string]$Action, [int]$I0 = 0, [int]$I1 = 0, [single]$F0 = 0, [single]$F1 = 0, [single]$F2 = 0, [single]$F3 = 0, [uint32]$Flags = 0) {
    Bot $I; Send-Re0DebugAction -Action $Action -I0 $I0 -I1 $I1 -F0 $F0 -F1 $F1 -F2 $F2 -F3 $F3 -Flags $Flags
}
function Tp([string]$I, [double]$X, [double]$Y, [double]$Z, [double]$YawDeg = [double]::NaN) {
    if ([double]::IsNaN($YawDeg)) { Act $I Teleport -I0 -1 -F0 $X -F1 $Y -F2 $Z | Out-Null }
    else { Act $I Teleport -I0 -1 -F0 $X -F1 $Y -F2 $Z -F3 ($YawDeg * [math]::PI / 180) -Flags 1 | Out-Null }
}
function TpZone([string]$I, [string]$Room, [int]$Index, [double]$YawDeg = [double]::NaN) { $z = Zone $Room $Index; Tp $I $z.X $z.Y $z.Z $YawDeg; $z }
function Flag([string]$I, [int]$Id, [int]$V = 1) { Act $I SetFlag -I0 $Id -I1 $V | Out-Null }
# A warp into pl0f (156) out of story order: its T4 (RoomEntry at entry 0, flag 258 clear) sets enemy flag 95, which
# respawns Billy from pl0f's arrange; in the story he was deleted by ch03 T2's SubDelete, here he isn't, and the second
# Billy asserts cPlayerThink.cpp:1022 (0x4FADD0) on the PC that runs it (Open items day, robustness). Flag 258 set first
# when a Billy unit exists on that PC.
function Warp([string]$I, [int]$RoomId, [int]$Entry = 0) {
    # Only while a Billy unit exists here: after the cable car (ch03 T2's SubDelete) T4's respawn is the story's.
    if ($RoomId -eq 156 -and -not ((& $Insp -p $I 'flags 258') -match '= 1') -and ((& $Insp -p $I players) -match '^(controlled|partner)\s+Billy\s')) {
        Act $I SetFlag -I0 258 -I1 1 | Out-Null; Write-Host "Warp: flag 258 set first (pl0f T4 would respawn a second Billy)" }
    Mark $I; Act $I WarpRoom -I0 $RoomId -I1 $Entry | Out-Null
}
function Phase([string]$I) { & $Insp -p $I phase }
function PhaseNo([string]$I) { $l = Phase $I; if ($l -match 'phase (-?\d+)') { [int]$Matches[1] } else { -1 } }
function Room([string]$I) { $l = Phase $I; if ($l -match 'room \S+\((\d+)\)|room (\d+)') { if ($Matches[1]) { [int]$Matches[1] } else { [int]$Matches[2] } } else { -1 } }
function Wait-Phase([string]$I, [int]$Phase = 1, [double]$TimeoutSec = 30) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { if ((PhaseNo $I) -eq $Phase) { return $true }; Start-Sleep -Milliseconds 150 }; $false }
function Wait-Room([string]$I, [int]$RoomId, [double]$TimeoutSec = 30) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { if ((Room $I) -eq $RoomId -and (PhaseNo $I) -eq 1) { return $true }; Start-Sleep -Milliseconds 150 }; $false }
function Both([string]$Cmd = 'phase ; players ; ui ; coop') { "--- A"; & $Insp -p A $Cmd; "--- B"; & $Insp -p B $Cmd }

# Both players in tr07, playable (Start-Pair with bots on both, New Game on A, the opening skipped).
function Setup-Tr07([switch]$ReadSaves) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Start-Pair -BotB | Out-Host
    # -ReadSaves: A's title past Press any key first (data0.bin read: SlotPoints / Save-Free work in that game).
    if ($ReadSaves) { Title-ReadSaves A | Out-Host }
    # The New Game at once (CoopTest 11, the guest follows) once both titles are idle: Goto-NewGame's menu
    # keys took 25.5 s of a 31.4 s setup. Goto-NewGame stays the fallback. Not before B's title is idle
    # too: started while B was still in its attract demo (2 of 5 runs), B followed but stayed in the
    # opening movie after the host's one skip decision.
    $t = [Diagnostics.Stopwatch]::StartNew(); $started = $false; $d0 = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d0) {
        $ta = TitleState A; $tb = TitleState B
        $idleA = $ta -and ($ta.State -eq 7 -or $ta.State -eq 0x20); $idleB = $tb -and ($tb.State -eq 7 -or $tb.State -eq 0x20)
        if ($idleA -and $idleB) { Act4 A CoopTest 11 1 | Out-Null; $started = $true; break }
        if (-not $idleA) { try { CoopSkip A 1 } catch {} }
        if (-not $idleB) { try { CoopSkip B 1 } catch {} }
        Start-Sleep -Milliseconds 250
    }
    if ($started -and ((Wait-Area A ingamestart 8) -or (Wait-Area A game 2))) { "New game (CoopTest 11): {0:N1} s" -f $t.Elapsed.TotalSeconds | Out-Host }
    else { Goto-NewGame A | Out-Host }
    # The opening: A's Esc is the host's skip vote (passes alone after 5 s; B votes too).
    $d = (Get-Date).AddSeconds(90)
    while ((Get-Date) -lt $d) {
        $inA = (Room A) -eq 7 -and (PhaseNo A) -eq 1; $inB = (Room B) -eq 7 -and (PhaseNo B) -eq 1
        if ($inA -and $inB) { break }
        foreach ($i in 'A', 'B') { try { Bot $i; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null } catch {} }
        Start-Sleep -Milliseconds 700
    }
    # Since M19 the start caption is skipped too, so phase 1 comes while the room's start-up load still
    # runs (game-state flags 0x300 for ~0.4 s; "state 0x300" in Phase): wait it out, no warp into it.
    Wait-Settled 5 | Out-Null
    "Setup-Tr07: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}
# Both (or $Insts) in the main phase with game-state flags 0 (no room load running); $false after $TimeoutSec.
function Wait-Settled([double]$TimeoutSec = 5, [string[]]$Insts = @('A', 'B')) {
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if (@($Insts | ?{ -not ((Phase $_) -match 'phase 1 main state 0x0 ') }).Count -eq 0) { return $true }
        Start-Sleep -Milliseconds 100
    }
    $false
}

# Review O1: a linked pair (Start-Pair -BotB) at the title; A starts a New Game (CoopTest 11) and both vote to skip
# the opening as soon as both are in aInGameStart (the movie's fade-in, where a single Esc doesn't take). After the
# decision nothing is sent to either game: their own retry must leave the opening. Then the start caption is
# voted away on both and both play in tr07. Times in seconds from the call; Again = "pressing Esc again" lines.
function Test-OpeningSkip([double]$TimeoutSec = 30) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $started = $false; $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) {
        $ta = TitleState A; $tb = TitleState B
        $idleA = $ta -and ($ta.State -eq 7 -or $ta.State -eq 0x20); $idleB = $tb -and ($tb.State -eq 7 -or $tb.State -eq 0x20)
        if ($idleA -and $idleB) { Act4 A CoopTest 11 1 | Out-Null; $started = $true; break }
        if (-not $idleA) { try { CoopSkip A 1 } catch {} }
        if (-not $idleB) { try { CoopSkip B 1 } catch {} }
        Start-Sleep -Milliseconds 250
    }
    if (-not $started) { return 'Test-OpeningSkip: the titles never went idle' }
    MarkBoth
    $d = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $d -and -not ((AreaOf A) -eq 'ingamestart' -and (AreaOf B) -eq 'ingamestart')) { Start-Sleep -Milliseconds 30 }
    $tIn = $sw.Elapsed.TotalSeconds
    CoopSkip B; CoopSkip A
    $dec = Wait-Log B 'opening skipped by vote' 10; $tDec = $sw.Elapsed.TotalSeconds
    $left = @{}; $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and $left.Count -lt 2) {
        foreach ($i in 'A', 'B') { if (-not $left.ContainsKey($i) -and (AreaOf $i) -ne 'ingamestart') { $left[$i] = [math]::Round($sw.Elapsed.TotalSeconds, 1) } }
        Start-Sleep -Milliseconds 100
    }
    $againA = @(Get-Content "$CoopRoot\A\enhanced.log" | Select-String 'opening still plays here').Count
    $againB = @(Get-Content "$CoopRoot\B\enhanced.log" | Select-String 'opening still plays here').Count
    # The start caption: a vote on both until both play in tr07.
    $d = (Get-Date).AddSeconds(40)
    while ((Get-Date) -lt $d) {
        if ((Room A) -eq 7 -and (PhaseNo A) -eq 1 -and (Room B) -eq 7 -and (PhaseNo B) -eq 1) { break }
        foreach ($i in 'A', 'B') { if ((AreaOf $i) -eq 'game') { try { CoopSkip $i } catch {} } }
        Start-Sleep -Milliseconds 500
    }
    Wait-Settled 5 | Out-Null
    [pscustomobject]@{ InGameStart = [math]::Round($tIn, 1); Decided = if ($dec) { [math]::Round($tDec, 1) } else { 'no' }
        LeftA = $left['A']; LeftB = $left['B']; AgainA = $againA; AgainB = $againB; Tr07 = [math]::Round($sw.Elapsed.TotalSeconds, 1)
        A = (Phase A); B = (Phase B) }
}

# Esc on both until A's log matches $EndRe (events skipped by vote).
function SkipBoth([string]$EndRe, [double]$TimeoutSec = 40) {
    $d = (Get-Date).AddSeconds($TimeoutSec); Mark A
    while ((Get-Date) -lt $d) {
        foreach ($i in 'A', 'B') { try { Bot $i; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null } catch {} }
        if (Wait-Log A $EndRe 0.7) { return $true }
    }
    $false
}

# From tr07 (spectating guest): Billy's join in tr0f by its own trigger (T6, zone 4) with flag 98 set
# (Movie 3's T4 done) and A warped into tr0f. Movie 4 and Demo 26 skipped by vote; the Player's Manual
# taken and closed on A. Ends with both in tr21 (tr0f's variant), playing.
function Join-Fast {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    # Billy must have met Rebecca (tr08 T11, Demo 2, sets flag 85): warp A into tr08 (camera 0 starts it).
    if (-not ((& $Insp -p A 'flags 85') -match '= 1')) {
        MarkBoth; Warp A 8 0; if (-not (Wait-Log A 'Demo 2 in tr08' 25)) { return "Join-Fast: no Demo 2" }
        SkipBoth 'release: end' 40 | Out-Null; Wait-Room A 8 20 | Out-Null; Wait-Room B 8 20 | Out-Null; Start-Sleep 1.5
    }
    Flag A 98 1
    Warp A 15 2   # entry 0 is inside zone 4 (T6 would start before the guest follows)
    if (-not (Wait-Room A 15 20)) { return "Join-Fast: A not in tr0f" }
    if (-not (Wait-Room B 15 20)) { return "Join-Fast: B didn't follow into tr0f" }; Start-Sleep 1.5
    MarkBoth
    TpZone A tr0f 4 90 | Out-Null
    $d = (Get-Date).AddSeconds(120)
    while ((Get-Date) -lt $d) {
        if (Wait-Log B 'Billy plays again' 0.1) {
            $ra = Room A; $pa = PhaseNo A; $pb = PhaseNo B
            if ($pa -eq 1 -and $pb -eq 1 -and ((Phase A) -match 'state 0x0$') -and ((Phase B) -match 'state 0x0$')) { break }
        }
        foreach ($i in 'A', 'B') { try { Bot $i; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null } catch {} }
        Start-Sleep -Milliseconds 400
        # The manual's item-get screen and pages: Enter takes, Esc closes.
        if ((PhaseNo A) -eq 5) { try { Bot A; Send-Re0Input -Keys Enter -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 400; Send-Re0Input -Keys Esc -TtlFrames 4 | Out-Null } catch {} }
    }
    "Join-Fast: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}

# ==== M16: clock, ini switching, menus, HP, hits ====================================================
# On top of coop-m15.ps1 (Setup-Tr07, Join-Fast, Warp, Tp, Act, ...). Only processes under F:\re0-coop\.
New-Item -ItemType Directory -Force $ShotDir | Out-Null
$global:T0 = $null
function Clock([string]$What) { if (-not $global:T0) { $global:T0 = [Diagnostics.Stopwatch]::StartNew() }; "[{0,6:N1} s] {1}" -f $global:T0.Elapsed.TotalSeconds, $What }
# B's co-op test keys: its enhanced-debug.ini [coop]; '' = none. (The pause rule for a "before" run: SetPolicy B 1.)
function Set-BIni([string]$Body) { Set-CoopDebug B $Body }
function Menu([string]$I) { & $Insp -p $I 'phase ; coop' }
function Inv([string]$I) { Bot $I; Send-Re0Input -Keys C -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 400 }
function Hp([string]$I) { [int]((& $Insp -p $I 'i32 [[0xDCBF3C]+0x2C]+0x1030') -replace '.*= *', '' -replace '\s.*', '') }
function SetHp([string]$I, [int]$V) { $hex = ([BitConverter]::GetBytes([int32]$V) | % { $_.ToString('X2') }) -join ''; & $Insp -p $I --write write '[[0xDCBF3C]+0x2C]+0x1030' $hex | Out-Null }
function Think([string]$I) { & $Insp -p $I 'i32 [[[0xDCBF3C]+0x2C]+0x67B8]+0x8 ; i32 [[[0xDCBF3C]+0x2C]+0x67B8]+0xC' }

# --- Deterministic skips (loader bot action CoopTest 6, M16) -----------------------------------------
# CoopTest 6 = the story's own skip: this player's vote during a synced event / the opening (both vote ->
# passes at once, the host presses Esc on both through the story's injection), else that injection directly.
# i1=1 forces the injection. Never waits a cutscene out: still in the same event 1.5 s after the request ->
# logged, one forced retry, then it throws.
function CoopSkip([string]$I, [int]$Force = 0) { Act $I CoopTest -I0 6 -I1 $Force | Out-Null }
function SetPolicy([string]$I, [int]$P) { Act $I CoopTest -I0 7 -I1 $P | Out-Null }   # 0 co-op rule, 1 always, 2 never
function EventOf([string]$I) {
    $p = PhaseNo $I; $c = & $Insp -p $I coop
    # Phase 13 with no synced event (kind 0) is a script's own EventPhaseIn (dm02 T5's camera pans after the panel):
    # nothing to skip there, single-player can't skip it either.
    $k = if ($c -match 'barrier (\d+) kind (\d+) id (\d+)') { "$($Matches[2])/$($Matches[3])" } else { '?' }
    [pscustomobject]@{ Phase = $p; Key = "${p}:${k}"; InEvent = $p -in 10, 12 -or ($p -eq 13 -and $k -notin '0/0', '?'); Opening = ($c -match 'new game [1-9]') }
}
$global:SkipLog = @()
function Skip-Event([double]$CheckSec = 1.5) {
    $ea = EventOf A; $eb = EventOf B
    if (-not ($ea.InEvent -or $eb.InEvent)) { return $false }
    $t = [Diagnostics.Stopwatch]::StartNew()
    # Demos (phase 10) didn't pass by vote within 1.5 s in cycle 2 (2.1 s each): the injection at once there.
    # A demo ignores Esc in its fade-in; two presses 1.5 s apart sometimes both fell into it (Demo 26 then
    # played in full): four tries for a demo.
    # Eight at ~5 fps (ted-inspiron): Demo 26's fade-in ignored Esc for ~10 s.
    $tries = if ($ea.Phase -eq 10 -or $eb.Phase -eq 10) { @(1, 1, 1, 1, 1, 1, 1, 1) } else { @(0, 1) }
    foreach ($force in $tries) {
        CoopSkip A $force; CoopSkip B $force
        $d = (Get-Date).AddSeconds($CheckSec)
        while ((Get-Date) -lt $d) {
            Start-Sleep -Milliseconds 150
            $na = EventOf A; $nb = EventOf B
            $aDone = -not $na.InEvent -or $na.Key -ne $ea.Key; $bDone = -not $nb.InEvent -or $nb.Key -ne $eb.Key
            if ($aDone -and $bDone) { $global:SkipLog += "skip A $($ea.Key) B $($eb.Key): {0:N2} s{1}" -f $t.Elapsed.TotalSeconds, $(if ($force) { ' (forced retry)' } else { '' }); return $true }
        }
        Write-Host ("Skip-Event: still in A {0} / B {1} {2:N1} s after the {3} request" -f $na.Key, $nb.Key, $t.Elapsed.TotalSeconds, $(if ($force) { 'forced' } else { 'first' }))
    }
    throw "Skip-Event: the skip failed (A $($na.Key), B $($nb.Key))"
}

# Both in tr07, playable: New Game on A, the opening skipped by both players' votes (CoopTest 6).
function Setup-Tr07b {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Start-Pair -BotB | Out-Host
    Goto-NewGame A | Out-Host
    $d = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $d) {
        if ((Room A) -eq 7 -and (PhaseNo A) -eq 1 -and (Room B) -eq 7 -and (PhaseNo B) -eq 1) { break }
        foreach ($i in 'A', 'B') { try { CoopSkip $i } catch {} }
        Start-Sleep -Milliseconds 500
    }
    "Setup-Tr07b: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}

# Billy's join without the setup cutscenes: flag 85 (Demo 2's meeting, tr08 T11) set directly instead of
# playing Demo 2; flag 98 (Movie 3 done); A into tr0f entry 2 with the guest following; A into zone 4 (T6,
# the join: Movie 4, Demo 26 and the manual, skipped with Skip-Event). -PlayDemo26: Demo 26 plays in full
# (~50 s; its end is where the guest asserted before the unpark fix, coop/unpark.h).
# -StopI / -StopRe: return 'stopped' as soon as $StopI's log matches (a moment inside the join, Test-Drop).
function Join-Fast2([switch]$PlayDemo26, [string]$StopI = '', [string]$StopRe = '') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    # Flag 85 alone crashed both games at 0x57F61F (EventProc 13 in tr0f T6, as in M15): Demo 2's script
    # (tr08 T11: PlayerEquip, the partner's unit) must run. The warp starts it; Skip-Event skips it.
    $t = [Diagnostics.Stopwatch]::StartNew()
    if (-not ((& $Insp -p A 'flags 85') -match '= 1')) {
        MarkBoth; Warp A 8 0
        $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and -not (EventOf A).InEvent) { Start-Sleep -Milliseconds 150 }
        while ((Get-Date) -lt $d.AddSeconds(20)) { if (-not (Skip-Event)) { if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { break }; Start-Sleep -Milliseconds 150 } }
        # T11 goes on after the demo (PlayerEquip 0x30000: Billy's unit, then AfterDemo2, the fade-in). At ~5 fps
        # (ted-inspiron, 16 Dec 2026) phase 1 came one frame before PlayerEquip, the warp below cut the script, and
        # with no partner unit both games faulted at 0x57F61F (EventProc 13 in tr0f T6). Wait for its end.
        $d2 = (Get-Date).AddSeconds(20)
        while ((Get-Date) -lt $d2 -and ((@(& $Insp -p A threads) + @(& $Insp -p B threads)) -match 'room tr08 T11 ')) { Start-Sleep -Milliseconds 150 }
        $global:SkipLog += "Demo 2 step: {0:N1} s" -f $t.Elapsed.TotalSeconds
    }
    Flag A 98 1
    Warp A 15 2
    if (-not (Wait-Room A 15 20)) { return "Join-Fast2: A not in tr0f" }
    if (-not (Wait-Room B 15 20)) { return "Join-Fast2: B didn't follow into tr0f" }; Start-Sleep 1
    MarkBoth
    TpZone A tr0f 4 90 | Out-Null
    $d = (Get-Date).AddSeconds(90)
    while ((Get-Date) -lt $d) {
        if ($StopRe -and (Wait-Log $StopI $StopRe 0.05)) { return 'stopped' }
        if (Wait-Log B 'Billy plays again' 0.05) {
            if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1 -and ((Phase A) -match 'state 0x0 ') -and ((Phase B) -match 'state 0x0 ')) { break }
        }
        if ($PlayDemo26 -and ((EventOf A).Key -eq '10:1/26' -or (EventOf B).Key -eq '10:1/26')) { $d = $d.AddMilliseconds(250); Start-Sleep -Milliseconds 250; continue }
        if (-not (Skip-Event)) { Start-Sleep -Milliseconds 200 }
        # The manual's item-get screen and pages: Enter takes, Esc closes.
        if ($StopRe -and (Wait-Log $StopI $StopRe 0.05)) { return 'stopped' }
        if ((PhaseNo A) -eq 5) { try { Bot A; Send-Re0Input -Keys Enter -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 400; CoopSkip A 1 } catch {} }
    }
    "Join-Fast2: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}

function Act4([string]$I, [string]$Action, [int]$I0 = 0, [int]$I1 = 0, [int]$I2 = 0, [int]$I3 = 0) { Bot $I; Send-Re0DebugAction -Action $Action -I0 $I0 -I1 $I1 -I2 $I2 -I3 $I3 }
function TestHit([string]$Owner, [int]$Own, [int]$Group, [int]$Index) { Act4 $Owner CoopTest 8 $Own $Group $Index | Out-Null }

# ==== #176: Steam invites (private lobby, runtime session, join freeze) =============================
# Both instances start dormant (single-player): their enhanced-debug.ini [coop] holds only invite keys with
# lobby=local (files in $CoopRoot\lobbies, UDP on 127.0.0.1); the [coop] section lets the second
# instance run. The guest is "invited" with the bot's CoopTest 9, which feeds the join handler exactly what
# Steam's callback 333 delivers (lobby id, friend id). Restore-InviteInis: both bot-only again.
# Each pair has its own local lobby folder ($CoopRoot\lobbies): pairs never see (or clear) each other's lobbies.
function LobbyDir { Join-Path $CoopRoot 'lobbies' }
function Set-InviteInis([int]$Port = $CoopPort, [string]$Extra = '') {
    foreach ($i in 'A', 'B') { Set-CoopDebug $i "lobby=local`r`nlobby_port=$Port`r`nlobby_dir=$(LobbyDir)`r`nname=$i`r`n$Extra" }
}
function Restore-InviteInis { Restore-Inis }
# The local lobby folder: stale files of games that ended are ignored by the loader; clear them anyway.
function Clear-Lobbies { $d = LobbyDir; if (Test-Path $d) { Get-ChildItem $d -Filter 'lobby-*.ini' | Remove-Item } else { New-Item -ItemType Directory $d | Out-Null } }
# Both dormant (no --host / --join), bots on both; returns when both windows are up.
function Start-Dormant([string]$ArgsA = '', [string]$ArgsB = '') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Set-Bot A $true; Set-Bot B $true; Clear-Lobbies
    foreach ($i in 'A', 'B') { $d = "$CoopRoot\$i"; if (Proc $i) { throw "$i already running" }; if (Test-Path "$d\enhanced.log") { Move-Item "$d\enhanced.log" "$d\enhanced-prev.log" -Force } }
    $global:M14Marks = @{ A = 0; B = 0 }
    foreach ($i in 'A', 'B') {
        $a = if ($i -eq 'A') { $ArgsA } else { $ArgsB }
        Start-GameExe $i $a
    }
    foreach ($i in 'A', 'B') { for ($t = 0; $t -lt 240; $t++) { $p = Proc $i; if ($p) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break } }; Start-Sleep -Milliseconds 250 } }
    [M14.Win]::MoveNoActivate((Hwnd A), 0, 0); [M14.Win]::MoveNoActivate((Hwnd B), 1300, 0)
    $a = Wait-Log A 'invite: our local lobby' 30; $b = Wait-Log B 'invite: our local lobby' 30
    # A start-up that stalls at Steam's start (the log stops after the invite line for minutes, seen on a busy PC):
    # that instance again, up to twice. Open items day (16 Dec 2026).
    foreach ($i in 'A', 'B') {
        for ($n = 0; $n -lt 2 -and -not (Wait-Log $i 'invite: our local lobby' 0.01); $n++) {
            "Start-Dormant: $i stalled at the start: restarted"; $p = Proc $i
            if ($p -and $p.Path -like "$CoopRoot\*") { $p.Kill(); [void]$p.WaitForExit(10000) }
            if (Start-DormantI $i) { if ($i -eq 'A') { $a = $true } else { $b = $true } }
        }
    }
    "Start-Dormant: {0:N1} s (A lobby {1}, B lobby {2})" -f $sw.Elapsed.TotalSeconds, [bool]$a, [bool]$b
}
# The coop view's invite part (EnhancedDebugState v2).
function InviteState([string]$I) {
    $l = & $Insp -p $I coop
    if ($l -match 'invite (\S+) session (\S+) frozen (\d) serial (\d+) lobby 0x([0-9A-F]+) lobbies (\S+) box (\d+)') {
        [pscustomobject]@{ Stage = $Matches[1]; Session = $Matches[2]; Frozen = [int]$Matches[3]; Serial = [int]$Matches[4]
            Lobby = [Convert]::ToUInt64($Matches[5], 16); Lobbies = $Matches[6]; Box = [int]$Matches[7]; Line = $l }
    } else { [pscustomobject]@{ Line = $l } }
}
# $Guest gets the join request for $HostI's own lobby, as callback 333 would deliver it (friend = 0).
function Invite([string]$Guest = 'B', [string]$HostI = 'A') {
    $lob = (InviteState $HostI).Lobby; if (-not $lob) { throw "$HostI has no lobby" }
    $bytes = [BitConverter]::GetBytes([uint64]$lob); $lo = [BitConverter]::ToInt32($bytes, 0); $hi = [BitConverter]::ToInt32($bytes, 4)
    Mark $Guest; Mark $HostI
    Act4 $Guest CoopTest 9 $lo $hi 0 | Out-Null
}
function Answer([string]$I, [bool]$Yes) { Act4 $I CoopTest 10 $(if ($Yes) { 1 } else { 2 }) | Out-Null }
# Review finding 8 (needs Set-InviteInis -Extra 'lobby_invite_only=1'): $Guest asks to join $HostI's invite-only lobby,
# so it knocks; seconds until the host asks its player (the Yes/No box), or -1.
function Knock-Ask([string]$Guest = 'B', [string]$HostI = 'A', [double]$TimeoutSec = 15) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invite $Guest $HostI
    if (Wait-Log $HostI 'knocked on our lobby: asking' $TimeoutSec) { [math]::Round($sw.Elapsed.TotalSeconds, 1) } else { -1 }
}
# Rejoin-B through an invite-only lobby: B restarted dormant knocks (a new local id each start), A says Yes; seconds
# until both resumed, or -1. $NoWait: return once B starts loading the host's record (finding 2: quit mid-load).
function Rejoin-BKnock([switch]$NoWait) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Stop-I B; Start-DormantI B | Out-Null; Wait-Titles 20 @('B') | Out-Null
    if ((Knock-Ask B A) -lt 0) { return -1 }
    Answer A $true
    if ($NoWait) { if (Wait-Log B 'loading the host''s save record' 30) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) } else { return -1 } }
    if ((Wait-Log A 'join: (resumed|the guest is in)' 45) -and (Wait-Log B 'join: resumed' 5)) { [math]::Round($sw.Elapsed.TotalSeconds, 1) } else { -1 }
}
# Review finding 2: a short hash of save slot $Slot's record in the save file's mirror (cSaveManager +0x23A7C8), the one
# the next save writes: a join borrows the spare slot (20) and must put it back. Read only.
function SlotHash([string]$I, [int]$Slot = 20) {
    $a = '[[0xDCC018]+0x20]+0x{0:X}' -f (0x23A7C8 + ($Slot - 1) * 0x1C850)
    $t = (& $Insp -p $I "read $a 0x1C850") -join "`n"
    if ($t.Length -lt 1000) { return "?" }
    $sha = [Security.Cryptography.SHA256]::Create(); ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::ASCII.GetBytes(($t -replace '(?m)^\S+\s+', '')))) -replace '-', '').Substring(0, 12)
}
# Suspends / resumes instance $I's process (ntdll NtSuspendProcess; only processes under F:\re0-coop\).
if (-not ('M14.Proc' -as [type])) {
    Add-Type -Namespace M14 -Name Proc -MemberDefinition '[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h); [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);'
}
function Suspend-I([string]$I) { $p = Proc $I; if ($p.Path -notlike $CoopSafe) { throw 'refusing' }; [void][M14.Proc]::NtSuspendProcess($p.Handle) }
function Resume-I([string]$I) { $p = Proc $I; if ($p.Path -notlike $CoopSafe) { throw 'refusing' }; [void][M14.Proc]::NtResumeProcess($p.Handle) }
# Review finding 2: the session ends while the guest loads the host's record (its borrowed slot not back yet). The
# load gets back to the game area ~1.06 s after it starts and the host needs ~1.1 s from WM_CLOSE to its Disconnect,
# so the guest is suspended as its load starts (log polled every 20 ms), the host closed, and the guest resumed: the
# Disconnect waits in its socket and ends the session on its next frame, before the load is over.
function Quit-HostMidLoad([string]$HostI = 'A', [string]$GuestI = 'B', [double]$TimeoutSec = 30) {
    $p = "$CoopRoot\$GuestI\enhanced.log"; $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if ((Get-Content $p -Tail 6) -match 'loading the host''s save record') {
            Suspend-I $GuestI
            try {
                $h = Proc $HostI; if ($h.Path -notlike $CoopSafe) { throw 'refusing' }
                [void]$h.CloseMainWindow(); if (-not $h.WaitForExit(20000)) { $h.Kill() }
            } finally { Resume-I $GuestI }
            return "closed $HostI while $GuestI loaded"
        }
        Start-Sleep -Milliseconds 20
    }
    "Quit-HostMidLoad: $GuestI never started loading"
}
# Review finding 6: one more line in $I's enhanced-debug.ini (e.g. 'menu=0', before its [coop]); Restore-DebugIni puts the
# bot-only file back.
function Set-DebugLine([string]$I, [string]$Line) { $global:DebugExtra[$I] = ($global:DebugExtra[$I] + "`r`n" + $Line).Trim(); Write-DebugIni $I }
# Game-state flags (sGameInfo +0x50): 0x8000 = the freeze, 0x10 = play time stopped.
function GsFlags([string]$I) { $l = & $Insp -p $I 'u32 [0xDCBE9C]+0x50'; if ($l -match '0x([0-9A-F]+)') { [Convert]::ToUInt32($Matches[1], 16) } else { -1 } }
function PlayTime([string]$I) { $l = & $Insp -p $I 'f32 [0xDCBE9C]+0x3C'; if ("$l" -match '([-\d.]+)') { [double]$Matches[1] } else { -1 } }
function Wait-Invite([string]$I, [scriptblock]$Cond, [double]$TimeoutSec = 30) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { $s = InviteState $I; if (& $Cond $s) { return $s }; Start-Sleep -Milliseconds 150 }; $null }
# A single-player New Game on one dormant instance, its opening skipped (the story's Esc injection,
# CoopTest 6 with i1=1, works without a session), until it plays in tr07.
function Solo-NewGame([string]$I = 'A', [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    # The title to "Press any key" (Esc past the logos), then CoopTest 11 (a New Game at once, Normal):
    # replaces Goto-NewGame's ~20 s of menu keys.
    $d0 = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d0) {
        $t = TitleState $I
        if ($t -and ($t.State -eq 7 -or $t.State -eq 0x20)) { Act4 $I CoopTest 11 1 | Out-Null; break }
        try { CoopSkip $I 1 } catch {}
        Start-Sleep -Milliseconds 300
    }
    if (-not (Wait-Area $I ingamestart 10) -and -not (Wait-Area $I game 5)) { Goto-NewGame $I | Out-Host }
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if ((Room $I) -eq 7 -and (PhaseNo $I) -eq 1) { break }
        try { CoopSkip $I 1 } catch {}
        Start-Sleep -Milliseconds 600
    }
    "Solo-NewGame ${I}: {0:N1} s ({1})" -f $sw.Elapsed.TotalSeconds, (Phase $I)
}
# The highest audio peak (0..1, -1 = no audio session) of instance $I over $Sec seconds, sampled every
# 20 ms: 0 = silent. The per-process meter of the volume mixer, so it doesn't depend on the focus.
function AudioPeak([string]$I, [double]$Sec = 1) {
    $p = Proc $I; if (-not $p) { return -1 }
    $best = -1.0; $d = (Get-Date).AddSeconds($Sec)
    do { $v = [M14.Audio]::Peak([uint32]$p.Id); if ($v -gt $best) { $best = $v }; Start-Sleep -Milliseconds 20 } while ((Get-Date) -lt $d)
    [math]::Round($best, 4)
}
# One frame of instance $I's own window (PrintWindow); PrintWindow sometimes gives an all-black frame (a
# 3 KB PNG): retried up to 10 times.
function GameFrame([string]$I) {
    for ($t = 0; $t -lt 10; $t++) {
        $b = [M14.Win]::Capture((Hwnd $I)); $sum = 0
        for ($k = 1; $k -lt 16; $k++) { for ($j = 1; $j -lt 9; $j++) { $c = $b.GetPixel([int]($b.Width * $k / 16), [int]($b.Height * $j / 9)); $sum += $c.R + $c.G + $c.B } }
        if ($sum -gt 0) { return $b }
        $b.Dispose(); Start-Sleep -Milliseconds 30
    }
    [M14.Win]::Capture((Hwnd $I))
}
# How much of instance $I's picture changes in $Ms (0..1: the share of a 64x36 grid of pixels that moved
# by more than 24 in a channel). 0 = a still picture (frozen camera, effects and movie). PrintWindow: the game's own window only, even when covered (a screen copy would take whatever is on top of it).
function ScreenMotion([string]$I, [int]$Ms = 1000) {
    $a = GameFrame $I; Start-Sleep -Milliseconds $Ms; $b = GameFrame $I
    $w = [math]::Min($a.Width, $b.Width); $h = [math]::Min($a.Height, $b.Height); $n = 0; $moved = 0
    for ($y = 0; $y -lt 36; $y++) { for ($x = 0; $x -lt 64; $x++) {
        $px = [int](($x + 0.5) * $w / 64); $py = [int](($y + 0.5) * $h / 36)
        $p = $a.GetPixel($px, $py); $q = $b.GetPixel($px, $py); $n++
        if ([math]::Abs($p.R - $q.R) -gt 24 -or [math]::Abs($p.G - $q.G) -gt 24 -or [math]::Abs($p.B - $q.B) -gt 24) { $moved++ } } }
    $a.Dispose(); $b.Dispose()
    [math]::Round($moved / $n, 3)
}
# Steam's invite dialog (bot CoopTest 13; players invite from Steam's friends list, no key or menu opens it):
# opens it, or a status box says why not (lobby=local: "not with lobby=local").
function InviteDialog([string]$I) { Mark $I; Act4 $I CoopTest 13 | Out-Null; Wait-Log $I 'invite dialog \(bot' 5 }
# The knock (a private lobby lets in only invitees): Set-InviteInis -Extra "lobby_invite_only=1`r`n" makes
# the local lobby invite only; the guest knocks and the host writes its lobby invite.
# The guest's resync (the debug menu's item, bot CoopTest 14): the host captures its game and the guest loads it.
function Resync([string]$Guest = 'B') { Act4 $Guest CoopTest 14 | Out-Null }
# Open items day (16 Dec 2026, restart markers): the guest quits to its title (CoopTest 48, as Quit Game) while the host plays
# on, on the same connection; its title asks for the host's game and it rejoins. Its events, item screens and the map a
# room start can open (dm0b's TimeAttack, phase 11) are closed. Seconds until it plays again after the join's resume, or -1.
function Quit-Rejoin([string]$Guest = 'B', [double]$TimeoutSec = 90) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $Guest; Act4 $Guest CoopTest 48 | Out-Null
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        $p = PhaseNo $Guest
        if ($p -eq 1 -and (Wait-Log $Guest 'join: resumed' 0.01) -and (Wait-Settled 0.3 @($Guest))) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        if ($p -in 10, 11, 12, 13) { try { CoopSkip $Guest 1 } catch {} } elseif ($p -in 2, 5) { try { K Enter 4 $Guest } catch {} }
        Start-Sleep -Milliseconds 250
    }
    -1
}
function TestFreeze([string]$I, [bool]$On) { Act4 $I CoopTest 12 $(if ($On) { 1 } else { 0 }) | Out-Null }
# Solo-NewGame on both dormant instances at once (two single-player games in tr07): ~16 s instead of 32.
function Solo-NewGame2([double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $started = @{ A = $false; B = $false }; $done = @{ A = $false; B = $false }
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and -not ($done.A -and $done.B)) {
        foreach ($i in 'A', 'B') {
            if ($done[$i]) { continue }
            if (-not $started[$i]) {
                $t = TitleState $i
                if ($t -and ($t.State -eq 7 -or $t.State -eq 0x20)) { Act4 $i CoopTest 11 1 | Out-Null; $started[$i] = $true; continue }
                if ((AreaOf $i) -in 'ingamestart', 'game') { $started[$i] = $true }
            } elseif ((Room $i) -eq 7 -and (PhaseNo $i) -eq 1) { $done[$i] = $true; continue }
            try { CoopSkip $i 1 } catch {}
        }
        Start-Sleep -Milliseconds 250
    }
    "Solo-NewGame2: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, $done.A, $done.B
}
# The title's main menu (state 0x20): the cursor to row $Menu (0 Load Game, 1 New Game, 2 Options, 3 Extras), Enter, and
# the title state 0.6 s later (still 0x20 = refused, e.g. a connected guest). Keys: the choice is the
# input under test.
function TitlePick([string]$I, [int]$Menu = 1, [double]$TimeoutSec = 15) {
    Bot $I; $d = (Get-Date).AddSeconds($TimeoutSec); $trace = @()
    while ((Get-Date) -lt $d) {
        $t = TitleState $I; if (-not $t) { Start-Sleep -Milliseconds 150; continue }
        $c = '{0:X}/{1}' -f $t.State, $t.Menu; if ($trace.Count -eq 0 -or $trace[-1] -ne $c) { $trace += $c }
        if ($t.State -eq 0x20) {
            if ($t.Menu -eq $Menu) { Send-Re0Input -Keys Enter -TtlFrames 3 | Out-Null; Start-Sleep -Milliseconds 600; return (TitleState $I).State }
            Send-Re0Input -Keys $(if ($t.Menu -lt $Menu) { 'Down' } else { 'Up' }) -TtlFrames 3 | Out-Null
        } elseif ($t.State -lt 7) { Send-Re0Input -Keys Esc -TtlFrames 3 | Out-Null }
        # 7 "Press any key"; 0x08..0x10 the save notice; 0x1F "Load successful" (Enter closes it, the menu opens)
        elseif ($t.State -eq 7 -or ($t.State -ge 8 -and $t.State -le 0x10) -or $t.State -eq 0x1F) { Send-Re0Input -Keys Enter -TtlFrames 3 | Out-Null; Start-Sleep -Milliseconds 400 }
        # other states (the save notice, menus closing): wait
        Start-Sleep -Milliseconds 250
    }
    Write-Host "TitlePick ${I}: timed out [$($trace -join ' ')]"; -1
}
# The title's Load Game -> Continue (state 0x25: Continue / Restart / Back, cursor 0 = Continue): loads the
# most recent save of the profile, read only (no slot list, nothing written). Waits for the game area.
function Title-Continue([string]$I, [double]$TimeoutSec = 30) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if ((TitlePick $I 0) -lt 0) { return "Title-Continue ${I}: no main menu" }
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if ((AreaOf $I) -eq 'game') { return "Title-Continue ${I}: {0:N1} s" -f $sw.Elapsed.TotalSeconds }
        $t = TitleState $I
        if ($t -and $t.State -eq 0x25) { Send-Re0Input -Keys $(if ($t.Cursor -gt 0) { 'Up' } else { 'Enter' }) -TtlFrames 3 | Out-Null; Start-Sleep -Milliseconds 500 }
        elseif ($t -and $t.State -eq 0x24) { Send-Re0Input -Keys Enter -TtlFrames 3 | Out-Null; Start-Sleep -Milliseconds 500 }
        else { Start-Sleep -Milliseconds 150 }
    }
    "Title-Continue ${I}: timed out ($(Phase $I))"
}
# The title's idle timer flags (title +0x29C: 1 running, 2 expired, 4 paused): the loader pauses it (4) on
# a connected guest, so no attract demo starts. -1 = no title object.
function TitleTimer([string]$I) { $l = & $Insp -p $I title; if ("$l" -match 'object 0x([0-9A-F]+)') { $v = & $Insp -p $I "u32 0x$($Matches[1])+0x29C"; if ("$v" -match '^\s*(\d+)') { [int]$Matches[1] } else { -2 } } else { -1 } }
# The last join's resume skew in ms (the host's freeze-off tick minus the guest's; > 0 = the guest first).
function JoinSkew { $a = (Log A 1 'freeze: off') -replace '.*tick (\d+).*', '$1'; $b = (Log B 1 'freeze: off') -replace '.*tick (\d+).*', '$1'; [int64]$a - [int64]$b }
# A mid-game join again with A playing on: B restarted dormant, invited from its title; returns the skew.
# ~17 s (B's boot ~3 s, the record's load ~10 s).
function Rejoin-B {
    Stop-I B; Start-DormantI B | Out-Null
    $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d) { $t = TitleState B; if ($t -and $t.State -ge 7) { break }; try { CoopSkip B 1 } catch {}; Start-Sleep -Milliseconds 300 }
    Invite B A; $null = Wait-Log A 'join: (resumed|the guest is in)' 40; $null = Wait-Log B 'join: resumed' 5; Start-Sleep -Milliseconds 200
    JoinSkew
}
# The last mid-game join on the host: how long it sat frozen (its "freeze: off after N s"), whether the guest
# skipped its start caption (M19 follow-up: no vote, the host is frozen for it) and the resume skew in ms.
function Join-Freeze([string]$HostI = 'A', [string]$GuestI = 'B') {
    $off = "$(Log $HostI 1 'freeze: off after')"; $sec = if ($off -match 'after ([\d.]+) s') { [double]$Matches[1] } else { -1 }
    [pscustomobject]@{ HostFrozen = $sec; GuestSkipped = [bool](Log $GuestI 1 'start caption skipped here'); Skew = JoinSkew }
}
# One dormant instance (the other keeps running).
function Start-DormantI([string]$I) {
    if (Proc $I) { throw "$I already running" }
    $d = "$CoopRoot\$I"; if (Test-Path "$d\enhanced.log") { Move-Item "$d\enhanced.log" "$d\enhanced-prev.log" -Force }
    $global:M14Marks[$I] = 0
    Start-GameExe $I
    for ($t = 0; $t -lt 240; $t++) { $p = Proc $I; if ($p) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break } }; Start-Sleep -Milliseconds 250 }
    [M14.Win]::MoveNoActivate((Hwnd $I), $(if ($I -eq 'A') { 0 } else { 1300 }), 0)
    if (Wait-Log $I 'invite: our local lobby' 30) { return $true }
    # Stalled at Steam's start (see Start-Dormant): once more.
    $p = Proc $I; if ($p -and $p.Path -like "$CoopRoot\*") { $p.Kill(); [void]$p.WaitForExit(10000) }
    if (Test-Path "$d\enhanced.log") { Move-Item "$d\enhanced.log" "$d\enhanced-prev.log" -Force }
    $global:M14Marks[$I] = 0
    Start-GameExe $I
    for ($t = 0; $t -lt 240; $t++) { $p = Proc $I; if ($p) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break } }; Start-Sleep -Milliseconds 250 }
    [M14.Win]::MoveNoActivate((Hwnd $I), $(if ($I -eq 'A') { 0 } else { 1300 }), 0)
    [bool](Wait-Log $I 'invite: our local lobby' 30)
}

# ==== M19: closing the game, the session's end, Load Game in step, the room-entry text vote ==========
# Closes instance $I the way the window's X does (WM_CLOSE through CloseMainWindow, no focus) and reports how
# it ended: seconds to exit, the exit code (0 = clean, 0xC0000005 = crashed), the log's shutdown lines and a
# crash dump written meanwhile (%LOCALAPPDATA%\CrashDumps). Kills it only after $TimeoutSec (a hang).
function Close-Check([string]$I, [double]$TimeoutSec = 20) {
    $p = Proc $I; if (-not $p) { return "Close-Check ${I}: not running" }
    if ($p.Path -notlike $CoopSafe) { throw 'refusing' }
    $null = $p.Handle # keeps the exit code readable
    if (Has-Bot $I) { try { Use-Re0Instance -Instance $I; Disconnect-Re0Bot } catch {} }
    $dumps = "$env:LOCALAPPDATA\CrashDumps"; $before = @(Get-ChildItem $dumps -Filter 're0hd*' -ErrorAction SilentlyContinue | % Name)
    $sw = [Diagnostics.Stopwatch]::StartNew(); [void]$p.CloseMainWindow()
    $hung = -not $p.WaitForExit([int]($TimeoutSec * 1000))
    if ($hung) { $p.Kill(); [void]$p.WaitForExit(10000) }
    $sec = $sw.Elapsed.TotalSeconds; $code = try { $p.ExitCode } catch { $null }
    Start-Sleep -Milliseconds 300
    $new = @(Get-ChildItem $dumps -Filter 're0hd*' -ErrorAction SilentlyContinue | ?{ $before -notcontains $_.Name } | % Name)
    $tail = Get-Content "$CoopRoot\$I\enhanced.log" -Tail 12 | Select-String 'shutdown|unloading|disconnected|left' | % { $_.Line -replace '^\[[^\]]*\]\s*', '' }
    [pscustomobject]@{ I = $I; Sec = [math]::Round($sec, 2); Exit = if ($null -ne $code) { '0x{0:X8}' -f ([int64]$code -band 0xFFFFFFFFL) } else { '?' }
        Hung = $hung; Dumps = ($new -join ','); Log = ($tail -join ' | ') }
}
# Both dormant with the local lobby, both at the title's "Press any key" or later (Esc through the logos).
# $Insts: only those (an instance in a game has no title: Wait-Titles A while B plays).
function Wait-Titles([double]$TimeoutSec = 30, [string[]]$Insts = @('A', 'B')) {
    $d = (Get-Date).AddSeconds($TimeoutSec); $ok = @{}; foreach ($i in $Insts) { $ok[$i] = $false }
    while ((Get-Date) -lt $d -and ($ok.Values -contains $false)) {
        foreach ($i in $Insts) { if (-not $ok[$i]) { $t = TitleState $i; if ($t -and $t.State -ge 6) { $ok[$i] = $true } else { try { CoopSkip $i 1 } catch {} } } }
        Start-Sleep -Milliseconds 250
    }
    -not ($ok.Values -contains $false)
}
# Invites B to A's lobby and waits until both are live and connected; seconds.
function Link-BA([double]$TimeoutSec = 20) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invite B A
    $a = Wait-Log A 'session is live as host' $TimeoutSec; $b = Wait-Log B 'guest: connected: the session is live' $TimeoutSec
    if (-not ($a -and $b)) { Write-Host "Link-BA: not live (A $([bool]$a), B $([bool]$b))" }
    [math]::Round($sw.Elapsed.TotalSeconds, 1)
}
# $Guest gets an invite to $HostI's lobby and both wait until live; seconds (Link-BA is Link B A).
function Link([string]$Guest, [string]$HostI, [double]$TimeoutSec = 20) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invite $Guest $HostI
    $a = Wait-Log $HostI 'session is live as host' $TimeoutSec; $b = Wait-Log $Guest 'guest: connected: the session is live' $TimeoutSec
    if (-not ($a -and $b)) { Write-Host "Link ${Guest}->${HostI}: not live (host $([bool]$a), guest $([bool]$b))" }
    [math]::Round($sw.Elapsed.TotalSeconds, 1)
}
# M19: what's left of a session on $I: the invite view, the status line, the zap patch byte (0x0F = in the
# game's own code, 0x90 = co-op's patch) and the title's idle timer.
function SessionLeft([string]$I) {
    $s = InviteState $I; $zap = & $Insp -p $I 'u8 0x60935F'; $st = & $Insp -p $I coop
    $status = if ("$st" -match 'status "([^"]*)"') { $Matches[1] } else { '?' }
    [pscustomobject]@{ I = $I; Session = $s.Session; Stage = $s.Stage; Lobby = ('0x{0:X}' -f $s.Lobby); Status = $status
        Zap = ("$zap" -replace '.*=\s*', '' -replace '\s.*', ''); Area = (AreaOf $I) }
}
# Waits for $I's live session to end (the M19 log line); seconds or -1.
function Wait-SessionEnd([string]$I, [double]$TimeoutSec = 30) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $l = Wait-Log $I 'invite: the session as \w+ ended' $TimeoutSec
    if ($l) { [math]::Round($sw.Elapsed.TotalSeconds, 1) } else { -1 }
}
# A linked pair at the title: $HostI starts a New Game at once (CoopTest 11, once its title is idle: Esc past an
# attract movie), the guest follows, the opening is skipped on both (direct skip); returns when both play in
# tr07. Seconds.
function Host-NewGame([string]$HostI = 'A', [string]$GuestI = 'B', [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds(20)
    while ((Get-Date) -lt $d) {
        $t = TitleState $HostI
        if ($t -and ($t.State -eq 7 -or $t.State -eq 0x20)) { Act4 $HostI CoopTest 11 1 | Out-Null; break }
        try { CoopSkip $HostI 1 } catch {}; Start-Sleep -Milliseconds 250
    }
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if ((Room $HostI) -eq 7 -and (PhaseNo $HostI) -eq 1 -and (Room $GuestI) -eq 7 -and (PhaseNo $GuestI) -eq 1) { break }
        try { CoopSkip $HostI 1; CoopSkip $GuestI 1 } catch {}; Start-Sleep -Milliseconds 400
    }
    [math]::Round($sw.Elapsed.TotalSeconds, 1)
}
# M19: when each instance's start caption opened and when its room started playing (sRoomControl +0x120, the
# room start's step: 1 = the caption is up, >= 2 after it), polled every ~60 ms; seconds from the call. Returns
# once all play, or after $TimeoutSec. Start it before the caption opens (Title-Continue returns in time).
# $Votes: @{ B = 1.0; A = 2.0 } = the skip input (CoopTest 6, a vote) on B 1 s after all captions opened, on A 2 s after.
function Caption-Times([string[]]$Insts = @('A', 'B'), [double]$TimeoutSec = 90, [hashtable]$Votes = @{}) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $r = @{}; $voted = @{}; $allOpen = $null
    foreach ($i in $Insts) { $r[$i] = [pscustomobject]@{ I = $i; Open = $null; Play = $null } }
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec -and @($r.Values | ?{ $null -eq $_.Play }).Count -gt 0) {
        foreach ($i in $Insts) {
            $x = $r[$i]; if ($null -ne $x.Play) { continue }
            $v = & $Insp -p $i 'area ; u32 [0xDCBEB4]+0x120'
            if ("$($v[0])" -match '^area game\b') {
                $st = if ("$($v[1])" -match '^\s*(\d+)') { [int]$Matches[1] } else { -1 }
                $t = [math]::Round($sw.Elapsed.TotalSeconds, 2)
                if ($st -eq 1 -and $null -eq $x.Open) { $x.Open = $t }
                if ($st -ge 2 -and $null -ne $x.Open) { $x.Play = $t }
            }
        }
        if ($null -eq $allOpen -and @($r.Values | ?{ $null -eq $_.Open }).Count -eq 0) { $allOpen = $sw.Elapsed.TotalSeconds }
        if ($null -ne $allOpen) { foreach ($k in $Votes.Keys) { if (-not $voted[$k] -and $sw.Elapsed.TotalSeconds -ge $allOpen + $Votes[$k]) { CoopSkip $k; $voted[$k] = [math]::Round($sw.Elapsed.TotalSeconds, 2); Write-Host "vote $k at $($voted[$k]) s: $(StatusOf $k)" } } }
        Start-Sleep -Milliseconds 30
    }
    $r.Values | sort I
}
# M19: the start caption's state on $I: the room start's step (sRoomControl +0x120) and the message's phase
# (uGUIInGameMessage +0x284: 0 typing, 5 the full text held, 7 closed).
function CaptionState([string]$I) { $v = & $Insp -p $I 'u32 [0xDCBEB4]+0x120 ; u32 [[0xE2DAA4]+0x3B0]+0x284'; "step $("$($v[0])" -replace '\s.*','') msg $("$($v[1])" -replace '\s.*','')" }
# The loader's status line on $I (the co-op view's status).
function StatusOf([string]$I) { $st = & $Insp -p $I coop; if ("$st" -match 'status "([^"]*)"') { $Matches[1] } else { '?' } }
# M19: the last start caption's release skew in ms (the host's release tick minus the guest's; > 0 = the guest first).
function CaptionSkew([string]$HostI = 'A', [string]$GuestI = 'B') { $a = "$(Log $HostI 1 'caption \d+: released')" -replace '.*tick (\d+).*', '$1'; $b = "$(Log $GuestI 1 'caption \d+: released')" -replace '.*tick (\d+).*', '$1'; if ($a -match '^\d+$' -and $b -match '^\d+$') { [int64]$a - [int64]$b } else { 'no release logged' } }

# ==== Demo 26 crash (array.h:50 at 0x618C94 on the guest): unpark spot and the demo end's camera cut ======
# Writes a float[3] position into a unit (re0-inspect --write): $Slot 0x2C = the controlled unit, 0x3C = the partner.
function Set-Pos([string]$I, [double]$X, [double]$Y, [double]$Z, [string]$Slot = '0x2C') {
    $hex = (@($X, $Y, $Z) | % { [BitConverter]::GetBytes([single]$_) | % { $_.ToString('X2') } }) -join ''
    & $Insp -p $I --write write "[[0xDCBF3C]+$Slot]+0x40" $hex | Out-Null
}
# The guard's probe: a separate process (re0-inspect only, no bot pipe) waits until $I plays demo $Demo, then
# puts $I's controlled unit at ($X, $Y, $Z) (default: where the old unpark put the guest's Billy, outside
# tr0f's car and every camera zone). Run Join-Fast2 meanwhile; the demo's end must log
# "camera: a demo's end found no camera zone" on $I and no assert.
function Start-OutOfZoneProbe([string]$I = 'B', [int]$Demo = 26, [double]$X = 6683.2, [double]$Y = 250, [double]$Z = -108.6, [double]$TimeoutSec = 180) {
    $hex = (@($X, $Y, $Z) | % { [BitConverter]::GetBytes([single]$_) | % { $_.ToString('X2') } }) -join ''
    $cmd = "`$d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt `$d) { `$c = & '$Insp' -p $I 'phase ; coop'; " +
        "if (`"`$c`" -match 'phase 10 ' -and `"`$c`" -match 'kind 1 id $Demo\b') { Start-Sleep -Milliseconds 300; & '$Insp' -p $I --write write '[[0xDCBF3C]+0x2C]+0x40' $hex | Out-Null; break }; Start-Sleep -Milliseconds 100 }"
    Start-Process pwsh -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile', '-Command', $cmd
}

# ==== Player push (player_push.h): is the other player's character solid? ===========================
# Both characters as one instance sees them: controlled / partner with X, Y, Z and +0x16EC (coll).
function PlayersXZ([string]$I) {
    $o = @{}
    & $Insp -p $I players | % { if ($_ -match '^(controlled|partner)\s+(\w+)\s.*pos \((-?\d+),(-?\d+),(-?\d+)\).*coll 0x([0-9A-F]+)') {
        $o[$Matches[1]] = [pscustomobject]@{ Name = $Matches[2]; X = [int]$Matches[3]; Y = [int]$Matches[4]; Z = [int]$Matches[5]; Coll = $Matches[6] } } }
    $o
}
# Centre distance between the two characters on instance $I (contact is 50: radii 22 + 28).
function Gap([string]$I) { $p = PlayersXZ $I; $dx = $p.controlled.X - $p.partner.X; $dz = $p.controlled.Z - $p.partner.Z; [int][math]::Sqrt($dx * $dx + $dz * $dz) }
# One line: each screen's own character, its puppet, the gap and the puppet's coll bits.
function PushLine([string]$Tag = '') {
    $a = PlayersXZ A; $b = PlayersXZ B
    $ga = [int][math]::Sqrt([math]::Pow($a.controlled.X - $a.partner.X, 2) + [math]::Pow($a.controlled.Z - $a.partner.Z, 2))
    $gb = [int][math]::Sqrt([math]::Pow($b.controlled.X - $b.partner.X, 2) + [math]::Pow($b.controlled.Z - $b.partner.Z, 2))
    "{0,-8} A: R({1},{2}) B({3},{4}) gap {5} coll {6} | B: B({7},{8}) R({9},{10}) gap {11} coll {12}" -f $Tag, $a.controlled.X, $a.controlled.Z,
        $a.partner.X, $a.partner.Z, $ga, $a.partner.Coll, $b.controlled.X, $b.controlled.Z, $b.partner.X, $b.partner.Z, $gb, $b.partner.Coll
}
# Places $I's own character at (X, Z) (its current Y) facing (FaceX, FaceZ).
function Place([string]$I, [double]$X, [double]$Z, [double]$FaceX, [double]$FaceZ) {
    $p = (PlayersXZ $I).controlled
    Tp $I $X $p.Y $Z ([math]::Atan2($FaceX - $X, $FaceZ - $Z) * 180 / [math]::PI)
}
# Holds a key on each walker for $Ms (@{ A = 'S'; B = 'W' }; the controls are camera-relative: in tr21 at
# x 6790..6970 z 180..230, S walks along +x, W along -x) and prints PushLine every $EveryMs.
function Push-Watch([hashtable]$Walkers, [int]$Ms = 1500, [int]$EveryMs = 150) {
    foreach ($w in $Walkers.Keys) { Bot $w; Send-Re0Input -Keys $Walkers[$w] -TtlFrames ([int]($Ms * 60 / 1000)) | Out-Null }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $Ms + 600) { PushLine ("{0,5}ms" -f $sw.ElapsedMilliseconds); Start-Sleep -Milliseconds $EveryMs }
}
# Records both screens at ~15 ms (re0-inspect watch players) while $Walkers walk (as Push-Watch), then
# sums each screen up: the smallest gap, the time spent overlapping (gap < 46: deeper than 4 units),
# and the puppet's jitter (direction reversals of more than 2 units within 100 ms). $Action runs once the
# recording runs (a warp, a teleport); only samples with both characters in the same room count.
function Push-Record([hashtable]$Walkers = @{}, [int]$Ms = 2000, [string]$Tag = 'case', [scriptblock]$Action = $null) {
    $files = @{}
    $procs = foreach ($i in 'A', 'B') {
        $f = Join-Path $env:TEMP "push-$i.txt"; $files[$i] = $f
        Start-Process $Insp -ArgumentList '-p', $i, '-t', ([string](($Ms + 1500) / 1000)), 'watch', 'players', '15' -RedirectStandardOutput $f -WindowStyle Hidden -PassThru
    }
    Start-Sleep -Milliseconds 300
    if ($Action) { & $Action | Out-Null }
    foreach ($w in $Walkers.Keys) { Bot $w; Send-Re0Input -Keys $Walkers[$w] -TtlFrames ([int]($Ms * 60 / 1000)) | Out-Null }
    $procs | % { $_.WaitForExit(($Ms + 5000)) | Out-Null }
    foreach ($i in 'A', 'B') {
        $rows = Get-Content $files[$i] | % {
            if ($_ -match '^\s*([\d.]+)\s.*controlled\s+\w+\s+room (\S+)\s+pos \((-?\d+),(-?\d+),(-?\d+)\).*partner\s+\w+\s+room (\S+)\s+pos \((-?\d+),(-?\d+),(-?\d+)\).*coll 0x([0-9A-F]+)' -and
                $Matches[2] -eq $Matches[6] -and [math]::Abs([int]$Matches[4] - [int]$Matches[8]) -lt 1000) {
                [pscustomobject]@{ T = [double]$Matches[1]; X = [int]$Matches[3]; Z = [int]$Matches[5]; PX = [int]$Matches[7]; PZ = [int]$Matches[9]; Coll = $Matches[10] } } }
        if (-not $rows) { "$Tag ${i}: no samples"; continue }
        $gaps = $rows | % { [math]::Sqrt([math]::Pow($_.X - $_.PX, 2) + [math]::Pow($_.Z - $_.PZ, 2)) }
        $min = ($gaps | Measure-Object -Minimum).Minimum
        $deep = 0.0; for ($k = 1; $k -lt $rows.Count; $k++) { if ($gaps[$k - 1] -lt 46) { $deep += $rows[$k].T - $rows[$k - 1].T } }
        # Jitter: the own character moving back and forth (a push and a snap back) within 100 ms.
        $rev = 0
        for ($k = 2; $k -lt $rows.Count; $k++) {
            $ax = $rows[$k - 1].X - $rows[$k - 2].X; $az = $rows[$k - 1].Z - $rows[$k - 2].Z; $bx = $rows[$k].X - $rows[$k - 1].X; $bz = $rows[$k].Z - $rows[$k - 1].Z
            if (($rows[$k].T - $rows[$k - 2].T) -lt 0.1 -and ($ax * $bx + $az * $bz) -lt -4 -and [math]::Abs($ax) + [math]::Abs($az) -gt 2 -and [math]::Abs($bx) + [math]::Abs($bz) -gt 2) { $rev++ } }
        $colls = ($rows | % Coll | Select-Object -Unique) -join ','
        $last = $rows[-1]
        $first = $rows[0]
        "{0} {1}: first together at {2:F2} s: own ({3},{4}) other ({5},{6}) gap {7:F0}" -f $Tag, $i, $first.T, $first.X, $first.Z, $first.PX, $first.PZ, $gaps[0]
        $tl = @(); $next = $first.T; for ($k = 0; $k -lt $rows.Count; $k++) { if ($rows[$k].T -ge $next) { $tl += "{0:F1}s:{1:F0}" -f ($rows[$k].T - $first.T), $gaps[$k]; $next += 0.25 } }
        "{0} {1}: gap every 0.25 s: {2}" -f $Tag, $i, ($tl -join ' ')
        "{0} {1}: {2} samples, min gap {3:F0}, overlapping >4 for {4:F2} s, reversals {5}, coll {6}, end own ({7},{8}) other ({9},{10})" -f $Tag, $i,
            $rows.Count, $min, $deep, $rev, $colls, $last.X, $last.Z, $last.PX, $last.PZ
    }
}
# The controlled and partner characters' grab phase (+0x69CC) and +0x16EC bits on $I (0x100/0x200: damage
# and grab states, 0x1 not solid, 0x8 own push-out off), as one string.
function GrabState([string]$I) {
    $v = & $Insp -p $I 'u32 [[0xDCBF3C]+0x2C]+0x69CC ; u32 [[0xDCBF3C]+0x2C]+0x16EC ; u32 [[0xDCBF3C]+0x3C]+0x69CC ; u32 [[0xDCBF3C]+0x3C]+0x16EC ; u32 [[[0xDCBF3C]+0x2C]+0x67B8]+0x8'
    $n = @($v | % { if ("$_" -match '\(0x([0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } else { 0 } })
    "own grab {0} bits 0x{1:X} think {4}, other grab {2} bits 0x{3:X}" -f $n[0], $n[1], $n[2], $n[3], $n[4]
}
# Polls both until either player is grabbed (grab phase != 0) or $TimeoutSec passes; prints each change.
function Wait-Grab([double]$TimeoutSec = 40) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $last = ''
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $s = "A: $(GrabState A) | B: $(GrabState B)"
        if ($s -ne $last) { "{0,5:N1}s {1}" -f $sw.Elapsed.TotalSeconds, $s; $last = $s }
        if ($s -match 'own grab [1-9]') { return }
        Start-Sleep -Milliseconds 100
    }
}
function PushLog([int]$N = 4) { foreach ($i in 'A', 'B') { Log $i $N 'puppet (solid|not solid)' | % { "  $i $_" } } }
# The player push cases after Join-Fast2 (both in tr21), each timed: walking into the other one, both
# walking, a teleport onto the other one (open floor, then against the west wall), and a door (WarpRoom
# entry 0) onto the other one, host first (tr22) and guest first (back to tr21).
function Test-PlayerPush {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Place B 6965 187 6790 230; Place A 6790 230 6965 187; Start-Sleep -Milliseconds 500
    Push-Record @{ A = 'S' } 2000 'A-into-B'; PushLog 2; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Place A 6790 230 6965 187; Place B 6965 187 6790 230; Start-Sleep -Milliseconds 500
    Push-Record @{ B = 'W' } 2500 'B-into-A'; PushLog 2; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Place A 6790 210 6965 210; Place B 6965 210 6790 210; Start-Sleep -Milliseconds 500
    Push-Record @{ A = 'S'; B = 'W' } 1500 'both'; PushLog 2; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Place A 6900 200 6900 400; Place B 6800 120 6800 400; Start-Sleep -Milliseconds 800
    Push-Record @{} 2000 'tp-open' { $b = (PlayersXZ B).controlled; Tp A $b.X $b.Y $b.Z }; PushLog 3; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Place A 6900 200 6900 400; Place B 6690 320 6400 320; Start-Sleep -Milliseconds 300
    Bot B; Send-Re0Input -Keys W -TtlFrames 20 | Out-Null; Start-Sleep -Milliseconds 700
    $b = (PlayersXZ B).controlled
    Push-Record @{} 2000 'tp-wall' { Tp A ($b.X + 8) $b.Y $b.Z }; PushLog 3
    Push-Record @{ A = 'S' } 1500 'tp-wall-walk-off'; PushLog 2; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Warp A 34 0; Wait-Room A 34 20 | Out-Null; Wait-Settled 5 @('A') | Out-Null; Start-Sleep -Milliseconds 1500
    Push-Record @{} 3000 'door-host-first' { Warp B 34 0 }; PushLog 3; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
    Warp B 33 0; Wait-Room B 33 20 | Out-Null; Wait-Settled 5 @('B') | Out-Null; Start-Sleep -Milliseconds 1500
    Push-Record @{} 3000 'door-guest-first' { Warp A 33 0 }; PushLog 3; "  ({0:N1} s)" -f $sw.Elapsed.TotalSeconds
}
# The movement key (camera-relative controls) that takes $I's character towards (X, Z) from where it stands:
# each of W, S, A, D is tapped for 8 frames and the one whose step points most towards the target wins.
function Key-Toward([string]$I, [double]$X, [double]$Z) {
    $best = 'W'; $bestDot = -2
    foreach ($k in 'W', 'S', 'A', 'D') {
        $p0 = (PlayersXZ $I).controlled
        Bot $I; Send-Re0Input -Keys $k -TtlFrames 8 | Out-Null; Start-Sleep -Milliseconds 450
        $p1 = (PlayersXZ $I).controlled
        $mx = $p1.X - $p0.X; $mz = $p1.Z - $p0.Z; $tx = $X - $p0.X; $tz = $Z - $p0.Z
        $m = [math]::Sqrt($mx * $mx + $mz * $mz); $t = [math]::Sqrt($tx * $tx + $tz * $tz)
        if ($m -gt 1 -and $t -gt 1) { $dot = ($mx * $tx + $mz * $tz) / ($m * $t); if ($dot -gt $bestDot) { $bestDot = $dot; $best = $k } }
    }
    $best
}
# tr1e (WarpRoom 6 after the join; train zombies), both Invincible: the grabbed-to-be player goes next to the
# live zombies, the other to the west end (x 3237); once the first is grabbed (bits 0x200/0x300 or think 2),
# the other is teleported 90 units west of it and walks into the pair (S walks +x here). Prints where the
# grabbed player and every zombie were before and after, on the owner (A).
function Test-PlayerPushGrab([string]$Grabbed = 'A', [double]$TimeoutSec = 40) {
    $other = if ($Grabbed -eq 'A') { 'B' } else { 'A' }
    $zs = @(Enemies 'A' | ? { $_.Routine -eq 1 }); $zx = [int](($zs | Measure-Object X -Average).Average); $zz = [int](($zs | Measure-Object Z -Average).Average)
    $g0 = (PlayersXZ $Grabbed).controlled; $o = (PlayersXZ $other).controlled
    Tp $Grabbed ($zx - 120) $g0.Y 190; Tp $other 3237 $o.Y 190
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) { if ((GrabState $Grabbed) -match '^own grab \d+ bits 0x[23]|think 2') { break }; Start-Sleep -Milliseconds 100 }
    "grab on {0} after {1:N1} s: A: {2} | B: {3}" -f $Grabbed, $sw.Elapsed.TotalSeconds, (GrabState A), (GrabState B)
    $g = (PlayersXZ $Grabbed).controlled
    Enemies 'A' | ? Routine -eq 1 | % { "  zombie {0} before: ({1},{2}) sub {3}" -f $_.Slot, $_.X, $_.Z, $_.Sub }
    Tp $other ($g.X - 90) $o.Y $g.Z
    Start-Sleep -Milliseconds 200
    $key = Key-Toward $other $g.X $g.Z
    Tp $other ($g.X - 90) $o.Y $g.Z
    Start-Sleep -Milliseconds 200
    Push-Record @{ $other = $key } 2000 "grab-$Grabbed (walks with $key)"
    PushLog 3
    Enemies 'A' | ? Routine -eq 1 | % { "  zombie {0} after: ({1},{2}) sub {3}" -f $_.Slot, $_.X, $_.Z, $_.Sub }
    "after: A: {0} | B: {1}" -f (GrabState A), (GrabState B)
}

# ==== The puppet's grab and damage bits (coop/puppet_held.h) ==========================================
# One read of $I: its own character's think state/sub, grab phase and +0x16EC, and the partner's (on the
# room owner, the partner is the other player's puppet) grab phase, +0x16EC and status +0x68C4.
function HeldState([string]$I) {
    $v = & $Insp -p $I 'u32 [[[0xDCBF3C]+0x2C]+0x67B8]+0x8 ; u32 [[[0xDCBF3C]+0x2C]+0x67B8]+0xC ; u32 [[0xDCBF3C]+0x2C]+0x69CC ; u32 [[0xDCBF3C]+0x2C]+0x16EC ; u32 [[0xDCBF3C]+0x3C]+0x69CC ; u32 [[0xDCBF3C]+0x3C]+0x16EC ; i32 [[0xDCBF3C]+0x2C]+0x1030 ; u32 [[0xDCBF3C]+0x3C]+0x68C4'
    $n = @($v | % { if ("$_" -match '\(0x([0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } elseif ("$_" -match '^\s*(-?\d+)') { [uint32][int64]$Matches[1] } else { 0 } })
    [pscustomobject]@{ Think = $n[0]; Sub = $n[1]; Phase = $n[2]; Bits = $n[3]; PuppetPhase = $n[4]; PuppetBits = $n[5]; Hp = [int]$n[6]; PuppetStatus = $n[7] }
}
# tr1e after the join (Warp both to 30; the AI owner is whoever came in first): $Grabbed stands among the
# zombies, the other one (Invincible) at the west end. $Count times: waits until $Grabbed is in a damage
# state (think 2) on its own PC, then until it is back in think 0, and checks the owner's puppet of it: its
# +0x16EC bits 0x300 and grab phase must follow (set while held, 0 once released). The grabbed player's HP
# is put back after each round. Prints one line per round with the times; returns the number of rounds whose
# puppet bits were still set 1.5 s after the release.
function Test-RepeatGrab([string]$Grabbed = 'B', [string]$Owner = 'A', [int]$Count = 3, [double]$TimeoutSec = 40) {
    $other = if ($Grabbed -eq 'A') { 'B' } else { 'A' }
    Invincible $other 1
    $hp0 = (HeldState $Grabbed).Hp
    $zs = @(Enemies $Owner | ? { $_.Routine -in 1, 2, 3 -and $_.Hp -gt 0 }); $zx = [int](($zs | Measure-Object X -Minimum).Minimum)
    $g0 = (PlayersXZ $Grabbed).controlled; $o = (PlayersXZ $other).controlled
    Tp $other 3237 $o.Y 190; Tp $Grabbed ($zx - 100) $g0.Y 190
    $stuck = 0; $sw = [Diagnostics.Stopwatch]::StartNew()
    for ($k = 1; $k -le $Count; $k++) {
        $t0 = $sw.Elapsed.TotalSeconds; $held = $null
        while ($sw.Elapsed.TotalSeconds - $t0 -lt $TimeoutSec) { $s = HeldState $Grabbed; if ($s.Think -eq 2) { $held = $s; break }; Start-Sleep -Milliseconds 50 }
        if (-not $held) { "round {0}: no grab or hit on {1} in {2:N0} s; owner puppet phase {3} bits 0x{4:X}" -f $k, $Grabbed, $TimeoutSec, (HeldState $Owner).PuppetPhase, (HeldState $Owner).PuppetBits; $stuck++; break }
        $tHeld = $sw.Elapsed.TotalSeconds
        $p = HeldState $Owner
        $maxSub = $held.Sub; $maxPhase = $held.Phase; $ownerSet = ($p.PuppetBits -band 0x300) -ne 0
        while ($sw.Elapsed.TotalSeconds - $tHeld -lt 20) {
            $s = HeldState $Grabbed; if ($s.Sub -gt $maxSub) { $maxSub = $s.Sub }; if ($s.Phase -gt $maxPhase) { $maxPhase = $s.Phase }
            if (-not $ownerSet -and (((HeldState $Owner).PuppetBits -band 0x300) -ne 0)) { $ownerSet = $true }
            if ($hp0 -gt 0 -and $s.Hp -lt $hp0 / 2) { SetHp $Grabbed $hp0 }
            if ($s.Think -ne 2) { break }; Start-Sleep -Milliseconds 50
        }
        $tFree = $sw.Elapsed.TotalSeconds
        # The owner's puppet of it: bits 0x300 and status 0x1C0 clear and grab phase 0 within 1.5 s of the release.
        $clear = $null
        while ($sw.Elapsed.TotalSeconds - $tFree -lt 1.5) { $p = HeldState $Owner; if (($p.PuppetBits -band 0x300) -eq 0 -and $p.PuppetPhase -eq 0 -and ($p.PuppetStatus -band 0x1C0) -eq 0) { $clear = $sw.Elapsed.TotalSeconds; break }; Start-Sleep -Milliseconds 30 }
        if (-not $clear) { $stuck++ }
        $hpNow = (HeldState $Grabbed).Hp
        "round {0}: {1} held at {2:N1} s (sub up to {3}, grab phase up to {4}, owner puppet bits set while held: {5}), free after {6:N1} s, hp {7}; owner puppet {8}" -f $k, $Grabbed, $tHeld,
            $maxSub, $maxPhase, $ownerSet, ($tFree - $tHeld), $hpNow, $(if ($clear) { "clear {0:N2} s after the release" -f ($clear - $tFree) } else { "STILL phase $($p.PuppetPhase) bits 0x{0:X} status 0x{1:X}" -f $p.PuppetBits, $p.PuppetStatus })
        if ($hp0 -gt 0) { SetHp $Grabbed $hp0 }
        # Back among the zombies if a knock-down moved it away.
        $g = (PlayersXZ $Grabbed).controlled; $zs = @(Enemies $Owner | ? { $_.Routine -in 1, 2, 3 -and $_.Hp -gt 0 })
        if ($zs) { $near = ($zs | % { [math]::Abs($_.X - $g.X) + [math]::Abs($_.Z - $g.Z) } | Measure-Object -Minimum).Minimum; if ($near -gt 400) { $z = $zs[0]; Tp $Grabbed ($z.X - 100) $g.Y $z.Z } }
    }
    if ($hp0 -gt 0) { SetHp $Grabbed $hp0 }; Tp $Grabbed 3237 $g0.Y 120
    "Test-RepeatGrab: {0} rounds in {1:N1} s, {2} with the owner's puppet bits left set" -f $Count, $sw.Elapsed.TotalSeconds, $stuck
    $stuck
}
# Plain damage hits (no grab): $Count times the owner's nearest live enemy hits its puppet of $Hit through
# the damage entry (TestHit: CoopTest 8, group 3 index 0, the PlayerHit routing as for a real attack). Each
# round waits for $Hit's damage state on its own PC and its end, then checks the owner's puppet as
# Test-RepeatGrab does. Returns the number of rounds whose puppet was left held.
function Test-PuppetHit([string]$Hit = 'B', [string]$Owner = 'A', [int]$Count = 2) {
    $hp0 = (HeldState $Hit).Hp; $stuck = 0; $sw = [Diagnostics.Stopwatch]::StartNew()
    for ($k = 1; $k -le $Count; $k++) {
        $t0 = $sw.Elapsed.TotalSeconds
        TestHit $Owner 0 3 0
        $held = $false; $sub = 0
        while ($sw.Elapsed.TotalSeconds - $t0 -lt 5) { $s = HeldState $Hit; if ($s.Think -eq 2) { $held = $true; $sub = $s.Sub; break }; Start-Sleep -Milliseconds 30 }
        $p = HeldState $Owner; $ownerSet = ($p.PuppetBits -band 0x300) -ne 0
        $tHeld = $sw.Elapsed.TotalSeconds
        while ($held -and $sw.Elapsed.TotalSeconds - $tHeld -lt 10) { $s = HeldState $Hit; if (-not $ownerSet -and (((HeldState $Owner).PuppetBits -band 0x300) -ne 0)) { $ownerSet = $true }; if ($s.Think -ne 2) { break }; Start-Sleep -Milliseconds 30 }
        $tFree = $sw.Elapsed.TotalSeconds; $clear = $null
        while ($sw.Elapsed.TotalSeconds - $tFree -lt 1.5) { $p = HeldState $Owner; if (($p.PuppetBits -band 0x300) -eq 0 -and $p.PuppetPhase -eq 0 -and ($p.PuppetStatus -band 0x1C0) -eq 0) { $clear = $sw.Elapsed.TotalSeconds; break }; Start-Sleep -Milliseconds 30 }
        if (-not $clear) { $stuck++ }
        "hit {0}: {1} {2} (sub {3}) {4:N1} s after the request, free after {5:N1} s, owner puppet bits set while held: {6}; owner puppet {7}" -f $k, $Hit,
            $(if ($held) { 'in a damage state' } else { 'NOT in a damage state' }), $sub, ($tHeld - $t0), ($tFree - $tHeld), $ownerSet,
            $(if ($clear) { "clear {0:N2} s after the release" -f ($clear - $tFree) } else { "STILL phase $($p.PuppetPhase) bits 0x{0:X} status 0x{1:X}" -f $p.PuppetBits, $p.PuppetStatus })
        if ($hp0 -gt 0) { SetHp $Hit $hp0 }
        Start-Sleep -Milliseconds 300
    }
    "Test-PuppetHit: {0} hits in {1:N1} s, {2} with the owner's puppet left held" -f $Count, $sw.Elapsed.TotalSeconds, $stuck
    $stuck
}

# ==== Resync or join during a grab (coop/enemy_target.h) ==============================================
# The attr bit an owner's zombie sets (attrC +0x6848) to force its target onto $I's character: 0x2 Rebecca
# (A, the host), 0x4 Billy (B).
function ForcedBit([string]$I) { if ($I -eq 'A') { 2 } else { 4 } }
# The players' arrange nodes on $I (sArrange *0xDCC010): the rooms 0x4124A0 last stored for the controlled
# unit and the partner (+0x24FB0 / +0x24FB4, the scene's +8) with their node slots (+0x24FB8 / +0x24FBC), and
# the room list each node is in (node +0x04). A record's room init spawns the players from these lists.
function PlayerNodes([string]$I) {
    $q = 'i32 [0xDCC010]+0x24FB0 ; i32 [0xDCC010]+0x24FB4 ; i32 [0xDCC010]+0x24FB8 ; i32 [0xDCC010]+0x24FBC'
    foreach ($u in '0x2C', '0x3C') { $q += " ; ptr [0xDCBF3C]+$u ; i32 [[[0xDCBF3C]+$u]+0xFF4]+8 ; i32 [[0xDCBF3C]+$u]+0xFF0 ; i32 [0xDCC010]+0x28+0x5C*[[[0xDCBF3C]+$u]+0xFF0]+4" }
    $n = @(& $Insp -p $I $q | % { if ("$_" -match '^\s*0x([0-9A-F]+)') { [Convert]::ToInt64($Matches[1], 16) } elseif ("$_" -match '^\s*(-?\d+)') { [int64]$Matches[1] } else { -9 } })
    $unit = { param($k) if ($n[4 + $k * 4] -eq 0) { 'none' } else { "scene room {0}, node {1} in list {2}" -f $n[5 + $k * 4], $n[6 + $k * 4], $n[7 + $k * 4] } }
    "stored: controlled room {0} node {1}, partner room {2} node {3} | live: controlled {4}; partner {5}" -f $n[0], $n[2], $n[1], $n[3], (& $unit 0), (& $unit 1)
}
# The owner's live zombies (routine 1..3) whose attrC forces the target onto $I's character.
function ForcedOnto([string]$I, [string]$Owner = 'A') {
    $bit = ForcedBit $I
    $zs = @(Enemies $Owner | ? { $_.Routine -in 1, 2, 3 -and $_.Hp -gt 0 -and ($_.Type -le 0x1A -or $_.Type -ge 0x50) })
    if (-not $zs) { return @() }
    $v = @(& $Insp -p $Owner (($zs | % { "u32 0x$($_.Unit)+0x6848" }) -join ' ; '))
    for ($k = 0; $k -lt $zs.Count; $k++) { if ("$($v[$k])" -match '\(0x([0-9A-F]+)\)' -and ([Convert]::ToUInt32($Matches[1], 16) -band $bit)) { $zs[$k] } }
}
# The guest restarted with --join while the host plays on: it joins mid-game from its title and loads the
# host's record (the same load as a resync). Returns the seconds until it is in room $Room (or the room A is in
# now: A may have moved on, or be in a variant of it, tr0f 15 / tr21 33), playable; its cutscenes are skipped.
function Rejoin-BLan([int]$Room = 30, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Stop-I B; Set-Bot B $true; Start-I B "--join 127.0.0.1:$CoopPort --name B"; $global:M14Marks['B'] = 0
    $d = (Get-Date).AddSeconds($TimeoutSec); $ok = $false
    while ((Get-Date) -lt $d) {
        if (-not (Proc B)) { return -1 }
        $p = PhaseNo B
        # In the host's room, or (since the hand-back keeps the other character where it was, 16 Dec 2026) back in its own.
        if ($p -eq 1 -and ((Room B) -in @($Room, (Room A)) -or (Wait-Log B 'join: resumed' 0.01))) { $ok = $true; break }
        if ($p -in 10, 12, 13) { try { CoopSkip B 1 } catch {} }
        $t = TitleState B; if ($t -and $t.State -lt 7) { try { CoopSkip B 1 } catch {} }
        Start-Sleep -Milliseconds 200
    }
    if (-not $ok) { return -1 }
    [math]::Round($sw.Elapsed.TotalSeconds, 1)
}
# tr1e after the join (both warped to 30, A first: A owns the zombies). $Count rounds, each: $Grabbed stands
# by the zombies; once it is grabbed (think 2, sub >= 6 on its own PC) or, with -Attack, once an owner zombie
# forces its target onto it (attrC, ForcedOnto) while it is still free, the guest resyncs (CoopTest 14) or,
# with -Join, restarts and joins mid-game (Rejoin-BLan). Then: neither game crashed, the guest is back in
# tr1e, the grab or attack ended (the grabbed player's think left 2 within 15 s, the owner's puppet bits
# cleared) and the next round's grab came. A last grab is waited for after the last round. One line per
# round with the times and the guard log lines (left out / chose the nearer player); returns the failures.
function Test-ResyncGrab([string]$Grabbed = 'B', [string]$Owner = 'A', [int]$Count = 5, [switch]$Attack, [switch]$Join, [double]$TimeoutSec = 40) {
    $other = if ($Grabbed -eq 'A') { 'B' } else { 'A' }
    Invincible A 1; Invincible B 1
    $hp0 = (HeldState $Grabbed).Hp; $fail = 0; $sw = [Diagnostics.Stopwatch]::StartNew()
    # Both players' HP put back at half (a grab's damage comes as GrabEvent, past Invincible): cycle 5 ended in a
    # game over while a rejoined guest, whose Invincible hit the old bot pipe, was grabbed again and again.
    $hpOf = @{ A = (HeldState A).Hp; B = (HeldState B).Hp }; $alive = @{ At = 0.0 }
    $keepAlive = { if ($sw.Elapsed.TotalSeconds -ge $alive.At) { $alive.At = $sw.Elapsed.TotalSeconds + 0.4; foreach ($p in 'A', 'B') { if (Proc $p) { $h = Hp $p; if ($hpOf[$p] -gt 0 -and $h -lt $hpOf[$p] / 2) { SetHp $p $hpOf[$p] } } } } }
    # The host drops the guest's requests for its game for 3 s after a join resumes (SyncJoinResumed): no
    # resync trigger before $readyAt (round 5 of cycle 4 asked 1.7 s after the resume and was dropped).
    $readyAt = 0
    # The other player at the west end, the grabbed one 60 units west of the westmost standing zombie (100
    # units off, the zombies kept to the nearer other player for 40 s, cycle 3).
    $place = {
        $zs = @(Enemies $Owner | ? { $_.Routine -eq 1 -and $_.Hp -gt 0 } | Sort-Object X)
        if ($zs) { $g0 = (PlayersXZ $Grabbed).controlled; $o = (PlayersXZ $other).controlled
            Tp $other 3237 $o.Y 120; Tp $Grabbed ($zs[0].X - 60) $g0.Y $zs[0].Z }
    }
    for ($k = 1; $k -le $Count + 1; $k++) {
        & $place
        $t0 = $sw.Elapsed.TotalSeconds; $trig = $null; $what = ''; $placed = $t0
        while ($sw.Elapsed.TotalSeconds - $t0 -lt $TimeoutSec) {
            $s = HeldState $Grabbed
            if ($s.Think -ne 2 -and $sw.Elapsed.TotalSeconds - $placed -gt 8) { & $place; $placed = $sw.Elapsed.TotalSeconds }
            & $keepAlive
            if ($k -le $Count -and $sw.Elapsed.TotalSeconds -lt $readyAt) { Start-Sleep -Milliseconds 40; continue }
            if ($k -gt $Count) { if ($s.Think -eq 2) { $trig = $s; $what = "think 2 sub $($s.Sub)"; break } }
            elseif ($Attack) { if ($s.Think -ne 2) { $z = @(ForcedOnto $Grabbed $Owner); if ($z) { $trig = $s; $what = "zombie $($z[0].Slot) attacks (sub $($z[0].Sub)), $Grabbed free"; break } } }
            elseif ($s.Think -eq 2 -and $s.Sub -ge 6) { $trig = $s; $what = "grabbed (sub $($s.Sub), phase $($s.Phase))"; break }
            Start-Sleep -Milliseconds 40
        }
        if (-not $trig) { "round {0}: no {1} on {2} in {3:N0} s" -f $k, $(if ($Attack -and $k -le $Count) { 'attack' } else { 'grab' }), $Grabbed, $TimeoutSec; $fail++; break }
        $tTrig = $sw.Elapsed.TotalSeconds
        if ($k -gt $Count) {
            # The last grab after the resyncs: it must end too.
            $tEnd = $null; while ($sw.Elapsed.TotalSeconds - $tTrig -lt 15) { $s = HeldState $Grabbed; & $keepAlive; if ($s.Think -ne 2) { $tEnd = $sw.Elapsed.TotalSeconds; break }; Start-Sleep -Milliseconds 50 }
            "after the last round: {0} {1} at {2:N1} s (waited {3:N1} s), {4}" -f $Grabbed, $what, $tTrig, ($tTrig - $t0), $(if ($tEnd) { "free {0:N1} s later" -f ($tEnd - $tTrig) } else { $fail++; 'STILL held after 15 s' })
            break
        }
        MarkBoth
        if ($Join) { $load = Rejoin-BLan 30 } else {
            Resync B
            $d = (Get-Date).AddSeconds(40); $seen = $false; $load = -1
            while ((Get-Date) -lt $d) {
                if (-not (Proc B) -or -not (Proc A)) { break }
                if (-not $seen) { $seen = [bool](Wait-Log B 'loading the host''s save record' 0.05) }
                elseif ((Room B) -eq 30 -and (PhaseNo B) -eq 1) { $load = [math]::Round($sw.Elapsed.TotalSeconds - $tTrig, 1); break }
                Start-Sleep -Milliseconds 100
            }
        }
        $crash = @(foreach ($i in 'A', 'B') { if (-not (Proc $i)) { "$i gone" }; $c = Wait-Log $i 'CRASH|GAME ASSERT' 0.05; if ($c) { "${i}: $c" } })
        if ($crash -or $load -lt 0) { "round {0}: {1} at {2:N1} s; FAILED: {3}" -f $k, $what, $tTrig, $(if ($crash) { $crash -join '; ' } else { 'the guest not back in tr1e' }); $fail++; break }
        Wait-Settled 5 @('B') | Out-Null; $readyAt = $sw.Elapsed.TotalSeconds + 3.5; $tBack = $sw.Elapsed.TotalSeconds
        # A restarted guest's first bot call can hit the old pipe ("Pipe is broken"): once more.
        try { Invincible B 1 } catch { Start-Sleep -Milliseconds 300; Invincible B 1 }
        # The guest is Billy again, with the host's Rebecca as its partner (the record's room init spawned both).
        $pb = PlayersXZ B; $units = "B controls $($pb.controlled.Name), partner $(if ($pb.partner) { $pb.partner.Name } else { 'none' })"
        if ($pb.controlled.Name -ne 'Billy' -or -not $pb.partner) { $fail++ }
        # The grab or attack ends: the grabbed player's own think leaves 2 (within 15 s of the guest being
        # back: a join takes ~12 s), the owner's puppet bits clear.
        $tEnd = $null; while ($sw.Elapsed.TotalSeconds - $tBack -lt 15) { $s = HeldState $Grabbed; & $keepAlive; if ($s.Think -ne 2) { $tEnd = $sw.Elapsed.TotalSeconds; break }; Start-Sleep -Milliseconds 50 }
        $p = HeldState $Owner; $clear = $null; $tc = $sw.Elapsed.TotalSeconds
        while ($sw.Elapsed.TotalSeconds - $tc -lt 3) { $p = HeldState $Owner; if (($p.PuppetBits -band 0x300) -eq 0 -and $p.PuppetPhase -eq 0) { $clear = $true; break }; Start-Sleep -Milliseconds 50 }
        # Not clear but released since the trigger and held again: a new hit right after (the guest is back
        # among the zombies; final run, round 1: free on the resume, hit again 0.7 s later), not a stuck puppet.
        $again = -not $clear -and [bool](Wait-Log $Owner 'puppet free \(the remote player left' 0.05)
        if (-not $tEnd -or (-not $clear -and -not $again)) { $fail++ }
        $guard = @(foreach ($i in 'A', 'B') { $n = @(Get-Content "$CoopRoot\$i\enhanced.log" | Select-Object -Skip $global:M14Marks[$i] | Select-String 'left out until|chose the nearer player|arrange node \d+ moved').Count; if ($n) { "$i $n" } })
        "round {0}: {1} at {2:N1} s (waited {3:N1} s); {4} back in tr1e {5:N1} s later ({10}); {6} free {7}; owner puppet {8}; guard lines: {9}" -f $k, $what, $tTrig, ($tTrig - $t0),
            $(if ($Join) { 'rejoined, B' } else { 'resync, B' }), $load, $Grabbed, $(if ($tEnd) { "{0:N1} s after the trigger" -f ($tEnd - $tTrig) } else { 'NOT within 15 s' }),
            $(if ($clear) { 'clear' } elseif ($again) { "released, then held again by a new hit (phase $($p.PuppetPhase) bits 0x{0:X})" -f $p.PuppetBits } else { "STILL phase $($p.PuppetPhase) bits 0x{0:X}" -f $p.PuppetBits }), $(if ($guard) { $guard -join ', ' } else { 'none' }), $units
        if ($hp0 -gt 0) { SetHp $Grabbed $hp0 }
    }
    "Test-ResyncGrab: {0} rounds in {1:N1} s, {2} failed" -f $Count, $sw.Elapsed.TotalSeconds, $fail
    $fail
}
# The AI's partner grabbed when a guest's mid-game join resumes (the host crashed at 0x4FD370 80 ms after the
# resume, final run of the grab fix: the first driven frame cleared the attacker of a partner still in the AI's
# grab). $Count times: B quits; on A the AI's Billy is put 50 units from the westmost zombie until one grabs him
# (think 2, sub >= 6; his HP kept up); then B joins again (Rejoin-BLan) and the host must live on, with the
# think reset logged. tr1e, both Invincible, A owns the zombies. Returns the failures.
function Test-JoinAiGrabbed([int]$Count = 2, [double]$TimeoutSec = 40) {
    $fail = 0; $sw = [Diagnostics.Stopwatch]::StartNew()
    $partnerThink = { $v = @(& $Insp -p A 'u32 [[[0xDCBF3C]+0x3C]+0x67B8]+0x8 ; u32 [[[0xDCBF3C]+0x3C]+0x67B8]+0xC ; i32 [[0xDCBF3C]+0x3C]+0x1030')
        $n = @($v | % { if ("$_" -match '^\s*(-?\d+)') { [int]$Matches[1] } else { -1 } }); [pscustomobject]@{ Think = $n[0]; Sub = $n[1]; Hp = $n[2] } }
    for ($k = 1; $k -le $Count; $k++) {
        $t0 = $sw.Elapsed.TotalSeconds; Mark A
        Stop-I B
        if (-not (Wait-Log A 'partner is now AI' 15)) { "round {0}: the AI didn't take the partner" -f $k; $fail++; break }
        $hp0 = (& $partnerThink).Hp; $grabbed = $null; $placed = -10
        while ($sw.Elapsed.TotalSeconds - $t0 -lt $TimeoutSec) {
            $s = & $partnerThink
            if ($hp0 -gt 0 -and $s.Hp -lt $hp0 / 2) { & $Insp -p A --write write '[[0xDCBF3C]+0x3C]+0x1030' (([BitConverter]::GetBytes([int32]$hp0) | % { $_.ToString('X2') }) -join '') | Out-Null }
            if ($s.Think -eq 2 -and $s.Sub -ge 6) { $grabbed = $s; break }
            if ($s.Think -ne 2 -and $sw.Elapsed.TotalSeconds - $placed -gt 3) {
                $z = @(Enemies A | ? { $_.Routine -eq 1 -and $_.Hp -gt 0 } | Sort-Object X)
                if ($z) { $a = (PlayersXZ A).controlled; Tp A 3237 $a.Y 120; Set-Pos A ($z[0].X - 50) 0 $z[0].Z '0x3C' }
                $placed = $sw.Elapsed.TotalSeconds
            }
            Start-Sleep -Milliseconds 50
        }
        if (-not $grabbed) { "round {0}: the AI's Billy not grabbed in {1:N0} s" -f $k, $TimeoutSec; $fail++; break }
        $tg = $sw.Elapsed.TotalSeconds
        $load = Rejoin-BLan 30
        Start-Sleep -Milliseconds 500
        $aAlive = [bool](Proc A); $crash = if ($aAlive) { Wait-Log A 'CRASH|GAME ASSERT' 0.05 } else { 'A gone' }
        $reset = Wait-Log A 'think state \d+/\d+ reset to 0 for the network' 0.05
        if (-not $aAlive -or $crash -or $load -lt 0) { $fail++ }
        try { Invincible B 1 } catch { Start-Sleep -Milliseconds 300; try { Invincible B 1 } catch {} }
        "round {0}: AI's Billy grabbed (think 2/{1}) at {2:N1} s; B rejoined in {3} s; host {4}; {5}" -f $k, $grabbed.Sub, ($tg - $t0), $load,
            $(if ($crash) { "FAILED: $crash" } else { 'alive' }), $(if ($reset) { "reset logged: $($reset -replace '^\[.*?\] ', '')" } else { 'no reset logged (the grab had ended by the resume)' })
        if ($crash) { break }
    }
    "Test-JoinAiGrabbed: {0} rounds in {1:N1} s, {2} failed" -f $Count, $sw.Elapsed.TotalSeconds, $fail
    $fail
}

# ==== Mixed door skip: one PC skips the door, the other plays it in full ==================================
# Door skip is per PC (#138): a real door (tr07/tr1f west door, model 117, into tr06 entry 1) takes ~8.3 s with its
# animation, ~1.4 s skipped. tr06 T8 (type 6, camera cut 0; flag 73 guards it) runs Movie 2 on arrival. The mode is
# switched at run time (bot CoopTest 15), so one session runs every case: no ini is written, nothing to restore.
# Typical session: Deploy; Setup-Tr07; Join-Fast2; Test-MixedDoorSkip (all cases); Stop-Both.
function Set-DoorSkip([string]$I, [ValidateSet('off', 'always', 'press', 'ini')][string]$Mode) {
    Act4 $I CoopTest 15 (@{ off = 0; always = 1; press = 2; ini = -1 }[$Mode]) | Out-Null
}
# The log lines of $I since its Mark, and the seconds stamp of a log line ("[22:48:46.123    88.375 493776] ...": local time, seconds, thread id).
function LogSince([string]$I) { $l = Get-Content "$CoopRoot\$I\enhanced.log" -ReadCount 0; $from = if ($global:M14Marks.ContainsKey($I)) { $global:M14Marks[$I] } else { 0 }; if ($from -lt $l.Count) { $l[$from..($l.Count - 1)] } else { @() } }
function LogSec([string]$Line) { if ($Line -match '^\[(?:[\d:.]+\s+)?\s*([\d.]+)\s+\d+\]') { [double]$Matches[1] } else { [double]::NaN } }
# Phase, base room (tr06 = 6 whatever its variant) and position, from one re0-inspect call.
function DoorSample([string]$I) {
    $l = & $Insp -p $I 'phase ; players' 2>$null
    $ph = if ("$l" -match 'phase (-?\d+)') { [int]$Matches[1] } else { -1 }
    $st = if ("$l" -match 'state (0x[0-9A-F]+)') { $Matches[1] } else { '?' }
    $me = $l | ? { $_ -match '^controlled' } | Select-Object -First 1
    $room = if ($me -match 'room (\S+)') { $Matches[1] } else { '?' }
    $pos = if ($me -match 'pos \((-?\d+),-?\d+,(-?\d+)\)') { '{0},{1}' -f $Matches[1], $Matches[2] } else { '?' }
    [pscustomobject]@{ Phase = $ph; State = $st; Room = $room; Pos = $pos }
}
# Wait-Room for any of the room ids (a room and its variants, e.g. tr07 = 7 or 31).
function Wait-RoomIn([string]$I, [int[]]$Ids, [double]$TimeoutSec = 30) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { if ((Room $I) -in $Ids -and (PhaseNo $I) -eq 1) { return $true }; Start-Sleep -Milliseconds 100 }; $false }
# The room's live enemies (A owns them): HP 1 (Prep-Fight), then shots from whichever player isn't grabbed (a grabbed one
# can't shoot; a grab ignores Invincible, so HP is topped up between shots). The lying ones (routine 3) die at their first hit.
function Clear-Enemies([double]$TimeoutSec = 15) {
    $live = { @(Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -in 1, 2 }).Count }
    if (-not (& $live)) { return }
    Prep-Fight A | Out-Null
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((& $live) -and (Get-Date) -lt $d) { foreach ($i in 'A', 'B') { Kill-All $i 2 | Out-Null; SetHp A 150; SetHp B 250 } }
    # The last one dead can start a story event ~5 s later (tr1e: T9-T11, type 38, then Movie 8): wait for it, skip it,
    # and wait until both play again (only after a kill; later calls find no live enemy and return at once).
    $d = (Get-Date).AddSeconds(10); $seen = $false
    while ((Get-Date) -lt $d) { if (Skip-Event) { $seen = $true } elseif ($seen -and (Wait-Settled 0.3)) { break } else { Start-Sleep -Milliseconds 200 } }
    Wait-Settled 5 | Out-Null
}
# Both back in tr07 (A first, so A owns it), playable, topped up, Movie 2 unseen (flag 73) unless -Seen.
function Reset-Tr07([switch]$Seen) {
    $v = if ($Seen) { 1 } else { 0 }
    # tr07 is shown as its variant tr1f (31) at this point of the story.
    Warp A 7 0; Wait-RoomIn A 7, 31 20 | Out-Null; Warp B 7 0; Wait-RoomIn B 7, 31 20 | Out-Null; Wait-Settled 5 | Out-Null
    Flag A 73 $v; Flag B 73 $v
    # tr1f's zombies grab the player left alone there (a grab ignores Invincible, and a grabbed player's door press
    # does nothing): once per session, HP 1 and a shot (~2 s); the lying ones die at their first hit.
    Clear-Enemies
    Invincible A; Invincible B; SetHp A 150; SetHp B 250 # Rebecca (host), Billy (guest)
}
# One case. $SkipOn skips (always), the other plays the full door (off); None: both full. $First uses the door first,
# the other $DelaySec later (0: back to back). -Plain: Movie 2 already seen (flag 73), a door with no story trigger.
# Returns one result object; prints the timeline with -Show.
# -KeepMode: no CoopTest 15 (a build without it): each PC keeps its start-up mode (press: a full door when Action isn't
# pressed again), for the both-full cases on an older build.
function Run-DoorCase([string]$Name, [ValidateSet('A', 'B', 'None')][string]$SkipOn, [string]$First = 'A', [double]$DelaySec = 0,
    [switch]$Plain, [double]$TimeoutSec = 30, [switch]$Show, [switch]$KeepMode) {
    $second = if ($First -eq 'A') { 'B' } else { 'A' }
    $tc = [Diagnostics.Stopwatch]::StartNew()
    Reset-Tr07 -Seen:$Plain
    if (-not $KeepMode) { foreach ($i in 'A', 'B') { Set-DoorSkip $i $(if ($SkipOn -eq $i) { 'always' } else { 'off' }) } }
    # The barrier skips an event op reached within 10 s of the same event's end (playedMemoryMs): the previous
    # case's Movie 2. Wait that out (the skipping PC reaches the op ~1.4 s after its press).
    $memWait = 0
    if (-not $Plain -and $global:DoorCaseMovieEnd) { $memWait = [math]::Max(0, 9 - ((Get-Date) - $global:DoorCaseMovieEnd).TotalSeconds); if ($memWait -gt 0) { Start-Sleep -Milliseconds ([int]($memWait * 1000)) } }
    $setupSec = $tc.Elapsed.TotalSeconds
    Tp $First 4700 0 175 -90 | Out-Null
    Start-Sleep -Milliseconds 200
    MarkBoth
    $t = [Diagnostics.Stopwatch]::StartNew()
    Bot $First; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    # The door's zone is small: the second player takes the same spot once the first is in its door.
    $go2 = $DelaySec -le 0; if ($go2) { Tp $second 4700 0 175 -90 | Out-Null; Bot $second; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null }
    $ev = @{}; $last = @{ A = ''; B = '' }; $timeline = @(); $skipped = $false; $doneAt = $null
    while ($t.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $now = $t.Elapsed.TotalSeconds
        if (-not $go2 -and $now -ge $DelaySec) { Tp $second 4700 0 175 -90 | Out-Null; Bot $second; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; $go2 = $true; $timeline += ('{0,5:N1}s {1}: door pressed' -f $now, $second) }
        $s = @{ A = (DoorSample A); B = (DoorSample B) }
        foreach ($i in 'A', 'B') {
            $k = "{0} {1} {2}" -f $s[$i].Phase, $s[$i].State, $s[$i].Room
            if ($k -ne $last[$i]) { $timeline += ('{0,5:N1}s {1}: phase {2} {3} {4} at {5}' -f $now, $i, $s[$i].Phase, $s[$i].State, $s[$i].Room, $s[$i].Pos); $last[$i] = $k }
            if ($s[$i].Phase -ne 1 -and -not $ev.ContainsKey("left$i")) { $ev["left$i"] = $now }
            if ($s[$i].Phase -eq 1 -and $s[$i].Room -match '^tr(06|1e)' -and -not $ev.ContainsKey("in$i")) { $ev["in$i"] = $now }
            if ($s[$i].Phase -eq 12 -and -not $ev.ContainsKey("movie$i")) { $ev["movie$i"] = $now }
            SetHp $i $(if ($i -eq 'A') { 150 } else { 250 }) # zombie grabs get past Invincible
        }
        if (-not ((Proc A) -and (Proc B))) { $timeline += 'a game closed!'; break }
        if ($ev.ContainsKey('movieA') -and $ev.ContainsKey('movieB') -and -not $skipped) { $skipped = Skip-Event; $timeline += ('{0,5:N1}s movie on both: skipped ({1})' -f $t.Elapsed.TotalSeconds, $skipped) }
        elseif (-not $skipped -and ($ev.ContainsKey('movieA') -xor $ev.ContainsKey('movieB')) -and $now - ($ev['movieA'], $ev['movieB'] | ? { $_ -ne $null } | Select-Object -First 1) -gt 3) { $skipped = $true; Skip-Event | Out-Null; $timeline += ('{0,5:N1}s movie on one PC only: skipped' -f $now) }
        $settled = $s.A.Phase -eq 1 -and $s.B.Phase -eq 1 -and $s.A.State -eq '0x0' -and $s.B.State -eq '0x0' -and $s.A.Room -match '^tr(06|1e)' -and $s.B.Room -match '^tr(06|1e)'
        $movieDone = $Plain -or ($ev.ContainsKey('movieA') -and $ev.ContainsKey('movieB'))
        if ($settled -and $movieDone -and -not $doneAt) { $doneAt = $now }
        if ($doneAt -and $now - $doneAt -gt 1.0) { break }
        if ($settled -and -not $Plain -and -not $doneAt -and $ev.ContainsKey('inA') -and $ev.ContainsKey('inB') -and $now - [math]::Max($ev['inA'], $ev['inB']) -gt 8) { break } # no movie at all
    }
    $caseSec = $t.Elapsed.TotalSeconds
    if ($ev.ContainsKey('movieA') -or $ev.ContainsKey('movieB')) { $global:DoorCaseMovieEnd = Get-Date }
    # The logs: T8 runs (own and replayed), dropped replays, direct plays, door ends, the release, game over.
    $L = @{ A = @(LogSince A); B = @(LogSince B) }
    $r = [ordered]@{ Case = $Name; SkipOn = $SkipOn; First = $First; Delay = $DelaySec }
    foreach ($i in 'A', 'B') {
        $r["T8own$i"] = @($L[$i] | ? { $_ -match 'trigger tr06 T8 .*runs here' }).Count
        $r["T8replay$i"] = @($L[$i] | ? { $_ -match 'trigger tr06 T8 .*replayed from the other player \(started' }).Count
        $r["drop$i"] = @($L[$i] | ? { $_ -match 'replay of tr06 T8 dropped|tr06 T8 .*not replayed' }).Count
        $r["direct$i"] = @($L[$i] | ? { $_ -match 'Movie 2 in tr06 plays here directly' }).Count
        $r["door$i"] = ($L[$i] | ? { $_ -match 'door: done in' } | Select-Object -First 1) -replace '^.*door: done in (\d+) ms \(skip (\w+).*', '$1 ms ($2)'
        $r["over$i"] = @($L[$i] | ? { $_ -match 'game over|GameOver from|died' }).Count
    }
    # Host clock: the guest's lines shifted by the release (both log "event N release: start" within a frame).
    $relA = $L.A | ? { $_ -match 'event \d+ release: start' } | Select-Object -First 1; $relB = $L.B | ? { $_ -match 'event \d+ release: start' } | Select-Object -First 1
    $doorEndA = LogSec ($L.A | ? { $_ -match 'door: done in' } | Select-Object -First 1); $doorEndB = LogSec ($L.B | ? { $_ -match 'door: done in' } | Select-Object -First 1)
    if ($relA -and $relB) {
        $off = (LogSec $relA) - (LogSec $relB)
        $lastDoor = [math]::Max($doorEndA, $doorEndB + $off)
        $r.ReleaseAfterDoors = '{0:N2} s' -f ((LogSec $relA) - $lastDoor)
    }
    else { $r.ReleaseAfterDoors = if ($Plain) { '-' } else { 'no release' } }
    $r.Movie = if ($ev.ContainsKey('movieA') -and $ev.ContainsKey('movieB')) { 'A {0:N1} s, B {1:N1} s; both in tr06 {2:N1} s' -f $ev.movieA, $ev.movieB, [math]::Max($ev.inA, $ev.inB) } elseif ($Plain) { '-' } else { "A $($ev.movieA) B $($ev.movieB)" }
    $end = @{ A = (DoorSample A); B = (DoorSample B) }
    $r.End = 'A {0} {1} ({2}) | B {3} {4} ({5})' -f $end.A.Phase, $end.A.Room, $end.A.Pos, $end.B.Phase, $end.B.Room, $end.B.Pos
    $r.Gap = try { 'A sees {0}, B sees {1}' -f (Gap A), (Gap B) } catch { '?' }
    # The arrival collision: the later player lands on the arrival spot where the earlier one (or, on the earlier
    # one's PC, the later one's puppet during its door) stands; they pass through. Each walks off in turn: both move,
    # and the gap opens past contact (50) on both PCs.
    $okWalk = $true
    if ($Plain) {
        $p0 = @{ A = (PlayersXZ A).controlled; B = (PlayersXZ B).controlled }
        Clear-Enemies # Movie 2's run sets tr1e's enemy flags: its zombies grab a player standing at the door
        # Both arrive at (4618, 203) facing the door's wall (W walks into it): the one that landed on top steps back into
        # the room with S. WalkTo is no good here: from the arrival spot it took B through tr1e's door into tr20.
        Hold S 1200 $second
        $p1 = @{ A = (PlayersXZ A).controlled; B = (PlayersXZ B).controlled }
        $moved = foreach ($i in 'A', 'B') { [math]::Abs($p1[$i].X - $p0[$i].X) + [math]::Abs($p1[$i].Z - $p0[$i].Z) }
        $gA = Gap A; $gB = Gap B
        $okWalk = $moved[[int]($second -eq 'B')] -gt 60 -and $gA -gt 50 -and $gB -gt 50 -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1
        $r.Walk = 'moved A {0} B {1}; gap A sees {2}, B sees {3}' -f $moved[0], $moved[1], $gA, $gB
    }
    $okT8 = $Plain -or (($r.T8ownA + $r.T8replayA) -eq 1 -and ($r.T8ownB + $r.T8replayB) -eq 1)
    $okMovie = $Plain -or ($ev.ContainsKey('movieA') -and $ev.ContainsKey('movieB') -and $relA -and $relB -and (LogSec $relA) -ge [math]::Max($doorEndA, $doorEndB + $off) -and $r.directA -eq 0 -and $r.directB -eq 0)
    $okEnd = $end.A.Phase -eq 1 -and $end.B.Phase -eq 1 -and $r.overA -eq 0 -and $r.overB -eq 0
    $r.Pass = $okT8 -and $okMovie -and $okEnd -and $okWalk
    # After the counts: T8's run sets tr1e's enemy flags, and its zombies come after Movie 2 and grab a player at the door
    # in the next case. Killing them plays Movie 8 (tr06 T10, type 38): skipped here too.
    $tk = [Diagnostics.Stopwatch]::StartNew()
    if (-not $Plain -and $settled) { Clear-Enemies }
    $r.Times = 'setup {0:N1} s (played-memory wait {2:N1} s), case {1:N1} s, clean-up {3:N1} s' -f $setupSec, $caseSec, $memWait, $tk.Elapsed.TotalSeconds
    if ($Show) { $timeline | % { "  $_" } | Out-Host; foreach ($i in 'A', 'B') { $L[$i] | ? { $_ -match 'tr06 T8|Movie 2|event \d+ release|door: (tr|done)|replay of|puppet (not )?solid|give way|pass' } | % { "  ${i}: $_" } | Out-Host } }
    [pscustomobject]$r
}
# Every case of the mixed door skip from one session (both in tr07 after Join-Fast2). Door skip back to the ini after.
# A movie case first: the plain cases need tr06 as T8's run leaves it. With flag 73 set but T8 never run (a fresh game),
# tr06's type 38 triggers (T9-T11) play Movie 8 and its script ends in a game over. The plain cases sit between the
# movie ones (the played-memory wait is then mostly spent on them).
function Test-MixedDoorSkip([string[]]$Cases = @('HostSkips', 'PlainHostSkips', 'GuestSkips', 'PlainGuestSkips', 'BothFullGuestLate',
        'GuestFirstHostOvertakes', 'HostFirstGuestOvertakes'), [switch]$Show) {
    if (UserGame) { Write-Host 'note: the user game is running (never touched)' }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $res = foreach ($c in $Cases) {
        if (-not ((Proc A) -and (Proc B)) -or ((PhaseNo A) -lt 0 -and (PhaseNo B) -lt 0)) { Write-Host "Test-MixedDoorSkip: a game is gone or off the game; $c and the rest not run"; break }
        switch ($c) {
            'HostSkips' { Run-DoorCase $c A A 0 -Show:$Show }
            'GuestSkips' { Run-DoorCase $c B A 0 -Show:$Show }
            'BothFullGuestLate' { Run-DoorCase $c None A 6 -Show:$Show }
            'GuestFirstHostOvertakes' { Run-DoorCase $c A B 1 -Show:$Show }
            'HostFirstGuestOvertakes' { Run-DoorCase $c B A 1 -Show:$Show }
            'PlainHostSkips' { Run-DoorCase $c A A 0 -Plain -Show:$Show }
            'PlainGuestSkips' { Run-DoorCase $c B A 0 -Plain -Show:$Show }
        }
    }
    foreach ($i in 'A', 'B') { Set-DoorSkip $i ini }
    "Test-MixedDoorSkip: {0} cases in {1:N1} s, {2} failed" -f @($res).Count, $sw.Elapsed.TotalSeconds, @($res | ? { -not $_.Pass }).Count | Out-Host
    $res
}

# --- Splits (15 Dec 2026, night tests): the basement fall (split 7/8), the cable car (split 9/10), resync apart ---
# Roles: $RebI is the instance that plays Rebecca, $BilI Billy (Set-Roles; -Swap = host Billy).
function Thr([string]$I) { "$(& $Insp -p $I threads)" }
# dm02 T5's 70 V panel (Up Up Down Up Up) on $I (Rebecca's PC), driven by the script thread's pc.
function T5Pc([string]$I) { $o = Thr $I; if ($o -match 'room 88 T5 pc 0x([0-9A-F]+) op \S+ \(-?\d+\) step (\S+) depth (\d+)') { [pscustomobject]@{ Pc = [Convert]::ToInt32($Matches[1], 16); Step = $Matches[2]; Depth = [int]$Matches[3] } } else { $null } }
function MsgUi([string]$I) { $u = "$(& $Insp -p $I ui)"; if ($u -match 'msg vis (\d) phase (\d+) choice (-?\d+)/(\d+)') { [pscustomobject]@{ Vis = [int]$Matches[1]; Phase = [int]$Matches[2]; Choice = [int]$Matches[3] } } }
function Solve-Dm02([string]$I = 'A') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not (T5Pc $I) -or (T5Pc $I).Pc -eq 0x2A3) { Tp $I 1540 600 1730 180; Start-Sleep -Milliseconds 300 }
    $pcs = @(0x2AD, 0x2B5, 0x2BD, 0x2C5, 0x2CD); $plan = @(0, 0, 1, 0, 0); $done = 0
    for ($n = 0; $n -lt 120 -and $done -lt 5; $n++) {
        $p = T5Pc $I
        if ($done -eq 0 -and (-not $p -or $p.Pc -in 0x1ED, 0x2A3)) { K F 3 $I; continue }
        if ($p -and $p.Pc -eq $pcs[$done] -and (MsgUi $I).Phase -eq 4) {
            for ($r = 0; $r -lt 6 -and (MsgUi $I).Choice -ne $plan[$done]; $r++) { K $(if ($plan[$done]) { 'D' } else { 'A' }) 3 $I; Start-Sleep -Milliseconds 150 }
            K F 3 $I; $done++; continue
        }
        Start-Sleep -Milliseconds 120
    }
    "Solve-Dm02: $done switches in {0:N1} s" -f $sw.Elapsed.TotalSeconds
}

function Timer([string]$I) { $l = & $Insp -p $I 'f32 [0xDCBEBC]+0x2C'; if ("$l" -match '(-?[\d.]+)\s*$') { [math]::Round([double]$Matches[1] / 30, 2) } else { "$l" } }
function Timers { "A {0} s | B {1} s" -f (Timer A), (Timer B) }
function GsF([string]$I) { '0x{0:X}' -f (GsFlags $I) }
# Skip every event until both play again (phase 1, state 0) and stay so for $QuietSec.
function Skip-All([double]$TimeoutSec = 60, [double]$QuietSec = 2.5) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds($TimeoutSec); $quiet = $null
    while ((Get-Date) -lt $d) {
        $sk = $false; try { $sk = Skip-Event } catch { Write-Host "Skip-All: $_" }
        if ($sk) { $quiet = $null; continue }
        if ((Phase A) -match 'phase 1 main' -and (Phase B) -match 'phase 1 main') { if (-not $quiet) { $quiet = [Diagnostics.Stopwatch]::StartNew() } elseif ($quiet.Elapsed.TotalSeconds -ge $QuietSec) { break } } else { $quiet = $null }
        Start-Sleep -Milliseconds 200
    }
    "Skip-All: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
$global:RebI = 'A'; $global:BilI = 'B'
function Moved([string]$I, [int]$Ms = 800) { $p0 = (PlayersXZ $I).controlled; Hold W $Ms $I; $p1 = (PlayersXZ $I).controlled; [int][math]::Sqrt(($p1.X - $p0.X) * ($p1.X - $p0.X) + ($p1.Z - $p0.Z) * ($p1.Z - $p0.Z)) }
# From the joined state: the basement fall (split 7) up to Billy's 5:00 run with his map closed. $BillyRoom: where Billy
# waits (dm0b; sh06 = 42 takes dm02 T5's InRoomCheck 0x30000, sh06 branch: SetEnemyFlag 117, 0).
function Route-Fall([int]$BillyRoom = 97) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    # dm0b T5's boost (flag 204) with both in dm0b, then Rebecca into dm02: Billy waits from the flag on (he spectates her and
    # his PC follows her into dm02 until the panel's flag 192; 17 Dec 2026). Setting it before the warps made him wait from
    # wherever he was.
    Invincible A; Invincible B
    Warp $RebI 97 0; Warp $BilI $BillyRoom 0; Wait-Room $RebI 97 30 | Out-Null; Wait-Room $BilI $BillyRoom 30 | Out-Null; Wait-Settled 5 | Out-Null
    Flag $RebI 204 1; Start-Sleep -Milliseconds 500
    Warp $RebI 88 0; Wait-Room $RebI 88 30 | Out-Null; Wait-Settled 8 | Out-Null
    MarkBoth
    Solve-Dm02 $RebI | Out-Host
    $d = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $d) {
        $sk = $false; try { $sk = Skip-Event } catch { Write-Host "Route-Fall: $_" }
        if ($sk) { continue }
        if ((PhaseNo $BilI) -eq 11) { CoopSkip $BilI 1; Start-Sleep -Milliseconds 800; continue }
        if ((Wait-Log $RebI 'is out of play: spectating' 0.05) -and (Wait-Settled 0.5)) { break }
        Start-Sleep -Milliseconds 200
    }
    "Route-Fall: {0:N1} s (timer {1})" -f $sw.Elapsed.TotalSeconds, (Timers)
}
function PartnerLine([string]$I) { "$(& $Insp -p $I players | ? { $_ -match '^partner' })" }
# Billy's run ends: Billy (BilI) into dm05 entry 0 (inside T5's camera: the rescue starts), every event skipped.
function Route-Rescue {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    Warp $BilI 91 0; Wait-Room $BilI 91 20 | Out-Null
    Skip-All 90 | Out-Null
    "Route-Rescue: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
# Re-arm the fall in a joined session (after a rescue or from the join): story flags back, then Route-Fall.
function Rearm-Fall { foreach ($f in 10, 192, 197, 196, 284, 54) { Flag A $f 0 }; Flag A 48 1; Flag A 204 1; Start-Sleep -Milliseconds 300 }
function SetTimerTicks([string]$I, [single]$Ticks) { $hex = ([BitConverter]::GetBytes($Ticks) | % { $_.ToString('X2') }) -join ''; & $Insp -p $I --write write '[0xDCBEBC]+0x2C' $hex | Out-Null }
# Roles: -Swap = host Billy (A), guest Rebecca (B) through [coop] character=.
function Set-Roles([switch]$Swap) {
    if ($Swap) { Set-CoopDebug A 'character=billy'; Set-CoopDebug B 'character=rebecca'; $global:RebI = 'B'; $global:BilI = 'A' }
    else { Set-CoopDebug A ''; Set-CoopDebug B ''; $global:RebI = 'A'; $global:BilI = 'B' }
}
# Join-Fast2 with Rebecca on $RebI.
function Join-FastR {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $R = $RebI
    if (-not ((& $Insp -p $R 'flags 85') -match '= 1')) {
        MarkBoth; Warp $R 8 0
        $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and -not (EventOf $R).InEvent) { Start-Sleep -Milliseconds 150 }
        while ((Get-Date) -lt $d.AddSeconds(20)) { if (-not (Skip-Event)) { if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { break }; Start-Sleep -Milliseconds 150 } }
    }
    Flag $R 98 1; Start-Sleep -Milliseconds 300
    Warp $R 15 2
    if (-not (Wait-Room $R 15 20)) { return "Join-FastR: $R not in tr0f" }
    if (-not (Wait-Room $BilI 15 20)) { return "Join-FastR: $BilI didn't follow into tr0f" }; Start-Sleep 1
    MarkBoth
    TpZone $R tr0f 4 90 | Out-Null
    $d = (Get-Date).AddSeconds(90)
    while ((Get-Date) -lt $d) {
        if (Wait-Log $BilI 'Billy plays again' 0.05) {
            if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1 -and ((Phase A) -match 'state 0x0 ') -and ((Phase B) -match 'state 0x0 ')) { break }
        }
        if (-not (Skip-Event)) { Start-Sleep -Milliseconds 200 }
        if ((PhaseNo $R) -eq 5) { try { Bot $R; Send-Re0Input -Keys Enter -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 400; CoopSkip $R 1 } catch {} }
    }
    "Join-FastR: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}

# From a joined session: the cable car (split 9). Both into ch03 entry 1, Rebecca at the door, F (and the choice), events skipped.
function Route-CableCar([scriptblock]$BeforeRide = $null) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    foreach ($f in @{234 = 0; 216 = 1; 217 = 0; 258 = 0}.GetEnumerator()) { Flag $RebI $f.Key $f.Value }
    Invincible A; Invincible B
    Warp $RebI 102 1; Wait-Room $RebI 102 30 | Out-Null; Warp $BilI 102 1; Wait-Room $BilI 102 30 | Out-Null; Wait-Settled 5 | Out-Null
    Skip-All 30 1.5 | Out-Null
    if ($BeforeRide) { & $BeforeRide | Out-Host }
    Ride-CableCar | Out-Host
    "Route-CableCar: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
# Both in ch03/ch14 (flag 217 clear): Rebecca at the cable car's door, F (and the choice) until the Billy PC spectates.
function Ride-CableCar {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    MarkBoth
    Tp $RebI 405 0 555 90; Start-Sleep -Milliseconds 300
    $d = (Get-Date).AddSeconds(90)
    while ((Get-Date) -lt $d) {
        if (Wait-Log $BilI 'is out of play: spectating' 0.05) { if (Wait-Settled 0.5) { break } }
        $sk = $false; try { $sk = Skip-Event } catch { Write-Host "Route-CableCar: $_" }
        if ($sk) { continue }
        $ph = PhaseNo $RebI
        if ($ph -eq 1 -and -not ((Thr $RebI) -match 'room 102 T2')) { Tp $RebI 405 0 555 90; Start-Sleep -Milliseconds 200; K F 4 $RebI }
        elseif ($ph -eq 2) { K F 4 $RebI }
        Start-Sleep -Milliseconds 250
    }
    "Ride-CableCar: {0:N1} s (B status '{1}')" -f $sw.Elapsed.TotalSeconds, (StatusOf $BilI)
}


# The players' sArrange nodes (43 Rebecca, 46 Billy after the tr0f join), raw.
function NodeDump([string]$I, [int[]]$Slots = @(43, 46)) {
    $l = "$(& $Insp -p $I 'u32 0xDCC010')"; $base = [Convert]::ToInt64(($l -replace '.*\(0x([0-9A-Fa-f]+)\).*', '$1'), 16)
    foreach ($s in $Slots) { "$I node $s"; & $Insp -p $I ("read 0x{0:X} 0x5C" -f ($base + 0x28 + $s * 0x5C)) }
}
# From a joined session in tr21: $RebI's player to tr06 (variant tr1e), then the guest's hard resync. The guest must come back
# as its own character in its own room (15 Dec 2026: it came back as the host's character, with no partner).
function Test-ResyncApart([string]$Away = $RebI) {
    Invincible A; Invincible B
    Warp $Away 6 0; Wait-Room $Away 30 20 | Out-Null; Wait-Settled 5 | Out-Null
    MarkBoth; $t = [Diagnostics.Stopwatch]::StartNew(); Resync B; Wait-Log B 'join: resumed with the host' 20 | Out-Null; Wait-Settled 5 | Out-Null; Invincible B
    $own = if ($BilI -eq 'B') { 'Billy' } else { 'Rebecca' }
    $ctl = (PlayersXZ B).controlled
    "Test-ResyncApart: {0:N1} s, B controls {1} in room {2} ({3}), status A '{4}' B '{5}'" -f $t.Elapsed.TotalSeconds, $ctl.Name, (Room B), $(if ($ctl.Name -eq $own) { 'ok' } else { 'WRONG' }), (StatusOf A), (StatusOf B)
}

# ==== Disconnects at bad moments (M13 goal 2, night of 15 Dec 2026) ========================================
# One PC leaves (or its link dies) at a bad moment; the other must play on (AI partner, no held barrier / vote /
# choice / timer, playable, moving), the guest joins again (Rejoin-BLan, or the automatic reconnect after a cut
# or a suspend) and both PCs must agree afterwards (flags, bags, each character's room and HP; no new mismatch).
# Typical session: Deploy; Setup-Tr07; Join-Fast2; Test-Drop <moment> <leaver> <how> ...; Stop-Both.
# What one PC sees: flags, bags, each character's room / position / HP, the coop line and the sync counters.
function StateOf([string]$I) {
    $out = @(& $Insp -p $I 'flags ; bag ; players ; coop')
    $pl = @{}
    $out | % { if ($_ -match '^(controlled|partner)\s+(\w+)\s+room (\S+)\s+pos \((-?\d+),(-?\d+),(-?\d+)\) hp (-?\d+)') {
        $pl[$Matches[2]] = [pscustomobject]@{ Role = $Matches[1]; Room = $Matches[3]; X = [int]$Matches[4]; Z = [int]$Matches[6]; Hp = [int]$Matches[7] } } }
    $coop = "$($out | ? { $_ -match '^coop:' })"
    $sl = Log $I 1 'coop: sync: sent'
    [pscustomobject]@{ I = $I; Flags = "$($out | ? { $_ -match 'flags set' })"; Bags = @($out | ? { $_ -match '^(Rebecca|Billy)\s+owner' }) -join ' / '
        Players = $pl; Coop = $coop; Status = if ($coop -match 'status "([^"]*)"') { $Matches[1] } else { '?' }
        Frame = if ($coop -match 'frame (\d+)') { [int64]$Matches[1] } else { -1 }; Barrier = if ($coop -match 'barrier (\d+)') { [int]$Matches[1] } else { -1 }
        Net = if ($coop -match '\| net (\w+(?: \w+)?)') { $Matches[1] } else { '?' }
        Mismatches = if ("$sl" -match 'mismatches (\d+)') { [int]$Matches[1] } else { -1 }; Hash = if ("$sl" -match 'flags ([0-9A-F]{16})') { $Matches[1] } else { '?' } }
}
# Differences between the two PCs (empty = they agree). Positions within $Near units (a puppet trails its owner).
function Compare-State([int]$Near = 120) {
    $a = StateOf A; $b = StateOf B; $d = @()
    if ($a.Flags -ne $b.Flags) {
        $fa = @($a.Flags -replace '^.*:\s*' -split ' '); $fb = @($b.Flags -replace '^.*:\s*' -split ' ')
        $d += "flags: only A {0}; only B {1}" -f (($fa | ? { $fb -notcontains $_ }) -join ','), (($fb | ? { $fa -notcontains $_ }) -join ',') }
    if ($a.Bags -ne $b.Bags) { $d += "bags: A [$($a.Bags)] B [$($b.Bags)]" }
    foreach ($c in 'Rebecca', 'Billy') {
        $pa = $a.Players[$c]; $pb = $b.Players[$c]
        if (-not $pa -and -not $pb) { continue } # not in the story yet (Billy before his join)
        if (-not $pa -or -not $pb) { $d += "${c}: missing on $(if (-not $pa) { 'A' } else { 'B' })"; continue }
        # The players in different rooms: the other PC keeps this character's puppet parked (hidden) in its own scene,
        # which `players` reports as its room. Only the HP is compared then.
        $own = if ($pa.Role -eq 'controlled') { $a } else { $b }; $oth = if ($pa.Role -eq 'controlled') { $b } else { $a }
        $othCtl = @($oth.Players.Values | ? { $_.Role -eq 'controlled' })[0]
        if ($othCtl -and $othCtl.Room -ne $own.Players[$c].Room) { if ($pa.Hp -ne $pb.Hp) { $d += "${c}: hp A $($pa.Hp) B $($pb.Hp)" }; continue }
        if ($pa.Room -ne $pb.Room) { $d += "${c}: room A $($pa.Room) B $($pb.Room)" }
        elseif ([math]::Abs($pa.X - $pb.X) + [math]::Abs($pa.Z - $pb.Z) -gt $Near) { $d += "${c}: pos A ($($pa.X),$($pa.Z)) B ($($pb.X),$($pb.Z))" }
        if ($pa.Hp -ne $pb.Hp) { $d += "${c}: hp A $($pa.Hp) B $($pb.Hp)" }
    }
    $d
}
# Instance $I plays on: alive, no crash, its frames advance, it reaches a playable frame (an event it is left in is
# skipped through its own injection), no barrier, no wait in the status line, and its player moves. Returns $null
# when all hold, else the first failure (text). Seconds in $Out.Sec.
function Alive-Check([string]$I, [double]$TimeoutSec = 30, [hashtable]$Out = @{}) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not (Proc $I)) { return "$I is gone" }
    $c = Wait-Log $I 'CRASH|GAME ASSERT' 0.01; if ($c) { return "${I}: $c" }
    $f0 = (StateOf $I).Frame; Start-Sleep -Milliseconds 300; $f1 = (StateOf $I).Frame
    if ($f1 -le $f0) { return "${I}: frames stand still ($f0 -> $f1)" }
    $d = (Get-Date).AddSeconds($TimeoutSec); $ok = $false; $why = ''; $menuTries = 0
    while ((Get-Date) -lt $d) {
        if (-not (Proc $I)) { return "$I is gone" }
        $p = PhaseNo $I; $s = StateOf $I
        if ($p -in 10, 12, 13) { try { CoopSkip $I 1 } catch {}; $why = "in event phase $p"; Start-Sleep -Milliseconds 400; continue }
        if ($p -in 2, 5, 11) { $menuTries++; K $(if ($p -ne 2 -and $menuTries % 2) { 'Esc' } else { 'Enter' }) 4 $I; $why = "in phase $p"; Start-Sleep -Milliseconds 300; continue }
        $settled = (Phase $I) -match 'phase 1 main state 0x0 '
        $held = $s.Status -match 'holding|waiting|chooses|voted|skip too'
        if ($settled -and $s.Barrier -eq 0 -and -not $held) { $ok = $true; break }
        $why = "phase: $(Phase $I); barrier $($s.Barrier); status '$($s.Status)'"
        Start-Sleep -Milliseconds 200
    }
    if (-not $ok) { return "${I}: not playable after $TimeoutSec s ($why)" }
    $Out.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    # It moves: W, else S (a wall in front).
    foreach ($k in 'W', 'S', 'A', 'D') {
        $p0 = (PlayersXZ $I).controlled; Hold $k 500 $I; $p1 = (PlayersXZ $I).controlled
        if ([math]::Abs($p1.X - $p0.X) + [math]::Abs($p1.Z - $p0.Z) -gt 15) { return $null }
    }
    "${I}: the player doesn't move (W/S/A/D)"
}
# Ends $I's part: Quit = the window closed (the game sends its Disconnect), Kill = the process killed (no Disconnect:
# the other times out after 10 s), Suspend = the process frozen (resumed by Restore-Drop), Cut = the link cut both ways
# for $CutMs (CoopTest 3; both time out after 10 s and reconnect when it ends; End-Cut ends it early, so the alive checks
# never overlap the reconnect's join freeze).
function Drop-I([string]$I, [ValidateSet('Quit', 'Kill', 'Suspend', 'Cut')][string]$How, [int]$CutMs = 120000) {
    $p = Proc $I; if (-not $p) { throw "$I not running" }; if ($p.Path -notlike "$CoopRoot\*") { throw 'refusing' }
    switch ($How) {
        'Quit' { try { Use-Re0Instance -Instance $I; Disconnect-Re0Bot } catch {}; [void]$p.CloseMainWindow() }
        'Kill' { try { Use-Re0Instance -Instance $I; Disconnect-Re0Bot } catch {}; $p.Kill() }
        'Suspend' { Suspend-I $I }
        'Cut' { Act4 $I CoopTest 3 $CutMs | Out-Null }
    }
}
# Waits until $I's network is no longer connected (the coop line's net state); seconds or -1.
function End-Cut([string]$I) { Act4 $I CoopTest 3 0 | Out-Null }
function Wait-NetDown([string]$I, [double]$TimeoutSec = 14) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) { if (-not (Proc $I)) { return -1 }; if ((StateOf $I).Net -ne 'connected') { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }; Start-Sleep -Milliseconds 100 }
    -1
}
# After a reconnect (cut / suspend): both connected again, the guest's join Synced, both playable; seconds or -1.
function Wait-Rejoined([double]$TimeoutSec = 45) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        if (-not ((Proc A) -and (Proc B))) { return -1 }
        $a = StateOf A; $b = StateOf B
        if ($a.Net -eq 'connected' -and $b.Net -eq 'connected' -and $b.Coop -match 'join Synced' -and $a.Coop -match 'join Synced' -and (Wait-Settled 0.2)) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        # A rejoin into the middle of a room script replays its events (pl18 T2 after the Queen Leech: Demo 124, then the
        # Gate Operation Manual's item screen): events skipped, item screens and messages pressed through.
        foreach ($i in 'A', 'B') { $p = PhaseNo $i; if ($p -in 10, 12, 13) { try { CoopSkip $i 1 } catch {} } elseif ($p -in 2, 5) { try { K Enter 4 $i } catch {} } }
        Start-Sleep -Milliseconds 250
    }
    -1
}
# The two PCs agree after a rejoin, and keep agreeing: no difference (Compare-State, a few tries while a puppet
# catches up) and no new mismatch in the next $HoldSec (the sync line comes every 5 s). Returns the failures as text.
# A join's first resync comes ~3.5 s after the resume (tr08's nodes, every join): $FirstSec waits it out first.
function Check-Agree([double]$HoldSec = 11, [double]$FirstSec = 5) {
    Start-Sleep -Milliseconds ([int]($FirstSec * 1000))
    $diff = @(); for ($k = 0; $k -lt 6; $k++) { $diff = @(Compare-State); if (-not $diff) { break }; Start-Sleep -Milliseconds 500 }
    $m0 = @{ A = (StateOf A).Mismatches; B = (StateOf B).Mismatches }
    Start-Sleep -Milliseconds ([int]($HoldSec * 1000))
    $m1 = @{ A = (StateOf A).Mismatches; B = (StateOf B).Mismatches }
    foreach ($i in 'A', 'B') { if ($m1[$i] -gt $m0[$i]) { $diff += "${i}: mismatches $($m0[$i]) -> $($m1[$i]) in $HoldSec s" } }
    $crash = foreach ($i in 'A', 'B') { $c = Wait-Log $i 'CRASH|GAME ASSERT' 0.01; if ($c) { "${i}: $c" } }
    @($diff) + @($crash)
}
# Moments: each scriptblock takes the pair (both playing after Join-Fast2, or as the last case left them) to the
# moment and returns once it is there (the drop follows at once), or throws. $global:DropCtx carries what a moment
# needs afterwards (the room to rejoin in).
$global:DropMoments = [ordered]@{}
$global:DropCtx = @{}
# One case: the moment, $Leaver drops ($How), the other plays on, then the rejoin and the agreement. One result object.
function Test-Drop([string]$Moment, [ValidateSet('A', 'B')][string]$Leaver, [ValidateSet('Quit', 'Kill', 'Suspend', 'Cut')][string]$How, [switch]$NoRejoin) {
    $stay = if ($Leaver -eq 'A') { 'B' } else { 'A' }
    $r = [ordered]@{ Moment = $Moment; Leaver = $Leaver; How = $How; Reach = $null; Down = $null; PlaysOn = $null; Rejoin = $null; Agree = $null; Pass = $false; Notes = '' }
    $sw = [Diagnostics.Stopwatch]::StartNew(); $global:DropCtx = @{}
    try { & $global:DropMoments[$Moment] $Leaver } catch { $r.Notes = "moment not reached: $_"; return [pscustomobject]$r }
    $r.Reach = [math]::Round($sw.Elapsed.TotalSeconds, 1); MarkBoth
    $room = (Room $stay); if ($global:DropCtx.Room) { $room = $global:DropCtx.Room }
    $t = [Diagnostics.Stopwatch]::StartNew()
    Drop-I $Leaver $How
    $r.Down = Wait-NetDown $stay $(if ($How -in 'Quit') { 5 } else { 14 })
    $o = @{}; $alive = Alive-Check $stay 30 $o
    $r.PlaysOn = if ($alive) { "FAIL: $alive" } else { "ok ($($o.Sec) s)" }
    if ($global:DropCtx.Timer) { $t1 = TimerTicks $stay; Start-Sleep 1; $t2 = TimerTicks $stay; $r.PlaysOn += "; timer {0:N0} -> {1:N0}" -f $t1, $t2; if (-not ($t2 -lt $t1 - 15 -and $t2 -gt 0)) { $r.PlaysOn += ' FAIL: the timer stands' } }
    $notes = @(LogSince $stay | ? { $_ -match 'story: off|partner is now|release: .*timed out|answers? (it )?(itself|here)|CRASH|ASSERT|the session ended|single-player' } | % { $_ -replace '^\[[^\]]*\]\s*coop: ', '' } | Select-Object -First 6)
    if ($How -in 'Suspend', 'Cut') {
        $o2 = @{}; $al2 = if ($How -eq 'Cut') { Alive-Check $Leaver 20 $o2 } else { $null }
        if ($al2) { $r.PlaysOn += "; leaver FAIL: $al2" }
        if ($How -eq 'Suspend') { Resume-I $Leaver } else { End-Cut $Leaver }
        $r.Rejoin = Wait-Rejoined 60
    }
    elseif ($Leaver -eq 'B' -and -not $NoRejoin) {
        if (Proc B) { $null = (Proc B).WaitForExit(15000) }
        $r.Rejoin = Rejoin-BLan $room 60
        try { Invincible B 1 } catch { Start-Sleep -Milliseconds 300; try { Invincible B 1 } catch {} }
    }
    else { $r.Rejoin = '-' }
    if ($r.Rejoin -is [double] -and $r.Rejoin -ge 0) { Wait-Settled 5 | Out-Null; $ag = @(Check-Agree); $r.Agree = if ($ag) { 'FAIL: ' + ($ag -join '; ') } else { 'ok' } }
    elseif ($r.Rejoin -eq '-') { $r.Agree = '-' } else { $r.Agree = 'FAIL: no rejoin' }
    if ($global:DropCtx.Timer -and $r.Agree -eq 'ok') { $ta = TimerTicks A; $tb = TimerTicks B; if ([math]::Abs($ta - $tb) -gt 15) { $r.Agree = "FAIL: timers A $ta B $tb" } else { $r.Agree += " (timers $([int]$ta) / $([int]$tb))" } }
    if ($global:DropCtx.Timer) { Stop-Timer }
    # tr00's split (the choice's flags: one waits, one plays) would swap the next case's lone player: undone.
    if ($global:DropCtx.Tr00 -and (Proc A) -and (Proc B)) { try { Away-Tr00 A; Away-Tr00 B; Reset-Tr00 } catch {} }
    $crash = @(foreach ($i in 'A', 'B') { if (Proc $i) { $c = Wait-Log $i 'CRASH|GAME ASSERT' 0.01; if ($c) { "${i}: $c" } } })
    $r.Pass = -not $alive -and -not ($r.PlaysOn -match 'FAIL') -and -not ($r.Agree -match 'FAIL') -and -not $crash
    $r.Notes = (@($notes) + @($crash)) -join ' | '
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# Moment: both idle in the same room (the baseline).
$global:DropMoments['Idle'] = { param($Leaver) Wait-Settled 5 | Out-Null }
# Both (or $Insts) playable: messages and choices pressed through (Enter), the inventory / map closed (Esc), events
# skipped (their own injection); then Wait-Settled. Bot actions sent while a game isn't playable wait in its queue and
# run later (a warp minutes later): every moment settles first.
function Settle-All([double]$TimeoutSec = 30, [string[]]$Insts = @('A', 'B')) {
    $d = (Get-Date).AddSeconds($TimeoutSec); $n = 0
    while ((Get-Date) -lt $d) {
        $busy = $false
        foreach ($i in $Insts) {
            $p = PhaseNo $i
            if ($p -in 2, 5, 11) { $busy = $true; $n++; K $(if ($p -ne 2 -and $n % 2) { 'Esc' } else { 'Enter' }) 4 $i }
            elseif ($p -in 10, 12, 13) { $busy = $true; try { CoopSkip $i 1 } catch {} }
            elseif ($p -ne 1) { $busy = $true }
        }
        if (-not $busy -and (Wait-Settled 0.3 $Insts)) { return $true }
        Start-Sleep -Milliseconds 300
    }
    $false
}
function Other([string]$I) { if ($I -eq 'A') { 'B' } else { 'A' } }
# The shared countdown (script manager +0x2C, ticks at 30/s; -1 = stopped).
function TimerTicks([string]$I) { $l = & $Insp -p $I 'f32 [0xDCBEBC]+0x2C'; if ("$l" -match '(-?[\d.]+)') { [double]$Matches[1] } else { [double]::NaN } }
function Stop-Timer { foreach ($i in 'A', 'B') { if (Proc $i) { & $Insp -p $i --write write '[0xDCBEBC]+0x2C' '000080BF' | Out-Null } } }
# tr00 T3 (Demo 29, "Who will stay behind?", Demo 13, the brake's 3:30) can run again: its flags cleared (Route-Brake's
# list), the timer stopped, both settled. T3 keeps running while a player is in tr00 (a SubAreaCheck loop): both must be
# out of tr00 first (Away-Tr00), or the flags restart it at once.
function Reset-Tr00 {
    Stop-Timer; foreach ($f in 121, 113, 108, 54, 109, 112) { Flag A $f 0 }
    Start-Sleep -Milliseconds 300; Wait-Settled 5 | Out-Null
}
# $I out of tr00 (into tr07, shown as tr1f) when it is there.
function Away-Tr00([string]$I) { Settle-All 30 | Out-Null; if ((Room $I) -eq 0) { Warp $I 7 0; Wait-RoomIn $I 7, 31 20 | Out-Null; Wait-Settled 5 @($I) | Out-Null } }
# Presses through $I's choice / message (phase 2 / 5) with Enter.
function Answer-Choice([string]$I, [int]$Max = 8) { for ($k = 0; $k -lt $Max -and (PhaseNo $I) -in 2, 5; $k++) { K Enter 4 $I; Start-Sleep -Milliseconds 400 } }
# Barrier start: both at tr07's west door, Movie 2 unseen (flag 73 clear): the stayer skips the door (~1.3 s), the
# leaver plays it in full (~8.3 s); tr06 T8 holds Movie 2 on the stayer for the leaver (tr00 T3 starts Demo 29 only
# with both in tr00: its hold is ~0.3 s).
$global:DropMoments['BarrierStart'] = { param($Leaver) $stay = Other $Leaver
    Stop-Timer; Invincible A 1; Invincible B 1
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Settle-All 15 | Out-Null; Flag A 73 0; Set-DoorSkip $stay always; Set-DoorSkip $Leaver off; Start-Sleep -Milliseconds 300
    Mark $stay; Tp $Leaver 4700 0 175 -90; Start-Sleep -Milliseconds 150; Bot $Leaver; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    $d = (Get-Date).AddSeconds(4); while ((Get-Date) -lt $d -and (PhaseNo $Leaver) -eq 1) { Start-Sleep -Milliseconds 50 }
    Tp $stay 4700 0 175 -90; Start-Sleep -Milliseconds 150; Bot $stay; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    if (-not (Wait-Log $stay 'Movie 2 in tr06 .*held: waiting' 15)) { throw 'no Movie 2 hold' }
    Start-Sleep -Milliseconds 300 }
# Barrier end: both in Demo 29; the stayer skips it alone (its own injection) and waits at the end barrier.
$global:DropMoments['BarrierEnd'] = { param($Leaver) $stay = Other $Leaver; $global:DropCtx.Tr00 = $true
    Away-Tr00 $Leaver; Away-Tr00 $stay; Reset-Tr00; Warp $stay 0 0; Start-Sleep -Milliseconds 300; Warp $Leaver 0 0
    if (-not (Wait-Log $stay 'Demo 29 in tr00 @0x[0-9A-F]+ runs' 25)) { throw 'Demo 29 not released' }
    Start-Sleep -Milliseconds 1500; Mark $stay; CoopSkip $stay 1
    if (-not (Wait-Log $stay 'finished here; waiting for the other player \(end barrier\)' 8)) { throw 'no end wait' } }
# Choice: both in tr00 (with both in a room the host owns it and answers an automatic trigger's choice): T3 shows the
# host an item screen (phase 5, Enter) and then the choice (phase 2), while the guest waits ("the other player chooses").
# Choice/A: the host leaves while the guest waits for its answer; Choice/B: the guest leaves while the host chooses.
$global:DropMoments['Choice'] = { param($Leaver) $global:DropCtx.Tr00 = $true
    Away-Tr00 'A'; Away-Tr00 'B'; Reset-Tr00; Warp A 0 0; Start-Sleep -Milliseconds 400; Warp B 0 0
    $d = (Get-Date).AddSeconds(45)
    while ((Get-Date) -lt $d) {
        $pa = PhaseNo A
        if ($pa -eq 2 -and (StateOf B).Status -match 'chooses') { return }
        if ($pa -eq 5) { K Enter 4 A }
        elseif ((PhaseNo B) -eq 5) { K Enter 4 B } # the guest ran T3 first (its room loaded first): its item screen
        elseif ((EventOf A).InEvent -or (EventOf B).InEvent) { try { Skip-Event | Out-Null } catch {} }
        Start-Sleep -Milliseconds 300
    }
    throw 'no choice wait' }
# Timer: the choice answered by the host, Demo 13 skipped, the brake's timer running on both.
$global:DropMoments['Timer'] = { param($Leaver) & $global:DropMoments['Choice'] $Leaver; Answer-Choice A
    $d = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $d) { if ((TimerTicks A) -gt 0 -and (TimerTicks B) -gt 0 -and (Wait-Settled 0.2)) { $global:DropCtx.Timer = $true; Start-Sleep 1; return }
        if ((PhaseNo A) -in 2, 5) { Answer-Choice A }
        if ((EventOf A).InEvent -or (EventOf B).InEvent) { try { Skip-Event | Out-Null } catch {} }; Start-Sleep -Milliseconds 300 }
    throw 'no timer' }
# The leaver (Inventory) or the stayer (InventoryStay) in the inventory, both in one room.
$global:DropMoments['Inventory'] = { param($Leaver) Stop-Timer; Wait-Settled 5 | Out-Null; Inv $Leaver; if ((PhaseNo $Leaver) -ne 5) { Inv $Leaver }; if ((PhaseNo $Leaver) -ne 5) { throw 'no inventory' } }
$global:DropMoments['InventoryStay'] = { param($Leaver) $stay = Other $Leaver; Stop-Timer; Wait-Settled 5 | Out-Null; Inv $stay; if ((PhaseNo $stay) -ne 5) { Inv $stay }; if ((PhaseNo $stay) -ne 5) { throw 'no inventory' } }
# A door: both in tr07 (tr1f), Movie 2 seen (flag 73), full doors (skip off); $Who walks through the west door into
# tr06 (~8.3 s) and the drop comes 1 s into it.
function Door-Moment([string]$Who) {
    Stop-Timer; Flag A 73 1
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Wait-Settled 5 | Out-Null; foreach ($i in 'A', 'B') { Set-DoorSkip $i off }
    Tp $Who 4700 0 175 -90; Start-Sleep -Milliseconds 200; Bot $Who; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and (PhaseNo $Who) -eq 1) { Start-Sleep -Milliseconds 50 }
    if ((PhaseNo $Who) -eq 1) { throw 'the door did not open' }
    Start-Sleep -Milliseconds 1000
}
$global:DropMoments['MidDoor'] = { param($Leaver) Door-Moment $Leaver }
$global:DropMoments['MidDoorStay'] = { param($Leaver) Door-Moment (Other $Leaver) }
# Different rooms: the leaver in tr07 (tr1f), the stayer in tr21.
$global:DropMoments['DiffRooms'] = { param($Leaver) $stay = Other $Leaver; Stop-Timer
    if ((Room $stay) -ne 33) { Warp $stay 33 0; Wait-Room $stay 33 20 | Out-Null }
    if ((Room $Leaver) -notin 7, 31) { Warp $Leaver 7 0; Wait-RoomIn $Leaver 7, 31 20 | Out-Null }
    if (-not (Wait-Settled 5)) { throw 'not settled' } }
# A grab in tr1e (A in first: A runs the zombies): $Who stands by the westmost zombie until it is grabbed (think 2,
# sub >= 6 on its own PC). Both Invincible, HP put back (a grab's damage passes Invincible).
function Grab-Moment([string]$Who, [double]$TimeoutSec = 40) {
    $other = Other $Who; Stop-Timer; Invincible A 1; Invincible B 1
    if ((Room A) -ne 30 -or (Room B) -ne 30) { foreach ($i in 'A', 'B') { Warp $i 30 0; Wait-Room $i 30 20 | Out-Null } }
    Wait-Settled 5 | Out-Null
    $hp = @{ A = 150; B = 250 }; $sw = [Diagnostics.Stopwatch]::StartNew(); $placed = -10
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $s = HeldState $Who
        if ($s.Think -eq 2 -and $s.Sub -ge 6) { return }
        foreach ($p in 'A', 'B') { if ((Hp $p) -lt $hp[$p] / 2) { SetHp $p $hp[$p] } }
        if ($s.Think -ne 2 -and $sw.Elapsed.TotalSeconds - $placed -gt 8) {
            $zs = @(Enemies A | ? { $_.Routine -eq 1 -and $_.Hp -gt 0 } | Sort-Object X)
            if (-not $zs) { throw 'no live zombie in tr1e' }
            $g0 = (PlayersXZ $Who).controlled; $o = (PlayersXZ $other).controlled
            Tp $other 3237 $o.Y 120; Tp $Who ($zs[0].X - 60) $g0.Y $zs[0].Z; $placed = $sw.Elapsed.TotalSeconds
        }
        Start-Sleep -Milliseconds 50
    }
    throw "no grab on $Who"
}
$global:DropMoments['Grab'] = { param($Leaver) Grab-Moment $Leaver }
$global:DropMoments['GrabStay'] = { param($Leaver) Grab-Moment (Other $Leaver) }
# The guest's load of the host's record from the title: B restarted with --join, the drop as its load starts.
$global:DropMoments['JoinLoad'] = { param($Leaver) Stop-Timer; $global:DropCtx.Room = Room A
    Stop-I B; Set-Bot B $true; Start-I B "--join 127.0.0.1:$CoopPort --name B"; $global:M14Marks['B'] = 0
    $p = "$CoopRoot\B\enhanced.log"; $d = (Get-Date).AddSeconds(40); $skipAt = Get-Date
    while ((Get-Date) -lt $d) {
        # The whole (fresh) log: the line is followed at once by a burst of spawn lines, past any -Tail.
        if ((Test-Path $p) -and ((Get-Content $p -ReadCount 0) -match 'loading the host''s save record')) { return }
        if ((Get-Date) -ge $skipAt) { $t = TitleState B; if ($t -and $t.State -lt 7) { try { CoopSkip B 1 } catch {} }; $skipAt = (Get-Date).AddMilliseconds(300) }
        Start-Sleep -Milliseconds 20
    }
    throw 'B never started loading' }
# Inside Billy's join (a new pair each: Setup-Tr07, then Join-Fast2 up to the moment).
function Join-Moment([string]$StopI, [string]$StopRe) {
    Stop-Both; Setup-Tr07 | Out-Null
    if ((Join-Fast2 -StopI $StopI -StopRe $StopRe) -ne 'stopped') { throw "the join never reached /$StopRe/ on $StopI" }
}
$global:DropMoments['JoinDemo26'] = { param($Leaver) Join-Moment A 'Demo 26 in tr0f @0x[0-9A-F]+ runs'; Start-Sleep -Milliseconds 500 }
$global:DropMoments['JoinResult'] = { param($Leaver) Join-Moment B 'Sub_GetResult in the copy of tr0f T6: waiting' }
$global:DropMoments['JoinBilly'] = { param($Leaver) Join-Moment B 'Billy plays again' }
# Before a case: both running, connected, the guest's join done (else a new pair: Setup-Tr07 + Join-Fast2).
function Ensure-Pair {
    $ok = (Proc A) -and (Proc B)
    if ($ok) { $a = StateOf A; $b = StateOf B; $ok = $a.Net -eq 'connected' -and $b.Coop -match 'join Synced' -and $b.Status -notmatch 'spectating' }
    if ($ok) { return 'pair ok' }
    $sw = [Diagnostics.Stopwatch]::StartNew(); Stop-Both; Setup-Tr07 | Out-Null; $j = Join-Fast2; Invincible A 1; Invincible B 1
    "new pair: {0:N1} s ({1})" -f $sw.Elapsed.TotalSeconds, $j
}
# Cases one after the other: each a "Moment/Leaver/How" string; a new pair only when needed. Results to the screen
# and to $global:DropResults.
function Run-Drops([string[]]$Cases) {
    if (-not $global:DropResults) { $global:DropResults = @() }
    foreach ($c in $Cases) {
        $m, $l, $h = $c -split '/'
        if ($m -notin 'JoinDemo26', 'JoinResult', 'JoinBilly') { Ensure-Pair | Out-Host; Stop-Timer; if (-not (Settle-All 30)) { Write-Host 'Run-Drops: the pair did not settle' } }
        $r = Test-Drop $m $l $h
        $global:DropResults += $r
        $r | Format-List | Out-String -Width 300 | Out-Host
    }
}

# ==== Enemy sweep (Dec 2026): every enemy class with co-op sync =======================================
# Warp-Both (owner first), Keep-Hp (a background job that tops both players' HP up), Ens (enemies with their
# arrange slot, the co-op net id), Drift (both PCs sampled at once: the puppets against the owner's units, raw
# and at the best playback lag), Shoot (bot CoopTest 16: our player's hit on an enemy slot through its +0x8C,
# the co-op routing included), Kills (sGameInfo +0x12), LogCount. See the Co-op wiki page, "Enemy sweep".
function Ens([string]$I) {
    Insp $I enemies | % {
        if ($_ -match '^#(\d+)\s+type 0x([0-9A-F]+) room (\S+)\s+routine (-?\d+)/(-?\d+)/(-?\d+) state (-?\d+) hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) motion 0x([0-9A-F]+) f ([-\d.]+) unit 0x([0-9A-F]+) slot (-?\d+) yaw (-?\d+) attr (\S+) coll 0x([0-9A-F]+)') {
            $t = [Convert]::ToInt32($Matches[2], 16)
            if ($t -ge 0x10 -and $t -le 0x6F) {
                [pscustomobject]@{ Idx = [int]$Matches[1]; Type = $t; Room = $Matches[3]; R = [int]$Matches[4]; Sub = [int]$Matches[5]; State = [int]$Matches[7]
                    Hp = [int]$Matches[8]; X = [int]$Matches[9]; Y = [int]$Matches[10]; Z = [int]$Matches[11]; Motion = $Matches[12]; Unit = $Matches[14]
                    Slot = [int]$Matches[15]; Yaw = [int]$Matches[16]; Attr = $Matches[17]; Coll = $Matches[18] } } } }
}
function EnTable([string]$I) { Ens $I | ft Slot, Type, R, Sub, Hp, X, Y, Z, Yaw, Motion, Coll -AutoSize | Out-String -Width 160 }
# Owner first (it keeps the room's AI), then the other one; both settled.
function Warp-Both([int]$RoomId, [string]$Owner = 'A', [int]$Entry = 0, [int]$OtherEntry = -1) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $other = if ($Owner -eq 'A') { 'B' } else { 'A' }
    # A room can load as a variant (tr02 as tr1b): the warp's own room= line, then the main phase.
    Warp $Owner $RoomId $Entry; $ok1 = [bool](Wait-Log $Owner 'room=' 25) -and (Wait-Settled 8 @($Owner))
    Warp $other $RoomId $(if ($OtherEntry -ge 0) { $OtherEntry } else { $Entry }); $ok2 = [bool](Wait-Log $other 'room=' 25)
    Wait-Settled 8 | Out-Null
    "Warp-Both {0} (owner {1}): {2:N1} s ({3}/{4})" -f $RoomId, $Owner, $sw.Elapsed.TotalSeconds, $ok1, $ok2
}
# (Kills: the kill count, u16 sGameInfo+0x38+0x12, 0x59CF40 / 0x417CD9.)
# Both players' HP back to $Set whenever it drops below $Min (every 250 ms), so a fight never ends in a game over;
# the damage itself still shows in the logs and in a dip. A detached hidden pwsh (it outlives this shell, ends
# with the games or Stop-Hp; pid in %TEMP%\re0-hp-<pair>.pid, log beside it).
function Keep-Hp([int]$Min = 90, [int]$Set = 140) {
    Stop-Hp
    $pidFile = Join-Path $env:TEMP "re0-hp-$CoopTag.pid"; $log = Join-Path $env:TEMP "re0-hp-$CoopTag.log"
    $script = @"
`$env:RE0_COOP_ROOT = '$CoopRoot'
`$hex = '$((([BitConverter]::GetBytes([int32]$Set) | % { $_.ToString('X2') }) -join ''))'
while (@(Get-Process re0hd -ErrorAction SilentlyContinue | ?{ try { `$_.Path -like '$CoopRoot\*' } catch { `$false } }).Count -gt 0) {
    foreach (`$i in 'A', 'B') {
        `$l = & '$Insp' -p `$i 'i32 [[0xDCBF3C]+0x2C]+0x1030' 2>`$null
        if ("`$l" -match '^\s*(-?\d+)' -and [int]`$Matches[1] -lt $Min -and [int]`$Matches[1] -gt -100) { & '$Insp' -p `$i --write write '[[0xDCBF3C]+0x2C]+0x1030' `$hex | Out-Null; Add-Content '$log' "`$(Get-Date -f HH:mm:ss.f) `$i hp `$(`$Matches[1]) -> $Set" }
    }
    Start-Sleep -Milliseconds 250
}
"@
    $enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($script))
    $p = Start-Process pwsh -ArgumentList '-NoProfile', '-EncodedCommand', $enc -WindowStyle Hidden -PassThru
    Set-Content $pidFile $p.Id
    "Keep-Hp: pid $($p.Id) (below $Min -> $Set)"
}
function Stop-Hp {
    $pidFile = Join-Path $env:TEMP "re0-hp-$CoopTag.pid"
    if (Test-Path $pidFile) { $id = [int](Get-Content $pidFile); $p = Get-Process -Id $id -ErrorAction SilentlyContinue; if ($p -and $p.ProcessName -eq 'pwsh') { Stop-Process -Id $id -Force }; Remove-Item $pidFile }
}
function HpLog([int]$N = 10) { $log = Join-Path $env:TEMP "re0-hp-$CoopTag.log"; if (Test-Path $log) { Get-Content $log -Tail $N } }
# Our player on $I hits enemy arrange slot $Slot (-1 the nearest) with weapon id $Weapon (3 the handgun), level $Level.
function Shoot([string]$I, [int]$Slot = -1, [int]$Weapon = 3, [int]$Level = 1, [switch]$Melee, [int]$Height = 100) {
    Bot $I; Send-Re0DebugAction -Action CoopTest -I0 16 -I1 $Slot -I2 $Weapon -I3 $Level -Flags ([uint32](($(if ($Melee) { 1 } else { 0 })) -bor (($Height -band 0xFF) -shl 8))) | Out-Null
}
function Kills([string]$I) { $l = & $Insp -p $I 'u16 [0xDCBE9C]+0x4A'; if ("$l" -match '^\s*(\d+)') { [int]$Matches[1] } else { -1 } }
# Lines of $I's log after its mark that match $Re.
function LogCount([string]$I, [string]$Re) { $p = "$CoopRoot\$I\enhanced.log"; $from = if ($global:M14Marks.ContainsKey($I)) { $global:M14Marks[$I] } else { 0 }; @(LinesFrom $I $from | ? { $_ -match $Re }).Count }
function LogAfter([string]$I, [string]$Re, [int]$N = 40) { $p = "$CoopRoot\$I\enhanced.log"; $from = if ($global:M14Marks.ContainsKey($I)) { $global:M14Marks[$I] } else { 0 }; LinesFrom $I $from | ? { $_ -match $Re } | Select-Object -Last $N }
# Both PCs' enemies sampled every 33 ms for $Sec seconds (two re0-inspect samplers, wall clock). For every live
# puppet sample, the owner's unit (same arrange slot) at the same time minus a lag (0..400 ms, interpolated):
# Raw = at lag 0, Best = at the lag with the smallest mean distance (the owner's states play back
# interp_delay + transport later). Yaw and motion compare at the best lag.
function Drift([double]$Sec = 6, [string]$Owner = 'A') {
    $puppet = if ($Owner -eq 'A') { 'B' } else { 'A' }
    $dir = Join-Path $env:TEMP "re0-drift-$CoopTag"; New-Item -ItemType Directory -Force $dir | Out-Null
    $pa = Start-Process -FilePath $Insp -ArgumentList '-p', $Owner, '-t', $Sec, 'sample', 'enemies', '33' -RedirectStandardOutput "$dir\o.txt" -NoNewWindow -PassThru
    $pb = Start-Process -FilePath $Insp -ArgumentList '-p', $puppet, '-t', $Sec, 'sample', 'enemies', '33' -RedirectStandardOutput "$dir\p.txt" -NoNewWindow -PassThru
    $pa.WaitForExit(); $pb.WaitForExit()
    $parse = { param($f) $h = @{}; foreach ($l in Get-Content $f) {
            if ($l -match '^(\d+) #\d+\s+type 0x([0-9A-F]+) .* hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) motion 0x([0-9A-F]+) .* slot (-?\d+) yaw (-?\d+)') {
                $t = [Convert]::ToInt32($Matches[2], 16); if ($t -lt 0x10 -or $t -gt 0x6F) { continue }
                $s = [int]$Matches[8]; if (-not $h.ContainsKey($s)) { $h[$s] = [Collections.Generic.List[object]]::new() }
                $h[$s].Add([pscustomobject]@{ T = [long]$Matches[1]; Type = $t; Hp = [int]$Matches[3]; X = [double]$Matches[4]; Y = [double]$Matches[5]; Z = [double]$Matches[6]; M = $Matches[7]; Yaw = [double]$Matches[9] }) } }; $h }
    $o = & $parse "$dir\o.txt"; $p = & $parse "$dir\p.txt"
    $at = { param($list, $t) # owner sample interpolated at time t
        if ($list.Count -eq 0 -or $t -lt $list[0].T -or $t -gt $list[$list.Count - 1].T) { return $null }
        $lo = 0; $hi = $list.Count - 1; while ($hi - $lo -gt 1) { $mid = [int](($lo + $hi) / 2); if ($list[$mid].T -le $t) { $lo = $mid } else { $hi = $mid } }
        $a = $list[$lo]; $b = $list[$hi]; $k = if ($b.T -ne $a.T) { ($t - $a.T) / ($b.T - $a.T) } else { 0 }
        [pscustomobject]@{ X = $a.X + ($b.X - $a.X) * $k; Y = $a.Y + ($b.Y - $a.Y) * $k; Z = $a.Z + ($b.Z - $a.Z) * $k; Yaw = $a.Yaw; M = $(if ($k -lt 0.5) { $a.M } else { $b.M }); Hp = $a.Hp } }
    $lags = 0..40 | % { $_ * 10 }; $best = 0; $bestMean = [double]::MaxValue; $res = @{}
    foreach ($lag in $lags) {
        $sum = 0; $n = 0
        foreach ($s in $p.Keys) { if (-not $o.ContainsKey($s)) { continue }; foreach ($q in $p[$s]) { if ($q.Hp -le 0) { continue }; $w = & $at $o[$s] ($q.T - $lag); if ($w) { $sum += [math]::Sqrt(($q.X - $w.X) * ($q.X - $w.X) + ($q.Z - $w.Z) * ($q.Z - $w.Z)); $n++ } } }
        if ($n -gt 0 -and $sum / $n -lt $bestMean) { $bestMean = $sum / $n; $best = $lag }
    }
    foreach ($s in ($p.Keys | Sort-Object)) {
        if (-not $o.ContainsKey($s)) { [pscustomobject]@{ Slot = $s; Type = '0x{0:X2}' -f $p[$s][0].Type; Note = 'no owner unit' }; continue }
        $raw = @(); $bd = @(); $yd = @(); $mm = 0; $n = 0
        foreach ($q in $p[$s]) {
            if ($q.Hp -le 0) { continue }
            $w0 = & $at $o[$s] $q.T; $w = & $at $o[$s] ($q.T - $best); if (-not $w -or -not $w0) { continue }
            $raw += [math]::Sqrt(($q.X - $w0.X) * ($q.X - $w0.X) + ($q.Z - $w0.Z) * ($q.Z - $w0.Z))
            $bd += [math]::Sqrt(($q.X - $w.X) * ($q.X - $w.X) + ($q.Z - $w.Z) * ($q.Z - $w.Z))
            $dy = [math]::Abs($q.Yaw - $w.Yaw) % 360; if ($dy -gt 180) { $dy = 360 - $dy }; $yd += $dy
            if ($q.M -eq $w.M) { $mm++ }; $n++
        }
        if ($n -eq 0) { [pscustomobject]@{ Slot = $s; Type = '0x{0:X2}' -f $p[$s][0].Type; Note = 'dead or no overlap' }; continue }
        $sorted = $bd | Sort-Object; $p95 = $sorted[[int][math]::Floor(0.95 * ($sorted.Count - 1))]
        $mv = $o[$s][$o[$s].Count - 1]; $mv0 = $o[$s][0]
        [pscustomobject]@{ Slot = $s; Type = '0x{0:X2}' -f $p[$s][0].Type; N = $n; Moved = [int][math]::Sqrt(($mv.X - $mv0.X) * ($mv.X - $mv0.X) + ($mv.Z - $mv0.Z) * ($mv.Z - $mv0.Z))
            RawMean = [math]::Round(($raw | Measure-Object -Average).Average, 1); RawMax = [math]::Round(($raw | Measure-Object -Maximum).Maximum, 1)
            Lag = $best; Mean = [math]::Round(($bd | Measure-Object -Average).Average, 1); P95 = [math]::Round($p95, 1); Max = [math]::Round(($bd | Measure-Object -Maximum).Maximum, 1)
            YawMean = [math]::Round(($yd | Measure-Object -Average).Average, 1); Motion = '{0:N0}%' -f (100 * $mm / $n) }
    }
}
# Both players' HP floor in the loader (bot CoopTest 17, every playable frame): A below $MinA back to $SetA, B likewise.
# 999 by default: above every attack's damage, so no instant kill either (the Hunter's lethal blow, index 8 of group 6,
# comes only when the target's HP <= the blow's damage, 0x448D02).
# With the floor each PC's player also struggles in a damage state (a dog's pin nobody shakes off kills at any HP); -NoStruggle not.
function Hp-Floor([int]$MinA = 900, [int]$SetA = 999, [int]$MinB = 900, [int]$SetB = 999, [switch]$NoStruggle) { $s = if ($NoStruggle) { 0 } else { 1 }; Act4 A CoopTest 17 $MinA $SetA $s | Out-Null; Act4 B CoopTest 17 $MinB $SetB $s | Out-Null }
# A fresh pair with Billy joined, both invincible, HP kept up: stop, deploy, Setup-Tr07, Join-Fast2 (~35 s).
function Fresh-Pair([switch]$Swap) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Stop-Hp; Stop-Both; Deploy; Set-Roles -Swap:$Swap; Setup-Tr07 | Out-Host; if ($Swap) { Join-FastR | Out-Host } else { Join-Fast2 | Out-Host }
    Invincible A; Invincible B; Hp-Floor; SetHp A 999; SetHp B 999
    "Fresh-Pair: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
# A sampler of $I's enemies (every $Ms) in the background for $Sec; Trace-Show prints each slot's changes of routine/sub,
# HP, motion and height (50-unit steps), with the time since the start: what an enemy did during a test.
function Trace-Start([string]$I = 'A', [double]$Sec = 20, [int]$Ms = 50) {
    $d = Join-Path $env:TEMP "re0-trace-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $global:TraceProc = Start-Process -FilePath $Insp -ArgumentList '-p', $I, '-t', $Sec, 'sample', 'enemies', $Ms -RedirectStandardOutput "$d\$I.txt" -NoNewWindow -PassThru
}
function Trace-Show([string]$I = 'A', [int]$Max = 80, [switch]$NoWait) {
    if (-not $NoWait -and $global:TraceProc) { $global:TraceProc.WaitForExit() }
    $f = Join-Path $env:TEMP "re0-trace-$CoopTag\$I.txt"; $last = @{}; $t0 = 0
    $out = foreach ($l in Get-Content $f) {
        if ($l -notmatch '^(\d+) #\d+\s+type 0x([0-9A-F]+) .* routine (-?\d+)/(-?\d+)/(-?\d+) .* hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) motion 0x([0-9A-F]+) .* slot (-?\d+)') { continue }
        $t = [Convert]::ToInt32($Matches[2], 16); if ($t -lt 0x10 -or $t -gt 0x6F) { continue }
        if ($t0 -eq 0) { $t0 = [long]$Matches[1] }
        $k = "$($Matches[3])/$($Matches[4]) hp$($Matches[6]) y$([int]([int]$Matches[8] / 50) * 50) m$($Matches[10])"
        if ($last[$Matches[11]] -ne $k) { $last[$Matches[11]] = $k; "{0,6:N2} s{1} 0x{2} r{3}/{4}/{5} hp{6} ({7},{8},{9}) m{10}" -f (([long]$Matches[1] - $t0) / 1000.0), $Matches[11], $Matches[2], $Matches[3], $Matches[4], $Matches[5], $Matches[6], $Matches[7], $Matches[8], $Matches[9], $Matches[10] }
    }
    $out | Select-Object -First $Max
}
# One enemy class in one room, both PCs (the sweep's standard cycle). $Owner warps in first and runs the AI; then:
# a hit from each player (CoopTest 16 on the nearest live enemy: routed to the owner, applied once), $FightSec of
# fight (the enemies' hits on each player: PlayerHit sent/applied, the owner's player seen in a damage state on the
# other PC, grabs, HP floor, falls), Drift, kills (HP 1 on the owner, one kill by each player: both PCs show the
# death, each counts its own), then both leave to $OutRoom and come back (owner first): the dead stay dead.
function Test-EnemyRoom([int]$Room, [string]$Owner = 'A', [int]$FightSec = 20, [int]$OutRoom = -1, [int]$Entry = 0, [int]$Weapon = 3,
                        [switch]$NoKill, [switch]$NoReenter, [double]$DriftSec = 6, [int[]]$KillTypes = @(), [int]$Height = 100) {
    # $Owner enters first; with both in the room the host runs the AI (a shared room is the host's), so a guest
    # that entered first hands it over: the owner below is the PC whose status shows AI:me.
    $sw = [Diagnostics.Stopwatch]::StartNew(); $first = $Owner
    $r = [ordered]@{ Room = $Room; First = $first }
    $r.Warp = Warp-Both $Room $first $Entry
    MarkBoth; Start-Sleep 1.5
    $Owner = if ((& $Insp -p B coop) -match 'AI:me') { 'B' } else { 'A' }; $other = if ($Owner -eq 'A') { 'B' } else { 'A' }
    $r.Owner = $Owner
    $r.Handoff = "{0} took over {1}" -f $Owner, (LogCount $Owner 'enemy: took over')
    $eo = @(Ens $Owner); $ep = @(Ens $other)
    $r.Types = (($eo | Group-Object Type | % { '0x{0:X2}x{1}' -f [int]$_.Name, $_.Count }) -join ' ')
    $r.Live = "{0}/{1}" -f @($eo | ? Hp -gt 0).Count, @($ep | ? Hp -gt 0).Count
    $r.Modes = "{0} / {1}" -f ((& $Insp -p $Owner coop) -replace '.*(AI:\S+ \d+).*', '$1'), ((& $Insp -p $other coop) -replace '.*(AI:\S+ \d+).*', '$1')
    if (@($eo | ? Hp -gt 0).Count -eq 0) { $r.Note = 'no live enemy'; return [pscustomobject]$r }
    # One hit from each player on the nearest live enemy.
    $hp0 = @{}; Ens $Owner | % { $hp0[$_.Slot] = $_.Hp }
    $tgt = @(Ens $Owner | ? { $_.Hp -gt 0 -and $_.R -lt 4 -and ($KillTypes.Count -eq 0 -or $KillTypes -contains $_.Type) } | Sort-Object Slot | Select-Object -First 1)
    $ts = if ($tgt.Count) { $tgt[0].Slot } else { -1 }
    Shoot $other $ts $Weapon 1 -Height $Height; Start-Sleep 0.6; Shoot $Owner $ts $Weapon 1 -Height $Height; Start-Sleep 0.6
    $r.HitOther = "sent {0} applied {1}" -f (LogCount $other 'our hit on slot .* sent to the room owner'), (LogCount $Owner 'applied (Billy|Rebecca).s hit')
    $r.HitOwner = (LogAfter $Owner 'test shot: slot' 1) -replace '.*(slot \d+).*(hp here .*)$', '$1 $2'
    $r.HpAfterHits = (Ens $Owner | ? { $hp0.ContainsKey($_.Slot) -and $_.Hp -ne $hp0[$_.Slot] } | % { "s$($_.Slot) $($hp0[$_.Slot])->$($_.Hp)" }) -join ' '
    # The fight.
    Trace-Start $Owner $FightSec 50; Start-Sleep ($FightSec + 0.5); $tr = Trace-Show $Owner 5000
    $r.Falls = @($tr | ? { $_ -match '\([-\d]+,(-\d+),' -and [int]$Matches[1] -lt -300 }).Count
    $r.OnOther = "sent {0} applied {1}" -f (LogCount $Owner 'hit the remote player'), (LogCount $other 'applied to our player')
    $r.OwnerHurt = "{0} (seen on {1})" -f (LogCount $other 'puppet held \(the remote player is in a damage state'), $other
    $r.Grabs = "sent {0} applied {1}" -f (LogCount $Owner 'grab phase \d+ damage .* sent'), (LogCount $other 'enemy: grab #')
    $r.Floor = "{0}/{1}" -f (LogCount $Owner 'test: our player.s hp \d'), (LogCount $other 'test: our player.s hp \d')
    $d = @(Drift $DriftSec $Owner | ? { $_.N })
    $r.Drift = ($d | % { "s$($_.Slot) moved $($_.Moved) lag $($_.Lag) mean $($_.Mean) p95 $($_.P95) max $($_.Max) yaw $($_.YawMean) motion $($_.Motion)" }) -join '; '
    if (-not $NoKill) {
        $ka = Kills $Owner; $kb = Kills $other
        $live = @(Ens $Owner | ? { $_.Hp -gt 0 -and $_.R -lt 4 -and ($KillTypes.Count -eq 0 -or $KillTypes -contains $_.Type) } | Sort-Object Slot)
        Prep-Fight $Owner | Out-Null
        if ($live.Count -ge 1) { Shoot $other $live[0].Slot $Weapon 1 -Height $Height; Start-Sleep 0.5 }
        if ($live.Count -ge 2) { Shoot $Owner $live[1].Slot $Weapon 1 -Height $Height }
        Start-Sleep 4
        $r.Kills = "{0}: {1}->{2}, {3}: {4}->{5}" -f $Owner, $ka, (Kills $Owner), $other, $kb, (Kills $other)
        $r.Dead = "{0} / {1}" -f ((Ens $Owner | ? { $_.Hp -le 0 } | % { "s$($_.Slot) r$($_.R)" }) -join ','), ((Ens $other | ? { $_.Hp -le 0 } | % { "s$($_.Slot) r$($_.R)" }) -join ',')
    }
    if (-not $NoReenter -and $OutRoom -ge 0) {
        $before = @(Ens $Owner | ? Hp -gt 0).Count
        Warp-Both $OutRoom $first | Out-Null; Warp-Both $Room $first $Entry | Out-Null; Start-Sleep 1.5
        $r.Reenter = "live before {0}; after: {1} {2} / {3} {4}" -f $before, $Owner, @(Ens $Owner | ? Hp -gt 0).Count, $other, @(Ens $other | ? Hp -gt 0).Count
    }
    $r.Asserts = "{0}/{1}" -f (LogCount A 'CRASH|GAME ASSERT'), (LogCount B 'CRASH|GAME ASSERT')
    $st = & $Insp -p B coop; $r.Desync = if ($st -match 'desync (\d+)') { "desync $($Matches[1])" } elseif ($st -match 'sync ok \((\d+) fixed\)') { "ok ($($Matches[1]) fixed)" } else { '?' }
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# The enemy records of a room (data/rooms/<code>.json): type, enemy flag (0x312 + n), act flag (0x612 + n).
function RoomEnemies([string]$Code) { $j = Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json; $j.enemies | % { [pscustomobject]@{ Room = $Code; RoomId = $j.roomId; Id = $_.id; Type = '0x{0:X2}' -f $_.type; Name = $_.typeName; EF = $_.enemyFlag; AF = $_.actFlag; State = $_.state } } }
# Sets the enemy flags (and act flags unless -NoAct) of a room's records on both PCs (bot SetFlag), so a warp in
# spawns them armed, as the story would. -Types limits it to some types (e.g. 0x2F, 0x39).
function Arm-Room([string]$Code, [int[]]$Types = @(), [switch]$NoAct, [string[]]$On = @('A', 'B')) {
    $recs = @(RoomEnemies $Code | ? { $Types.Count -eq 0 -or $Types -contains [Convert]::ToInt32($_.Type.Substring(2), 16) })
    $flags = @($recs | ? { $_.EF -gt 0 } | % { 0x312 + $_.EF }) + @(if (-not $NoAct) { $recs | ? { $_.AF -gt 0 } | % { 0x612 + $_.AF } }) | Sort-Object -Unique
    foreach ($i in $On) { foreach ($f in $flags) { Flag $i $f 1 } }
    "Arm-Room {0}: {1} record(s) {2}, flags {3}" -f $Code, $recs.Count, (($recs | % { "$($_.Type)/EF$($_.EF)/AF$($_.AF)" }) -join ' '), (($flags | % { '0x{0:X}' -f $_ }) -join ' ')
}
# Test-EnemyRoom over a list of cases (@{ Code = 'sh0e'; Types = @(0x2C); ... }), each armed first (Arm-Room); a fresh
# pair when the last case ended in a game over or a crash. Every result is appended to $Out (JSON lines).
function Sweep-Rooms([object[]]$Cases, [string]$Out = (Join-Path $env:TEMP "re0-sweep-$CoopTag.jsonl")) {
    foreach ($c in $Cases) {
        $alive = (Proc A) -and (Proc B) -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1
        if (-not $alive) { Fresh-Pair | Select-Object -Last 1 | Out-Host }
        $types = if ($c.Types) { [int[]]$c.Types } else { @() }
        Arm-Room $c.Code -Types $types | Out-Host
        $id = (Get-Content "$repo\data\rooms\$($c.Code).json" -Raw | ConvertFrom-Json).roomId
        $args2 = @{ Room = $id; Owner = $(if ($c.First) { $c.First } else { 'A' }); OutRoom = $(if ($c.Out) { $c.Out } else { 36 }); FightSec = $(if ($c.Fight) { $c.Fight } else { 12 }); KillTypes = $types }
        if ($c.Height) { $args2.Height = $c.Height }
        $r = Test-EnemyRoom @args2
        $r | Add-Member -NotePropertyName Code -NotePropertyValue $c.Code -Force
        $r | Add-Member -NotePropertyName GameOver -NotePropertyValue ((LogCount A 'game over started|game over for both') -gt 0) -Force
        ($r | ConvertTo-Json -Compress) | Add-Content $Out
        $r | Format-List | Out-String -Width 300 | Out-Host
    }
}
# A boss fight from a warp (Dec 2026): the flags and the spot that start its script, then the intro skipped.
# Stinger: tr0b T6 (zone 4, flag 120 set and 78 clear) -> Movie 11. Giant Bat: ch01 T4's flags 214/404 and EF83,
# then a re-entry (the bat flies at once). Proto-Tyrant 2: pl13 T5 (camera 4/5 with local flag 2, which the other
# player in zone 3/6 sets) -> Demo 112. Queen Leech 1: pl17, its intro (Demo 33) at the warp. Centurion: sh1d EF111
# (no story context: its death trigger T9 needs flag 178). Queen Leech 2: pl18 (T2 runs on entry), Movie 34 skipped;
# End-QueenLeech2 then takes it to Demo 124 and Turn-Valves to the staff roll. Returns the boss's slot, or $null.
# Moment (15 Dec 2026): Rebecca's player (A) 2 s into turning pl18's valve 1 (~14 s), after the Queen Leech 2 (both in
# pl18; the fight and its Demo 124 once, then only the valve flags 378-381 cleared). The stayer must play on (and the
# turn finish there when A stays); after the rejoin both agree, valve flag included.
$global:DropMoments['Valve'] = { param($Leaver)
    Settle-All 30 | Out-Null
    $here = (Room A) -eq 165 -and (Room B) -eq 165 -and "$(& $Insp -p A 'flags 377')" -match '= 1'
    if (-not $here) { Start-BossFight QueenLeech2 | Out-Null; End-QueenLeech2 B A | Out-Host; Settle-All 30 | Out-Null }
    foreach ($f in 378..381) { Flag A $f 0 }; Start-Sleep -Milliseconds 600
    Mark A; Tp A 421.6 2700 -5393.5 -90 | Out-Null; Start-Sleep 0.3; Bot A; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    if (-not (Wait-Log A 'valve 1 \(flag' 3)) { Bot A; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; if (-not (Wait-Log A 'valve 1 \(flag' 3)) { throw 'the valve turn did not start' } }
    Start-Sleep 2; $global:DropCtx.Room = 165
}
# The host alone in pl18's valve phase (the guest quit): Rebecca turns valve 1 herself. Returns the seconds to the
# flag, or a failure text. Leaves A alone (B closed).
function Test-ValveAlone {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $here = (Room A) -eq 165 -and "$(& $Insp -p A 'flags 377')" -match '= 1'
    if (-not $here) { Start-BossFight QueenLeech2 | Out-Null; End-QueenLeech2 B A | Out-Host; Settle-All 30 | Out-Null }
    if (Proc B) { Stop-I B; Wait-NetDown A 8 | Out-Null }
    foreach ($f in 378..381) { Flag A $f 0 }; Start-Sleep -Milliseconds 600
    Mark A; Tp A 421.6 2700 -5393.5 -90 | Out-Null; Start-Sleep 0.3
    for ($k = 0; $k -lt 2 -and -not (Wait-Log A 'valve 1 \(flag' 0.01); $k++) { Bot A; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; Wait-Log A 'valve 1 \(flag' 3 | Out-Null }
    if (-not (Wait-Log A 'valve 1 \(flag' 0.01)) { return 'FAIL: the turn did not start' }
    if (-not (Wait-Log A 'valve 1 turned' 20)) { return 'FAIL: not turned in 20 s' }
    if ("$(& $Insp -p A 'flags 378')" -notmatch '= 1') { return 'FAIL: flag 378 not set' }
    [math]::Round($sw.Elapsed.TotalSeconds, 1)
}
function Start-BossFight([ValidateSet('Stinger', 'GiantBat', 'ProtoTyrant2', 'QueenLeech1', 'QueenLeech2', 'Centurion')][string]$Boss) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    switch ($Boss) {
        'Stinger' { foreach ($i in 'A', 'B') { Flag $i 120 1 }; Warp-Both 11 | Out-Null; Set-Pos A 2540 250 190 }
        'GiantBat' { Arm-Room ch01 | Out-Null; foreach ($i in 'A', 'B') { Flag $i 214 1; Flag $i 404 1 }; Warp-Both 99 | Out-Null; Warp-Both 100 | Out-Null }
        'ProtoTyrant2' { Arm-Room pl13 -NoAct | Out-Null; Warp-Both 160 | Out-Null; Set-Pos B 5950 0 4550; Set-Pos A 5950 0 4560; Start-Sleep 1.5; Set-Pos A 6000 0 5000; Set-Pos B 5940 0 5000 }
        'QueenLeech1' { Warp-Both 164 | Out-Null }
        'QueenLeech2' { Warp-Both 165 | Out-Null }
        'Centurion' { Arm-Room sh1d -Types 0x3A | Out-Null; Warp-Both 65 | Out-Null }
    }
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.Elapsed.TotalSeconds -lt 4 -and -not ((EventOf A).InEvent -or (EventOf B).InEvent)) { Start-Sleep 0.3 }
    $t.Restart()
    while (((EventOf A).InEvent -or (EventOf B).InEvent) -and $t.Elapsed.TotalSeconds -lt 25) { Skip-Event | Out-Null; Start-Sleep 0.5 }
    $types = @{ Stinger = 0x31; GiantBat = 0x3C; ProtoTyrant2 = 0x38; QueenLeech1 = 0x46; QueenLeech2 = 0x47; Centurion = 0x3A }
    $unit = Ens A | ? Type -eq $types[$Boss] | Select-Object -First 1 # not $boss: names ignore case
    "Start-BossFight {0}: {1:N1} s, slot {2} routine {3}/{4} hp {5}; events A {6} B {7}" -f $Boss, $sw.Elapsed.TotalSeconds, $unit.Slot, $unit.R, $unit.Sub, $unit.Hp, (EventOf A).Key, (EventOf B).Key | Out-Host
    if ($unit) { $unit.Slot }
}

# ==== Splits night 2 (15 Dec 2026): saves, game over, Load Game, retries ====================================
# Save slots as the game's own Save/Load list sees them: 0x5D28C0 (the list's "has data") reads the slot record's
# save point byte (cSaveManager +0xC8 + n * 0x1C850 + 4) and shows "No Data" when it is 0. Valid only once this PC
# read data0.bin (the title past "Press any key": the read fills the records from the file; before it every slot
# is 0, which is what the first splits night saw). Returns 20 ints (slot 1 first), or $null before the read.
function SaveMgr([string]$I) { [Convert]::ToInt64(((& $Insp -p $I 'u32 [0xDCC018]+0x20') -replace '.*\(0x([0-9A-Fa-f]+)\).*', '$1'), 16) }
function SaveRead([string]$I) { "$(& $Insp -p $I 'u32 [[0xDCC018]+0x20]+0xA0')" -notmatch '^0 ' }
function SlotPoints([string]$I) {
    if (-not (SaveRead $I)) { return $null }
    $cs = SaveMgr $I
    $cmd = (0..19 | % { 'u8 0x{0:X}' -f ($cs + 0xC8 + $_ * 0x1C850 + 4) }) -join ' ; '
    @(& $Insp -p $I $cmd | % { [int]("$_" -replace '\s.*', '') })
}
function SlotsLine([string]$I) { $p = SlotPoints $I; if (-not $p) { return "$I hasn't read the save file" }; (0..19 | % { "{0}:{1}" -f ($_ + 1), $(if ($p[$_]) { 'data' } else { 'No Data' }) }) -join ' ' }
# data0.bin (read only: its write time). Every save writes the whole file from the saving PC's mirror, so a save is
# only safe while the file is unchanged since that PC read it ($global:SaveStamp, set by Stamp-Saves).
function SaveFile { Get-ChildItem "${env:ProgramFiles(x86)}\Steam\userdata" -Recurse -Depth 4 -Filter data0.bin -ErrorAction SilentlyContinue | ? { $_.FullName -like '*\339340\remote\*' } | select -First 1 }
# The stamp is kept in a file per pair (a new shell sees it), and is set only by Title-ReadSaves and our own saves.
$SaveStampFile = Join-Path $env:TEMP "re0-enhanced-savestamp-$CoopTag$CoopPort.txt"
function Stamp-Saves { $global:SaveStamp = (SaveFile).LastWriteTimeUtc; [IO.File]::WriteAllText($SaveStampFile, $global:SaveStamp.Ticks.ToString()) }
if (Test-Path $SaveStampFile) { $global:SaveStamp = [datetime]::new([int64](Get-Content $SaveStampFile -Raw), [DateTimeKind]::Utc) }
# A host save to $Slot (15..19 only) after the checks: this PC read the file, the game's list shows the slot as No
# Data, data0.bin unchanged since the read (Stamp-Saves), the user's game not running. The bot's SaveSlot (op 3).
function Save-Free([string]$I, [int]$Slot) {
    if ($Slot -lt 15 -or $Slot -gt 19) { throw "Save-Free: only slots 15..19" }
    if (UserGame) { return "Save-Free: the user's game is running: not saving" }
    $p = SlotPoints $I; if (-not $p) { return "Save-Free: $I hasn't read the save file: not saving" }
    if ($p[$Slot - 1] -ne 0) { return "Save-Free: slot $Slot holds a save: not saving" }
    if (-not $global:SaveStamp -or (SaveFile).LastWriteTimeUtc -ne $global:SaveStamp) { return "Save-Free: data0.bin changed since $I read it: not saving" }
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $I
    Act $I SaveSlot -I0 ($Slot - 1) | Out-Null
    $d = (Get-Date).AddSeconds(15); while ((Get-Date) -lt $d -and (SlotPoints $I)[$Slot - 1] -eq 0) { Start-Sleep -Milliseconds 200 }
    Start-Sleep -Milliseconds 500; Stamp-Saves
    "Save-Free ${I}: slot $Slot point $((SlotPoints $I)[$Slot - 1]) in {0:N1} s; data0.bin {1}" -f $sw.Elapsed.TotalSeconds, (SaveFile).LastWriteTime
}
# A's title to its main menu (state 0x20: the save file read), then the slots stamped.
function Title-ReadSaves([string]$I = 'A', [double]$TimeoutSec = 30) {
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        $t = TitleState $I; if ($t -and $t.State -eq 0x20) { break }
        if (-not $t -or $t.State -lt 7) { try { CoopSkip $I 1 } catch {} }
        elseif ($t.State -eq 7 -or ($t.State -ge 8 -and $t.State -le 0x10) -or $t.State -eq 0x1F) { K Enter 4 $I }
        Start-Sleep -Milliseconds 250
    }
    Stamp-Saves; SlotsLine $I
}
# A game over for both: the fatal row of the test hit (group 3 index 7: reaction kind 17, the player dies at once;
# kinds 17..19 are the death rows of the reaction table 0xD8D6F8) on $V's own player, then both titles.
function Die([string]$V, [double]$TimeoutSec = 30) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; Invincible $V 0; TestHit $V 1 3 7
    if (-not (Wait-Log $V 'died: game over' 8)) { return "Die ${V}: no death ($(Log $V 1 'test hit'))" }
    $a = Wait-Area A title $TimeoutSec; $b = Wait-Area B title $TimeoutSec
    "Die ${V}: both titles {0} in {1:N1} s" -f ($a -and $b), $sw.Elapsed.TotalSeconds
}
# A game over from a real enemy: $Room's enemy records armed on both PCs (Arm-Room; dm0b: two eliminators), the
# other player warped to $OtherRoom (default tr21) and $V into $Room at $Hp with invincibility off; $V is put next to
# the first live enemy until it dies (~5 s in dm0b), then both titles. ~25 s with the titles.
function Die-Real([string]$V, [string]$Room = 'dm0b', [int]$OtherRoom = 33, [int]$Hp = 15, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = if ($V -eq 'A') { 'B' } else { 'A' }
    $id = [int](Get-Content "$repo\data\rooms\$Room.json" -Raw | ConvertFrom-Json).roomId
    Arm-Room $Room | Out-Null; Warp $o $OtherRoom; Warp $V $id
    if (-not ((Wait-Room $V $id 20) -and (Wait-Room $o $OtherRoom 20))) { return "Die-Real ${V}: warps didn't settle (A $(Room A), B $(Room B))" }
    MarkBoth; Invincible $V 0; SetHp $V $Hp; $d = (Get-Date).AddSeconds($TimeoutSec); $died = $false
    while ((Get-Date) -lt $d) {
        if (Wait-Log $V 'died' 0.1) { $died = $true; break }
        $z = Ens $V | ? { $_.Hp -gt 0 } | Select-Object -First 1; $me = (PlayersXZ $V).controlled
        if ($z -and $me -and [math]::Abs($me.X - $z.X) + [math]::Abs($me.Z - $z.Z) -gt 300) { Tp $V ($z.X + 100) $me.Y $z.Z -90 }
        Start-Sleep -Milliseconds 500
    }
    if (-not $died) { return "Die-Real ${V}: no death in $TimeoutSec s (HP $Hp, enemies: $(@(Ens $V | ? { $_.Hp -gt 0 }).Count) live)" }
    $other = [bool](LogAfter $o 'game over started')
    $a = Wait-Area A title 30; $b = Wait-Area B title 30
    "Die-Real ${V}: died in {0}, game over on $o {1}, both titles {2} in {3:N1} s" -f $Room, $other, ($a -and $b), $sw.Elapsed.TotalSeconds
}
# After a load: both PCs' players, flagged BAD at the (40, y, 40) spawn seen once after a Continue or below the floor
# (but not parked, y > -90000).
function Check-Spawn([string]$Tag = '') {
    $out = foreach ($i in 'A', 'B') {
        $p = PlayersXZ $i
        $bad = @($p.controlled, $p.partner | ? { $_ -and (([math]::Abs($_.X - 40) -lt 5 -and [math]::Abs($_.Z - 40) -lt 5) -or ($_.Y -lt -60 -and $_.Y -gt -90000)) })
        "$i room $(Room $i) ctl $($p.controlled.Name) ($($p.controlled.X),$($p.controlled.Y),$($p.controlled.Z)) par $($p.partner.Name) ($($p.partner.X),$($p.partner.Y),$($p.partner.Z))$(if ($bad) { ' <<< BAD' })"
    }
    "[$Tag] " + ($out -join ' || ')
}
# The host's title: Load Game -> Continue (the most recent save; the guest follows by M19's Load Game in step), both
# playable. Main menu item 0 is Load Game, state 0x25 item 0 Continue.
# -Slot (1..20): the list opens on sSaveManager +0x24 (the last slot saved or loaded; 0 in a fresh game), so that is
# written first; the log's "loads slot N's record" (0-based) tells which one loaded.
function Continue-Host([int]$Slot = 0, [double]$TimeoutSec = 40) {
    # A process that went from the title straight into a new game (Setup-Tr07) never read data0.bin: its Continue list
    # ignores Enter (40 s lost). Start-FromSave's processes have read it.
    if (-not (SaveRead A)) { return "Continue-Host: A's title hasn't read the save file (a Setup-Tr07 process): use Start-FromSave" }
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $d = (Get-Date).AddSeconds($TimeoutSec)
    if ($Slot -gt 0) { $hex = ([BitConverter]::GetBytes([int32]($Slot - 1)) | % { $_.ToString('X2') }) -join ''; & $Insp -p A --write write '[0xDCC018]+0x24' $hex | Out-Null }
    while ((Get-Date) -lt $d -and (AreaOf A) -eq 'title') {
        $t = TitleState A
        if (-not $t) { }
        elseif ($t.State -eq 0x20) { if ($t.Menu -ne 0) { K Up 3 A } else { K Enter 3 A } }
        elseif ($t.State -eq 0x25) { if ($t.Cursor -gt 0) { K Up 3 A } else { K Enter 3 A } }
        elseif ($t.State -lt 7) { try { CoopSkip A 1 } catch {} }
        elseif ($t.State -eq 7 -or ($t.State -ge 8 -and $t.State -le 0x10) -or $t.State -eq 0x1F) { K Enter 3 A }
        Start-Sleep -Milliseconds 250
    }
    while ((Get-Date) -lt $d -and -not ((Room A) -gt 0 -and (Room B) -gt 0 -and (Wait-Settled 0.3))) { Start-Sleep -Milliseconds 200 }
    "Continue-Host: {0:N1} s (A {1}, B {2}; {3})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B), ((LogSince A | Select-String 'loads slot \d+' | select -Last 1).Matches.Value)
}
# A fresh pair straight into the host's most recent save (slot 16: ch14 at the cable car, 15 Dec 2026), both linked.
function Start-FromSave {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Start-Pair -BotB | Out-Host
    Title-ReadSaves A | Out-Null
    $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d) { $t = TitleState B; if ($t -and $t.State -ge 7) { break }; try { CoopSkip B 1 } catch {}; Start-Sleep -Milliseconds 250 }
    Continue-Host 16 | Out-Host
    "Start-FromSave: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
# Billy ($BilI) works the sh1d winch (T8, Demo 38 skipped): flags 185/178/177 = 0, both into sh1d (unless -Here: both
# are there already), Billy at the winch (zone 4, facing +x), F through the messages and the up-cut. Returns once
# Rebecca's PC has flag 185 (the cage is up) and Billy's PC plays again, without waiting for anything after that, so
# a check of what T17 (the cage's RoomAuto) does next starts right at the end of the winch's run.
function Route-Winch([switch]$Here, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $Here) {
        foreach ($f in 185, 178, 177) { Flag $RebI $f 0 }
        Invincible A; Invincible B
        Warp $RebI 65 0; Warp $BilI 65 0; Wait-Room $RebI 65 30 | Out-Null; Wait-Room $BilI 65 30 | Out-Null; Skip-All 20 1.5 | Out-Null
    }
    MarkBoth; Tp $BilI 3350 1200 3180 90; Start-Sleep -Milliseconds 400
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and -not ((FlagVal $RebI 185) -eq 1 -and (PhaseNo $BilI) -eq 1 -and -not (EventOf $BilI).InEvent)) {
        if ((PhaseNo $BilI) -in 7, 1, 2 -and -not ((EventOf $BilI).InEvent)) { if ((PhaseNo $BilI) -eq 1 -and -not ((Thr $BilI) -match 'room 65 T8')) { Tp $BilI 3350 1200 3180 90; Start-Sleep -Milliseconds 300 }; K F 4 $BilI }
        else { try { Skip-Event | Out-Null } catch {} }
        Start-Sleep -Milliseconds 200
    }
    "Route-Winch: {0:N1} s (185: $RebI {1}, $BilI {2})" -f $sw.Elapsed.TotalSeconds, (FlagVal $RebI 185), (FlagVal $BilI 185)
}
# Rebecca ($RebI) walks to sh1d's cage from outside it with bot input, no teleport into it: she starts at (2244, 1000,
# $FromZ) on the lower floor north of the cage and steps (120 ms at a time) with whichever key moves her toward the
# cage's centre (Key-Toward, measured again every 4 steps: the controls are camera-relative) until within $Near. The
# cage is centred on (2240, 2404) and the Facility Key (item 68, a type 113 unit: `units`) lies at (2248, 1000, 2394);
# the cage's floor (zone 9, the surface T17 checks) spans about X 2168..2293, Z 2348..2467, so she is under the cage
# then. The pickup needs the key about 50 in front of her (Take-FacilityKey's stand point faces it from the south).
# -ToX/-ToZ/-Yaw: another point to walk to, another start facing. Returns where she stopped, the last key and her
# winch state.
function Walk-ToKey([double]$FromZ = 2650, [double]$Near = 45, [int]$MaxSteps = 40, [double]$ToX = 2240, [double]$ToZ = 2404, [double]$Yaw = 180) {
    Tp $RebI 2244 1000 $FromZ $Yaw; Start-Sleep -Milliseconds 500
    $p = (PlayersXZ $RebI).controlled; $k = 'W'
    $dist = { param($q) [math]::Sqrt(($q.X - $ToX) * ($q.X - $ToX) + ($q.Z - $ToZ) * ($q.Z - $ToZ)) }
    for ($n = 0; $n -lt $MaxSteps -and (& $dist $p) -gt $Near; $n++) {
        if ($n % 4 -eq 0) { $k = Key-Toward $RebI $ToX $ToZ }
        Hold $k $(if ((& $dist $p) -gt 120) { 120 } else { 60 }) $RebI; $p = (PlayersXZ $RebI).controlled
    }
    $kd = [math]::Sqrt(($p.X - 2240) * ($p.X - 2240) + ($p.Z - 2404) * ($p.Z - 2404))
    [pscustomobject]@{ Reached = ((& $dist $p) -le $Near); Steps = $n; Key = $k; End = "$($p.X),$($p.Y),$($p.Z) ($([int]$kd) from the cage's centre)"; State = (Winch-State $RebI) }
}
# The left stick on $I's virtual pad for $Frames frames ($LX/$LY -32767..32767), then a short wait.
function Stick([string]$I, [int]$LX, [int]$LY, [int]$Frames) { Bot $I; Send-Re0Input -UsePad -ThumbLX $LX -ThumbLY $LY -TtlFrames $Frames | Out-Null; Start-Sleep -Milliseconds ([int]($Frames * 1000 / 60) + 150) }
# Steers $I's controlled character to world (X, Z) with the analog stick (the controls are camera-relative, so the
# stick's world mapping is measured first: a push up and a push right, measured again when a push doesn't get closer),
# until it is within $Near. Returns the character's last position, the number of pushes and the mapping ($M).
# A push is at least one step (about 45 units), and a camera cut on the way changes the mapping: in sh1d it reached a
# point 50 north of the key from outside the cage, but couldn't line Rebecca up to face the key (17 Dec 2026).
function Steer-To([string]$I, [double]$X, [double]$Z, [double]$Near = 12, [int]$MaxPushes = 16) {
    $pos = { $q = (PlayersXZ $I).controlled; [pscustomobject]@{ X = [double]$q.X; Z = [double]$q.Z } }
    $cal = {
        $p0 = & $pos; Stick $I 0 32767 6; $p1 = & $pos; Stick $I 32767 0 6; $p2 = & $pos
        @{ ux = $p1.X - $p0.X; uz = $p1.Z - $p0.Z; rx = $p2.X - $p1.X; rz = $p2.Z - $p1.Z }
    }
    $m = & $cal; $p = & $pos; $n = 0
    for (; $n -lt $MaxPushes; $n++) {
        $dx = $X - $p.X; $dz = $Z - $p.Z; $d = [math]::Sqrt($dx * $dx + $dz * $dz)
        if ($d -le $Near) { break }
        # world = a * up + b * right: solve for the stick (b, a).
        $det = $m.ux * $m.rz - $m.uz * $m.rx
        if ([math]::Abs($det) -lt 1) { $m = & $cal; $p = & $pos; continue }
        $a = ($dx * $m.rz - $dz * $m.rx) / $det; $bb = ($m.ux * $dz - $m.uz * $dx) / $det
        $len = [math]::Sqrt($a * $a + $bb * $bb); $ly = [int](32767 * $a / $len); $lx = [int](32767 * $bb / $len)
        # A 6-frame push moved about |up|; scale the push to the distance (2..20 frames).
        $step = [math]::Max(1, [math]::Sqrt($m.ux * $m.ux + $m.uz * $m.uz) / 6)
        Stick $I $lx $ly ([int][math]::Min(20, [math]::Max(2, $d / $step)))
        $q = & $pos
        if ([math]::Sqrt(($X - $q.X) * ($X - $q.X) + ($Z - $q.Z) * ($Z - $q.Z)) -ge $d) { $m = & $cal; $q = & $pos }
        $p = $q
    }
    [pscustomobject]@{ X = $p.X; Z = $p.Z; Pushes = $n; M = $m; Reached = ([math]::Sqrt(($X - $p.X) * ($X - $p.X) + ($Z - $p.Z) * ($Z - $p.Z)) -le $Near) }
}
# The stick (LX, LY) that moves toward world direction (dx, dz) under Steer-To's mapping $M.
function Stick-Toward([hashtable]$M, [double]$dx, [double]$dz) {
    $det = $M.ux * $M.rz - $M.uz * $M.rx; $a = ($dx * $M.rz - $dz * $M.rx) / $det; $bb = ($M.ux * $dz - $M.uz * $dx) / $det
    $len = [math]::Sqrt($a * $a + $bb * $bb); @([int](32767 * $bb / $len), [int](32767 * $a / $len))
}
# Billy ($BilI) lets go of the winch. His pose is think state 15 (thinkPadNFix 0x505F90), which ends (resetPlayerState,
# and hideWeapon in sh1d) on the pad's cancel test (pad vtable +0x1C) or on its aim test (+0x5C) with a weapon: inputs
# are tried in turn until his unit no longer plays motion 0x73. Returns the input and his motion after it.
function Let-Go {
    $m = ''
    foreach ($k in 'Shift', 'X', 'PadB', 'S') {
        if ($k -eq 'PadB') { Bot $BilI; Send-Re0Input -PadButtons 0x2000 -TtlFrames 36 | Out-Null; Start-Sleep -Milliseconds 650 }
        else { Hold $k 600 $BilI }
        Start-Sleep -Milliseconds 200
        $m = @(& $Insp -p $BilI players) | ? { $_ -match '^controlled' } | % { if ($_ -match 'motion 0x([0-9A-F]+)') { $Matches[1] } }
        if ("$m" -notmatch '73$') { return "let go with $k (motion 0x$m)" }
    }
    "still at the winch (motion 0x$m)"
}
# ==== dm0a's fences (16 Dec 2026 session, item 22) ====
# The seven fences of dm0a (room objects 112/117, nth 0..6) on $I: each one's height (Y: up or down) and the panel's
# mask (sEventScript +0x46; its low 7 bits are rebuilt from the heights at each press).
function Fences([string]$I) {
    $ys = @(& $Insp -p $I objects) | ? { $_ -match '^obj 117 ' } | % { if ($_ -match 'pos \([-\d.]+,([-\d.]+),') { [int][double]$Matches[1] } }
    $mask = "$(& $Insp -p $I 'u16 [0xDCBEBC]+0x46')" -replace '.*=\s*', '' -replace '\s.*', ''
    "fences y $($ys -join ',') mask $mask"
}
# $I presses dm0a's panel (T6, an Action: CoopTest 19) and picks $Choice in its message (the cursor: 0 red, 1 blue,
# 2 green: EventProcWait 4, 5, 6; 3 leaves the fences as they are); returns
# once the press's script has ended (the fences have stopped there).
function Press-Fences([string]$I, [int]$Choice, [double]$TimeoutSec = 20) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds($TimeoutSec); $picked = -1; $trail = @()
    RunTrig $I 6
    while ((Get-Date) -lt $d) {
        $m = MsgUi $I; $p = PhaseNo $I
        if ($picked -lt 0 -and $m -and $m.Phase -eq 4) {
            # The choice (msg phase 4): D/A or S/W moves the cursor, F takes it.
            foreach ($keys in @('D', 'A'), @('S', 'W')) {
                for ($r = 0; $r -lt 6 -and (MsgUi $I).Choice -ne $Choice; $r++) { $c0 = (MsgUi $I).Choice; K $(if ($c0 -lt $Choice) { $keys[0] } else { $keys[1] }) 3 $I; Start-Sleep -Milliseconds 150; if ((MsgUi $I).Choice -eq $c0) { break } }
                if ((MsgUi $I).Choice -eq $Choice) { break }
            }
            $picked = (MsgUi $I).Choice; K F 3 $I; $trail += "pick $picked"; Start-Sleep -Milliseconds 300; continue
        }
        if ($picked -lt 0 -and ($p -in 2, 5 -or "$(& $Insp -p $I ui)" -match 'msg vis 1 phase (?!4)')) { K F 3 $I; $trail += "text (phase $p)"; Start-Sleep -Milliseconds 250; continue }
        if ((EventOf $I).InEvent) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 150; continue }
        if ($picked -ge 0 -and $p -eq 1 -and -not ((Thr $I) -match 'room 96 T6 ')) { break }
        Start-Sleep -Milliseconds 120
    }
    "Press-Fences $I choice $picked`: {0:N1} s ({1})" -f $sw.Elapsed.TotalSeconds, (($trail | select -Unique) -join ', ')
}
# The winch's state on $I: flag 185 (the cage is up), the cage's height (sh1d object 101, Y) and both player units'
# motion (getPlayerAnimNo2 is its low byte: 0x73 holds the winch; sEventScript::pool, EventProc 10, drops the
# cage (sh1d T17) when neither unit plays it).
function Winch-State([string]$I) {
    $cage = @(& $Insp -p $I objects) -match '^obj 101 ' | select -First 1
    $y = if ("$cage" -match 'pos \([-\d.]+,([-\d.]+),') { $Matches[1] } else { '?' }
    $m = @(& $Insp -p $I players) | % { if ($_ -match '^(controlled|partner)\s+(\w+).* motion 0x([0-9A-F]+) .* think (\S+)') { "$($Matches[2]) $($Matches[3]) t$($Matches[4])" } }
    "185={0} cage y {1} | {2}" -f (FlagVal $I 185), $y, ($m -join ', ')
}
# Samples Winch-State on both PCs every $Ms for $Sec; prints a line whenever one changes (time since the start).
function Watch-Winch([double]$Sec = 15, [int]$Ms = 150) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $last = @{}
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        foreach ($i in 'A', 'B') { $s = Winch-State $i; $k = $s -replace ' t\S+', '' -replace 'cage y ([-\d]+)\.\d', 'cage y $1'; if ($last[$i] -ne $k) { $last[$i] = $k; "[{0,5:N1}] {1} {2}" -f $sw.Elapsed.TotalSeconds, $i, $s } }
        Start-Sleep -Milliseconds $Ms
    }
}
# Split 5 (sh1d T8 / T15) from a joined session: flags 185/178/177 = 0, both into sh1d, Billy ($BilI) at the winch
# (zone 4, facing +x) works it (F through the messages and the up-cut), then Rebecca ($RebI) takes the Facility Key
# (pickup 5, Enter on the item screen): Demo 51, Rebecca spectates and Billy plays in sh2a with the Centurion.
function Route-Split5 {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Route-Winch | Out-Host
    Skip-All 20 1.5 | Out-Null
    Take-FacilityKey | Out-Host
    "Route-Split5: {0:N1} s (A '{1}', B '{2}')" -f $sw.Elapsed.TotalSeconds, (StatusOf A), (StatusOf B)
}
# After Route-Winch: Rebecca ($RebI) goes under the cage and takes the Facility Key (sh1d T15: pickup 5, Enter on the
# item screen; its EventProc 10 needs Billy at the winch): Demo 51, Rebecca spectates and Billy plays in sh2a.
# -Here: she is at the key already (Walk-ToKey) and isn't teleported there.
function Take-FacilityKey([switch]$Here, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and -not (Wait-Log $RebI 'Rebecca is out of play: spectating|roles \(CharChange2\): Rebecca spectate' 0.05)) {
        $ph = PhaseNo $RebI
        if ($ph -in 2, 5) { K Enter 4 $RebI }
        elseif ($ph -eq 1 -and -not ((EventOf $RebI).InEvent -or (EventOf $BilI).InEvent)) { if (-not $Here) { Tp $RebI 2248 1000 2344 0 }; Start-Sleep -Milliseconds 400; K F 4 $RebI }
        else { try { Skip-Event | Out-Null } catch {} }
        Start-Sleep -Milliseconds 300
    }
    Skip-All 20 1.5 | Out-Null
    "Take-FacilityKey: {0:N1} s (178: A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (FlagVal A 178), (FlagVal B 178)
}
# Split 6 from Route-Split5: the Centurion (type 0x3A) at HP 1 on the playing player's PC ($BilI, which runs
# sh2a's AI), one shot (CoopTest 16), the death demo skipped, until both PCs log the TraceOn role change
# (split 6: Rebecca plays again).
function Route-Split6([double]$TimeoutSec = 40) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    $c = Enemies $BilI | ? { $_.Type -eq 0x3A -and $_.Hp -gt 0 } | select -First 1
    if (-not $c) { return "Route-Split6: no live Centurion on $BilI" }
    & $Insp -p $BilI --write write "0x$($c.Unit)+0x1030" 01000000 | Out-Null
    Shoot $BilI -1
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and -not ((Wait-Log A 'roles \(.*\): Rebecca play, Billy play \(split 6' 0.05) -and (Wait-Log B 'roles \(.*\): Rebecca play, Billy play \(split 6' 0.05))) {
        try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 250
    }
    Skip-All 10 1 | Out-Null
    "Route-Split6: {0:N1} s (A '{1}', B '{2}')" -f $sw.Elapsed.TotalSeconds, (StatusOf A), (StatusOf B)
}
# Split 11 (pl18 T2, the Queen Leech): $First warps into pl18 (165) alone (the other player's character stays
# behind in the shared room's scene: the leech's owner has one player in its room), then the other follows.
# Movie 34 skipped on each; returns when both are playable in pl18 with the host's timer running.
function Route-Split11([string]$First = 'B') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $second = if ($First -eq 'A') { 'B' } else { 'A' }
    Invincible A; Invincible B
    foreach ($i in $First, $second) {
        MarkBoth; Warp $i 165
        $d = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $d -and -not ((Room $i) -eq 165 -and (PhaseNo $i) -eq 1 -and -not (EventOf $i).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 250 }
    }
    "Route-Split11: {0:N1} s (A '{1}' timer {2}, B '{3}' timer {4})" -f $sw.Elapsed.TotalSeconds, (StatusOf A), (Timer A), (StatusOf B), (Timer B)
}
# Queen Leech 2 (pl18): the owner's copy set to $Hp, then $Shooter shoots it to 1 (the damage entry stops there):
# Demo 124 on both, skipped, then the Gate Operation Manual closed (Enter takes it, Esc closes). ~8 s.
function End-QueenLeech2([string]$Shooter = 'B', [string]$Owner = 'A', [int]$Hp = 20) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $ql = Ens $Owner | ? Type -eq 0x47 | Select-Object -First 1
    if (-not $ql) { return "End-QueenLeech2: no Queen Leech on $Owner" }
    & $Insp -p $Owner --write write "0x$($ql.Unit)+0x1030" (([BitConverter]::GetBytes([int32]$Hp) | % { $_.ToString('X2') }) -join '') | Out-Null
    for ($k = 0; $k -lt 10 -and -not ((EventOf A).InEvent -and (EventOf B).InEvent); $k++) { Shoot $Shooter $ql.Slot; Start-Sleep 0.5 }
    $ev = "A $((EventOf A).Key) B $((EventOf B).Key)"
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.Elapsed.TotalSeconds -lt 30 -and -not ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1)) {
        foreach ($i in 'A', 'B') { if ((PhaseNo $i) -eq 5) { Bot $i; Send-Re0Input -Keys Enter -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 400; CoopSkip $i 1 } }
        try { Skip-Event | Out-Null } catch {}; Start-Sleep 0.3 # one PC can wait at the next barrier
    }
    "End-QueenLeech2: {0:N1} s, events at HP 1: {1}; flag 377 A {2} B {3}" -f $sw.Elapsed.TotalSeconds, $ev, "$(& $Insp -p A 'flags 377')", "$(& $Insp -p B 'flags 377')"
}
# The four pl18 valves turned by Rebecca's player ($I): teleported to each stand point (room x, z + the scene's offset
# (0, 2700, -7350)), Action (F), the turn (~14 s, the motion's four loops), the shutter movie skipped. After the fourth:
# Movies 43 and 29, Demo 130, Movie 35 (the ending) skipped to the staff roll (phase 16). Close the games there: the
# results and the clear save come next. ~100 s.
function Turn-Valves([string]$I = 'A') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $I
    # x, z, and the stand's facing (the loader's ValveYaw in degrees: since 16 Dec 2026 the turn needs her to face it).
    $valves = @(@(421.6, -5393.5, -90), @(217.7, -6778.2, 0), @(2279.1, -5403.8, 180), @(123.7, -6026.2, 0))
    for ($n = 0; $n -lt 4; $n++) {
        $v = $valves[$n]; $t = [Diagnostics.Stopwatch]::StartNew()
        Tp $I $v[0] 2700 $v[1] $v[2] | Out-Null; Start-Sleep 0.3; Bot $I; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
        if (-not (Wait-Log $I "valve $($n + 1) \(flag" 3)) { Send-Re0Input -Keys F -TtlFrames 6 | Out-Null }
        $done = [bool](Wait-Log $I "valve $($n + 1) turned" 30)
        $t2 = [Diagnostics.Stopwatch]::StartNew(); while ($t2.Elapsed.TotalSeconds -lt 6 -and -not ((EventOf A).InEvent -or (EventOf B).InEvent)) { Start-Sleep 0.2 }
        $ev = "A $((EventOf A).Key) B $((EventOf B).Key)"
        # After valve 4 one PC can already wait at Demo 130's barrier while the other skips Movie 29: Skip-Event throws then.
        while (((EventOf A).InEvent -or (EventOf B).InEvent -or ($n -eq 3 -and -not ((PhaseNo A) -eq 16 -and (PhaseNo B) -eq 16))) -and $t2.Elapsed.TotalSeconds -lt 60) { try { Skip-Event | Out-Null } catch {}; Start-Sleep 0.3 }
        "valve {0}: turned {1} in {2:N1} s, flag {3} on both: {4}/{5}, movie {6}" -f ($n + 1), $done, $t.Elapsed.TotalSeconds, (378 + $n), "$(& $Insp -p A "flags $(378 + $n)")", "$(& $Insp -p B "flags $(378 + $n)")", $ev
        if (-not $done) { break }
    }
    "Turn-Valves: {0:N1} s, phase A {1} B {2}" -f $sw.Elapsed.TotalSeconds, (PhaseNo A), (PhaseNo B)
}
# ==== Floor falls and odd deaths (Dec 2026, night 2) ====================================================
# Rec-Start: $I's players (last hit group/index, grab phase, attacker) and enemies sampled every $Ms in the background
# (re0-inspect `sample fight`). Rec-Falls: each enemy or player that went below $MinY (the parked puppet at -100000
# aside), with its last lines before it; Rec-Player: the controlled player's changes (think, hp, dmg, grab).
function Rec-Start([string]$I = 'A', [double]$Sec = 60, [int]$Ms = 100) {
    $d = Join-Path $env:TEMP "re0-rec-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    if ($global:RecProc -and -not $global:RecProc.HasExited -and $global:RecI -eq $I) { $global:RecProc.Kill() }
    $global:RecI = $I
    $global:RecProc = Start-Process -FilePath $Insp -ArgumentList '-p', $I, '-t', $Sec, 'sample', 'fight', $Ms -RedirectStandardOutput "$d\$I.txt" -NoNewWindow -PassThru
}
function Rec-Lines([string]$I = 'A') { Get-Content (Join-Path $env:TEMP "re0-rec-$CoopTag\$I.txt") }
function Rec-Falls([string]$I = 'A', [int]$MinY = -150, [int]$Before = 8) {
    $hist = @{}; $seen = @{}
    foreach ($l in Rec-Lines $I) {
        $key = if ($l -match '^\d+ #\d+\s+type .* slot (-?\d+) ') { "s$($Matches[1])" } elseif ($l -match '^\d+ (controlled|partner) ') { $Matches[1] } else { continue }
        if (-not $hist.ContainsKey($key)) { $hist[$key] = [Collections.Generic.Queue[string]]::new() }
        $hist[$key].Enqueue($l); if ($hist[$key].Count -gt $Before) { [void]$hist[$key].Dequeue() }
        if ($l -match 'pos \(([-\d]+),([-\d]+),([-\d]+)\)' -and [int]$Matches[2] -lt $MinY -and [int]$Matches[2] -gt -90000 -and -not $seen[$key]) {
            $seen[$key] = $true; "--- $key fell:"; $hist[$key] }
    }
}
function Rec-Player([string]$I = 'A', [string]$Who = 'controlled', [int]$Max = 60) {
    $last = ''; $t0 = 0
    $(foreach ($l in Rec-Lines $I) {
        if ($l -notmatch "^(\d+) $Who\s+\S+\s+room \S+\s+pos \(([-\d]+),([-\d]+),([-\d]+)\) hp (-?\d+) motion 0x([0-9A-F]+) .* think (\S+) held .* dmg (\S+) grab (\d+) cond (\d+) attacker 0x([0-9A-F]+)") { continue }
        if ($t0 -eq 0) { $t0 = [long]$Matches[1] }
        $k = "hp $($Matches[5]) think $($Matches[7]) dmg $($Matches[8]) grab $($Matches[9]) cond $($Matches[10]) by $($Matches[11])"
        if ($k -ne $last) { $last = $k; "{0,6:N1} s ({1},{2},{3}) m{4} {5}" -f (([long]$Matches[1] - $t0) / 1000.0), $Matches[2], $Matches[3], $Matches[4], $Matches[6], $k }
    }) | Select-Object -Last $Max
}
# A struggle on $I while its player is pinned (think 2/8, a Cerberus or a zombie on the ground): keys mashed through the bot
# until it is free, for $Sec. A dog's pin that nobody shakes off ends in its kill (group 1 index 5, life 0 at any HP,
# vanilla): a fight test without a struggle dies there whatever its HP floor. Returns the pins and the escapes.
function Struggle([string]$I = 'B', [double]$Sec = 20, [switch]$Never) {
    Bot $I; $sw = [Diagnostics.Stopwatch]::StartNew(); $n = 0; $pins = 0; $was = $false; $escapes = 0
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        $th = "$(& $Insp -p $I 'i32 [[[0xDCBF3C]+0x2C]+0x67B8]+0x8 ; i32 [[[0xDCBF3C]+0x2C]+0x67B8]+0xC')" -replace '\s+', ' '
        $pinned = $th -match '^\s*2\D+8\b'
        if ($pinned -and -not $was) { $pins++ }; if ($was -and -not $pinned) { $escapes++ }; $was = $pinned
        if ($pinned -and -not $Never) { Send-Re0Input -Keys @(@('Space'), @('E'), @('Space', 'E'))[$n % 3] -TtlFrames 2 | Out-Null; $n++; Start-Sleep -Milliseconds 60 }
        else { Start-Sleep -Milliseconds 120 }
        if ((PhaseNo $I) -ne 1) { break }
    }
    "Struggle {0}: {1} pin(s), {2} ended, {3} presses" -f $I, $pins, $escapes, $n
}
# One fall-hunt case in a room (both PCs recorded, Rec-Falls on each): $First warps in first; $Mode:
#   Both     the other one follows (a hand-off to the host when the guest was first), $Sec of fight;
#   Leave    as Both, then the other one leaves mid-fight to $OutRoom and comes back;
#   Resync   as Both, then the guest's hard resync mid-fight (CoopTest 14);
#   Alone    the other one stays out ($OutRoom).
# Returns a line per case: falls (enemy or player below -150 on either PC), owner, game over.
function Fall-Case([string]$Code, [string]$First = 'A', [ValidateSet('Both', 'Leave', 'Resync', 'Alone')][string]$Mode = 'Both',
                   [double]$Sec = 20, [int]$OutRoom = 8) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $other = if ($First -eq 'A') { 'B' } else { 'A' }
    $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    Arm-Room $Code | Out-Null
    if ((Room $other) -eq $id -or (Room $First) -eq $id) { Warp $other $OutRoom; Warp $First $OutRoom; Wait-Settled 8 | Out-Null; Start-Sleep 1 }
    MarkBoth
    $d = Join-Path $env:TEMP "re0-rec-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $recs = foreach ($i in 'A', 'B') { Start-Process -FilePath $Insp -ArgumentList '-p', $i, '-t', ($Sec + 20), 'sample', 'fight', 100 -RedirectStandardOutput "$d\$i.txt" -NoNewWindow -PassThru }
    Warp $First $id; Wait-Log $First 'room=' 25 | Out-Null; Wait-Settled 8 @($First) | Out-Null
    if ($Mode -ne 'Alone') { Start-Sleep 1; Warp $other $id; Wait-Log $other 'room=' 25 | Out-Null; Wait-Settled 8 | Out-Null }
    $t = [Diagnostics.Stopwatch]::StartNew()
    switch ($Mode) {
        'Leave' { Start-Sleep ($Sec / 2); Warp $other $OutRoom; Wait-Log $other 'room=' 25 | Out-Null; Start-Sleep 3; Warp $other $id; Wait-Log $other 'room=' 25 | Out-Null }
        'Resync' { Start-Sleep ($Sec / 2); Mark B; Resync B; Wait-Log B 'sync ok|room=' 30 | Out-Null; Wait-Settled 10 | Out-Null }
    }
    while ($t.Elapsed.TotalSeconds -lt $Sec) { if ((LogCount A 'game over requested') -gt 0) { break }; Start-Sleep 0.5 }
    $recs | % { if (-not $_.HasExited) { $_.Kill() } }
    $owner = if ((& $Insp -p B coop) -match 'AI:me') { 'B' } elseif ((& $Insp -p A coop) -match 'AI:me') { 'A' } else { '-' }
    $falls = foreach ($i in 'A', 'B') { $global:RecI = $i; $f = @(Rec-Falls $i); if ($f.Count) { "== falls on ${i}:"; $f } }
    $go = (LogCount A 'game over requested') + (LogCount B 'game over requested')
    $hand = "{0}/{1}" -f (LogCount A 'enemy: took over'), (LogCount B 'enemy: took over')
    "Fall-Case {0} first {1} {2}: {3:N0} s, owner {4}, take-overs A/B {5}, falls {6}, game over {7}, asserts {8}/{9}" -f $Code, $First, $Mode, $sw.Elapsed.TotalSeconds, $owner, $hand,
        @($falls | ? { $_ -like '== *' }).Count, $go, (LogCount A 'CRASH|GAME ASSERT'), (LogCount B 'CRASH|GAME ASSERT')
    $falls
}
# Bot CoopTest 18: enemy slot $Slot of $I's room moved $Dy units (a fall through the floor, for the fall guard).
function Drop-Enemy([string]$I, [int]$Slot, [int]$Dy = -5000) { Act4 $I CoopTest 18 $Slot $Dy | Out-Null }
# ==== The guest as room owner (Dec 2026, night 2) =========================================================
# A shared room is always the host's: the guest runs a room's AI only while the host is elsewhere. One room,
# guest first: (1) the guest alone owns it: a hit (applied on the guest), $SoloSec of fight on the guest's player
# (the guest's own hits, falls), a kill by the guest (HP 1 on one enemy); (2) the host comes in and takes the room
# over from the guest's hand-off: position jumps, the dead one dead on the host, HP carried over; (3) both in, the
# host owning: a hit from each (the guest's routed), Drift, a kill by the guest through the network; (4) both leave
# and come back (host first): the dead stay dead. Asserts, crashes and game overs on both.
function Test-GuestSolo([string]$Code, [int[]]$Types = @(), [int]$SoloSec = 10, [int]$OutRoom = 36, [int]$Weapon = 3, [int]$Height = 100, [int]$Entry = 0) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    $r = [ordered]@{ Code = $Code; Room = $id }
    Hp-Floor; Arm-Room $Code -Types $Types | Out-Null
    if ((Room A) -eq $id -or (Room B) -eq $id) { Warp A $OutRoom; Warp B $OutRoom; Wait-Settled 8 | Out-Null; Start-Sleep 1 }
    $pick = { param($I) @(Ens $I | ? { $_.Hp -gt 0 -and $_.R -lt 4 -and ($Types.Count -eq 0 -or $Types -contains $_.Type) } | Sort-Object Slot) }
    # (1) The guest alone.
    MarkBoth; Warp B $id $Entry; Wait-Log B 'room=' 25 | Out-Null; Wait-Settled 8 @('B') | Out-Null; Start-Sleep 1.5
    $r.GuestMode = (& $Insp -p B coop) -replace '.*(AI:\S+ \d+).*', '$1'
    $live = & $pick B
    $r.Types = (($live | Group-Object Type | % { '0x{0:X2}x{1}' -f [int]$_.Name, $_.Count }) -join ' ')
    if ($live.Count -eq 0) { $r.Note = 'no live enemy'; return [pscustomobject]$r }
    $t0 = $live[0]; Shoot B $t0.Slot $Weapon 1 -Height $Height; Start-Sleep 0.6
    $r.SoloHit = (LogAfter B 'test shot: slot' 1) -replace '.*(slot \d+).*(hp here .*)$', '$1 $2'
    $r.SoloSent = LogCount B 'sent to the room owner'
    $d = Join-Path $env:TEMP "re0-rec-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $rec = Start-Process -FilePath $Insp -ArgumentList '-p', 'B', '-t', $SoloSec, 'sample', 'fight', 100 -RedirectStandardOutput "$d\B.txt" -NoNewWindow -PassThru
    $rec.WaitForExit()
    $r.SoloHurt = @(Rec-Player B -Max 500 | ? { $_ -match 'think 2/' }).Count
    $r.SoloFalls = @(Rec-Falls B | ? { $_ -like '--- *' }).Count
    $kb = Kills B
    $e0 = Ens B | ? Slot -eq $t0.Slot
    if ($e0 -and $e0.Hp -gt 1) { & $Insp -p B --write write "0x$($e0.Unit)+0x1030" 01000000 | Out-Null; Shoot B $t0.Slot $Weapon 1 -Height $Height }
    Start-Sleep 5 # (a crow or a bat dies of the first hit: no HP write over its corpse)
    $r.SoloKill = "slot {0}: hp {1}, kills B {2}->{3}" -f $t0.Slot, (Ens B | ? Slot -eq $t0.Slot).Hp, $kb, (Kills B)
    $hpB = @{}; Ens B | % { $hpB[$_.Slot] = $_.Hp }
    # (2) The host comes in.
    Mark A; Warp A $id $Entry; Wait-Log A 'room=' 25 | Out-Null; Wait-Settled 8 | Out-Null; Start-Sleep 1.5
    $r.Modes = "{0} / {1}" -f ((& $Insp -p A coop) -replace '.*(AI:\S+ \d+).*', '$1'), ((& $Insp -p B coop) -replace '.*(AI:\S+ \d+).*', '$1')
    $jumps = LogAfter A 'take over slot' 40 | % { if ($_ -match 'slot (\d+): \(([-\d]+), ([-\d]+)\) -> \(([-\d]+), ([-\d]+)\)') { [math]::Sqrt([math]::Pow([int]$Matches[2] - [int]$Matches[4], 2) + [math]::Pow([int]$Matches[3] - [int]$Matches[5], 2)) } }
    $r.Takeover = "{0} ({1} units, spawn -> state max {2:N0})" -f ((LogAfter A 'took over' 1) -replace '.*took over \S+ ', ''), @($jumps).Count, ($jumps | Measure-Object -Maximum).Maximum
    $r.HpCarried = (Ens A | ? { $hpB.ContainsKey($_.Slot) -and $_.Hp -ne $hpB[$_.Slot] } | % { "s$($_.Slot) B $($hpB[$_.Slot]) A $($_.Hp)" }) -join ' '
    $r.DeadOnHost = "slot {0} hp {1} r{2}" -f $t0.Slot, (Ens A | ? Slot -eq $t0.Slot).Hp, (Ens A | ? Slot -eq $t0.Slot).R
    # (3) Both in, the host owning.
    MarkBoth; $live = & $pick A
    if ($live.Count -gt 0) {
        $t1 = $live[0]; $h0 = $t1.Hp
        Shoot B $t1.Slot $Weapon 1 -Height $Height; Start-Sleep 0.6; Shoot A $t1.Slot $Weapon 1 -Height $Height; Start-Sleep 0.6
        $r.Hits = "slot {0}: {1} -> {2} (B sent {3}, A applied {4})" -f $t1.Slot, $h0, (Ens A | ? Slot -eq $t1.Slot).Hp, (LogCount B 'sent to the room owner'), (LogCount A 'applied (Billy|Rebecca).s hit')
        $dr = @(Drift 6 'A' | ? { $_.N })
        $r.Drift = ($dr | % { "s$($_.Slot) mean $($_.Mean) p95 $($_.P95) yaw $($_.YawMean)" }) -join '; '
        $r.OnGuest = "sent {0} applied {1}" -f (LogCount A 'hit the remote player'), (LogCount B 'applied to our player')
        $kb = Kills B; $ka = Kills A
        $e1 = Ens A | ? Slot -eq $t1.Slot
        if ($e1 -and $e1.Hp -gt 1) { & $Insp -p A --write write "0x$($e1.Unit)+0x1030" 01000000 | Out-Null; Shoot B $t1.Slot $Weapon 1 -Height $Height }
        Start-Sleep 5
        $r.NetKill = "slot {0}: hp A {1} B {2}, kills A {3}->{4} B {5}->{6}" -f $t1.Slot, (Ens A | ? Slot -eq $t1.Slot).Hp, (Ens B | ? Slot -eq $t1.Slot).Hp, $ka, (Kills A), $kb, (Kills B)
    }
    # (4) Out and back.
    $dead = @(Ens A | ? Hp -le 0 | % Slot)
    Warp-Both $OutRoom A | Out-Null; Warp-Both $id A $Entry | Out-Null; Start-Sleep 1.5
    $r.Reenter = "dead before {0}; live again A {1} B {2}" -f ($dead -join ','), (@(Ens A | ? { $dead -contains $_.Slot -and $_.Hp -gt 0 }).Count), (@(Ens B | ? { $dead -contains $_.Slot -and $_.Hp -gt 0 }).Count)
    $r.Asserts = "{0}/{1}" -f (LogCount A 'CRASH|GAME ASSERT'), (LogCount B 'CRASH|GAME ASSERT')
    $r.GameOver = (LogCount A 'game over requested') + (LogCount B 'game over requested')
    $st = & $Insp -p B coop; $r.Desync = if ($st -match 'desync (\d+)') { "desync $($Matches[1])" } elseif ($st -match 'sync ok \((\d+) fixed\)') { "ok ($($Matches[1]) fixed)" } else { '?' }
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# Test-GuestSolo over a list of cases (@{ Code = 'sh08'; Types = @(0x16, 0x17) ... }), a fresh pair after a game over or crash;
# JSON lines to $Out.
function Sweep-Guest([object[]]$Cases, [string]$Out = (Join-Path $env:TEMP "re0-guest-$CoopTag.jsonl"), [switch]$Swap) {
    foreach ($c in $Cases) {
        $alive = (Proc A) -and (Proc B) -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1
        if (-not $alive) { Fresh-Pair -Swap:$Swap | Select-Object -Last 1 | Out-Host }
        $a = @{ Code = $c.Code }; foreach ($k in 'Types', 'SoloSec', 'OutRoom', 'Height', 'Entry', 'Weapon') { if ($c.ContainsKey($k)) { $a[$k] = $c[$k] } }
        $r = Test-GuestSolo @a
        $r | Add-Member -NotePropertyName Swap -NotePropertyValue ([bool]$Swap) -Force
        ($r | ConvertTo-Json -Compress) | Add-Content $Out
        $r | Format-List | Out-String -Width 300 | Out-Host
    }
}


# ==== A long session under the simulator (M13 goal 3) ======================================================
# The simulator on both at run time (CoopTest 2: one-way delay, jitter, loss in %); 0 0 0 = off.
function Set-SimBoth([int]$Delay, [int]$Jitter, [double]$LossPct) { foreach ($i in 'A', 'B') { Act4 $i CoopTest 2 $Delay $Jitter ([int]($LossPct * 100)) | Out-Null } }
# Empty Bottles (item 38, the drop test's item) in both bags as $I sees them.
function Bottles([string]$I) {
    $n = 0; & $Insp -p $I bag | % { foreach ($m in [regex]::Matches($_, '(\d+)x(\d+)')) { if ($m.Groups[1].Value -eq '38') { $n += [int]$m.Groups[2].Value } } }; $n
}
# Empty Bottles on $I's floor of arrange list $List (tr07's 7: tr1f keeps its nodes there): the type 0x71 nodes with
# id 38 among the drop slots 560..659 (sArrange *0xDCC010, node i at +0x28 + 0x5C i: +4 list, +0xC type, +0x10 id).
function FloorBottles([string]$I, [int]$List = 7, [int]$From = 560, [int]$Count = 100) {
    $l = "$(& $Insp -p $I 'u32 0xDCC010')"; $base = [Convert]::ToInt64(($l -replace '.*\(0x([0-9A-Fa-f]+)\).*', '$1'), 16)
    $bytes = [Collections.Generic.List[byte]]::new()
    foreach ($line in (& $Insp -p $I ("read 0x{0:X} 0x{1:X}" -f ($base + 0x28 + $From * 0x5C), ($Count * 0x5C)))) {
        foreach ($m in [regex]::Matches(($line -replace '^\S+\s+', '').Substring(0, [Math]::Min(48, ($line -replace '^\S+\s+', '').Length)), '\b[0-9A-F]{2}\b')) { $bytes.Add([Convert]::ToByte($m.Value, 16)) }
    }
    $a = $bytes.ToArray(); $n = 0
    for ($k = 0; ($k + 1) * 0x5C -le $a.Length; $k++) {
        $o = $k * 0x5C
        if ([BitConverter]::ToInt32($a, $o + 4) -eq $List -and [BitConverter]::ToInt32($a, $o + 0xC) -eq 0x71 -and [BitConverter]::ToInt32($a, $o + 0x10) -eq 38) { $n++ }
    }
    $n
}
# Takes every Empty Bottle out of both bags (bottles don't stack: 4 pickups fill a bag), each character's on its own
# player's PC (Rebecca on A, Billy on B) so the bag sync carries it.
function Clear-Bottles {
    foreach ($line in (& $Insp -p A bag)) {
        if ($line -notmatch '^(Rebecca|Billy)\s.*slots (.*?) personal') { continue }
        $ch = if ($Matches[1] -eq 'Rebecca') { 0 } else { 1 }; $pc = if ($ch -eq 0) { 'A' } else { 'B' }
        $slots = $Matches[2] -split '\s+'
        for ($k = 0; $k -lt $slots.Count; $k++) { if ($slots[$k] -match '^38x') { Act4 $pc SetBagSlot $ch $k 0 0 | Out-Null } }
    }
    Start-Sleep -Milliseconds 800
}
# The floor items (type 0x71 nodes with item 38) of $I's room as re0-inspect's arrange can't list them: the units.
# $Who drops a bottle at its feet (CoopTest 5) and $Takers press Action there at once (Enter takes it on the item
# screen). Returns the bottles in both bags before/after on both PCs: exactly one more on each PC = the pickup counted once.
# $Spot >= 0: $Who goes to tr07's spot first (x 4900 + 150 * ($Spot % 8), z 189; the floor is x 4744-6000, z 149-229
# there; west of it is the door's void), so a pickup never meets an earlier case's leftover bottle.
# $Takers press Action (standing in front of an item), then Enter on every item screen until all are closed. The screen
# opens ~0.5-0.9 s after the press; about 1 press in 6 opened none (the item stayed on both floors): one more press then.
# Returns the presses made (1 or 2).
function Press-Take([string[]]$Takers) {
    foreach ($t in $Takers) { Bot $t; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null }
    $start = Get-Date; $d = $start.AddSeconds(10); $seen = $false; $again = $false
    while ((Get-Date) -lt $d) {
        $busy = $false
        foreach ($t in 'A', 'B') { $ph = PhaseNo $t; if ($ph -in 2, 5) { $busy = $true; K Enter 4 $t } }
        if ($busy) { $seen = $true }
        elseif ($seen) { break }
        elseif (((Get-Date) - $start).TotalSeconds -gt 2.5) {
            if ($again) { break }
            $again = $true; $start = Get-Date; foreach ($t in $Takers) { Bot $t; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null }
        }
        Start-Sleep -Milliseconds 250
    }
    if ($again) { 2 } else { 1 }
}function Pickup-Case([string]$Who, [string[]]$Takers, [int]$Spot = -1) {
    if ($Spot -ge 0) { Tp $Who (4900 + 150 * ($Spot % 8)) 0 189 0; Start-Sleep -Milliseconds 500 }
    $b0 = @{ A = (Bottles A); B = (Bottles B) }; $f0 = @{ A = (FloorBottles A); B = (FloorBottles B) }
    Act4 $Who CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 700
    # The item lands at $Who's feet; Action takes it only from in front: the first taker 40 units on -z facing +z
    # (yaw 0), the second 40 units on +z facing -z (yaw 180).
    $p = (PlayersXZ $Who).controlled; $k = 0
    if ($Takers -notcontains $Who) { Tp $Who ($p.X + 120) $p.Y $p.Z 0 } # off the item: a taker's Action met the dropper
    foreach ($t in $Takers) { if ($k -eq 0) { Tp $t $p.X $p.Y ($p.Z - 40) 0 } else { Tp $t $p.X $p.Y ($p.Z + 40) 180 }; $k++ }
    Start-Sleep -Milliseconds 500
    $presses = Press-Take $Takers; $again = $presses -gt 1
    # 1.5 s for the bags to cross, and the pickup guard's take-back (0.5 s after normal play) under the simulator.
    Start-Sleep -Milliseconds 2000
    $b1 = @{ A = (Bottles A); B = (Bottles B) }; $f1 = @{ A = (FloorBottles A); B = (FloorBottles B) }
    # Under loss the guard's take-back of a late double take can come 0.8-0.9 s after the other's pickup lands (the
    # regression soak, 16 Dec 2026): up to 3 s more for the bags to settle before a double counts.
    $d = (Get-Date).AddSeconds(3)
    while ((Get-Date) -lt $d -and -not (($b1.A - $b0.A) -eq 1 -and ($b1.B - $b0.B) -eq 1)) { Start-Sleep -Milliseconds 500; $b1 = @{ A = (Bottles A); B = (Bottles B) }; $f1 = @{ A = (FloorBottles A); B = (FloorBottles B) } }
    # Kept: bags + floor grew by exactly the one drop on each PC (0: an item lost, 2: one doubled).
    $kept = @('A', 'B' | % { ($b1[$_] + $f1[$_]) - ($b0[$_] + $f0[$_]) })
    [pscustomobject]@{ Who = $Who; Takers = ($Takers -join '+'); A = "$($b0.A)->$($b1.A)"; B = "$($b0.B)->$($b1.B)"; Ok = ($b1.A - $b0.A) -eq 1 -and ($b1.B - $b0.B) -eq 1
        Floor = "$($f0.A)->$($f1.A)/$($f0.B)->$($f1.B)"; Kept = ($kept -join '/'); Conserved = ($kept[0] -eq 1 -and $kept[1] -eq 1); Pressed = $(if ($again) { 2 } else { 1 }) }
}
# $I's log from line $From on (Get-Content -ReadCount 0 gives the whole file as one pipeline object: piped into
# Select-Object -Skip it was skipped whole).
function LinesFrom([string]$I, [int]$From) { $l = Get-Content "$CoopRoot\$I\enhanced.log" -ReadCount 0; if ($From -lt $l.Count) { $l[$From..($l.Count - 1)] } else { @() } }
# The health lines (once a minute) of $I since its mark (or since line $From: warps move the mark), parsed.
function HealthSince([string]$I, [int]$From = -1) {
    $lines = if ($From -ge 0) { LinesFrom $I $From } else { LogSince $I }
    $lines | ? { $_ -match 'coop: health: frames (\d+) avg ([\d.]+) ms max (\d+) ms >50ms (\d+) \| private (\d+) MB handles (\d+) \| net in (\d+) \(peak (\d+), drops (\d+)/(\d+)/(\d+)\) out (\d+) \(peak (\d+)\) \| (.*)$' } | % {
        [pscustomobject]@{ I = $I; T = [int](LogSec $_); AvgMs = [double]$Matches[2]; MaxMs = [int]$Matches[3]; Hitches = [int]$Matches[4]; PrivMB = [int]$Matches[5]; Handles = [int]$Matches[6]
            InPeak = [int]$Matches[8]; Drops = "$($Matches[9])/$($Matches[10])/$($Matches[11])"; OutPeak = [int]$Matches[13]; Rest = $Matches[14] } }
}
# One soak round's fight: both in tr1e (A first: A runs the zombies), the zombies kept alive (HP 300 on the owner), each
# player fires $Shots; HP kept up (grabs pass Invincible).
function Soak-Fight([int]$Shots = 3) {
    foreach ($i in 'A', 'B') { if ((Room $i) -ne 30) { Warp $i 30 0; Wait-Room $i 30 20 | Out-Null } }
    Settle-All 10 | Out-Null
    foreach ($e in (Enemies A | ? { $_.Hp -gt 0 -and $_.Hp -lt 300 })) { & $Insp -p A --write write "0x$($e.Unit)+0x1030" '2C010000' | Out-Null }
    foreach ($i in 'A', 'B') { Bot $i; Send-Re0Fire -Count $Shots -AimMs 300 -BetweenMs 250 | Out-Null; SetHp $i $(if ($i -eq 'A') { 150 } else { 250 }) }
    Settle-All 10 | Out-Null
    @(Enemies A | ? { $_.Hp -gt 0 }).Count
}
# One round's doors: both into tr07 (warps), then each through the west door into tr06 (A's door full, B's skipped).
function Soak-Doors {
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Settle-All 10 | Out-Null; Flag A 73 1; Set-DoorSkip A off; Set-DoorSkip B always
    foreach ($i in 'A', 'B') { Tp $i 4700 0 175 -90; Start-Sleep -Milliseconds 400; Bot $i; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; Start-Sleep -Milliseconds 700 }
    # A press that started no door (the soak's "door never started": the player still in tr07, playing): once more.
    foreach ($i in 'A', 'B') {
        if (Wait-RoomIn $i 6, 30 6) { continue }
        if ((Room $i) -in 7, 31 -and (PhaseNo $i) -eq 1) { Tp $i 4700 0 175 -90; Start-Sleep -Milliseconds 400; Bot $i; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; Write-Host "Soak-Doors: $i pressed again" }
    }
    $ok = (Wait-RoomIn A 6, 30 20) -and (Wait-RoomIn B 6, 30 20)
    Settle-All 10 | Out-Null; $ok
}
# M13 goal 3: rounds of a fight, pickups (each player, then both on one item), doors and (every 3rd round) a resync
# for $Minutes under the simulator; then the health lines of both PCs. Returns the rounds and the health samples.
function Test-Soak([double]$Minutes = 20, [int]$Delay = 75, [int]$Jitter = 25, [double]$LossPct = 2) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; Invincible A 1; Invincible B 1
    $from = @{}; foreach ($i in 'A', 'B') { $from[$i] = @(Get-Content "$CoopRoot\$i\enhanced.log" -ReadCount 0).Count }
    Set-SimBoth $Delay $Jitter $LossPct
    $rounds = @(); $k = 0
    while ($sw.Elapsed.TotalMinutes -lt $Minutes) {
        $k++; $t = [Diagnostics.Stopwatch]::StartNew(); $r = [ordered]@{ Round = $k }
        try {
            $r.Zombies = Soak-Fight
            # Pickups in tr07 (no enemies: a zombie's grab broke the press in tr1e), where the doors start.
            foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
            Settle-All 10 | Out-Null
            Clear-Bottles; $p = @(Pickup-Case A @('A') (3 * $k); Pickup-Case B @('B') (3 * $k + 1); Pickup-Case A @('A', 'B') (3 * $k + 2))
            $r.Pickups = ($p | % { "$($_.Takers):$(if ($_.Ok) { 'ok' } else { "FAIL $($_.A) $($_.B)" })" }) -join ' '
            $r.Doors = Soak-Doors
            if ($k % 3 -eq 0) { Resync B; $r.Resync = [bool](Wait-Log B 'join: resumed with the host' 40); Settle-All 15 | Out-Null }
            $d = @(); for ($j = 0; $j -lt 6; $j++) { $d = @(Compare-State); if (-not $d) { break }; Start-Sleep -Milliseconds 500 }
            $r.Diff = $d -join '; '
            # Mismatches: block differences seen (transients included); Fixed: the confirmed ones resynced.
            $r.Mism = "$((StateOf A).Mismatches)/$((StateOf B).Mismatches)"
            $r.Fixed = (@('A', 'B') | % { if ((StateOf $_).Status -match '\((\d+) fixed\)|desync (\d+)') { "$($Matches[1])$($Matches[2])" } else { '0' } }) -join '/'
        } catch { $r.Error = "$_" }
        $r.Crash = (@('A', 'B') | % { if (-not (Proc $_)) { "$_ gone" } else { Wait-Log $_ 'CRASH|GAME ASSERT' 0.01 } } | ? { $_ }) -join '; '
        $r.Sec = [math]::Round($t.Elapsed.TotalSeconds, 1)
        $rounds += [pscustomobject]$r
        [pscustomobject]$r | Format-List | Out-String -Width 300 | Out-Host
        if ($r.Crash) { break }
    }
    Set-SimBoth 0 0 0; foreach ($i in 'A', 'B') { Set-DoorSkip $i ini }
    [pscustomobject]@{ Rounds = $rounds; Health = @(HealthSince A $from.A) + @(HealthSince B $from.B); Minutes = [math]::Round($sw.Elapsed.TotalMinutes, 1) }
}

# ==== The story under the simulator (M13 leftovers, 15 Dec 2026) ===========================================
# tr00 T3 from both players in tr00 at $Delay +- $Jitter ms and $LossPct % loss: Demo 29's start barrier, both players
# vote to skip it (CoopSkip 0 on both: a vote, not the forced skip), the host's item screen and choice, the guest
# takes the answer, Demo 13 skipped by vote again, and the brake's timer starts on both. Returns the hold times, the
# votes, the choice wait and the timers' difference; the simulator off and tr00's flags cleared afterwards.
function Story-Sim([int]$Delay = 75, [int]$Jitter = 25, [double]$LossPct = 2) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $r = [ordered]@{ Sim = "$Delay+-$Jitter $LossPct%" }
    Set-SimBoth 0 0 0; Away-Tr00 A; Away-Tr00 B; Reset-Tr00; Set-SimBoth $Delay $Jitter $LossPct; MarkBoth
    Warp A 0 0; Start-Sleep -Milliseconds 400; Warp B 0 0; $global:M14Marks['A'] = 0; $global:M14Marks['B'] = 0
    $mA = (Get-Content "$CoopRoot\A\enhanced.log" -ReadCount 0).Count; $mB = (Get-Content "$CoopRoot\B\enhanced.log" -ReadCount 0).Count
    $since = { param($I, $m) LinesFrom $I $m }
    $wait = { param($I, $m, $re, $sec) $d = (Get-Date).AddSeconds($sec); while ((Get-Date) -lt $d) { $l = @(& $since $I $m) -match $re; if ($l) { return $l[-1] }; Start-Sleep -Milliseconds 150 }; $null }
    $l = & $wait A $mA 'Demo 29 in tr00 @0x[0-9A-F]+ runs \(serial \d+, held (\d+) ms\)' 30
    $r.Demo29Held = if ($l -match 'held (\d+) ms') { [int]$Matches[1] } else { 'none' }
    Start-Sleep -Milliseconds 1500; CoopSkip A 0; Start-Sleep -Milliseconds 300; CoopSkip B 0
    $va = & $wait A $mA 'skipped by vote' 12; $vb = & $wait B $mB 'skipped by vote' 6
    $r.Vote29 = "A $([bool]$va) B $([bool]$vb)"
    $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) { $pa = PhaseNo A; if ($pa -eq 2 -and (StateOf B).Status -match 'chooses') { break }; if ($pa -eq 5) { K Enter 4 A }; Start-Sleep -Milliseconds 300 }
    Start-Sleep -Milliseconds 500; Answer-Choice A
    $c = & $wait B $mB 'the other player answered \d+ \(waited (\d+) ms\)' 15
    $r.ChoiceWaitMs = if ($c -match 'waited (\d+) ms') { [int]$Matches[1] } else { 'none' }
    $l = & $wait A $mA 'Demo 13 in tr00 @0x[0-9A-F]+ runs \(serial \d+, held (\d+) ms\)' 15
    $r.Demo13Held = if ($l -match 'held (\d+) ms') { [int]$Matches[1] } else { 'none' }
    Start-Sleep -Milliseconds 1200; $n0a = @(& $since A $mA | ? { $_ -match 'skipped by vote' }).Count
    CoopSkip B 0; Start-Sleep -Milliseconds 300; CoopSkip A 0
    $d = (Get-Date).AddSeconds(12); $v13 = $false
    while ((Get-Date) -lt $d) { if (@(& $since A $mA | ? { $_ -match 'skipped by vote' }).Count -gt $n0a) { $v13 = $true; break }; Start-Sleep -Milliseconds 200 }
    $r.Vote13 = $v13
    $d = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $d) { if ((TimerTicks A) -gt 0 -and (TimerTicks B) -gt 0) { break }; if ((PhaseNo A) -in 2, 5) { Answer-Choice A }; if ((EventOf A).InEvent -or (EventOf B).InEvent) { try { Skip-Event | Out-Null } catch {} }; Start-Sleep -Milliseconds 300 }
    Start-Sleep 2; $ta = TimerTicks A; $tb = TimerTicks B; $r.TimerAB = "$([int]$ta) / $([int]$tb)"; $r.TimerDiffTicks = [math]::Round($ta - $tb, 1)
    $r.Ends = (@(& $since A $mA) -match 'end released after (\d+) ms' | % { if ($_ -match 'after (\d+) ms') { $Matches[1] } }) -join ','
    $r.Mism = "$((StateOf A).Mismatches)/$((StateOf B).Mismatches)"
    Set-SimBoth 0 0 0; Stop-Timer; try { Away-Tr00 A; Away-Tr00 B; Reset-Tr00 } catch {}
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# Doors and pickups by each player under the simulator: Soak-Doors (A's door full, B's skipped) and the six pickup
# cases (each player alone, both on one item in either order, one dropping and the other taking). One line each.
# Open items day (16 Dec 2026): two guest drops in flight at once in the host's tr07 (a $DelayMs one-way delay on both
# PCs, so the host's answers come ~2x later), each taken back by the guest before its answer (from 40 units in front,
# at x $X: a spot no earlier case left a bottle on). Pass: the guest's bag
# +2 on both PCs, no bottle left on either floor, no undo and no room resync.
function Test-TwoDropsInFlight([int]$DelayMs = 5000, [int]$X = 5500) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Stop-Timer
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Settle-All 10 | Out-Null; Invincible A 1; Invincible B 1; Kill-All A 10 | Out-Null; Clear-Bottles; Tp A 5900 0 189 0; Tp B $X 0 189 0; Start-Sleep -Milliseconds 400
    $m = @{ A = (Get-Content "$CoopRoot\A\enhanced.log" -ReadCount 0).Count; B = (Get-Content "$CoopRoot\B\enhanced.log" -ReadCount 0).Count }
    $a0 = Bottles A; $b0 = Bottles B; $fa0 = FloorBottles A; $fb0 = FloorBottles B
    Set-SimBoth $DelayMs 0 0; Start-Sleep -Milliseconds 300; $t0 = $sw.Elapsed.TotalSeconds
    Act4 B CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 300; Act4 B CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 500
    $fbMid = FloorBottles B; Tp B $X 0 149 0; Start-Sleep -Milliseconds 300; $n1 = Press-Take @('B'); $n2 = Press-Take @('B'); $tTaken = $sw.Elapsed.TotalSeconds - $t0
    Start-Sleep -Milliseconds (2 * $DelayMs + 1500); Set-SimBoth 0 0 0; Start-Sleep 2
    $a1 = Bottles A; $b1 = Bottles B; $fa1 = FloorBottles A; $fb1 = FloorBottles B
    $lines = foreach ($i in 'A', 'B') { LinesFrom $i $m[$i] | ? { $_ -match 'undo|refus|room tr0\w (resync:|applied \(\d+ nodes, reason 2)|ASSERT|CRASH' } | % { "$i $_" } }
    $ok = $b1 -eq $b0 + 2 -and $a1 -eq $a0 + 2 -and $fa1 -eq $fa0 -and $fb1 -eq $fb0 -and $fbMid -eq $fb0 + 2 -and -not $lines
    [pscustomobject]@{ Ok = $ok; Bags = "A $a0->$a1, B $b0->$b1"; Floor = "A $fa0->$fa1, B $fb0->$fbMid->$fb1"; TakenAfter = [math]::Round($tTaken, 1)
        Presses = "$n1/$n2"; Lines = ($lines -join ' | '); Seconds = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
function Items-Sim([int]$Delay = 75, [int]$Jitter = 25, [double]$LossPct = 2) {
    Set-SimBoth $Delay $Jitter $LossPct; $out = @()
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Settle-All 10 | Out-Null; $k = 0
    foreach ($c in @(@('A', 'A'), @('B', 'B'), @('A', 'A', 'B'), @('B', 'B', 'A'), @('A', 'B'), @('B', 'A'))) {
        Clear-Bottles; $p = Pickup-Case $c[0] @($c[1..($c.Count - 1)]) $k; $k++
        $out += "pickup $($p.Who) by $($p.Takers): A $($p.A) B $($p.B) floor $($p.Floor) $(if ($p.Ok) { 'ok' } elseif ($p.Conserved) { 'miss (on the floor)' } else { "FAIL (kept $($p.Kept))" })$(if ($p.Pressed -gt 1) { ' (pressed twice)' })"
    }
    $sw = [Diagnostics.Stopwatch]::StartNew(); $ok = Soak-Doors; $out += "doors (A full, B skipped): $ok, $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s"
    $d = @(); for ($j = 0; $j -lt 6; $j++) { $d = @(Compare-State); if (-not $d) { break }; Start-Sleep -Milliseconds 500 }
    $out += "after: diff '$($d -join '; ')' status A '$((StateOf A).Status)' B '$((StateOf B).Status)'"
    Set-SimBoth 0 0 0; foreach ($i in 'A', 'B') { Set-DoorSkip $i ini }
    $out
}

# ==== Grabs and pins on each player (Dec 2026, enemies 3) =================================================
# The damage episodes of one player in a `sample fight` recording: each stretch with the player's think state 2
# (a hit, a grab, a pin), with its subs, the hit row (group/index), the lowest HP, the grab phases seen and how it
# ended (free, dead, or still held at the end of the recording).
function Grab-Episodes([string]$File, [string]$Who = 'controlled') {
    $eps = @(); $cur = $null; $last = $null
    foreach ($l in Get-Content $File) {
        if ($l -notmatch "^(\d+) $Who\s+(\w+).* hp\s+(-?\d+) .*think (-?\d+)/(-?\d+)/(-?\d+).* dmg (-?\d+)/(-?\d+) grab (-?\d+)") { continue }
        $t = [long]$Matches[1]; $hp = [int]$Matches[3]; $th = [int]$Matches[4]; $sub = [int]$Matches[5]; $g = "$($Matches[7])/$($Matches[8])"; $ph = [int]$Matches[9]
        $last = $t
        if ($th -eq 2 -or $th -eq 3) {
            if (-not $cur) { $cur = [pscustomobject]@{ Start = $t; End = $t; Subs = [Collections.Generic.List[int]]::new(); Rows = [Collections.Generic.List[string]]::new(); Phases = [Collections.Generic.List[int]]::new(); MinHp = $hp; Dead = $false; Open = $true } }
            $cur.End = $t; if (-not $cur.Subs.Contains($sub)) { $cur.Subs.Add($sub) }; if (-not $cur.Rows.Contains($g)) { $cur.Rows.Add($g) }
            if (-not $cur.Phases.Contains($ph)) { $cur.Phases.Add($ph) }; if ($hp -lt $cur.MinHp) { $cur.MinHp = $hp }; if ($th -eq 3 -or $hp -le 0) { $cur.Dead = $true }
        } elseif ($cur) { $cur.Open = $false; $cur.End = $t; $eps += $cur; $cur = $null }
    }
    if ($cur) { $eps += $cur }
    $eps | % { [pscustomobject]@{ Sec = [math]::Round(($_.End - $_.Start) / 1000, 2); Subs = ($_.Subs -join ','); Rows = ($_.Rows -join ' '); Phases = ($_.Phases -join ','); MinHp = $_.MinHp
            End = $(if ($_.Dead) { 'dead' } elseif ($_.Open) { 'held' } else { 'free' }) } }
}
# One player ($Victim) beside the enemies of room $Code (armed; both in it, $Owner first so it runs the AI), the
# other one ($Far) where the warp put it, or at ($FX, $FZ). The victim stands $Near units from the nearest live enemy
# of $Types (all types if empty) on the way to the warp spot, placed again every $ReplaceSec while not in a damage
# state; or at ($VX, $VZ). The victim struggles (bot keys, CoopTest 17 i3=1) unless -NoStruggle; HP floor 999 on
# both. Both PCs' fight views are recorded for $Sec seconds; returns the victim's damage episodes on its own PC
# (Grab-Episodes) and the owner's grab/hit lines. Stops early once the victim is dead (a game over).
function Test-Pin([string]$Victim = 'B', [string]$Owner = 'A', [switch]$NoStruggle, [double]$Sec = 20, [string]$Code = 'tr09', [int[]]$Types = @(),
                  [double]$VX = [double]::NaN, [double]$VZ = 0, [double]$VY = [double]::NaN, [double]$FX = [double]::NaN, [double]$FZ = 0,
                  [double]$Near = 70, [double]$ReplaceSec = 6, [switch]$NoWarp, [int]$Entry = 0, [switch]$FarEntry, [int]$VictimHp = 999) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $far = if ($Victim -eq 'A') { 'B' } else { 'A' }
    if (-not $NoWarp) { Arm-Room $Code | Out-Null; Warp-Both (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId $Owner $Entry | Out-Null }
    # -VictimHp: the victim's HP kept at it (floor 10 below) instead of 999: low-HP attacks (the Hunter's neck attack).
    Act4 $Victim CoopTest 17 ([math]::Min(900, $VictimHp - 10)) $VictimHp $(if ($NoStruggle) { 0 } else { 1 }) | Out-Null; Act4 $far CoopTest 17 900 999 1 | Out-Null
    SetHp $Victim $VictimHp; SetHp $far 999
    if (-not [double]::IsNaN($FX)) { Tp $far $FX $(if ([double]::IsNaN($VY)) { 0 } else { $VY }) $FZ }
    elseif ($FarEntry) {
        # The room entry (walkable) farthest from the live enemies: the other player out of their way.
        $o = @(& $Insp -p $Owner 'f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x20 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x24 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x28' | % { [double](("$_" -split '\s+')[0]) })
        $en = @(Ens $Owner | ? { $_.Hp -gt 0 })
        $best = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).entries | ? { $_.walkable } | % {
            $x = $_.pos[0] + $o[0]; $y = $_.pos[1] + $o[1]; $z = $_.pos[2] + $o[2]
            $m = ($en | % { ($_.X - $x) * ($_.X - $x) + ($_.Z - $z) * ($_.Z - $z) } | Measure-Object -Minimum).Minimum
            [pscustomobject]@{ X = $x; Y = $y; Z = $z; D = $m } } | Sort-Object D -Descending | Select-Object -First 1
        if ($best) { Tp $far $best.X $best.Y $best.Z; "far player $far at entry ($([int]$best.X), $([int]$best.Y), $([int]$best.Z)), $([int][math]::Sqrt($best.D)) from the nearest enemy" }
    }
    $place = {
        if (-not [double]::IsNaN($VX)) { Tp $Victim $VX $(if ([double]::IsNaN($VY)) { 0 } else { $VY }) $VZ; return }
        $f = (PlayersXZ $Owner); $fp = if ($Owner -eq $far) { $f.controlled } else { $f.partner }
        $en = @(Ens $Owner | ? { $_.Hp -gt 0 -and ($Types.Count -eq 0 -or $Types -contains $_.Type) } | Sort-Object { ($_.X - $fp.X) * ($_.X - $fp.X) + ($_.Z - $fp.Z) * ($_.Z - $fp.Z) })
        if (-not $en) { return }
        $e = $en[0]; $dx = $fp.X - $e.X; $dz = $fp.Z - $e.Z; $l = [math]::Max(1, [math]::Sqrt($dx * $dx + $dz * $dz))
        Tp $Victim ($e.X + $dx / $l * $Near) $(if ([double]::IsNaN($VY)) { $e.Y } else { $VY }) ($e.Z + $dz / $l * $Near)
    }
    & $place
    MarkBoth
    $d = Join-Path $env:TEMP "re0-pin-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $recs = foreach ($i in 'A', 'B') { Start-Process -FilePath $Insp -ArgumentList '-p', $i, '-t', $Sec, 'sample', 'fight', 33 -RedirectStandardOutput "$d\$i.txt" -NoNewWindow -PassThru }
    $t = [Diagnostics.Stopwatch]::StartNew(); $lastPlace = 0
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        if ((LogCount $Victim 'game over requested') -gt 0 -or (PhaseNo $Victim) -ne 1) { Start-Sleep 1; break }
        if ($t.Elapsed.TotalSeconds - $lastPlace -ge $ReplaceSec) { $th = "$(Think $Victim)"; if ($th -notmatch '^\s*2\b') { & $place }; $lastPlace = $t.Elapsed.TotalSeconds }
        Start-Sleep 0.5
    }
    $recs | % { if (-not $_.HasExited) { $_.Kill() } }
    $eps = @(Grab-Episodes "$d\$Victim.txt" 'controlled')
    $go = (LogCount A 'game over requested') + (LogCount B 'game over requested')
    "Test-Pin {0} victim {1} owner {2} struggle {3}: {4:N0} s, {5} episode(s), game over {6}, asserts {7}/{8}" -f $Code, $Victim, $Owner, (-not $NoStruggle), $sw.Elapsed.TotalSeconds, $eps.Count, $go,
        (LogCount A 'CRASH|GAME ASSERT'), (LogCount B 'CRASH|GAME ASSERT')
    $eps | ft -AutoSize | Out-String -Width 200
    if ($Victim -ne $Owner) { LogAfter $Owner 'holds the remote player|grab phase' 6; LogAfter $Victim 'grab #' 6 }
}
# Test-Pin for each of: the other player (non-owner) and the owner as the victim, each struggling and not. One room.
function Sweep-Pins([string]$Code, [int[]]$Types = @(), [double]$Sec = 20, [double]$VY = [double]::NaN, [string[]]$Combos = @('B+', 'A+', 'B-', 'A-'), [switch]$FarEntry) {
    $first = $true
    foreach ($k in $Combos) {
        $v = $k.Substring(0, 1); $ns = $k.EndsWith('-')
        if ((PhaseNo A) -ne 1 -or (PhaseNo B) -ne 1) { "pair not playable: Fresh-Pair"; Fresh-Pair | Select-Object -Last 1; $first = $true }
        Test-Pin $v A -NoStruggle:$ns -Sec $Sec -Code $Code -Types $Types -VY $VY -NoWarp:(-not $first) -FarEntry:$FarEntry
        $first = $false
    }
}

# ==== Room variants (15 Dec 2026, protocol 12) ================================================================
# The shared room state (ownership, PlayerRoom, node events, snapshots, hashes) is keyed by the arrange list room: tr1f
# (31) -> tr07 (7), tr1e (30) -> tr06 (6), tr21 (33) -> tr0f (15). Drops, pickups and hand-offs in variants with the
# players moving between them: the guest alone in tr1f (it owns list 7) drops and takes, drops one and leaves (its
# hand-off carries the bottle), the host comes back alone and takes it; in tr1e the host leaves (the guest runs the AI
# and owns list 6), the guest kills and drops, leaves, the host comes back alone, then the guest. One line per step.
function Variant-Items {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $out = @()
    $m0 = @{}; foreach ($i in 'A', 'B') { $m0[$i] = (Get-Content "$CoopRoot\$i\enhanced.log" -ReadCount 0).Count }
    $mark = { param($I) (Get-Content "$CoopRoot\$I\enhanced.log" -ReadCount 0).Count }
    $go = { param($I, $Room, $Ids) Warp $I $Room 0; Wait-RoomIn $I $Ids 20 | Out-Null; Settle-All 10 | Out-Null }
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { & $go $i 7 @(7, 31) } }
    Settle-All 10 | Out-Null; Clear-Bottles
    # 1. The host leaves for tr21: the guest owns tr07's list; its drop and pickup are facts.
    & $go A 33 @(33, 15)
    $p = Pickup-Case B @('B') 1
    $out += "1 guest alone in tr1f, own drop+take: bags A $($p.A) B $($p.B), floor $($p.Floor), kept $($p.Kept) $(if ($p.Conserved -and $p.Ok) { 'ok' } else { 'FAIL' })"
    # 2. It drops one and leaves: the hand-off of list 7 carries the bottle.
    Tp B 5350 0 189 0; Start-Sleep -Milliseconds 400; $fa0 = FloorBottles A; Act4 B CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 1200
    $fa1 = FloorBottles A; $fb1 = FloorBottles B; $ma = & $mark A
    & $go B 33 @(33, 15)
    $h = @(LinesFrom A $ma | ? { $_ -match 'room (tr\w+) applied \((\d+) nodes, reason 1\)' } | % { "$($Matches[1]) $($Matches[2]) nodes" })
    $out += "2 guest drops in tr1f and leaves: floor A $fa0->$fa1 (B $fb1); host applied the hand-off: $($h -join ', ') $(if ($fa1 -eq $fa0 + 1 -and $fb1 -eq $fa1 -and ($h -match 'tr07 [1-9]')) { 'ok' } else { 'FAIL' })"
    # 3. The host comes back alone and takes it.
    & $go A 7 @(7, 31)
    $b0 = Bottles A; $f0 = FloorBottles A; Tp A 5350 0 149 0; Start-Sleep -Milliseconds 500; $n = Press-Take @('A'); Start-Sleep -Milliseconds 2000
    $b1 = Bottles A; $f1 = FloorBottles A; $bb = Bottles B; $fb = FloorBottles B
    $out += "3 host alone takes it: A bags $b0->$b1 floor $f0->$f1; B bags $bb floor $fb (presses $n) $(if ($b1 -eq $b0 + 1 -and $f1 -eq $f0 - 1 -and $bb -eq $b1 -and $fb -eq $f1) { 'ok' } else { 'FAIL' })"
    # 4. tr1e: both in (the host first: it runs the AI), then the host leaves for tr1f: the guest takes over.
    Invincible A 1; Invincible B 1
    & $go A 30 @(30, 6); & $go B 30 @(30, 6)
    $alive0 = @(Enemies A | ? { $_.Hp -gt 0 }).Count; $ma = & $mark A; $mb = & $mark B
    & $go A 7 @(7, 31); Start-Sleep 1
    $own = @(LinesFrom B $mb | ? { $_ -match 'room tr06 owner host -> guest' }).Count
    $k = Kill-All B 10; Start-Sleep 1
    $aliveB = @(Enemies B | ? { $_.Hp -gt 0 }).Count
    $fb0 = FloorBottles B 6; Act4 B CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 1200; $fb1 = FloorBottles B 6; $fa1 = FloorBottles A 6
    $out += "4 tr1e, host left: guest owns tr06 ($own), zombies $alive0 -> $aliveB on B ($k); guest's drop: floor B $fb0->$fb1, A $fa1"
    # 5. The guest leaves for tr1f (hand-off of list 6), the host comes back alone: the dead stay dead, the bottle lies there.
    $ma = & $mark A; & $go B 7 @(7, 31)
    $h = @(LinesFrom A $ma | ? { $_ -match 'room (tr\w+) applied \((\d+) nodes, reason 1\)' } | % { "$($Matches[1]) $($Matches[2]) nodes" })
    & $go A 30 @(30, 6); Start-Sleep 1
    $aliveA = @(Enemies A | ? { $_.Hp -gt 0 }).Count; $faBack = FloorBottles A 6
    $out += "5 guest left, host back alone: hand-off on A: $($h -join ', '); zombies alive on A $aliveA (B left $aliveB), bottle floor A $faBack (B had $fb1) $(if ($aliveA -eq $aliveB -and $faBack -eq $fb1 -and ($h -match 'tr06 [1-9]')) { 'ok' } else { 'FAIL' })"
    # 6. The guest comes back too: both agree.
    & $go B 30 @(30, 6); Start-Sleep 2
    $d = @(); for ($j = 0; $j -lt 6; $j++) { $d = @(Compare-State); if (-not $d) { break }; Start-Sleep -Milliseconds 500 }
    $aliveB2 = @(Enemies B | ? { $_.Hp -gt 0 }).Count; $fbBack = FloorBottles B 6
    $out += "6 both in tr1e: zombies A $aliveA B $aliveB2, floor A $(FloorBottles A 6) B $fbBack, diff '$($d -join '; ')' $(if (-not $d -and $aliveB2 -eq $aliveA) { 'ok' } else { 'FAIL' })"
    $rs = foreach ($i in 'A', 'B') { LinesFrom $i $m0[$i] | ? { $_ -match 'room (tr\w+) (resync:|applied \(\d+ nodes, reason 2)' } | % { "$i $($Matches[1])" } }
    $crash = foreach ($i in 'A', 'B') { LinesFrom $i $m0[$i] | ? { $_ -cmatch 'ASSERT|CRASH' } }
    $out += "room resyncs: $(@($rs).Count) ($(($rs | Group-Object | % { "$($_.Name) x$($_.Count)" }) -join ', ')); crashes/asserts: $(@($crash).Count); $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s"
    $out
}
# The single-player reference for Test-Pin: one instance with no session (Start-I $I ''; Solo-NewGame $I), its player
# kept near the nearest live enemy of $Types for $Sec (HP floor, struggling or not), its grab episodes.
function Solo-Pin([string]$I = 'A', [string]$Code = 'tr09', [switch]$NoStruggle, [double]$Sec = 20, [int[]]$Types = @(), [double]$Near = 70,
                  [double]$VY = [double]::NaN, [double]$ReplaceSec = 6, [switch]$NoWarp) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $NoWarp) { Arm-Room $Code -On $I | Out-Null; Warp $I (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId; Wait-Log $I 'room=' 25 | Out-Null; Wait-Settled 8 @($I) | Out-Null }
    Invincible $I 0; Act4 $I CoopTest 17 900 999 $(if ($NoStruggle) { 0 } else { 1 }) | Out-Null; SetHp $I 999
    $place = {
        $p = (PlayersXZ $I).controlled
        $en = @(Ens $I | ? { $_.Hp -gt 0 -and ($Types.Count -eq 0 -or $Types -contains $_.Type) } | Sort-Object { ($_.X - $p.X) * ($_.X - $p.X) + ($_.Z - $p.Z) * ($_.Z - $p.Z) })
        if (-not $en) { return }
        $e = $en[0]; $dx = $p.X - $e.X; $dz = $p.Z - $e.Z; $l = [math]::Max(1, [math]::Sqrt($dx * $dx + $dz * $dz))
        Tp $I ($e.X + $dx / $l * $Near) $(if ([double]::IsNaN($VY)) { $e.Y } else { $VY }) ($e.Z + $dz / $l * $Near)
    }
    & $place; Mark $I
    $d = Join-Path $env:TEMP "re0-pin-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $rec = Start-Process -FilePath $Insp -ArgumentList '-p', $I, '-t', $Sec, 'sample', 'fight', 33 -RedirectStandardOutput "$d\solo-$I.txt" -NoNewWindow -PassThru
    $t = [Diagnostics.Stopwatch]::StartNew(); $last = 0
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        if ((PhaseNo $I) -ne 1) { Start-Sleep 1; break }
        if ($t.Elapsed.TotalSeconds - $last -ge $ReplaceSec) { if ("$(Think $I)" -notmatch '^\s*2\b') { & $place }; $last = $t.Elapsed.TotalSeconds }
        Start-Sleep 0.5
    }
    if (-not $rec.HasExited) { $rec.Kill() }
    $eps = @(Grab-Episodes "$d\solo-$I.txt" 'controlled')
    "Solo-Pin {0} {1} struggle {2}: {3:N0} s, {4} episode(s), game over {5}" -f $Code, $I, (-not $NoStruggle), $sw.Elapsed.TotalSeconds, $eps.Count, (LogCount $I 'game over requested')
    $eps | ft -AutoSize | Out-String -Width 200
}# Each enemy's stretches in routine $R sub $Sub in a `sample fight` / `sample enemies` recording (an attack or a grab), in s.
function Sub-Episodes([string]$File, [int]$R = 1, [int]$Sub = 13) {
    $open = @{}; $out = @()
    foreach ($l in Get-Content $File) {
        if ($l -notmatch '^(\d+) #\d+\s+type 0x([0-9A-F]+) .* routine (-?\d+)/(-?\d+)/(-?\d+) .* slot (-?\d+)') { continue }
        $t = [long]$Matches[1]; $s = [int]$Matches[6]; $in = [int]$Matches[3] -eq $R -and [int]$Matches[4] -eq $Sub
        if ($in -and -not $open.ContainsKey($s)) { $open[$s] = $t }
        elseif (-not $in -and $open.ContainsKey($s)) { $out += [pscustomobject]@{ Slot = $s; Type = $Matches[2]; Sec = [math]::Round(($t - $open[$s]) / 1000, 2) }; $open.Remove($s) }
    }
    $out
}
# ==== The Lurker (pl16 as pl1f, flag 241: behaviour 7, the one that always comes up on a first visit) =========
# Its AI is the 27-state machine at +0x6DC4 (0x454400): behaviour +0x6E24 per room and camera cut (0x451B80), a done
# mask +0x6E20, state 1 waits for a player within 100 of the behaviour's trigger point (+0x6AD0 + 16 b) with its
# story-flag gate (+0x6D24 + 4 b) open; state 7 swallows (sub 6 -> 7) a target in front of it, on its level and more
# than 310 away (0x455580 == 0xF), else lashes its tongue (sub 1).
function LurkerState([string]$I) {
    $e = Ens $I | ? Type -eq 0x30 | Select-Object -First 1; if (-not $e) { return $null }
    $v = @(& $Insp -p $I "i32 0x$($e.Unit)+0x6E24 ; u32 0x$($e.Unit)+0x6DC4 ; u32 0x$($e.Unit)+0x6E20 ; u32 0x$($e.Unit)+0x6E00" | % { [int64](("$_" -split '\s+')[0]) })
    [pscustomobject]@{ Slot = $e.Slot; R = $e.R; Sub = $e.Sub; Hp = $e.Hp; X = $e.X; Y = $e.Y; Z = $e.Z; Yaw = $e.Yaw; Unit = $e.Unit; Beh = $v[0]; State = $v[1]; Done = $v[2]; Target = $v[3] }
}
# Into pl16 as pl1f (flag 241) with $Owner first, the Lurker's done mask cleared on the owner (a first visit), $Victim to
# the trigger point (local (850, -200, 1400), on the catwalk); once it is up (state 6/7), $Victim backs off along the catwalk to local x $BackX,
# more than 310 from it (the catwalk is x 212..962 at z ~1400). Records both PCs' fight views for $Sec.
function Lurker-Swallow([string]$Victim = 'B', [string]$Owner = 'A', [double]$BackX = 420, [double]$Sec = 25, [switch]$NoWarp, [switch]$NoStruggle,
                        [double]$ShootAt = -1, [int]$Shots = 3, [int]$PerTick = 1) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $NoWarp) { foreach ($i in 'A', 'B') { Flag $i 241 1 }; Arm-Room pl16 | Out-Null; Warp-Both 163 $Owner | Out-Null }
    $far = if ($Victim -eq 'A') { 'B' } else { 'A' }
    Act4 $Victim CoopTest 17 900 999 $(if ($NoStruggle) { 0 } else { 1 }) | Out-Null; Act4 $far CoopTest 17 900 999 1 | Out-Null
    $l = LurkerState $Owner; if (-not $l) { return "no Lurker" }
    & $Insp -p $Owner --write write "0x$($l.Unit)+0x6E20" '00000000' | Out-Null; & $Insp -p $Owner --write write "0x$($l.Unit)+0x6DC4" '00000000' | Out-Null
    $o = @(& $Insp -p $Owner 'f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x20 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x24 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x28' | % { [double](("$_" -split '\s+')[0]) })
    $tx = @(& $Insp -p $Owner "f32 0x$($l.Unit)+0x6B40 ; f32 0x$($l.Unit)+0x6B44 ; f32 0x$($l.Unit)+0x6B48" | % { [double](("$_" -split '\s+')[0]) })
    MarkBoth
    $d = Join-Path $env:TEMP "re0-pin-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $recs = foreach ($i in 'A', 'B') { Start-Process -FilePath $Insp -ArgumentList '-p', $i, '-t', $Sec, 'sample', 'fight', 33 -RedirectStandardOutput "$d\$i.txt" -NoNewWindow -PassThru }
    Tp $Victim ($o[0] + $tx[0]) ($o[1] + $tx[1]) ($o[2] + $tx[2])
    $t = [Diagnostics.Stopwatch]::StartNew(); $moved = $false; $log = @(); $held = $null; $shot = 0
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        $l = LurkerState $Owner; if (-not $l) { break }
        $log += "{0,5:N1} s R{1}/{2} state {3} hp {4} ({5},{6},{7}) yaw {8}" -f $t.Elapsed.TotalSeconds, $l.R, $l.Sub, $l.State, $l.Hp, $l.X, $l.Y, $l.Z, $l.Yaw
        if (-not $moved -and $l.State -ge 6 -and $l.State -le 7) {
            Tp $Victim ($o[0] + $BackX) ($o[1] - 200) ($o[2] + 1400); $moved = $true; $log += "  victim backs off to local x $BackX" }
        # -ShootAt: $ShootAt s into the swallow (the victim in think 2/10), the other player shoots the frog $Shots times.
        if ($ShootAt -ge 0 -and $shot -lt $Shots) {
            if (-not $held -and "$(Think $Victim)" -match '^\s*2\s+10') { $held = $t.Elapsed.TotalSeconds; $log += "  victim swallowed at {0:N1} s" -f $held }
            if ($held -and $t.Elapsed.TotalSeconds - $held -ge $ShootAt) { for ($j = 0; $j -lt $PerTick -and $shot -lt $Shots; $j++) { Shoot $far $l.Slot; $shot++ }; $log += "  $far shoots it ({0:N1} s, hp {1})" -f $t.Elapsed.TotalSeconds, $l.Hp }
        }
        if ((PhaseNo $Victim) -ne 1) { break }
        Start-Sleep -Milliseconds 300
    }
    $recs | % { if (-not $_.HasExited) { $_.Kill() } }
    "Lurker-Swallow victim {0} owner {1}: {2:N0} s" -f $Victim, $Owner, $sw.Elapsed.TotalSeconds
    $log | Select-Object -Unique
    "victim's episodes:"; Grab-Episodes "$d\$Victim.txt" | ft -AutoSize | Out-String -Width 200
}

# ==== Boss takeover night (15 Dec 2026): every boss and enemy taken over mid-fight, hangs ========================
# The owner leaves mid-fight (walks out, its link cut, its game closed; the guest as owner too) and the other PC's
# takeover is checked: no crash, assert or hang, the enemy fights on, its player fields (re0-inspect `refs`) point at
# real units, the fight can be finished and its end trigger fires. Boss-Cycle <Boss> [-Swap] [-Grab] (a fresh pair, the
# fight, Walk / GuestQuit / Cut / Quit, finished on the guest), QL2-Cycle (pl18 has no doors: its reachable leaves
# only), Enemy-Case <code> <type> (walk and cut in an existing pair). $global:BossRoom: the room AiOwner looks in.
# Stack-Sample <I> <tid>: a hung game thread's EIP and the code addresses on its stack (no debugger needed; the log's
# second column is the game thread's id). Only processes under $CoopRoot.# Refs: each enemy's player-unit fields on $I (re0-inspect refs), parsed.
function Refs([string]$I) {
    Insp $I refs | % {
        if ($_ -match '^#(\d+) slot (-?\d+) type 0x([0-9A-F]+) hp (-?\d+) routine (-?\d+)/(-?\d+) unit 0x([0-9A-F]+): ?(.*)$') {
            [pscustomobject]@{ Slot = [int]$Matches[2]; Type = [Convert]::ToInt32($Matches[3], 16); Hp = [int]$Matches[4]; R = "$($Matches[5])/$($Matches[6])"; Unit = $Matches[7]; Refs = $Matches[8] }
        }
    }
}
function AiOwner { foreach ($i in 'A', 'B') { if ((Proc $i) -and ($null -eq $global:BossRoom -or (Room $i) -eq $global:BossRoom) -and ((& $Insp -p $i coop) -match 'AI:me')) { return $i } }; '-' }
# Waits (up to $Sec) until $I's enemy of $Type holds a player in a field other than its last attacker (+0x6860): mid-attack.
function Wait-Targeting([string]$I, [int]$Type, [double]$Sec = 15) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $Sec) { $r = Refs $I | ? Type -eq $Type | Select-Object -First 1; $f = @("$($r.Refs)" -split ' ' | ? { $_ -and $_ -notlike '+0x6860=*' }); if ($f) { return "targeting ($($f -join ' ')) after $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s" }; Start-Sleep -Milliseconds 100 }
    "not targeting in $Sec s"
}
# The stayer's fight after a takeover, for $Sec: samples (every 250 ms) of the boss's routine/sub, motion, HP, the
# player-unit fields (refs) and the stayer's player (hp, think, attacker). Returns a summary.
function Watch-Fight([string]$I, [int]$Type, [double]$Sec = 8) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $routines = @{}; $motions = @{}; $refsSeen = @{}; $hits = 0; $lastHp = $null; $dmg = 0
    $me = $null
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        if (-not (Proc $I)) { return "$I is gone" }
        $e = Ens $I | ? Type -eq $Type | Select-Object -First 1
        $r = Refs $I | ? Type -eq $Type | Select-Object -First 1
        if ($e) { $routines["$($e.R)/$($e.Sub)"] = 1; $motions[$e.Motion] = 1 }
        if ($r) { $refsSeen[$(if ($r.Refs) { $r.Refs } else { '(none)' })] = 1 }
        $fl = @(Insp $I fight | ? { $_ -match '^controlled' })
        if ($fl -and $fl[0] -match ' hp (-?\d+) .* attacker 0x([0-9A-F]+)') { $hp = [int]$Matches[1]; if ($null -ne $lastHp -and $hp -lt $lastHp) { $dmg++ }; $lastHp = $hp; if ($e -and $Matches[2] -eq $e.Unit) { $hits++ } }
        Start-Sleep -Milliseconds 250
    }
    "routines {0}; motions {1}; refs {2}; our hp dips {3}, samples attacked by it {4}" -f (($routines.Keys | Sort-Object) -join ','), $motions.Count, (($refsSeen.Keys) -join ' | '), $dmg, $hits
}
function Crashes { $c = foreach ($i in 'A', 'B') { if (Proc $i) { $n = LogCount $i 'CRASH|GAME ASSERT'; if ($n) { "${i}: " + ((LogAfter $i 'CRASH|GAME ASSERT' 2) -join ' / ') } } else { "${i}: gone" } }; if ($c) { $c -join ' || ' } else { 'none' } }
# The owner walks out (a warp to $OutRoom) mid-fight: the other one takes the boss over from the hand-off and fights
# on; then the owner comes back and takes it over again from the other's hand-off. One line per step.
function Test-Walk([int]$Type, [int]$OutRoom = 33, [double]$Sec = 8, [switch]$Grab) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = AiOwner; if ($o -eq '-') { return "Test-Walk: no owner" }; $s = Other $o
    $room = Room $o; MarkBoth
    "owner $o before: $(Watch-Fight $o $Type 2)"
    "owner ${o}: $(if ($Grab) { Wait-Grabbed $o $Type } else { Wait-Targeting $o $Type })"; Warp $o $OutRoom; $t = Wait-Log $s 'took over' 15
    "$s took over ($(if ($t) { $t -replace '.*took over ', '' } else { 'NO TAKEOVER' })): $(Watch-Fight $s $Type $Sec)"
    MarkBoth; Warp $o $room; $t = Wait-Log $o 'took over' 20; Wait-Settled 5 | Out-Null
    "$o back ($(if ($t) { $t -replace '.*took over ', '' } else { 'NO TAKEOVER' })): $(Watch-Fight $o $Type ($Sec / 2))"
    "Test-Walk 0x{0:X2}: {1:N1} s, crashes {2}" -f $Type, $sw.Elapsed.TotalSeconds, (Crashes)
}
# $Leaver's link cut (CoopTest 3) or its game closed (Quit) / killed / suspended mid-fight: the other one takes the boss
# over from its last batch and fights on. A cut / suspend is then ended and the reconnect checked.
function Test-Drop2([int]$Type, [ValidateSet('Quit', 'Kill', 'Suspend', 'Cut')][string]$How, [string]$Leaver = '', [double]$Sec = 8, [switch]$Grab) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = AiOwner; if (-not $Leaver) { $Leaver = $o }; $s = Other $Leaver
    MarkBoth
    "owner $o before: $(Watch-Fight $o $Type 2)"
    "owner ${o}: $(if ($Grab) { Wait-Grabbed $o $Type } else { Wait-Targeting $o $Type })"; Drop-I $Leaver $How; $t = Wait-Log $s 'took over' 20
    "$s after $Leaver $How ($(if ($t) { $t -replace '.*took over ', '' } else { 'NO TAKEOVER' })): $(Watch-Fight $s $Type $Sec)"
    if ($How -eq 'Cut') { "$Leaver alone: $(Watch-Fight $Leaver $Type 3)"; End-Cut $Leaver; "rejoined in $(Wait-Rejoined 60) s"; "owner after: $(AiOwner): $(Watch-Fight (AiOwner) $Type 4)" }
    if ($How -eq 'Suspend') { Resume-I $Leaver; "rejoined in $(Wait-Rejoined 60) s"; "owner after: $(AiOwner): $(Watch-Fight (AiOwner) $Type 4)" }
    "Test-Drop2 0x{0:X2} {1} {2}: {3:N1} s, crashes {4}" -f $Type, $Leaver, $How, $sw.Elapsed.TotalSeconds, (Crashes)
}
# The fight finished on $I (it runs the AI): the boss at HP 1 there, one shot from $I. Then events skipped. Returns
# the boss's state on $I and the log's event lines.
function Finish-Boss([string]$I, [int]$Type, [int]$Hp = 1, [double]$Sec = 6) {
    MarkBoth; $e = Ens $I | ? { $_.Type -eq $Type -and $_.Hp -gt 0 } | Select-Object -First 1
    if (-not $e) { return "Finish-Boss: no live 0x$('{0:X2}' -f $Type) on $I" }
    & $Insp -p $I --write write "0x$($e.Unit)+0x1030" (([BitConverter]::GetBytes([int32]$Hp) | % { $_.ToString('X2') }) -join '') | Out-Null
    for ($k = 0; $k -lt 6; $k++) { Shoot $I $e.Slot; Start-Sleep 0.5; $x = Ens $I | ? Slot -eq $e.Slot; if (-not $x -or $x.Hp -le 0) { break } }
    $t = [Diagnostics.Stopwatch]::StartNew(); $evs = @{}
    while ($t.Elapsed.TotalSeconds -lt $Sec) { foreach ($i in 'A', 'B') { if (Proc $i) { $ev = EventOf $i; if ($ev.InEvent) { $evs["$i $($ev.Key)"] = 1 } } }; try { Skip-Event | Out-Null } catch {}; Start-Sleep 0.4 }
    $x = Ens $I | ? Slot -eq $e.Slot
    "Finish-Boss 0x{0:X2} on {1}: hp {2} routine {3}/{4}; events seen: {5}; log: {6}" -f $Type, $I, $x.Hp, $x.R, $x.Sub, (($evs.Keys) -join ', '), ((@('A', 'B') | ? { Proc $_ } | % { $j = $_; LogAfter $j 'story: (event|Demo|Movie)|reports slot \d+ dead' 3 | % { "${j}: " + ($_ -replace '^\[[^\]]*\]\s*coop: ', '') } }) -join ' / ')
}
# The guest owns the fight (the host walked out), then the guest leaves ($How: Quit or Cut); the host comes back into
# the room alone and fights on; then the guest rejoins (Quit) or reconnects (Cut).
function Test-GuestOwnerLeaves([int]$Type, [ValidateSet('Quit', 'Cut')][string]$How = 'Quit', [int]$OutRoom = 33, [double]$Sec = 6) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $room = Room A; MarkBoth
    Warp A $OutRoom; $t = Wait-Log B 'took over' 15; Wait-Settled 5 @('A') | Out-Null
    "B owns ($(if ($t) { $t -replace '.*took over ', '' } else { 'NO TAKEOVER' })): $(Watch-Fight B $Type 3)"
    "B: $(Wait-Targeting B $Type)"; MarkBoth; Drop-I B $How; Wait-NetDown A 14 | Out-Null
    Warp A $room; Wait-Log A 'room=' 20 | Out-Null; Wait-Settled 8 @('A') | Out-Null
    "A back alone after B $How ($((LogAfter A 'took over|enemy: .*(slot|Queen)' 2) -join ' / ')): $(Watch-Fight A $Type $Sec)"
    if ($How -eq 'Quit') { if (Proc B) { $null = (Proc B).WaitForExit(15000) }; "rejoin $(Rejoin-BLan $OutRoom 60) s"; try { Invincible B 1 } catch {}; Hp-Floor; Wait-Settled 5 | Out-Null }
    else { End-Cut B; "reconnect $(Wait-Rejoined 60) s" }
    if ((Room B) -ne $room) { Mark B; Warp B $room; Wait-Log B 'room=' 20 | Out-Null; Wait-Settled 8 | Out-Null }
    "after: owner $(AiOwner): $(Watch-Fight (AiOwner) $Type 4)"
    "Test-GuestOwnerLeaves 0x{0:X2} {1}: {2:N1} s, crashes {3}" -f $Type, $How, $sw.Elapsed.TotalSeconds, (Crashes)
}
$global:BossTypes = @{ Stinger = 0x31; GiantBat = 0x3C; ProtoTyrant2 = 0x38; QueenLeech1 = 0x46; QueenLeech2 = 0x47; Centurion = 0x3A }
function Boss-Cycle([string]$Boss, [switch]$Swap, [switch]$NoFresh, [string[]]$Steps = @('Walk', 'GuestQuit', 'Cut', 'Quit'), [switch]$Grab) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $type = $global:BossTypes[$Boss]
    if (-not $NoFresh) { Fresh-Pair -Swap:$Swap | Select-Object -Last 1 }
    $global:BossRoom = $null; $slot = Start-BossFight $Boss; $global:BossRoom = Room A; "slot $slot room $global:BossRoom"
    foreach ($st in $Steps) {
        "== $st"
        switch ($st) {
            'Walk' { Test-Walk $type -Grab:$Grab }
            'GuestQuit' { Test-GuestOwnerLeaves $type Quit }
            'GuestCut' { Test-GuestOwnerLeaves $type Cut }
            'Cut' { Test-Drop2 $type Cut -Grab:$Grab }
            'Quit' { Test-Drop2 $type Quit -Grab:$Grab; Finish-Boss B $type }
        }
    }
    "Boss-Cycle {0}{1}: {2:N1} s" -f $Boss, $(if ($Swap) { ' (swapped)' } else { '' }), $sw.Elapsed.TotalSeconds
}
# Waits (up to $Sec) until a player on $I is held by $I's enemy of $Type (the player's attacker +0x68FC is the boss and
# its think state is 2, a damage / grab state): the moment to leave in the middle of a grab or a carry.
function Wait-Grabbed([string]$I, [int]$Type, [double]$Sec = 30) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        $e = Ens $I | ? Type -eq $Type | Select-Object -First 1
        if ($e) { foreach ($l in Insp $I fight) { if ($l -match '^(controlled|partner)\s+(\S+) .* think (\d+)/(\d+)/\S+ .* grab (\d+) .* attacker 0x([0-9A-F]+)' -and $Matches[6] -eq $e.Unit -and $Matches[3] -eq '2') { return "$($Matches[1]) $($Matches[2]) held (think 2/$($Matches[4]) grab $($Matches[5]), boss r$($e.R)/$($e.Sub)) after $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s" } } }
        Start-Sleep -Milliseconds 100
    }
    "no grab in $Sec s"
}
# Queen Leech 2 with the reachable leaves only (pl18 has no doors): the guest alone in pl18 (it owns the leech) quits,
# the host comes in alone, the guest rejoins into pl18; then the host's link cut and the host quitting.
function QL2-Cycle([switch]$Swap) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $type = 0x47; $global:BossRoom = 165
    Fresh-Pair -Swap:$Swap | Select-Object -Last 1
    MarkBoth; Warp B 165; $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d -and -not ((Room B) -eq 165 -and (PhaseNo B) -eq 1 -and -not (EventOf B).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 250 }
    "B alone in pl18 (owner $(AiOwner)): $(Watch-Fight B $type 3)"
    "B: $(Wait-Targeting B $type)"; MarkBoth; Drop-I B Quit; Wait-NetDown A 14 | Out-Null
    Warp A 165; $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d -and -not ((Room A) -eq 165 -and (PhaseNo A) -eq 1 -and -not (EventOf A).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 250 }
    "A alone after B quit: $(Watch-Fight A $type 6); events: $((LogAfter A 'story: (Demo|Movie) \d+' 3 | % { $_ -replace '^\[[^\]]*\]\s*coop: ', '' }) -join ' / ')"
    if (Proc B) { $null = (Proc B).WaitForExit(15000) }; "rejoin $(Rejoin-BLan 165 60) s"; try { Invincible B 1 } catch {}; Hp-Floor; Wait-Settled 5 | Out-Null
    "B rejoined in $(Room B); held on B: $((LogAfter B 'AI is held' 1) -join '')"; if ((Room B) -ne 165) { Mark B; Warp B 165; $d = (Get-Date).AddSeconds(30); while ((Get-Date) -lt $d -and -not ((Room B) -eq 165 -and (PhaseNo B) -eq 1 -and -not (EventOf B).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 250 } }
    "after rejoin: owner $(AiOwner): $(Watch-Fight (AiOwner) $type 4); B: $(Watch-Fight B $type 3)"
    "== Cut"; Test-Drop2 $type Cut
    "== Quit"; Test-Drop2 $type Quit; Finish-Boss B $type 8
    "QL2-Cycle: {0:N1} s, flag 377 on B: {1}, crashes {2}" -f $sw.Elapsed.TotalSeconds, "$(Insp B 'flags 377')", (Crashes)
}
# One enemy type in its room: armed, both warped in (A first, so A owns), both put ~150 units from the first live one,
# then the owner walks out mid-attack (and back), then the owner's link cut. One block of lines per case.
function Enemy-Case([string]$Code, [int]$Type, [switch]$Grab, [double]$Sec = 6, [string[]]$Steps = @('Walk', 'Cut')) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    Arm-Room $Code -Types $Type | Out-Null
    if ((Room A) -eq $id -or (Room B) -eq $id) { Warp-Both 36 | Out-Null }
    Warp-Both $id | Out-Null; Skip-All 10 1 | Out-Null; $global:BossRoom = Room A; Hp-Floor
    $e = Ens A | ? { $_.Type -eq $Type -and $_.Hp -gt 0 } | Select-Object -First 1
    if (-not $e) { return "Enemy-Case ${Code}: no live 0x$('{0:X2}' -f $Type) on A" }
    Set-Pos A ($e.X + 150) $e.Y $e.Z; Set-Pos B ($e.X - 150) $e.Y $e.Z; Start-Sleep 1.5
    "== $Code 0x$('{0:X2}' -f $Type) slot $($e.Slot): owner $(AiOwner): $(Watch-Fight A $Type 3)"
    foreach ($st in $Steps) {
        switch ($st) {
            'Walk' { Test-Walk $Type -Sec $Sec -Grab:$Grab }
            'Retarget' { Retarget-Walk $Type -Sec $Sec }
            'Cut' { $e = Ens A | ? { $_.Type -eq $Type -and $_.Hp -gt 0 } | Select-Object -First 1; if ($e) { Set-Pos A ($e.X + 150) $e.Y $e.Z; Set-Pos B ($e.X - 150) $e.Y $e.Z; Start-Sleep 1 }; Test-Drop2 $Type Cut -Sec $Sec -Grab:$Grab }
        }
    }
    "Enemy-Case {0} 0x{1:X2}: {2:N1} s" -f $Code, $Type, $sw.Elapsed.TotalSeconds
}
# Samples a 32-bit thread's EIP and the code addresses on its stack (Wow64GetThreadContext). Only for F:\re0-coop processes.
if (-not ('Stk.T' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Collections.Generic;
namespace Stk {
public static class T {
    [DllImport("kernel32.dll")] static extern IntPtr OpenThread(int access, bool inherit, int id);
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(int access, bool inherit, int id);
    [DllImport("kernel32.dll")] static extern int SuspendThread(IntPtr h);
    [DllImport("kernel32.dll")] static extern int ResumeThread(IntPtr h);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern bool Wow64GetThreadContext(IntPtr h, byte[] ctx);
    [DllImport("kernel32.dll")] static extern bool ReadProcessMemory(IntPtr p, IntPtr a, byte[] b, int n, out IntPtr r);
    // WOW64_CONTEXT: ContextFlags at 0, Esp at 0xC4, Eip at 0xB8, Ebp at 0xB4; size 0x2CC.
    public static string Sample(int pid, int tid, int words) {
        IntPtr th = OpenThread(0x0002 | 0x0008 | 0x0040, false, tid); // suspend/resume, get context, query
        IntPtr ph = OpenProcess(0x0010 | 0x0400, false, pid);
        if (th == IntPtr.Zero || ph == IntPtr.Zero) return "open failed";
        var ctx = new byte[0x2CC]; BitConverter.GetBytes(0x10007).CopyTo(ctx, 0); // CONTEXT_i386 | CONTROL | INTEGER | SEGMENTS
        SuspendThread(th);
        bool ok = Wow64GetThreadContext(th, ctx);
        uint eip = BitConverter.ToUInt32(ctx, 0xB8), esp = BitConverter.ToUInt32(ctx, 0xC4), ebp = BitConverter.ToUInt32(ctx, 0xB4);
        var stack = new byte[words * 4]; IntPtr rd;
        bool sok = ReadProcessMemory(ph, new IntPtr(esp), stack, stack.Length, out rd);
        ResumeThread(th); CloseHandle(th); CloseHandle(ph);
        if (!ok) return "context failed";
        var sb = new System.Text.StringBuilder();
        sb.AppendFormat("eip {0:X8} esp {1:X8} ebp {2:X8} | ", eip, esp, ebp);
        if (sok) for (int i = 0; i < words; i++) { uint v = BitConverter.ToUInt32(stack, i * 4); if (v >= 0x401000 && v < 0xC00000) sb.AppendFormat("{0:X} ", v); else if (v >= 0x10000000 && v < 0x10400000) sb.AppendFormat("L{0:X} ", v); }
        return sb.ToString();
    }
}}
'@
}
function Stack-Sample([string]$I, [int]$Tid, [int]$N = 5, [int]$Words = 256) {
    $p = Proc $I; if (-not $p -or $p.Path -notlike "$CoopRoot\*") { throw 'refusing' }
    for ($k = 0; $k -lt $N; $k++) { [Stk.T]::Sample($p.Id, $Tid, $Words); Start-Sleep -Milliseconds 200 }
}

# ==== Spectator night (16 Dec 2026): the spectator's freeze, its keys, the switch-character button's watch =====
# Reads (re0-inspect): the controlled unit (or the partner with -Partner) and sGameUnit's chara line 9: Hold = its no-move
# bit (0x2 at [0xE2D434]+0x100: a spectator's hold or a pause mode), Stop = the pause modes stop it (+0x33D8D4 bit 9).
function CtlUnit([string]$I, [switch]$Partner) {
    $u = if ($Partner) { '[[0xDCBF3C]+0x3C]' } else { '[[0xDCBF3C]+0x2C]' }
    $o = & $Insp -p $I "u16 $u+0x4A4 ; f32 $u+0x4EC ; u32 [0xE2D434]+0x100 ; u32 [0xE2D434]+0x33D8D4 ; f32 $u+0x40 ; f32 $u+0x48"
    $n = { param($l) [int64](($l -replace ' .*', '')) }
    [pscustomobject]@{ Mot = ('0x{0:X4}' -f (& $n $o[0])); Frame = [double]$o[1]; Hold = ((& $n $o[2]) -band 2) -ne 0; Stop = ((& $n $o[3]) -shr 9 -band 1) -eq 1; X = [int][double]$o[4]; Z = [int][double]$o[5] }
}
# The unit holds its pose: the same motion, frame and place over $Ms (a walk cycle on the spot changes the frame).
function Still([string]$I, [switch]$Partner, [int]$Ms = 600) { $a = CtlUnit $I -Partner:$Partner; Start-Sleep -Milliseconds $Ms; $b = CtlUnit $I -Partner:$Partner; $a.Mot -eq $b.Mot -and $a.Frame -eq $b.Frame -and $a.X -eq $b.X -and $a.Z -eq $b.Z }
function Cut([string]$I) { [int](& $Insp -p $I 'i32 [[0xDCBF40]+0x20]+0x10') }                        # the current scene's camera cut
function CamTarget([string]$I) { [int]((& $Insp -p $I 'u32 [0xDCBE9C]+0x58') -replace ' .*', '') }   # 0 controlled, 1 partner, 2 script
function PauseMenu([string]$I) { [int]((& $Insp -p $I 'u32 [0xDCBEA8]+0x24') -replace ' .*', '') }   # sGamePause state, 0 closed
function PadStart([string]$I) { Bot $I; Send-Re0Input -PadButtons 0x10 -UsePad -TtlFrames 8 | Out-Null; Start-Sleep -Milliseconds 800 }
function StatusOfLine([string]$I) { $c = & $Insp -p $I coop; if ("$c" -match 'status "([^"]*)"') { $Matches[1] } else { '' } }
# Back to the main phase: the story's Esc injection (CoopTest 6, forced), as often as needed.
function Close-ToMain([string]$I, [int]$Tries = 6) { for ($n = 0; $n -lt $Tries -and (PhaseNo $I) -ne 1; $n++) { CoopSkip $I 1; Start-Sleep -Milliseconds 800 }; (PhaseNo $I) -eq 1 }

# The player ($P) walks and stops its characters (inventory C, map Q, pause menu: pad Start); the spectator ($S) must hold its
# view (the watched character's pose) until the player plays again. One row per case; times from the menu key.
function Test-SpectatorFreeze([string]$P = 'A', [string]$S = 'B') {
    $rows = @()
    foreach ($case in 'inventory', 'map', 'pause') {
        $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $S
        Bot $P; Send-Re0Input -Keys W -TtlFrames 120 | Out-Null; Start-Sleep -Milliseconds 600
        switch ($case) { 'inventory' { K C 4 $P } 'map' { K Q 4 $P } 'pause' { PadStart $P } }
        $still = Still $S; $u = CtlUnit $S; $ph = Phase $P
        switch ($case) { 'pause' { PadStart $P } default { K C 4 $P; Close-ToMain $P | Out-Null } }
        Start-Sleep -Milliseconds 600; $moves = -not (Still $S -Ms 300)
        $rows += [pscustomobject]@{ Case = $case; Player = ($ph -replace '.*(phase \d+ \S+).*pause (0x[0-9A-F]+).*', '$1 pause $2'); SpectatorStill = $still; Hold = $u.Hold; AnimatesAfter = $moves; Log = "$(Wait-Log $S 'coop: spectate: the other' 0.1)" -replace '.*coop: spectate: ', ''; Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
    }
    $rows
}
# The spectator's keys: C, Q and F must open nothing (phase 1), pad Start opens and closes the pause menu.
function Test-SpectatorKeys([string]$S = 'B') {
    Mark $S; $r = [ordered]@{}
    foreach ($k in 'C', 'Q', 'F') { K $k 6 $S; Start-Sleep -Milliseconds 300; $r[$k] = PhaseNo $S }
    PadStart $S; $r['StartOpens'] = PauseMenu $S; PadStart $S; $r['StartCloses'] = (PauseMenu $S) -eq 0
    $r['HeldBack'] = @(LinesFrom $S $global:M14Marks[$S] | Select-String 'coop: input: ').Count
    [pscustomobject]$r
}
# The switch-character button (V) on $W while both play in one room: the camera follows $O's character through its cuts, $W's
# character doesn't move, V again gives it back. $Zones: positions in $O's room with different cuts (tr21's by default).
function Test-Watch([string]$W = 'B', [string]$O = 'A', $Zones = @(@(7739, 250, 130), @(7221, 250, 161), @(6683, 250, 11))) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $W; $r = [ordered]@{}
    K V 4 $W; $r['Target'] = CamTarget $W; $r['Status'] = StatusOfLine $W
    $cuts = foreach ($z in $Zones) { Tp $O $z[0] $z[1] $z[2]; Start-Sleep -Milliseconds 900; "$(Cut $O)/$(Cut $W)" }
    $r['Cuts (other/watcher)'] = $cuts -join ' '
    $a = CtlUnit $W; Hold W 600 $W; K C 4 $W; $b = CtlUnit $W
    $r['OwnMoved'] = [math]::Abs($a.X - $b.X) + [math]::Abs($a.Z - $b.Z); $r['PhaseAfterC'] = PhaseNo $W
    K V 4 $W; $r['TargetAfter'] = CamTarget $W; $r['Sec'] = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# ==== Doors and room objects (16 Dec 2026): tr15's sliding door, the power's live variant ==================================
# tr08's powered sliding door (tr15 with flag 92, tr22 with flag 64): object 112/37, the arrange slot 1006 (z 189 shut,
# 89 open). T9 (somebody in zone 7) starts it, T17 (somebody in zone 8) opens it a step a frame, T10 (nobody in zone 7)
# closes it a step a frame; flags 103/104 are its state, per PC. Each PC runs them for both characters.
function DoorZ([string]$I, [int]$Slot = 1006) { $l = Insp $I enemies | ? { $_ -match "slot $Slot\b" }; if ($l -match 'pos \(([-\d]+),([-\d]+),([-\d]+)\)') { [int]$Matches[3] } else { $null } }
$global:Tr15Zone7 = @{ X = 6541; Z = 150 }   # in zone 7 (and 8), in front of the door
$global:Tr15Away = @{ A = @{ X = 6245; Z = 91 }; B = @{ X = 6293; Z = 62 } } # the room's west end, out of both zones
# Both in tr15 (flag 92: power on), settled, away from the door: ~6 s.
function Setup-Tr15 {
    Flag A 92 1; Start-Sleep -Milliseconds 300
    foreach ($i in 'A', 'B') { if ((Room $i) -ne 21) { Warp $i 8 3; Wait-RoomIn $i 21 20 | Out-Null } }
    Wait-Settled 5 | Out-Null
    foreach ($i in 'A', 'B') { Tp $i $Tr15Away[$i].X 0 $Tr15Away[$i].Z 90 }
    Start-Sleep -Milliseconds 1500
}
# Samples the door on both PCs for $Sec after $Action; returns the samples and the times both opened / shut.
function Watch-Door([scriptblock]$Action, [double]$Sec = 2.5, [int]$OpenZ = 100, [int]$ShutZ = 180) {
    $t = [Diagnostics.Stopwatch]::StartNew(); & $Action
    $s = @(); $open = @{}; $shut = @{}
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        $za = DoorZ A; $zb = DoorZ B; $now = $t.Elapsed.TotalSeconds
        $s += '{0:N1}s A {1} B {2}' -f $now, $za, $zb
        foreach ($p in @(@('A', $za), @('B', $zb))) {
            if ($p[1] -ne $null -and $p[1] -le $OpenZ -and -not $open[$p[0]]) { $open[$p[0]] = $now }
            if ($p[1] -ne $null -and $p[1] -ge $ShutZ -and -not $shut[$p[0]]) { $shut[$p[0]] = $now }
        }
    }
    [pscustomobject]@{ Samples = $s; OpenA = $open.A; OpenB = $open.B; ShutA = $shut.A; ShutB = $shut.B; EndA = (DoorZ A); EndB = (DoorZ B) }
}
# The cases: each player walks up alone (the other in the room, away), both, then away again; then the guest alone in
# the room (the host out in tr07). Pass: the door opens (z <= 100) and shuts (z >= 180) on both PCs that have the room.
function Test-SlidingDoor {
    $res = @()
    $go = { param($w) foreach ($i in $w) { Tp $i $Tr15Zone7.X 0 $Tr15Zone7.Z 90 } }
    $back = { param($w) foreach ($i in $w) { Tp $i $Tr15Away[$i].X 0 $Tr15Away[$i].Z 90 } }
    foreach ($case in @(@('B'), @('A'), @('A', 'B'))) {
        $o = Watch-Door { & $go $case } 4.0 # 2.5 s missed a door still opening at ~5 fps (ted-inspiron)
        $c = Watch-Door { & $back $case } 3.0
        $ok = $o.EndA -le 100 -and $o.EndB -le 100 -and $c.EndA -ge 180 -and $c.EndB -ge 180
        $res += [pscustomobject]@{ Case = "together, $($case -join '+') walks up"; Open = "A $($o.OpenA) B $($o.OpenB) (end $($o.EndA)/$($o.EndB))"; Shut = "A $($c.ShutA) B $($c.ShutB) (end $($c.EndA)/$($c.EndB))"; Pass = $ok }
    }
    # Apart: the host leaves through the west door's room (a warp to tr07), the guest uses the door alone.
    Warp A 7 0; Wait-RoomIn A 7, 31 20 | Out-Null; Wait-Settled 5 | Out-Null
    $o = Watch-Door { & $go @('B') } 2.5; $c = Watch-Door { & $back @('B') } 3.0
    $res += [pscustomobject]@{ Case = 'apart, B alone in tr15'; Open = "B $($o.OpenB) (end $($o.EndB))"; Shut = "B $($c.ShutB) (end $($c.EndB))"; Pass = ($o.EndB -le 100 -and $c.EndB -ge 180) }
    Warp A 8 3; Wait-RoomIn A 21 20 | Out-Null; Wait-Settled 5 | Out-Null; & $back @('A')
    $res
}
# The power from the roof (bug 3): flag 92 clear, the guest in the kitchen (tr22), the host on the roof (tr11); the host
# sets 92 (as tr11 T3 does). Pass: the guest's kitchen becomes tr15 in place (no door) and its door works.
function Test-LivePower([string]$Kitchen = 'B', [string]$Roof = 'A') {
    $t = [Diagnostics.Stopwatch]::StartNew()
    # Out of the kitchen first: a warp into the loaded room is refused (with 92 set the kitchen is tr15).
    Warp $Roof 17 0; Wait-RoomIn $Roof 17 20 | Out-Null; Warp $Kitchen 7 0; Wait-RoomIn $Kitchen 7, 31 20 | Out-Null
    Flag $Roof 92 0; Start-Sleep -Milliseconds 300
    Warp $Kitchen 8 3; Wait-RoomIn $Kitchen 34 20 | Out-Null; Wait-Settled 5 | Out-Null
    $before = Room $Kitchen; MarkBoth
    $t2 = [Diagnostics.Stopwatch]::StartNew(); Flag $Roof 92 1
    $swapped = $null; while ($t2.Elapsed.TotalSeconds -lt 10) { if ((Room $Kitchen) -eq 21 -and (PhaseNo $Kitchen) -eq 1) { $swapped = $t2.Elapsed.TotalSeconds; break }; Start-Sleep -Milliseconds 100 }
    Wait-Settled 5 | Out-Null
    Tp $Kitchen $Tr15Zone7.X 0 $Tr15Zone7.Z 90; Start-Sleep -Milliseconds 1500; $z = DoorZ $Kitchen
    Tp $Kitchen $Tr15Away[$Kitchen].X 0 $Tr15Away[$Kitchen].Z 90
    [pscustomobject]@{ Kitchen = $Kitchen; Before = $before; After = (Room $Kitchen); SwapSec = $swapped; DoorZ = $z; Pass = ($swapped -ne $null -and $z -le 100); Log = @(LogSince $Kitchen | ? { $_ -match 'variant|CheckBgChange|room load' }); Sec = [math]::Round($t.Elapsed.TotalSeconds, 1) }
}

# ==== Doors together (16 Dec 2026): the spectator follows at the other player's door start; the puppet fades ===========
# Polls both PCs' room phase (Insp, ~70 ms a sample) from $Action on: when each leaves phase 1 (its door or warp starts).
function DoorStarts([scriptblock]$Action, [double]$Sec = 6) {
    $t = [Diagnostics.Stopwatch]::StartNew(); & $Action; $left = @{}
    while ($t.Elapsed.TotalSeconds -lt $Sec -and -not ($left.A -and $left.B)) { foreach ($i in 'A', 'B') { if (-not $left[$i] -and (PhaseNo $i) -ne 1) { $left[$i] = $t.Elapsed.TotalSeconds } } }
    [pscustomobject]@{ A = $left.A; B = $left.B; Skew = if ($left.A -and $left.B) { [math]::Round($left.B - $left.A, 2) } else { $null } }
}
# Before the join (B spectates Rebecca): A takes the tr07 west door (tr06, model 117; Movie 2 seen, flag 73) in door skip
# $Mode on both. Pass: B's transition starts within 0.5 s of A's (it was 1.7-2.2 s after). Both back in tr07 after.
function Test-SpectatorFollow([ValidateSet('always', 'off')][string]$Mode = 'always') {
    foreach ($i in 'A', 'B') { Set-DoorSkip $i $Mode }
    Flag A 73 1; Tp A 4700 0 175 -90; Start-Sleep -Milliseconds 800; MarkBoth
    $r = DoorStarts { Bot A; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null } 8
    Wait-RoomIn A 6, 30 30 | Out-Null; Wait-RoomIn B 6, 30 30 | Out-Null; Wait-Settled 8 | Out-Null
    $log = @(LogSince B | ? { $_ -match "spectating: (the other player's door|following)|door: tr" })
    $res = [pscustomobject]@{ Mode = $Mode; AStart = $r.A; BStart = $r.B; Skew = $r.Skew; RoomA = (Room A); RoomB = (Room B); Pass = ($r.Skew -ne $null -and [math]::Abs($r.Skew) -le 0.5 -and (Room B) -eq (Room A)); Log = $log }
    Warp A 7 0; Wait-RoomIn A 7, 31 20 | Out-Null; Wait-RoomIn B 7, 31 20 | Out-Null; Wait-Settled 8 | Out-Null
    $res
}
# The other player's puppet as $I sees it: alpha (uBaseModel +0x158) and drawn (no hide bit but bit 0 in uGameModel +0xFC8,
# setModelVisible 0x6534F0).
function PuppetAlpha([string]$I) { $l = @(& $Insp -p $I 'f32 partner+0x158 ; u32 partner+0xFC8'); $a = if ("$($l[0])" -match '^\s*(-?[\d.]+)') { [double]$Matches[1] } else { $null }; $h = if ("$($l[1])" -match '^(\d+)') { [uint32]$Matches[1] } else { 0 }; [pscustomobject]@{ Alpha = $a; Drawn = (($h -band 0xFFFFFFFE) -eq 0) } }
# Starts re0-inspect's watch of the puppet's alpha on $I in the background (every 15 ms, for $Sec s): Stop-AlphaWatch
# returns its changes ("  0.250  0.48"). Returns once the first sample is written.
# -Expr: another alpha, e.g. '[partner+0x6A44]+0x158' (the puppet's attached head model, uPlayerBase +0x6A44).
function Start-AlphaWatch([string]$I, [double]$Sec = 6, [string]$Expr = 'partner+0x158', [string]$Tag = '') {
    $f = [IO.Path]::Combine($env:TEMP, "re0-alpha-$I-$PID$Tag.txt")
    $p = Start-Process -FilePath $Insp -ArgumentList '-p', $I, '-t', "$Sec", 'watch', $Expr, '15', 'f32' -RedirectStandardOutput $f -NoNewWindow -PassThru
    $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and -not ((Test-Path $f) -and (Get-Item $f).Length -gt 0)) { Start-Sleep -Milliseconds 20 }
    [pscustomobject]@{ Proc = $p; File = $f }
}
function Stop-AlphaWatch($W) { $W.Proc.WaitForExit(); $l = @(Get-Content $W.File); Remove-Item $W.File -ErrorAction SilentlyContinue; $l | % { $_.Trim() } }
# After the join, both in tr1f: $Mover goes through the west door (fade out on $Watcher's screen), then warps back (fade in).
# The alpha as $Watcher's PC writes it, from an in-process watch (the ramps take 0.5 s).
function Test-PuppetFade([string]$Mover = 'A', [string]$Watcher = 'B', [ValidateSet('always', 'off')][string]$Mode = 'always') {
    foreach ($i in 'A', 'B') { Set-DoorSkip $i $Mode; Invincible $i 1 }
    if ((Room A) -in 7, 31) { Clear-Enemies }
    Flag A 73 1; Tp $Watcher 4900 0 175 -90; Tp $Mover 4700 0 175 -90; Start-Sleep -Milliseconds 1500; MarkBoth
    # The head (the attached model, uPlayerBase +0x6A44) watched beside the body: it must ramp with it (16 Dec 2026: it
    # stayed opaque until the puppet was parked).
    $head = '[partner+0x6A44]+0x158'
    $w = Start-AlphaWatch $Watcher 5; $wh = Start-AlphaWatch $Watcher 5 $head 'h'; Bot $Mover; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    $out = Stop-AlphaWatch $w; $outHead = Stop-AlphaWatch $wh
    Wait-RoomIn $Mover 6, 30 30 | Out-Null; Wait-Settled 8 | Out-Null; Start-Sleep -Milliseconds 1200
    $w = Start-AlphaWatch $Watcher 6; $wh = Start-AlphaWatch $Watcher 6 $head 'h'; Warp $Mover 7 0
    $in = Stop-AlphaWatch $w; $inHead = Stop-AlphaWatch $wh
    Wait-Settled 8 | Out-Null
    $fadeLog = @(LogSince $Watcher | ? { $_ -match 'puppet (fades|parked|shown)' })
    $ramp = { param($l) @($l | ? { $_ -match '\s(0\.\d+)$' }).Count }
    [pscustomobject]@{ Mode = $Mode; Mover = $Mover; Out = $out; In = $in; OutSteps = (& $ramp $out); InSteps = (& $ramp $in)
        OutHead = $outHead; InHead = $inHead; OutHeadSteps = (& $ramp $outHead); InHeadSteps = (& $ramp $inHead); Log = $fadeLog }
}
# Both playing, both in tr1f at the west door (tr06): $Lead presses, the other $LagMs later ('both': A, then B at once).
# Each PC runs its own door; Skew is B's start minus A's (polling ~70 ms a sample). Both back in tr1f after.
function Test-DoorTogether([ValidateSet('A', 'B', 'both')][string]$Lead = 'both', [int]$LagMs = 300, [ValidateSet('always', 'off')][string]$Mode = 'always') {
    foreach ($i in 'A', 'B') { Set-DoorSkip $i $Mode; Invincible $i 1 }
    Flag A 73 1; Tp A 4700 0 175 -90; Tp B 4700 0 215 -90; Start-Sleep -Milliseconds 800
    foreach ($i in 'A', 'B') { Use-Re0Instance -Instance $i; Connect-Re0Bot | Out-Null }
    $first = if ($Lead -eq 'B') { 'B' } else { 'A' }; $second = Other $first; $lag = if ($Lead -eq 'both') { 0 } else { $LagMs }
    $r = DoorStarts { Bot $first; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; if ($lag) { Start-Sleep -Milliseconds $lag }; Bot $second; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null } 8
    Wait-RoomIn A 6, 30 30 | Out-Null; Wait-RoomIn B 6, 30 30 | Out-Null; Wait-Settled 8 | Out-Null
    $res = [pscustomobject]@{ Mode = $Mode; Lead = $Lead; LagMs = $lag; AStart = $r.A; BStart = $r.B; Skew = $r.Skew; RoomA = (Room A); RoomB = (Room B) }
    Warp-Both 7 'A' | Out-Null; Wait-Settled 8 | Out-Null
    $res
}
# ==== Test session fixes (16 Dec 2026): Billy before the join, lone cutscenes, scripted entrances ===========
# Both PCs' enemies view every 33 ms (wall clock in ms) in the background for $Sec, into $Dir\A.txt / B.txt.
function Start-Samplers([double]$Sec, [string]$Dir) {
    New-Item -ItemType Directory -Force $Dir | Out-Null
    foreach ($i in 'A', 'B') { Start-Process -FilePath $Insp -ArgumentList @('-p', $i, '-t', "$Sec", 'sample', 'enemies', '33') -RedirectStandardOutput "$Dir\$i.txt" -WindowStyle Hidden }
}
function Read-AllSamples([string]$File) {
    Get-Content $File | % {
        if ($_ -match '^(\d+) #(\d+)\s+type 0x([0-9A-F]+) room (\S+)\s+routine (-?\d+)/(-?\d+)/(-?\d+) state (-?\d+) hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) motion 0x([0-9A-F]+) f ([-\d.]+) unit 0x([0-9A-F]+) slot (-?\d+)') {
            $t = [Convert]::ToInt32($Matches[3], 16)
            if ($t -ge 0x10 -and $t -le 0x6F) { [pscustomobject]@{ T = [int64]$Matches[1]; Type = $t; Room = $Matches[4]; Slot = [int]$Matches[16]; R = [int]$Matches[5]; Sub = [int]$Matches[6]
                X = [int]$Matches[10]; Y = [int]$Matches[11]; Z = [int]$Matches[12]; M = $Matches[13]; F = [double]$Matches[14]; Unit = $Matches[15]; Hp = [int]$Matches[9] } } } }
}
# Per slot of a Start-Samplers run: the puppet's longest streak (ms) with its motion frame standing still while the
# owner's (nearest in time) moves in the same motion (a frozen pose), and the position gap p95 / max.
function Entrance-Stats([string]$Dir, [string]$Owner) {
    $p = if ($Owner -eq 'A') { 'B' } else { 'A' }
    $o = @(Read-AllSamples "$Dir\$Owner.txt"); $q = @(Read-AllSamples "$Dir\$p.txt")
    foreach ($g in ($q | Group-Object Slot)) {
        $slot = [int]$g.Name; $os = @($o | ? Slot -eq $slot); $ps = @($g.Group); if ($os.Count -lt 3 -or $ps.Count -lt 3) { continue }
        $j = 0; $streak = 0; $maxStreak = 0; $gaps = @(); $prevF = $null; $prevOF = $null; $prevT = $null
        foreach ($s in $ps) {
            while ($j + 1 -lt $os.Count -and [Math]::Abs($os[$j + 1].T - $s.T) -le [Math]::Abs($os[$j].T - $s.T)) { $j++ }
            $w = $os[$j]; $gaps += [Math]::Sqrt(($w.X - $s.X) * ($w.X - $s.X) + ($w.Z - $s.Z) * ($w.Z - $s.Z) + ($w.Y - $s.Y) * ($w.Y - $s.Y))
            if ($null -ne $prevF) { if ($s.F -eq $prevF -and $s.M -eq $w.M -and $w.F -ne $prevOF -and $w.Hp -gt 0) { $streak += $s.T - $prevT; if ($streak -gt $maxStreak) { $maxStreak = $streak } } else { $streak = 0 } }
            $prevF = $s.F; $prevOF = $w.F; $prevT = $s.T
        }
        $sorted = $gaps | Sort-Object
        [pscustomobject]@{ Slot = $slot; Type = '0x{0:X2}' -f $ps[0].Type; Frozen = [int]$maxStreak; GapP95 = [int]$sorted[[int](0.95 * ($sorted.Count - 1))]; GapMax = [int]$sorted[-1]
            OwnerMotions = (($os | % { $_.M } | Select -Unique) -join ','); Routines = (($os | % { "$($_.R)/$($_.Sub)" } | Select -Unique | Select -First 6) -join ',') }
    }
}
# The motion speed (+0x1004) of $I's enemies in $Slots: "s<slot>:<speed>".
function Speeds([string]$I, [int[]]$Slots) { (Ens $I | ? { $Slots -contains $_.Slot } | % { $u = "0x$($_.Unit)"; $v = & $Insp -p $I "f32 $u+0x1004"; "s{0}:{1}" -f $_.Slot, ("$v" -replace '.*= *', '' -replace '\s.*', '') }) -join ' ' }
# A scripted entrance: $Code armed without its act flags (Arm-Room -NoAct, the act flags cleared), both warped in ($First
# first), then the act flags set as the room's script would, on the owner (-ActOn owner) or on the other PC (-ActOn other:
# its player's trigger, carried by the flag sync), both PCs sampled for $Sec. A puppet whose speed differed from the
# owner's logs "the owner's motion speed" (before 96f4e6f it kept its own: frozen motions).
function Entrance-Case([string]$Code, [string]$First = 'A', [int]$Sec = 8, [int[]]$Types = @(), [int]$Entry = 0, [ValidateSet('owner', 'other')][string]$ActOn = 'owner') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $recs = @(RoomEnemies $Code | ? { $Types.Count -eq 0 -or $Types -contains [Convert]::ToInt32($_.Type.Substring(2), 16) })
    $acts = @($recs | ? { $_.AF -gt 0 } | % { 0x612 + $_.AF } | Sort-Object -Unique)
    Arm-Room $Code -Types $Types -NoAct | Out-Null
    foreach ($i in 'A', 'B') { foreach ($f in $acts) { Flag $i $f 0 } }
    $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    $warp = Warp-Both $id $First $Entry
    Start-Sleep 1
    $owner = if ((& $Insp -p B coop) -match 'AI:me') { 'B' } else { 'A' }; $p = Other $owner
    $dir = Join-Path $env:TEMP "re0-entr-$CoopTag$Code-$First"
    MarkBoth; Start-Samplers $Sec $dir; Start-Sleep 1
    $setOn = if ($ActOn -eq 'owner') { $owner } else { $p }; foreach ($f in $acts) { Flag $setOn $f 1 }
    # A room cutscene (sh1e's Demo 30) holds the puppets for its length: skip it, don't sample it.
    $d = (Get-Date).AddSeconds($Sec + 0.5); while ((Get-Date) -lt $d) { if (-not (Skip-Event)) { Start-Sleep -Milliseconds 200 } }
    $slots = @(Ens $owner | % { $_.Slot })
    [pscustomobject]@{ Code = $Code; First = $First; Owner = $owner; Acts = (($acts | % { $_ - 0x612 }) -join ','); Warp = $warp -replace '^Warp-Both \S+ ', ''
        SpeedsOwner = Speeds $owner $slots; SpeedsPuppet = Speeds $p $slots; SpeedLines = @(LogAfter $p 'the owner.s motion speed' 50).Count
        Holds = "$(LogAfter $p 'enemy: AI' 1)" -replace '.*hold (\d+).*', '$1'; Stats = @(Entrance-Stats $dir $owner); Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# Entrance-Case over rooms, both variants (A first / act flags on the owner, B first / on the other PC), one JSON line per
# case into $Out; a fresh pair when a game is gone. Don't put a room right after a Marcus room (sh04): the debug warp of a
# player held by its leeches crashes the next Marcus room's load (uEnemy43::onInit, the unit budget full).
# 16 Dec 2026: 34 rooms, 68 cases, 1988 s (29 s a case).
function Sweep-Entrances([string[]]$Codes, [string]$Out, [int]$Sec = 8) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    foreach ($code in $Codes) {
        foreach ($v in @(@{ First = 'A'; On = 'owner' }, @{ First = 'B'; On = 'other' })) {
            try {
                if (-not ((Proc A) -and (Proc B) -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1)) { Fresh-Pair | Select -Last 1 | Out-Host }
                $r = Entrance-Case $code $v.First $Sec -ActOn $v.On
                $r | Add-Member -NotePropertyName Variant -NotePropertyValue "$($v.First)/$($v.On)" -Force
                $r | Add-Member -NotePropertyName Crash -NotePropertyValue (Crashes) -Force
                ($r | ConvertTo-Json -Compress -Depth 4) | Add-Content $Out
                "{0,6:N0} s {1} {2}: speeds {3} / {4} lines {5} frozen {6}" -f $sw.Elapsed.TotalSeconds, $code, $r.Variant, $r.SpeedsOwner, $r.SpeedsPuppet, $r.SpeedLines, (($r.Stats | % { "s$($_.Slot):$($_.Frozen)/$($_.GapP95)" }) -join ' ') | Out-Host
            } catch { "$code $($v.First): ERROR $_" | Out-Host; (@{ Code = $code; Variant = $v.First; Error = "$_" } | ConvertTo-Json -Compress) | Add-Content $Out }
        }
    }
    "Sweep-Entrances: {0:N0} s" -f $sw.Elapsed.TotalSeconds
}
# tr02's T6 (zone 5): $Taker examines the item (yaw 0, F), takes it (Enter through the messages and the item screen);
# Demo 0 plays, then CheckBgChange makes the room tr10 and its two Cerberus come in (act flags 9 and 10).
function Take-Tr02Item([string]$Taker = 'A', [double]$TimeoutSec = 15) {
    TpZone $Taker tr02 5 0 | Out-Null; Start-Sleep 0.3; K F 6 $Taker
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d -and -not ((EventOf A).InEvent -or (EventOf B).InEvent)) { K Enter 6 $Taker; Start-Sleep -Milliseconds 500 }
}
# From Setup-Tr07 (the guest spectating, as in the 15 Dec session): both into tr02, the item taken, Demo 0 skipped,
# both in tr10. -SampleDir: Start-Samplers from the item screen on.
function To-Tr10([string]$Taker = 'A', [string]$SampleDir = '') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    # Invincible alone didn't keep Rebecca alive through the dogs (game over at 0x5037F1): the HP floor too.
    Invincible A 1; Invincible B 1; Hp-Floor
    if ((Room A) -ne 2) { Warp A 2 0; Wait-Room A 2 20 | Out-Null }
    Wait-Room B 2 20 | Out-Null; Wait-Settled 8 | Out-Null
    if ($SampleDir) { Start-Samplers 45 $SampleDir }
    MarkBoth; Take-Tr02Item $Taker
    $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d) { if (-not (Skip-Event)) { if ((Room A) -eq 16 -and (Room B) -eq 16 -and (PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { break }; Start-Sleep -Milliseconds 100 } }
    "To-Tr10: {0:N1} s (A {1}, B {2})" -f $sw.Elapsed.TotalSeconds, (Phase A), (Phase B)
}
# Billy before the join (after Setup-Tr07): Demo 2 in tr08 skipped, then both PCs' partner lines. The guest's Billy must
# stand where the host's does (not parked at y -100000).
function Test-StoryNpc {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $R = if ($global:RebI) { $global:RebI } else { 'A' }; Warp $R 8 0
    $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and -not (EventOf $R).InEvent) { Start-Sleep -Milliseconds 150 }
    while ((Get-Date) -lt $d.AddSeconds(20)) { if (-not (Skip-Event)) { if ((PhaseNo A) -eq 1 -and (PhaseNo B) -eq 1) { break }; Start-Sleep -Milliseconds 150 } }
    Start-Sleep 1
    [pscustomobject]@{ Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1); A = PartnerLine A; B = PartnerLine B; BLog = "$(LogAfter (Other $R) 'story.s NPC|parked' 1)" }
}
# One player alone in a cutscene: $I in tr0b (the other in tr21 after Join-Fast2), into T10's zone 8 (flag 122 cleared):
# Demo 4 / 27 plays on $I only; $I's skip (CoopTest 6, its vote) must end it at once. Seconds from the vote to the end.
function Test-SoloSkip([string]$I = 'B') {
    $o = Other $I
    if ((Room $o) -eq 11) { Warp $o 33 0; Wait-Room $o 33 20 | Out-Null }
    Flag $I 122 0; Start-Sleep 0.3
    if ((Room $I) -ne 11) { Warp $I 11 0; Wait-Room $I 11 20 | Out-Null } else { Tp $I 643 0 185 | Out-Null }
    Wait-Settled 8 | Out-Null
    MarkBoth; TpZone $I tr0b 8 | Out-Null
    $d = (Get-Date).AddSeconds(10); while ((Get-Date) -lt $d -and -not (EventOf $I).InEvent) { Start-Sleep -Milliseconds 100 }
    $ev = (EventOf $I).Key; Start-Sleep 1.5
    $t = [Diagnostics.Stopwatch]::StartNew(); CoopSkip $I
    $d = (Get-Date).AddSeconds(8); while ((Get-Date) -lt $d -and (EventOf $I).InEvent) { Start-Sleep -Milliseconds 50 }
    # SkipToEnd: the vote to the event's end in the voter's own log (game time). EndAfterVote also waits out tr0b's reload
    # after Demo 4, ~0.3 s alone but 1.6-2 s on the loaded test machine (16 Dec 2026: 3.03 and 3.45 s, the skip itself 1.1 s).
    $skipEnd = (LogSec "$(LogAfter $I '(Demo|Movie) finished here' 1)") - (LogSec "$(LogAfter $I 'Esc: skip vote' 1)")
    [pscustomobject]@{ Who = $I; Event = $ev; SkipToEnd = [math]::Round($skipEnd, 2); EndAfterVote = [math]::Round($t.Elapsed.TotalSeconds, 2); Vote = "$(LogAfter $I 'Esc: skip vote' 1)" -replace '.*\); ', ''
        OtherPressed = @(LogAfter $o 'pressing Esc' 5).Count; Status = StatusOf $I }
}

# ==== Combat effects (16 Dec 2026): weapons in hand, bursts, effect spawn counts ======================
# Wear <I> <item> [amount]: the controlled player equips the item as the inventory's Equip does (bot CoopTest 41: the
# item's bag slot becomes the equipped one, $Amount of it added first as a pickup places it when it isn't in the bag, and
# the weapon is loaded, then worn: the bag and the hand agree, and the weapon's motions are there). The item an earlier
# Wear added is taken out first, so a sweep doesn't fill the bag. Items (Item IDs): 2 knife, 3/4 handguns, 5 hunting
# gun, 6 shotgun, 7/8/9 grenade launcher (grenade / napalm / acid), 10 magnum, 11 sub-machine gun, 14 molotov, 22 magnum
# revolver, 23 rocket launcher.
if ($null -eq $global:WearAdded) { $global:WearAdded = @{} }
# The first bag grid slot of $I's character (Billy on $BilI) holding $Item, or -1.
function BagSlot([string]$I, [int]$Item) {
    $who = if ($I -eq $global:BilI) { 'Billy' } else { 'Rebecca' }
    $l = "$(Insp $I bag | Select-String "^$who")" -replace '.*slots ', '' -replace ' personal.*', ''
    [array]::IndexOf(@([regex]::Matches($l, '(\d+)x(\d+)') | % { [int]$_.Groups[1].Value }), $Item)
}
function Wear([string]$I, [int]$Item, [int]$Amount = 100) {
    $c = if ($I -eq $global:BilI) { 1 } else { 0 }
    $prev = $global:WearAdded[$I]; $had = (BagSlot $I $Item) -ge 0
    # The bot's SetBagSlot can run after a CoopTest sent behind it: wait until the bag shows the old item gone.
    if (-not $had -and $prev -and $prev -ne $Item) {
        $s = BagSlot $I $prev
        if ($s -ge 0) { Act4 $I SetBagSlot $c $s 0 0 | Out-Null; for ($k = 0; $k -lt 20 -and (BagSlot $I $prev) -ge 0; $k++) { Start-Sleep -Milliseconds 50 } }
    }
    Act4 $I CoopTest 41 $Item $Amount | Out-Null
    Start-Sleep -Milliseconds 300
    if (-not $had -and (BagSlot $I $Item) -ge 0) { $global:WearAdded[$I] = $Item }
    $w = & $Insp -p $I 'u32 [[0xDCBF3C]+0x2C]+0x6950'; "Wear ${I}: item $Item -> weapon $w"
}
# Aim, then hold fire for $Ms (an automatic weapon's burst), then lower the weapon.
function Burst([string]$I, [int]$Ms = 1500, [int]$AimMs = 400) {
    Bot $I; Send-Re0Hold -Keys @('Shift') -Ms $AimMs | Out-Null; Send-Re0Hold -Keys @('Shift', 'Space') -Ms $Ms | Out-Null; Send-Re0Hold -Keys @('Shift') -Ms 300 | Out-Null
}
# effect_log lines of $I after its mark, counted by caller and unit ("0x50CEEE puppet" = the puppet's muzzle flash).
function FxCount([string]$I) {
    LogAfter $I 'coop: fx: from ' 100000 | % { if ($_ -match 'from (0x[0-9A-F]+) (us|puppet|partner|enemy|other|none)') { "$($Matches[1]) $($Matches[2])" } } |
        Group-Object | Sort-Object Name | % { "{0} x{1}" -f $_.Name, $_.Count }
}

# ==== The molotov's flame and the other weapons worn from the network (open items day, 16 Dec 2026) ====================
# A weapon worn from the network loads its chara resource first, as the inventory does (coop/weapon_load.h): the weapon
# unit's effect provider, the lit molotov. Insp <I> weapons shows each player's weapon unit, provider and the molotov
# flame's handle (live or dead), and sGameChara's weapon resources.
# FxOutcome <I>: effect_log lines after the mark, by caller, unit and outcome ("0x50D7F3 puppet spawned x1").
function FxOutcome([string]$I) {
    LogAfter $I 'coop: fx: from ' 100000 | % { if ($_ -match 'from (0x[0-9A-F]+) (us|puppet|partner|enemy|other|none) .*: (\w+)') { "$($Matches[1]) $($Matches[2]) $($Matches[3])" } } |
        Group-Object | Sort-Object Name | % { "{0} x{1}" -f $_.Name, $_.Count }
}
# Weapon-Sweep <I> <items>: $I wears each item (Wear: the test wear, loaded first) and fires it ($Ms held); for each: how
# long the other PC's puppet waited for the resource, both PCs' weapon lines, and the effect calls by outcome on both
# (a "nothing" is a spawn that had no provider). Needs effect_log=1 (Set-CoopKeep 'effect_log=1').
function Weapon-Sweep([string]$I = 'B', [int[]]$Items = @(5, 6, 7, 8, 9, 10, 11, 22, 23, 14), [int]$Ms = 400, [double]$WaitSec = 2.5) {
    $o = if ($I -eq 'A') { 'B' } else { 'A' }
    foreach ($item in $Items) {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        MarkBoth; Wear $I $item | Out-Null; Start-Sleep -Milliseconds 800
        $wait = "$(LogAfter $o 'puppet: weapon \d+ worn after' 1)" -replace '.*worn after (\d+ frames) \(([^)]*)\).*', '$1 ($2)'
        $own = "$(Insp $I weapons | Select-Object -First 1)" -replace '^controlled\s+', ''
        $pup = "$(Insp $o weapons | Select-Object -Skip 1 -First 1)" -replace '^partner\s+', ''
        MarkBoth; Burst $I $Ms; Start-Sleep -Seconds $WaitSec
        [pscustomobject]@{ Item = $item; PuppetWait = $wait; Own = $own; Puppet = $pup
            OwnFx = (FxOutcome $I) -join ', '; PuppetFx = (FxOutcome $o) -join ', '; Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
    }
}

# ==== Menus under the co-op menu rule (M16; test session fixes, 16 Dec 2026) ===========================================
# A menu (inventory, map, pause menu) runs while the other player is in the room, pauses otherwise; the menu
# player's character reads the no-input pad (sGamePad +0xC34) meanwhile. State only: phases, sGamePause, pause modes.
function PlayerPos([string]$I) { $l = (Insp $I players | Select-String '^controlled').Line; if ($l -match 'pos \((-?\d+),(-?\d+),(-?\d+)\)') { [pscustomobject]@{ X = [int]$Matches[1]; Y = [int]$Matches[2]; Z = [int]$Matches[3]; Line = $l } } }
function IsUp([string]$I) { $p = Proc $I; [bool]($p -and -not $p.HasExited) }
# The coop view's first line: status text, and the menu rule's state (running, paused, closing, - for none).
function CoopStatus([string]$I) { $l = (Insp $I coop | Select-Object -First 1); if ($l -match 'status "([^"]*)"') { $Matches[1] } else { '?' } }
function MenuOf([string]$I) { $l = (Insp $I coop | Select-Object -First 1); if ($l -match '\| menu (\S+)') { $Matches[1] } else { '?' } }
function EnemyInbox([string]$I) { $l = (Insp $I coop | Select-Object -First 1); if ($l -match 'enemy inbox (\d+)') { [int]$Matches[1] } else { -1 } }
function BagLine([string]$I) { (Insp $I bag | Select-String '^(Rebecca|Billy)' | % { $_.Line -replace '\s+byte.*', '' }) -join ' / ' }
function HpOf([string]$I) { $r = Insp $I players; $c = ($r | Select-String '^controlled').Line -replace '.*hp (-?\d+).*', '$1'; $p = ($r | Select-String '^partner').Line -replace '.*hp (-?\d+).*', '$1'; "controlled $c partner $p" }
# sGameUnit's pause-mode mask (0x180: inventory/map paused, 0x40: pause menu paused) and sGamePause's state (1 open).
function PauseModes([string]$I) { (& $Insp -p $I 'u32 [0xE2D434]+0x33D8D0') -replace '.*\((0x[0-9A-F]+)\).*', '$1' }
function PauseMenuState([string]$I) { (& $Insp -p $I 'i32 [0xDCBEA8]+0x24') -replace ' .*', '' }
# The inventory's condition display: ECG sequence ids of the controlled character (+0x410) and the partner (+0x414).
function CondSeq([string]$I) {
    $r = & $Insp -p $I 'u32 [[[[[0xDCEBD0]+0x60]+0x410]+0xEC]+0x94] ; u32 [[[[[0xDCEBD0]+0x60]+0x414]+0xEC]+0x94]'
    $v = @($r | % { if ($_ -match '\(0x([0-9A-F]+)\)') { '0x' + $Matches[1].TrimStart('0') } else { "$_" } })
    "main $($v[0]) sub $($v[1])"
}
# Inventory GUI: sub-menu mode, GUI state (2 bag, 6 commands, 11 examine, 3 closing), bag cursor, command cursor.
function InvState([string]$I) { $r = & $Insp -p $I 'i32 [0xDCEBD0]+0x2C ; i32 [[0xDCEBD0]+0x60]+0x294 ; i32 [[0xDCEBD0]+0x60]+0x2B4 ; i32 [[0xDCEBD0]+0x60]+0x348'; $v = @($r | % { ($_ -split '\s+')[0] }); [pscustomobject]@{ Mode = [int]$v[0]; State = [int]$v[1]; Cur = [int]$v[2]; Cmd = [int]$v[3]; Ph = (PhaseNo $I) } }
function Open-Inv([string]$I) { Inv $I; Wait-Phase $I 5 3 }
function Open-Map([string]$I) { K Q 4 $I; Wait-Phase $I 11 3 }
function Close-Menu([string]$I, [double]$Sec = 6) { $d = (Get-Date).AddSeconds($Sec); while ((Get-Date) -lt $d) { $ph = PhaseNo $I; if ($ph -eq 1 -and (MenuOf $I) -eq '-') { return $true }; if ($ph -in 5, 11, 2) { CoopSkip $I 1 }; Start-Sleep -Milliseconds 350 }; $false }
# The pause menu: Esc opens it in plain play (Alt no longer reaches the game); the loader's Esc injection closes it.
function Open-Pause([string]$I) { K Esc 4 $I; $d = (Get-Date).AddSeconds(3); while ((Get-Date) -lt $d) { if ((PauseMenuState $I) -eq '1') { return $true }; Start-Sleep -Milliseconds 100 }; $false }
function Close-Pause([string]$I) { $d = (Get-Date).AddSeconds(6); while ((Get-Date) -lt $d) { if ((PauseMenuState $I) -eq '0') { return $true }; CoopSkip $I 1; Start-Sleep -Milliseconds 600 }; $false }
# A focus loss without touching the window: sMain +0x28310 is the "window inactive" byte the game polls (it opens the
# pause menu, over an inventory or map too). 0 gives the focus back.
function Set-WindowInactive([string]$I, [int]$V) { & $Insp -p $I --write write '[0xE2D904]+0x28310' ('{0:X2}' -f $V) | Out-Null }
# In an open inventory on $I: cursor to bag slot $Slot (2 columns), Enter, command $Cmd (0 use/equip, 1 examine, 2 combine), Enter.
function Inv-Command([string]$I, [int]$Slot, [int]$Cmd) {
    $s = InvState $I; if ($s.State -ne 2) { CoopSkip $I 1; Start-Sleep -Milliseconds 400 }
    for ($k = 0; $k -lt 8 -and (InvState $I).Cur -ne $Slot; $k++) { $c = (InvState $I).Cur; $key = if ([int][Math]::Floor($c / 2) -lt [int][Math]::Floor($Slot / 2)) { 'Down' } elseif ([int][Math]::Floor($c / 2) -gt [int][Math]::Floor($Slot / 2)) { 'Up' } elseif ($c -lt $Slot) { 'Right' } else { 'Left' }; K $key 4 $I }
    K Enter 4 $I; Start-Sleep -Milliseconds 300
    for ($k = 0; $k -lt 6 -and (InvState $I).Cmd -ne $Cmd; $k++) { if ((InvState $I).Cmd -lt $Cmd) { K Down 4 $I } else { K Up 4 $I } }
    K Enter 4 $I; Start-Sleep -Milliseconds 600
    InvState $I
}
# The item-screen crash (0x60905F): $I stands at ($X, $Z) facing $Yaw in front of a floor item, opens the item screen with
# Action, holds W (the character must not move), then confirms with Action. tr03's green herb: 1946 300 0.
function Take-Case([string]$I, [double]$X, [double]$Z, [double]$Yaw, [string]$Tag) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Mark $I
    Tp $I $X 0 $Z $Yaw | Out-Null; Start-Sleep -Milliseconds 300
    # The first Action press is sometimes ignored on the S1 path (16 Dec 2026, cause not found): press again, up to 4 times.
    K F 6 $I; $opened = Wait-Phase $I 5 1.5; $tries = 1; while (-not $opened -and $tries -lt 4) { K F 6 $I; $tries++; $opened = Wait-Phase $I 5 1.5 }
    Start-Sleep -Milliseconds 300; $p0 = PlayerPos $I
    Hold W 800 $I; $p1 = PlayerPos $I
    $d = (Get-Date).AddSeconds(12); $presses = 0
    while ((Get-Date) -lt $d -and (PhaseNo $I) -eq 5) { K F 4 $I; $presses++; Start-Sleep -Milliseconds 300 }
    Start-Sleep -Milliseconds 1200
    [pscustomobject]@{ Case = $Tag; I = $I; Opened = $opened; Tries = $tries; MovedInMenu = [Math]::Abs($p1.X - $p0.X) + [Math]::Abs($p1.Z - $p0.Z); Presses = $presses; PhaseAfter = (PhaseNo $I)
        Up = "$(IsUp A)/$(IsUp B)"; Pickup = ((LogSince $I) | Select-String 'local pickup' | Select -Last 1).Line; Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# Act blocks for MenuCase (param($M, $O): the menu player and the other one).
# $O drops a test item (CoopTest 5), steps 40 units back facing it and takes it.
# The step back goes away from $M (open items day, 16 Dec 2026): 40 units towards $M put $O's puppet inside the menu player's
# contact (50), and the players' push-out moved the menu player 16-32 units (the "map player moved" open item).
$global:MenuActTake = { param($M, $O) Act4 $O CoopTest 5 | Out-Null; Start-Sleep -Milliseconds 700; $p = (PlayersXZ $O).controlled; $m = (PlayersXZ $M).controlled; $dz = if ($m -and $m.Z -lt $p.Z) { 40 } else { -40 }; Tp $O $p.X $p.Y ($p.Z + $dz) $(if ($dz -lt 0) { 0 } else { 180 }) | Out-Null; Start-Sleep -Milliseconds 400; K F 6 $O; $op = Wait-Phase $O 5 1.5; $tr = 1; while (-not $op -and $tr -lt 4) { K F 6 $O; $tr++; $op = Wait-Phase $O 5 1.5 }; $n = 0; $d = (Get-Date).AddSeconds(8); while ((Get-Date) -lt $d -and (PhaseNo $O) -eq 5) { K F 4 $O; $n++; Start-Sleep -Milliseconds 300 }; Start-Sleep -Milliseconds 1500; $pk = (LogSince $O | Select-String 'local pickup' | Select -Last 1).Line -replace '^\[[^\]]*\]\s*', ''; "item screen $op ($tr tries), $n presses; $pk" }
# $O kills the room's live enemies (HP 1 on the owner A, then shots).
$global:MenuActKill = { param($M, $O) $live = @(Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -ne 3 }); foreach ($e in $live) { & $Insp -p A --write write "0x$($e.Unit)+0x1030" '01000000' | Out-Null }; $n = 0; while ($n -lt 12 -and @(Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -ne 3 }).Count -gt 0) { Shoot $O -1 3 3; $n++; Start-Sleep -Milliseconds 350 }; Start-Sleep -Milliseconds 800; "live before $($live.Count), shots $n, live after A $(@(Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -ne 3 }).Count) B $(@(Enemies B | ? { $_.Hp -gt 0 -and $_.Routine -ne 3 }).Count)" }
# One case: $M opens the inventory or map, $Act runs, then the menu's state, the menu player's movement, both
# characters' condition, crashes, bags and sync are read, and the menu is closed.
function MenuCase([ValidateSet('inv', 'map')][string]$Menu, [string]$M, [string]$What, [scriptblock]$Act, [int]$WaitMs = 1500, [switch]$NoClose) {
    $O = if ($M -eq 'A') { 'B' } else { 'A' }
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    $opened = if ($Menu -eq 'map') { Open-Map $M } else { Open-Inv $M }
    Start-Sleep -Milliseconds 400
    $p0 = PlayerPos $M; $st0 = MenuOf $M
    $note = ''; if ($Act) { $note = "$(& $Act $M $O)" }
    Start-Sleep -Milliseconds $WaitMs
    $p1 = PlayerPos $M; $st1 = MenuOf $M; $ph1 = PhaseNo $M; $cond = if ($Menu -ne 'map' -and $ph1 -eq 5) { CondSeq $M } else { '' }; $hp = HpOf $M
    $closed = if ($NoClose) { $true } else { Close-Menu $M }
    Start-Sleep -Milliseconds 800
    $bad = @('A', 'B' | % { LogSince $_ | Select-String 'CRASH|ASSERT|fatal' | Select -First 1 | % { "$_" } }) | ? { $_ }
    [pscustomobject]@{ Menu = $Menu; M = $M; What = $What; Opened = $opened; MenuState = "$st0>$st1"; Moved = [Math]::Abs($p1.X - $p0.X) + [Math]::Abs($p1.Z - $p0.Z)
        Cond = $cond; Hp = $hp; Closed = $closed; Up = "$(IsUp A)/$(IsUp B)"; Bad = ($bad -join ' | '); BagsEq = ((BagLine A) -eq (BagLine B)); StA = (CoopStatus A); StB = (CoopStatus B); Note = $note; Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# The same for the pause menu; also holds W for 0.8 s (MovedByW must be 0).
function PauseCase([string]$M, [string]$What, [scriptblock]$Act, [int]$WaitMs = 1200) {
    $O = if ($M -eq 'A') { 'B' } else { 'A' }; $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    $opened = Open-Pause $M; Start-Sleep -Milliseconds 500
    $m0 = "$(PauseMenuState $M)/$(PauseModes $M)/$(MenuOf $M)"; $p0 = PlayerPos $M
    Hold W 800 $M; $pw = PlayerPos $M
    $note = ''; if ($Act) { $note = "$(& $Act $M $O)" }
    Start-Sleep -Milliseconds $WaitMs
    $m1 = "$(PauseMenuState $M)/$(PauseModes $M)/$(MenuOf $M)"; $ib = EnemyInbox $M; $hp = HpOf $M
    $closed = Close-Pause $M; Start-Sleep -Milliseconds 700
    $m2 = "$(PauseMenuState $M)/$(PauseModes $M)/$(MenuOf $M)"
    $bad = @('A', 'B' | % { LogSince $_ | Select-String 'CRASH|ASSERT|fatal' | Select -First 1 | % { "$_" } }) | ? { $_ }
    [pscustomobject]@{ Menu = 'pause'; M = $M; What = $What; Opened = $opened; StateModesMenu = "$m0 > $m1 > $m2"; MovedByW = [Math]::Abs($pw.X - $p0.X) + [Math]::Abs($pw.Z - $p0.Z); Inbox = $ib; Hp = $hp; Closed = $closed
        Up = "$(IsUp A)/$(IsUp B)"; Bad = ($bad -join ' | '); BagsEq = ((BagLine A) -eq (BagLine B)); StA = (CoopStatus A); StB = (CoopStatus B); Note = $note; Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# $I opens the inventory next to tr1e's first live zombie and waits for the grab interrupt; then how long the close took.
function Wait-GrabInMenu([string]$I, [double]$Sec = 25) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    $z = Enemies A | ? { $_.Hp -gt 0 -and $_.Routine -ne 3 } | Sort-Object X | Select -First 1
    Tp $I ($z.X - 60) 0 $z.Z 90 | Out-Null; Start-Sleep -Milliseconds 300
    $o = Open-Inv $I; $hit = $null
    $d = (Get-Date).AddSeconds($Sec); while ((Get-Date) -lt $d) { $hit = LogSince $I | Select-String 'menu: inventory: (an enemy grabbed|our player died)' | Select -First 1; if ($hit) { break }; Start-Sleep -Milliseconds 300 }
    $t = $sw.Elapsed.TotalSeconds
    $d = (Get-Date).AddSeconds(8); while ((Get-Date) -lt $d -and (PhaseNo $I) -ne 1) { Start-Sleep -Milliseconds 200 }
    $closedAt = $sw.Elapsed.TotalSeconds
    [pscustomobject]@{ I = $I; Opened = $o; Interrupt = "$hit" -replace '^\[[^\]]*\]\s+coop: menu: inventory: ', ''; AtSec = [Math]::Round($t, 1); ClosedAtSec = [Math]::Round($closedAt, 1); Phase = (PhaseNo $I) }
}
# The other player's game over while $M is in a menu ('inv', 'map' or 'pause'): $Dier ('A' or 'B') takes a death hit
# (CoopTest 8 group 3 index 7) from the nearest enemy of its room, which must be active (routine 1 or 2: a dormant zombie's
# hit does nothing, and so does a test hit on the host's own player; let the guest die). Ends the game (both go to the
# title). Returns how long each PC took to reach the dead phase (14). Seen: 0.1-1.4 s after the dier's.
function GameOverInMenu([string]$M, [ValidateSet('inv', 'map', 'pause')][string]$Menu, [string]$Dier) {
    Hp-Floor 0 0 0 0 -NoStruggle; Invincible $Dier 0; MarkBoth
    $o = switch ($Menu) { 'inv' { Open-Inv $M } 'map' { Open-Map $M } 'pause' { Open-Pause $M } }
    Start-Sleep -Milliseconds 300; $how = "$(MenuOf $M) modes $(PauseModes $M)"
    SetHp $Dier 1; TestHit $Dier 1 3 7; $sw = [Diagnostics.Stopwatch]::StartNew(); $at = @{}
    while ($sw.Elapsed.TotalSeconds -lt 20 -and $at.Count -lt 2) { foreach ($i in 'A', 'B') { if (-not $at.ContainsKey($i) -and (PhaseNo $i) -eq 14) { $at[$i] = [Math]::Round($sw.Elapsed.TotalSeconds, 1) } }; Start-Sleep -Milliseconds 100 }
    [pscustomobject]@{ M = $M; Menu = $Menu; Opened = $o; Before = $how; DeadPhaseA = $at['A']; DeadPhaseB = $at['B']
        Log = (LogSince $M | Select-String 'game over started|menu: .*other player died' | % { $_.Line -replace '^\[[^\]]*\]\s*', '' }) -join ' | ' }
}

# ==== Test session fixes (16 Dec 2026): re-formed sessions, joins from a game, the guest's save =======================
# Invite sessions (lobby=local) only: a session re-formed from a game that goes on needs the runtime roles.
# Who plays what on $I: the controlled and the partner unit's character, room and position (re0-inspect players).
# Each PC holds both player units, one Billy and one Rebecca (re0-inspect players). A PC without one of them
# (a join record that left the player's own character out, 16 Dec 2026) crashes the first script op that asks it
# for both, as sh1d T8's EventProc 28 did at 0x526490.
function Both-Units([string[]]$Insts = @('A', 'B')) {
    $txt = foreach ($i in $Insts) { $w = Who $i; "$i $(if ($w.Ctrl) { $w.Ctrl } else { 'none' })+$(if ($w.Partner) { $w.Partner } else { 'none' })" }
    $ok = -not ($txt | ? { $_ -notmatch ' (Billy\+Rebecca|Rebecca\+Billy)$' })
    [pscustomobject]@{ Ok = [bool]$ok; Text = ($txt -join ', ') }
}
function Who([string]$I) {
    $o = [ordered]@{ I = $I; Ctrl = $null; CtrlRoom = $null; CtrlPos = $null; Partner = $null; PartnerRoom = $null; PartnerPos = $null }
    foreach ($l in (& $Insp -p $I players)) {
        if ($l -match '^(controlled|partner)\s+(\w+)\s+room (\S+)\s+pos \(([-\d.]+),([-\d.]+),([-\d.]+)\)') {
            $k = if ($Matches[1] -eq 'controlled') { 'Ctrl' } else { 'Partner' }
            $o[$k] = $Matches[2]; $o["${k}Room"] = $Matches[3]; $o["${k}Pos"] = @([double]$Matches[4], [double]$Matches[5], [double]$Matches[6])
        }
    }
    [pscustomobject]$o
}
function WhoLine([string]$I) { $w = Who $I; $cp = if ($w.CtrlPos) { $w.CtrlPos } else { @(0, 0, 0) }; $pp = if ($w.PartnerPos) { $w.PartnerPos } else { @(0, 0, 0) }; '{0}: plays {1} in {2} ({3:N0},{4:N0}); partner {5} in {6} ({7:N0},{8:N0})' -f $I, $w.Ctrl, $w.CtrlRoom, $cp[0], $cp[2], $w.Partner, $w.PartnerRoom, $pp[0], $pp[2] }
function Dist2([double[]]$P, [double[]]$Q) { [math]::Sqrt([math]::Pow($P[0] - $Q[0], 2) + [math]::Pow($P[2] - $Q[2], 2)) }
# The single-player zap on $I (bot CoopTest 24): control goes to the other character (same room, no session).
function Zap([string]$I) { Mark $I; Act4 $I CoopTest 24 | Out-Null; Wait-Log $I 'debug zap' 5 }
# A fresh invite pair (lobby=local), the built loader deployed (as Fresh-Pair): both dormant, B linked to A at the title, a New Game, Billy joined (Join-Fast2);
# A hosts Rebecca, B is the guest's Billy. ~45 s.
function Fresh-Invite([string]$Extra = '') {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Stop-Both; Deploy; Set-InviteInis -Extra $Extra; Start-Dormant | Out-Host; Wait-Titles 30 | Out-Null
    Link-BA | Out-Null; Host-NewGame | Out-Null; Join-Fast2 | Out-Host
    "Fresh-Invite: {0:N1} s" -f $sw.Elapsed.TotalSeconds
}
# $Leaver leaves the session: Quit (the window's X), Kill (a crash), Timeout (suspended until the other times out
# after 10 s, then killed). Returns once $Stayer's session has ended (the characters handed back); seconds or -1.
function Leave-Session([string]$Leaver, [ValidateSet('Quit', 'Kill', 'Timeout')][string]$How) {
    $stayer = Other $Leaver; Mark $stayer
    switch ($How) {
        'Quit' { Drop-I $Leaver Quit }
        'Kill' { Drop-I $Leaver Kill }
        'Timeout' { Drop-I $Leaver Suspend }
    }
    $t = Wait-SessionEnd $stayer 40
    if ($How -eq 'Timeout') { $p = Proc $Leaver; if ($p -and $p.Path -like "$CoopRoot\*") { $p.Kill(); [void]$p.WaitForExit(10000) } }
    elseif ($How -eq 'Quit') { $p = Proc $Leaver; if ($p) { [void]$p.WaitForExit(15000) } }
    $t
}
# One re-formed session: [$Apart: $Leaver warped to another room first] -> $Leaver leaves ($How) -> the stayer plays on
# [$Zap: swaps character first] -> $Leaver restarts and the stayer invites it (the leaver joins as the guest). Checks:
# the stayer keeps the character it controlled, the joiner gets the other one, the other character stays where it
# was (its room, its place: no teleport into the stayer's room), both connected and playing. One result object.
# $StayerMoves (with $Apart): the stayer goes to the other room instead (its game moves the hidden puppet along).
function Test-Reform([string]$Leaver = 'A', [ValidateSet('Quit', 'Kill', 'Timeout')][string]$How = 'Kill', [switch]$Zap, [switch]$Apart,
    [switch]$StayerMoves, [int]$ApartRoom = 0) {
    $stayer = Other $Leaver
    if (-not $global:ReformResults) { $global:ReformResults = @() }
    $r = [ordered]@{ Leaver = $Leaver; How = $How; Zap = [bool]$Zap; Apart = $(if ($StayerMoves) { 'stayer' } elseif ($Apart) { 'leaver' } else { '-' }); Ended = $null; Reload = $null; Join = $null
        Stayer = $null; Joiner = $null; Pass = $false; Notes = @(); Info = @() }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $Apart -and (Room $Leaver) -ne (Room $stayer)) {
        # Together first: the leaver into the stayer's room (WarpRoom takes the room as Room reports it, e.g. 33 = tr21).
        Warp $Leaver (Room $stayer) 0; $d = (Get-Date).AddSeconds(20)
        while ((Get-Date) -lt $d -and ((Room $Leaver) -ne (Room $stayer) -or (PhaseNo $Leaver) -ne 1)) { Start-Sleep -Milliseconds 200 }
        Settle-All 20 | Out-Null; Start-Sleep -Milliseconds 800
    }
    if ($Apart -and (Room $Leaver) -eq (Room $stayer)) {
        # tr21 (33, tr0f's room after Billy's join) and tr22 (34, tr08's): either is the other one.
        $mover = if ($StayerMoves) { $stayer } else { $Leaver }
        $from = Room $mover; $to = if ($ApartRoom) { $ApartRoom } elseif ($from -eq 34) { 33 } else { 34 }; Warp $mover $to 0
        $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and ((Room $mover) -eq $from -or (PhaseNo $mover) -ne 1)) { Start-Sleep -Milliseconds 200 }
        if ((Room $mover) -eq $from) { $r.Notes += 'warp failed' }
        Settle-All 20 | Out-Null; Start-Sleep -Milliseconds 800
    }
    $lv = Who $Leaver; $st0 = Who $stayer
    MarkBoth; $r.Ended = Leave-Session $Leaver $How
    if ($Apart) { $l = Wait-Log $stayer 'hand-back: reloaded in (\d+) ms' 30; $r.Reload = if ($l -match 'reloaded in (\d+) ms') { [int]$Matches[1] / 1000 } else { -1 } }
    if (-not (Settle-All 20 @($stayer))) { $r.Notes += 'stayer not settled' }
    $st1 = Who $stayer
    # Alone in a split the stayer plays the character the story has in play (coop.cpp ApplyCharacter): expected, and
    # the left character is then the stayer's controlled one; the re-form gives the stayer its own character back.
    $alone = [bool](LinesFrom $stayer | Select-String -SimpleMatch 'alone: the character the story has in play')
    $left = if ($st1.Ctrl -eq $lv.Ctrl) { @{ Room = $st1.CtrlRoom; Pos = $st1.CtrlPos } } else { @{ Room = $st1.PartnerRoom; Pos = $st1.PartnerPos } }
    # The left player's character: where the leaver had it (apart: its room and place), else where it was here.
    $keptRoom = if ($Apart) { $lv.CtrlRoom } else { $st0.PartnerRoom }
    if ($st1.Ctrl -ne $st0.Ctrl) { if ($alone) { $r.Info += "stayer plays $($st1.Ctrl) alone (split)" } else { $r.Notes += "stayer's control changed at the drop: $($st0.Ctrl) -> $($st1.Ctrl)" } }
    if ($left.Room -ne $keptRoom) { $r.Notes += "the left character is in $($left.Room), not $keptRoom" }
    elseif ((Dist2 $left.Pos $lv.CtrlPos) -gt 150) { $r.Notes += "the left character moved {0:N0} from its place" -f (Dist2 $left.Pos $lv.CtrlPos) }
    if ($Zap) { if ($st1.PartnerRoom -ne $st1.CtrlRoom) { $r.Notes += 'zap: apart, not swapped' } else { Zap $stayer | Out-Null; Start-Sleep -Milliseconds 500; $st1 = Who $stayer } }
    $t = [Diagnostics.Stopwatch]::StartNew()
    Start-DormantI $Leaver | Out-Null; Wait-Titles 20 @($Leaver) | Out-Null
    Link $Leaver $stayer | Out-Null
    $ok = (Wait-Log $stayer 'join: (resumed|the guest is in)' 45) -and (Wait-Log $Leaver 'join: resumed' 10)
    $r.Join = if ($ok) { [math]::Round($t.Elapsed.TotalSeconds, 1) } else { -1 }
    Settle-All 20 | Out-Null; Start-Sleep -Milliseconds 600
    $s2 = Who $stayer; $j2 = Who $Leaver
    $r.Stayer = "$($s2.Ctrl) in $($s2.CtrlRoom)"; $r.Joiner = "$($j2.Ctrl) in $($j2.CtrlRoom)"
    if ($s2.Ctrl -ne $st1.Ctrl -and -not ($alone -and $s2.Ctrl -eq $st0.Ctrl)) { $r.Notes += "the new host's character changed: $($st1.Ctrl) -> $($s2.Ctrl)" }
    if ($j2.Ctrl -eq $s2.Ctrl -or -not $j2.Ctrl) { $r.Notes += "the joiner plays $($j2.Ctrl)" }
    if ($j2.CtrlRoom -ne $left.Room) { $r.Notes += "the joiner is in $($j2.CtrlRoom), its character was in $($left.Room)" }
    elseif ((Dist2 $j2.CtrlPos $left.Pos) -gt 150) { $r.Notes += "the joiner is {0:N0} from where its character was" -f (Dist2 $j2.CtrlPos $left.Pos) }
    if ($s2.CtrlRoom -ne $st1.CtrlRoom) { $r.Notes += "the host moved rooms: $($st1.CtrlRoom) -> $($s2.CtrlRoom)" }
    $crash = foreach ($i in 'A', 'B') { if (Proc $i) { $c = Wait-Log $i 'CRASH|GAME ASSERT' 0.01; if ($c) { "${i}: $c" } } }
    $r.Notes += @($crash)
    $r.Pass = $ok -and $r.Notes.Count -eq 0
    $r.Notes = $r.Notes -join '; '
    $r.Info = $r.Info -join '; '
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    $global:ReformResults += [pscustomobject]$r
    [pscustomobject]$r
}
# The game's message box (sDialog's uGUIDialog): open, group, id ("Loading content" is group 0x12 id 4).
function TitleObj([string]$I) { $l = & $Insp -p $I title; if ($l -match 'object 0x([0-9A-F]+)') { [Convert]::ToInt64($Matches[1], 16) } else { 0 } }
function Dlg([string]$I) {
    $v = & $Insp -p $I 'u8 [[0xDCBEA0]+0x20]+0x280 ; u32 [[0xDCBEA0]+0x20]+0x290 ; u32 [[0xDCBEA0]+0x20]+0x294'
    $n = @($v | % { if ("$_" -match '^\s*(-?\d+)') { [int64]$Matches[1] } else { $null } })
    [pscustomobject]@{ Open = $n[0]; Group = $n[1]; Id = $n[2]; Text = ('open {0} group 0x{1:X} id {2}' -f $n[0], $n[1], $n[2]) }
}
# Bug 2 (16 Dec 2026): $Guest joins $HostI's game from a game of its own at a $Moment, answering Yes. Both play their own
# single-player game first (Solo-NewGame2 unless -NoSetup). Moments: Play, Menu (inventory open), Event (tr08's Demo 2),
# Door (a warp starts as Yes is answered), GameOver (its game over screen), TitleRead (back at the title, its save file
# being read: "Loading content"). Result: joined or backed out, seconds, any message box left open, the host unfrozen.
function Join-FromGame([ValidateSet('Play', 'Menu', 'Event', 'Door', 'GameOver', 'TitleRead', 'TitleNotice', 'TitleHold')][string]$Moment, [string]$Guest = 'B',
    [string]$HostI = 'A', [switch]$NoSetup) {
    $r = [ordered]@{ Moment = $Moment; Reach = $null; Outcome = $null; Sec = $null; GuestBox = $null; HostFrozen = $null; Notes = '' }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $NoSetup) {
        Stop-Both; Set-InviteInis; Start-Dormant | Out-Null; Wait-Titles 30 | Out-Null
        if ($Moment -like 'Title*') { Solo-NewGame $HostI | Out-Null } else { Solo-NewGame2 | Out-Null }
    }
    switch ($Moment) {
        'Menu' { Inv $Guest; $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and (PhaseNo $Guest) -notin 5, 11) { Start-Sleep -Milliseconds 100 } }
        'Event' { Warp $Guest 8 0; $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and -not (EventOf $Guest).InEvent) { Start-Sleep -Milliseconds 150 } }
        'GameOver' { SetHp $Guest 1; TestHit $Guest 1 3 7; $d = (Get-Date).AddSeconds(15); while ((Get-Date) -lt $d -and (PhaseNo $Guest) -ne 14) { Start-Sleep -Milliseconds 150 }; Start-Sleep 2 }
        { $_ -in 'TitleRead', 'TitleNotice', 'TitleHold' } {
            # The guest stays at its title (never read its saves): "Press any key" starts the read.
            $d = (Get-Date).AddSeconds(30); while ((Get-Date) -lt $d) { $t = TitleState $Guest; if ($t -and $t.State -ge 6) { break }; try { CoopSkip $Guest 1 } catch {}; Start-Sleep -Milliseconds 200 }
            Bot $Guest; Send-Re0Input -Keys Enter -TtlFrames 3 | Out-Null
            if ($Moment -eq 'TitleNotice') { $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and -not (($t = TitleState $Guest) -and $t.State -ge 8)) { Start-Sleep -Milliseconds 50 }; break }
            # Through the save notice (Enter) to "Loading content" (0x13: the read runs).
            $d = (Get-Date).AddSeconds(15)
            while ((Get-Date) -lt $d) { $t = TitleState $Guest; if ($t -and $t.State -ge 0x13) { break }; if ($t -and $t.State -ge 8 -and $t.State -lt 0x13) { Send-Re0Input -Keys Enter -TtlFrames 2 | Out-Null }; Start-Sleep -Milliseconds 40 }
            if ($Moment -eq 'TitleHold') {
                # Ted's stuck "Loading content": state 0x14 shows the box for a minimum time (+0x2BC, a float, counts down)
                # after the read is done (~1 s here, too short to hit). Held: once the read is over (0x1F, its box open),
                # timer 100000 frames and state 0x14 again: the save manager idle, a box open, the title in 0x14.
                $obj = TitleObj $Guest
                $d = (Get-Date).AddSeconds(10); while ((Get-Date) -lt $d -and (TitleState $Guest).State -lt 0x1F) { Start-Sleep -Milliseconds 50 }
                & $Insp -p $Guest ('write 0x{0:X} 00 50 C3 47 ; write 0x{1:X} 14 00 00 00' -f ($obj + 0x2BC), ($obj + 0x27C)) | Out-Null
                $r.Notes = 'title held at 0x14; '
            }
        }
    }
    $r.Reach = "{0} ({1}, phase {2}, title {3})" -f [math]::Round($sw.Elapsed.TotalSeconds, 1), (AreaOf $Guest), (PhaseNo $Guest), $(if ($t = TitleState $Guest) { '0x{0:X}' -f $t.State } else { '-' })
    $t0 = [Diagnostics.Stopwatch]::StartNew(); Invite $Guest $HostI
    $asked = Wait-Log $Guest 'Leave your game and join|guest: connected: the session is live' 10
    if ($Moment -eq 'Door') { Warp $Guest 7 0 }
    if ($asked -match 'Leave your game') { Answer $Guest $true }
    $d = (Get-Date).AddSeconds($(if ($Moment -eq 'TitleHold') { 12 } else { 45 }))
    while ((Get-Date) -lt $d) {
        if ((Wait-Log $Guest 'join: resumed' 0.01) -and (Wait-Log $HostI 'join: (resumed|the guest is in)' 0.01)) { $r.Outcome = 'joined'; break }
        if (Wait-Log $Guest 'join: backed out|couldn''t join|didn''t join' 0.01) { $r.Outcome = 'backed out'; break }
        Start-Sleep -Milliseconds 200
    }
    if (-not $r.Outcome) { $r.Outcome = 'STUCK' }
    if ($Moment -eq 'TitleHold') {
        # Held: the fix waits (no load) until the title's step ends; let it end and see the join through.
        $r.Notes += "held: {0} ({1}, box {2}); " -f $r.Outcome, (AreaOf $Guest), (Dlg $Guest).Text
        if ((AreaOf $Guest) -eq 'title') {
            & $Insp -p $Guest ('write 0x{0:X} 00 00 00 00' -f ((TitleObj $Guest) + 0x2BC)) | Out-Null
            $r.Outcome = $null; $d = (Get-Date).AddSeconds(30)
            while ((Get-Date) -lt $d) {
                if ((Wait-Log $Guest 'join: resumed' 0.01) -and (Wait-Log $HostI 'join: (resumed|the guest is in)' 0.01)) { $r.Outcome = 'joined after the release'; break }
                Start-Sleep -Milliseconds 200
            }
            if (-not $r.Outcome) { $r.Outcome = 'STUCK after the release' }
        }
    }
    $r.Sec = [math]::Round($t0.Elapsed.TotalSeconds, 1)
    Start-Sleep 2
    $box = Dlg $Guest; $r.GuestBox = $box.Text
    $r.HostFrozen = (GsFlags $HostI) -band 0x8000
    $r.Notes += "guest {0} phase {1}; host {2} phase {3}" -f (AreaOf $Guest), (PhaseNo $Guest), (AreaOf $HostI), (PhaseNo $HostI)
    [pscustomobject]$r
}
# Bug 2 (16 Dec 2026), Ted's stuck "Loading content": $HostI plays; $Guest (restarted, dormant, at its title) is invited
# with net_delay so its connection takes ~3 s. After our "Joining game" box shows, the title's read starts (state 0x13
# opens "Loading content" over our box), and 0x14 is held (its minimum time +0x2BC = 100000 frames: the read done, the save
# manager idle, the box open) as a player pressing a key at "Press any key" while joining. The old build loaded then and
# the box stayed open in the game. -Release lets the title go on after -HoldSec. Result: area, phase, box, times.
function Test-TitleBoxJoin([string]$Guest = 'B', [string]$HostI = 'A', [double]$HoldSec = 8, [switch]$NoRelease) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $r = [ordered]@{ Case = 'TitleBoxJoin'; Held = $null; Outcome = $null; Sec = $null; Box = $null; Notes = '' }
    Stop-I $Guest
    Set-CoopDebug $Guest "lobby=local`r`nlobby_port=$CoopPort`r`nlobby_dir=$(LobbyDir)`r`nname=$Guest`r`nnet_delay=3000"
    Start-DormantI $Guest | Out-Null; Wait-Titles 30 @($Guest) | Out-Null
    $o = TitleObj $Guest; Mark $Guest; Mark $HostI; Invite $Guest $HostI
    Wait-Log $Guest 'box "Joining game"' 10 | Out-Null
    & $Insp --write -p $Guest ('write 0x{0:X} 13 00 00 00' -f ($o + 0x27C)) | Out-Null
    $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and (TitleState $Guest).State -lt 0x14) { Start-Sleep -Milliseconds 10 }
    & $Insp --write -p $Guest ('write 0x{0:X} 00 50 C3 47' -f ($o + 0x2BC)) | Out-Null
    $r.Held = "{0:N1} s: title 0x{1:X}, {2}" -f $sw.Elapsed.TotalSeconds, (TitleState $Guest).State, (Dlg $Guest).Text
    $t0 = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds($HoldSec)
    while ((Get-Date) -lt $d) { if (Wait-Log $Guest 'join: resumed' 0.01) { break }; Start-Sleep -Milliseconds 200 }
    $r.Notes = "after {0:N1} s held: {1} phase {2}, {3}; " -f $t0.Elapsed.TotalSeconds, (AreaOf $Guest), (PhaseNo $Guest), (Dlg $Guest).Text
    if (-not $NoRelease -and (AreaOf $Guest) -eq 'title') {
        & $Insp --write -p $Guest ('write 0x{0:X} 00 00 00 00' -f ($o + 0x2BC)) | Out-Null
        $t0.Restart(); $d = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $d) { if (Wait-Log $Guest 'join: resumed' 0.01) { break }; Start-Sleep -Milliseconds 200 }
        $r.Notes += "released: {0:N1} s to the join; " -f $t0.Elapsed.TotalSeconds
    }
    Start-Sleep 1.5
    $r.Outcome = if (Wait-Log $Guest 'join: resumed' 0.01) { 'joined' } else { 'not joined' }
    $r.Box = (Dlg $Guest).Text; $r.Notes += "{0} phase {1}" -f (AreaOf $Guest), (PhaseNo $Guest)
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# Bug 3 (16 Dec 2026): $I saves at tr04's typewriter (T2; the room shows as tr1c) into slot 19, as in single player. Needs
# save_slot_only=19 in both inis (Fresh-Invite -Extra 'save_slot_only=19': any other slot is refused by the loader).
# Its own character gets $Ribbons ink ribbons (bag slot 5) unless -NoRibbon; F at (2627, 0, 100) facing 180; Enter
# through the messages; the save list's cursor (uGUISave +0x3D0 slot, +0x3D4 row) put on slot 19 by memory; the
# overwrite question's cursor (+0x3D8, 1 = Yes) by memory. Result: the log's save lines, the ribbons before and after
# on both PCs, both phases, the slot-19 header in the save file mirror.
function SaveScr([string]$I) { $l = & $Insp -p $I save; $o = if ($l -match 'object 0x([0-9A-F]+)') { [Convert]::ToInt64($Matches[1], 16) } else { 0 }
    [pscustomobject]@{ Line = $l; Obj = $o; Mode = $(if ($l -match 'mode (\d+)') { [int]$Matches[1] } else { 0 }); Step = $(if ($l -match 'step (\d+) slot') { [int]$Matches[1] } else { -1 }) } }
function Ribbons([string]$I, [int]$Char) { $l = @(& $Insp -p $I bag)[$Char]; $n = 0; foreach ($m in [regex]::Matches("$l", '\b55x(\d+)')) { $n += [int]$m.Groups[1].Value }; $n }
function LogTail([string]$I, [string]$Re, [int]$N = 60) { Get-Content "$CoopRoot\$I\enhanced.log" -Tail $N | Where-Object { $_ -match $Re } }
function Test-Typewriter([string]$I = 'B', [int]$Ribbons = 2, [switch]$NoRibbon, [switch]$NoWarp) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = Other $I
    $r = [ordered]@{ Saver = $I; Char = $null; Before = $null; After = $null; Saved = $null; Header = $null; Sec = $null; OtherPhase = $null; Notes = '' }
    $c = if ((WhoLine $I) -match ': plays Billy') { 1 } else { 0 }; $r.Char = @('Rebecca', 'Billy')[$c]
    if (-not $NoWarp -and (Room $I) -ne 28) { Warp $I 4 0; $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and -not ((Room $I) -eq 28 -and (PhaseNo $I) -eq 1)) { Start-Sleep -Milliseconds 150 } }
    if (-not $NoRibbon) { Act4 $I SetBagSlot $c 5 55 $Ribbons | Out-Null; Start-Sleep -Milliseconds 400 }
    $r.Before = "{0}: {1} / {2}: {3}" -f $I, (Ribbons $I $c), $o, (Ribbons $o $c)
    Tp $I 2627 0 100 180; Start-Sleep -Milliseconds 300
    $t0 = [Diagnostics.Stopwatch]::StartNew(); Bot $I; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    # The messages (phase 2) to the save screen's list (mode 4); its textures load first (up to ~12 s on a busy PC).
    $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) { $s = SaveScr $I; if ($s.Mode -eq 4) { break }; if ((PhaseNo $I) -eq 2) { K Enter 4 $I } else { Start-Sleep -Milliseconds 100 } }
    if ($s.Mode -ne 4) { $r.Saved = 'no save screen'; $r.Notes = (LogTail $I 'typewriter|save' 20) -join ' / '; $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1); return [pscustomobject]$r }
    $r.Notes += "list after {0:N1} s; " -f $t0.Elapsed.TotalSeconds
    # The file's header as the typewriter's read brought it; after the save the written one must be the same bytes.
    $hb = Join-Path $env:TEMP "re0-hdr-$I-before.bin"; $ha = Join-Path $env:TEMP "re0-hdr-$I-after.bin"
    & $Insp -p $I "dump [[0xDCC018]+0x20]+0x23A718 0xB0 $hb" | Out-Null
    & $Insp --write -p $I ('write 0x{0:X} 12 00 00 00 ; write 0x{1:X} 05 00 00 00' -f ($s.Obj + 0x3D0), ($s.Obj + 0x3D4)) | Out-Null
    K Enter 4 $I
    $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and -not (($s = SaveScr $I).Mode -eq 5 -and $s.Step -ge 1)) { Start-Sleep -Milliseconds 100 }
    & $Insp --write -p $I ('write 0x{0:X} 01 00 00 00' -f ($s.Obj + 0x3D8)) | Out-Null
    K Enter 4 $I
    # The save (mode 6) and its message, Enter on it; done when the screen is gone or back at the list.
    $d = (Get-Date).AddSeconds(30); $modes = @()
    while ((Get-Date) -lt $d) {
        $s = SaveScr $I; if ($modes.Count -eq 0 -or $modes[-1] -ne $s.Mode) { $modes += $s.Mode }
        if ($s.Mode -eq 0 -or ($s.Mode -eq 4 -and $modes -contains 6)) { break }
        if ((Dlg $I).Open -eq 1) { K Enter 4 $I } else { Start-Sleep -Milliseconds 150 }
    }
    $r.Notes += "modes {0}; " -f ($modes -join ' ')
    if ((SaveScr $I).Mode -ne 0) { K Esc 4 $I; $d = (Get-Date).AddSeconds(10); while ((Get-Date) -lt $d -and (PhaseNo $I) -ne 1) { if ((Dlg $I).Open -eq 1) { K Left 4 $I; K Enter 4 $I } else { Start-Sleep -Milliseconds 150 } } }
    & $Insp -p $I "dump [[0xDCC018]+0x20]+0x23A718 0xB0 $ha" | Out-Null
    $x = [IO.File]::ReadAllBytes($hb); $y = [IO.File]::ReadAllBytes($ha); $diff = @(0..0xAF | Where-Object { $x[$_] -ne $y[$_] } | ForEach-Object { '{0:X2}' -f $_ })
    $r.Header = if ($diff.Count -eq 0) { 'file header unchanged' } else { 'file header CHANGED at ' + ($diff -join ' ') }
    Remove-Item $hb, $ha -ErrorAction SilentlyContinue
    $r.Saved = (LogTail $I 'saves at a typewriter|system data|refused|typewriter: ' 80) -join ' / '
    $r.After = "{0}: {1} / {2}: {3}" -f $I, (Ribbons $I $c), $o, (Ribbons $o $c)
    $r.OtherPhase = "{0} phase {1}, {2} phase {3}" -f $I, (PhaseNo $I), $o, (PhaseNo $o)
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}
# Bug 3 (16 Dec 2026): $I (restarted unless -NoRestart, single player, invites on) loads slot $Slot through the title's
# menus, as a player does: Enter through "Press any key" and the save notices, Load Game (main menu cursor 0), the load
# list's cursor put on the slot by memory (uGUISave +0x3D0/+0x3D4), Enter, then Continue (title state 0x25). Not the bot's
# LoadSlot. Returns the trace and where the game starts.
function Load-TitleSlot([string]$I = 'B', [int]$Slot = 19, [switch]$NoRestart, [double]$TimeoutSec = 90) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $trace = @(); $last = ''; $placed = $false
    if (-not $NoRestart) { Stop-I $I; Start-DormantI $I | Out-Null; Wait-Titles 30 @($I) | Out-Null }
    Bot $I
    while ($sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
        $area = AreaOf $I
        if ($area -eq 'game' -and (PhaseNo $I) -eq 1) { break }
        if ($area -ne 'title') { Start-Sleep -Milliseconds 200; continue }
        $t = TitleState $I; $s = SaveScr $I; $box = Dlg $I
        $key = $null
        if ($t -and $t.State -eq 0x25) {
            # Continue / Restart / Back after the slot's read: Continue only for the wanted slot, else Esc (back to the list).
            $state = "title 0x25"; $key = if ($s.Line -match "slot $($Slot - 1)$") { 'Enter' } else { 'Esc' }
        }
        elseif ($s.Mode -gt 0) {
            $state = "save {0}/{1}" -f $s.Mode, $s.Step
            if ($s.Mode -eq 4 -and $s.Step -eq 0) {
                # The list resets its cursor while it opens and ignores keys for a moment: the cursor is written once
                # the list has settled, and Enter only while the view shows the wanted slot (never another one).
                if ($s.Line -match "slot $Slot row") { if (-not $placed) { $placed = $true; Start-Sleep -Milliseconds 300 }; $key = 'Enter' }
                else { Start-Sleep -Milliseconds 1200; & $Insp --write -p $I ('write 0x{0:X} {1:X2} 00 00 00 ; write 0x{2:X} 05 00 00 00' -f ($s.Obj + 0x3D0), ($Slot - 1), ($s.Obj + 0x3D4)) | Out-Null }
            }
            elseif ($box.Open -eq 1) { $key = 'Enter' }
        }
        elseif ($t) {
            $state = "title 0x{0:X}" -f $t.State
            $key = switch ($t.State) {
                7 { 'Enter' }
                0x20 { if ($t.Menu -gt 0) { 'Up' } else { 'Enter' } }
                default { if ($t.State -ge 8 -and $t.State -le 0x1F -and $box.Open -eq 1) { 'Enter' } else { $null } }
            }
        }
        if ($state -ne $last) { $trace += "{0:N1}:{1}" -f $sw.Elapsed.TotalSeconds, $state; $last = $state }
        if ($key) { Send-Re0Input -Keys $key -TtlFrames 4 | Out-Null; Start-Sleep -Milliseconds 650 } else { Start-Sleep -Milliseconds 150 }
    }
    "Load-TitleSlot ${I}: {0:N1} s [{1}] -> {2}" -f $sw.Elapsed.TotalSeconds, ($trace -join ' '), (WhoLine $I)
}

# ==== Hold to swap and the spectating label (16 Dec 2026, swap.h) ============================================# Reads EnhancedDebugState v3 (re0-inspect coop): the label and the indicator as drawn (text, alpha), the button's stage,
# the handshake, swaps done, the character this PC plays, the last refusal shown (swap::Refusal).
function SwapSt([string]$I) {
    $c = "$(& $Insp -p $I coop)"
    if ($c -match 'label "([^"]*)" alpha ([-\d.]+) \| swap hold (\S+) stage (\S+) swaps (\d+) plays (\S+) refusal (\d+) \| local "([^"]*)" ([-\d.]+) \| remote "([^"]*)" ([-\d.]+)') {
        [pscustomobject]@{ I = $I; Label = $Matches[1]; LabelA = [double]$Matches[2]; Hold = $Matches[3]; Stage = $Matches[4]; Swaps = [int]$Matches[5]
            Plays = $Matches[6]; Refusal = [int]$Matches[7]; Local = $Matches[8]; LocalA = [double]$Matches[9]; Remote = $Matches[10]; RemoteA = [double]$Matches[11] }
    }
}
# The switch-character button held for $Ms on $I (bot CoopTest 30: the loader's own hold, no window or key needed; returns at
# once); LetGoV lets it go early. KeyV holds the real V key through DirectInput instead (the keyboard path).
function HoldV([string]$I, [int]$Ms) { Act4 $I CoopTest 30 $Ms | Out-Null }
function LetGoV([string]$I) { Act4 $I CoopTest 30 0 | Out-Null }
function KeyV([string]$I, [int]$Ms) { Bot $I; Send-Re0Input -Keys V -TtlFrames ([int]($Ms * 60 / 1000)) | Out-Null }
# Who plays what where, on both PCs: controlled / partner, room, places.
function Ctl2 {
    foreach ($i in 'A', 'B') {
        $p = PlayersXZ $i; $s = SwapSt $i
        [pscustomobject]@{ I = $i; Plays = $p.controlled.Name; Config = $s.Plays; Room = (Room $i); At = "$($p.controlled.X),$($p.controlled.Z)"; Partner = $p.partner.Name; PartnerAt = "$($p.partner.X),$($p.partner.Z)"; Swaps = $s.Swaps }
    }
}
function Wait-Swaps([int]$N, [double]$TimeoutSec = 10) {
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) { if ((SwapSt A).Swaps -ge $N -and (SwapSt B).Swaps -ge $N) { return $true }; Start-Sleep -Milliseconds 100 }
    $false
}
# The label's alpha over $Ms (every ~100 ms): min, max and the text, to check the breathing (0.5..1.0, 2.6 s; 0.6 before 16 Dec 2026).
function LabelPulse([string]$I, [int]$Ms = 3000) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $a = @(); $text = ''
    while ($sw.ElapsedMilliseconds -lt $Ms) { $s = SwapSt $I; $a += $s.LabelA; $text = $s.Label; Start-Sleep -Milliseconds 80 }
    [pscustomobject]@{ I = $I; Label = $text; Min = [math]::Round(($a | Measure-Object -Minimum).Minimum, 2); Max = [math]::Round(($a | Measure-Object -Maximum).Maximum, 2); Samples = $a.Count }
}
# One swap: $First holds, then $Second after $GapMs (both for $HoldMs: 2 s asks since 17 Dec 2026, 3 s before; a request
# stays after the release); waits for the swap (or not). Returns the time from the first press to both swapped, both PCs'
# state after, and the swap log lines.
function Do-Swap([string]$First = 'A', [string]$Second = 'B', [int]$GapMs = 300, [int]$HoldMs = 2400, [switch]$ExpectRefusal) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $n = (SwapSt A).Swaps
    HoldV $First $HoldMs; Start-Sleep -Milliseconds $GapMs; HoldV $Second $HoldMs
    $ok = if ($ExpectRefusal) { [bool](Wait-Log A 'coop: swap: refused' ($HoldMs / 1000 + 3)) } else { Wait-Swaps ($n + 1) ($HoldMs / 1000 + 6) }
    $t = $sw.Elapsed.TotalSeconds
    LetGoV A; LetGoV B
    [pscustomobject]@{ Ok = $ok; Sec = [math]::Round($t, 1); A = (SwapSt A); B = (SwapSt B)
        LogA = @(LinesFrom A $global:M14Marks.A | Select-String 'coop: (swap|overlay|watch)' | % { $_.Line -replace '^.*?coop: ', '' })
        LogB = @(LinesFrom B $global:M14Marks.B | Select-String 'coop: (swap|overlay|watch)' | % { $_.Line -replace '^.*?coop: ', '' }) }
}
# The same-room cases (both play in one room): swaps in both orders, a cancel by either player, a cancel then a new
# hold, the real V key. One row per case: Ok, seconds, both PCs' character afterwards and the indicator as seen.
function Test-SwapRoom {
    $rows = @()
    $row = { param($case, $ok, $sec, $note) $c = Ctl2; [pscustomobject]@{ Case = $case; Ok = $ok; Sec = $sec; A = "$($c[0].Plays)@$($c[0].Room)"; B = "$($c[1].Plays)@$($c[1].Room)"; Swaps = $c[0].Swaps; Note = $note } }
    $r = Do-Swap A B; $rows += & $row 'A holds first' $r.Ok $r.Sec ''
    $r = Do-Swap B A; $rows += & $row 'B holds first (swap back)' $r.Ok $r.Sec ''
    # A request stays after the release: $c[0] holds 2.3 s and lets go; $c[1] holds 3 s later: the swap.
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $n = (SwapSt A).Swaps
    HoldV A 2300; Start-Sleep -Milliseconds 5300; $seen = SwapSt B; HoldV B 2300
    $ok = Wait-Swaps ($n + 1) 6; $rows += & $row 'A asks, lets go; B asks 3 s later' $ok ([math]::Round($sw.Elapsed.TotalSeconds, 1)) "B saw '$($seen.Remote)' $($seen.RemoteA)"
    foreach ($c in @(@('A', 'B'), @('B', 'A'))) {
        # $c[0] asks (shown on both), presses again (a short press cancels it); $c[1] asks after: no swap.
        $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $n = (SwapSt A).Swaps
        HoldV $c[0] 2300; Start-Sleep -Milliseconds 2600
        $seen = SwapSt $c[1]; HoldV $c[0] 250; Start-Sleep -Milliseconds 600; HoldV $c[1] 2300; Start-Sleep -Milliseconds 3200
        $after = SwapSt $c[1]; $ok = (SwapSt A).Swaps -eq $n -and (LinesFrom $c[0] $global:M14Marks[$c[0]] | Select-String 'pressed the button again: the request is cancelled')
        $rows += & $row "cancel by $($c[0])" ([bool]$ok) ([math]::Round($sw.Elapsed.TotalSeconds, 1)) "other saw '$($seen.Remote)' $($seen.RemoteA); then '$($after.Remote)' $($after.RemoteA)"
        HoldV $c[1] 250; Start-Sleep -Milliseconds 800 # its own request cancelled too
    }
    # A cancel, then a new hold by the same player: swaps.
    $sw = [Diagnostics.Stopwatch]::StartNew(); HoldV A 2300; Start-Sleep -Milliseconds 2600; HoldV A 250; Start-Sleep -Milliseconds 600
    $r = Do-Swap A B; $rows += & $row 'cancel by A, then hold again' $r.Ok ([math]::Round($sw.Elapsed.TotalSeconds, 1)) ''
    # The real V key (DirectInput, the keymap's key 16) on both.
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $n = (SwapSt A).Swaps; KeyV A 2600; Start-Sleep -Milliseconds 300; KeyV B 2600
    $ok = Wait-Swaps ($n + 1) 10; $rows += & $row 'real V key on both' $ok ([math]::Round($sw.Elapsed.TotalSeconds, 1)) ''
    Start-Sleep 2
    $rows
}

# A refused hold on $I: the button held 6 s (CoopTest 30), $During run $AtMs into it (the state that must refuse comes
# up before the 2 s mark), the refusal ($Expect: swap::Refusal) read from the log and EnhancedDebugState. Only the refusals
# that last show (17 Dec 2026): a spectator before the join (2), a split that keeps the characters (8). A menu, a door, a
# hit or an event wait instead: Wait-Swap.
# A request stays after the release since 17 Dec 2026 (it waits): a press again cancels it. Only where one is on (a short
# press without one toggles the watch).
function Clear-SwapRequests {
    $any = $false
    foreach ($i in 'A', 'B') { if ((SwapSt $i).Hold -in 'requesting', 'waiting') { HoldV $i 250; $any = $true } }
    if ($any) { Start-Sleep -Milliseconds 500 }
}
function Refuse-Swap([string]$Case, [string]$I, [int]$Expect, [scriptblock]$During = $null, [int]$AtMs = 1500, [string]$Also = '') {
    Clear-SwapRequests
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    HoldV $I 6000; if ($Also) { Start-Sleep -Milliseconds 200; HoldV $Also 6000 }
    if ($During) { Start-Sleep -Milliseconds ([Math]::Max(0, $AtMs - $sw.ElapsedMilliseconds)); & $During | Out-Null }
    $got = Wait-Log $I 'coop: swap: refused' 8; $t = $sw.Elapsed.TotalSeconds; $s = SwapSt $I
    LetGoV $I; if ($Also) { LetGoV $Also }
    $line = (LinesFrom $I $global:M14Marks[$I] | Select-String 'coop: swap: refused[^(]*' | select -First 1).Matches.Value -replace '^coop: swap: ', ''
    $swaps = (SwapSt A).Swaps
    [pscustomobject]@{ Case = $Case; I = $I; Ok = [bool]$got -and $s.Refusal -eq $Expect; Refusal = $s.Refusal; Expect = $Expect; Sec = [math]::Round($t, 1); Swaps = $swaps; Log = $line }
}
# Every refusal from a joined session (Join-Fast2), in one run. One row per case. Cases: menu, door, hurt (tr1f's enemies
# hit a player), event (tr00's Demo 29), story (the brake's split: one player waits), and with -GameOver a game over
# before the brake (both at the title after it; the brake's roles stay until the story ends the split, so it comes last
# otherwise). A spectating player (split 1, before Billy joins) is Refuse-Swap before Join-Fast2.
function Test-SwapRefusals([switch]$GameOver) {
    $rows = @(); $all = [Diagnostics.Stopwatch]::StartNew(); $t = @{}
    $lap = { param($n) $t[$n] = [math]::Round($all.Elapsed.TotalSeconds, 1) }
    Invincible A; Invincible B
    # Menu (17 Dec 2026: waits, no box): the inventory open on A (the host's own check), then on B (its frozen state on A).
    $rows += Wait-Swap 'menu (A in the inventory)' { Open-Inv A | Out-Null } { Close-Menu A | Out-Null }
    $rows += Wait-Swap 'menu (B in the inventory)' { Open-Inv B | Out-Null } { Close-Menu B | Out-Null }; & $lap menu
    # Door: A warps while both ask (the load waits it out, then the swap: apart, each into the other's room).
    $rows += Wait-Swap 'door (A warps)' { Warp A 7 } { Wait-RoomIn A 7, 31 20 | Out-Null } -HoldDuring
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0 }; Wait-RoomIn $i 7, 31 20 | Out-Null }
    Settle-All 15 | Out-Null; & $lap door
    # Hurt (tr1f, its enemies): a test hit (group 3 index 0: a knock back; 3/7 kills) on the asking player, then on the
    # other: the swap waits out the hit.
    Hp-Floor; Invincible A 0; Invincible B 0
    $rows += Wait-Swap 'hurt (A hit)' { TestHit A 1 3 0 } {} -HoldDuring
    Start-Sleep 2; $rows += Wait-Swap 'hurt (B hit)' { TestHit B 1 3 0 } {} -HoldDuring
    Invincible A; Invincible B; Hp-Floor 0 0 0 0; Start-Sleep 2; & $lap hurt
    if ($GameOver) {
        # Game over: B dies 2.5 s into A's hold (A sees the other player dying); both go to the title.
        $rows += Refuse-Swap 'game over (B dies, A holds)' A 7 { Invincible B 0; Hp-Floor 0 0 0 0 -NoStruggle; SetHp B 1; TestHit B 1 3 7 }; & $lap gameover
    }
    else {
        # Event: both into tr00 with T3's flags cleared: Demo 29 (the story's barrier), held during it.
        Away-Tr00 A; Away-Tr00 B; Reset-Tr00; Warp A 0 0; Start-Sleep -Milliseconds 400; Warp B 0 0
        $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and -not ((EventOf A).InEvent)) { Start-Sleep -Milliseconds 150 }
        $rows += Wait-Swap 'event (Demo 29)' {} { try { Skip-Event | Out-Null } catch {} } -NoSwapExpected; & $lap event
        # Story: the brake's split (the choice answered, Demo 13 skipped, the timer running): one player waits at the brake.
        $d = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $d) {
            if ((TimerTicks A) -gt 0 -and (TimerTicks B) -gt 0 -and (Wait-Settled 0.2)) { break }
            if ((PhaseNo A) -in 2, 5) { Answer-Choice A }
            if ((EventOf A).InEvent -or (EventOf B).InEvent) { try { Skip-Event | Out-Null } catch {} }; Start-Sleep -Milliseconds 300
        }
        Stop-Timer
        $rows += Refuse-Swap "story (brake split, A holds)" A 8
        $rows += Refuse-Swap 'story (brake split, B holds)' B 8; & $lap story
    }
    "Test-SwapRefusals: {0:N1} s (laps: {1})" -f $all.Elapsed.TotalSeconds, (($t.GetEnumerator() | sort Value | % { "$($_.Key) $($_.Value)" }) -join ', ') | Out-Host
    $rows
}# After a swap: the guest resyncs (a reconnect); the host's HelloReply gives it the character it plays now.
function Test-SwapResync {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $before = Ctl2; MarkBoth; Resync B
    $ok = Wait-Log B 'join: resumed with the host|session started as guest' 30; Start-Sleep 2; $after = Ctl2
    [pscustomobject]@{ Ok = [bool]$ok -and $before[1].Plays -eq $after[1].Plays -and $before[0].Plays -eq $after[0].Plays; Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
        Before = "A $($before[0].Plays) B $($before[1].Plays)"; After = "A $($after[0].Plays) B $($after[1].Plays)"
        Log = @(LinesFrom B $global:M14Marks.B | Select-String 'host gives us|assigned|playerChange|plays (Billy|Rebecca)' | select -First 4 | % { $_.Line -replace '^.*?coop: ', '' }) }
}
# ==== Session feedback 16 Dec 2026, A1 (17 Dec 2026): the waiting swap, the swap's camera, spectating across rooms ==========
# A swap that waits (no box): $Setup makes a passing refusal (a menu, a warp, a hit), both players ask, the swap must not
# happen while it lasts and no refusal box shows; $Clear ends it, and the swap must follow (unless -NoSwapExpected: an event
# that a skip ends with both still asking; then the requests are cancelled). -HoldDuring: $Setup runs after both asked.
function Wait-Swap([string]$Case, [scriptblock]$Setup, [scriptblock]$Clear, [switch]$HoldDuring, [switch]$NoSwapExpected, [double]$ClearAfterSec = 2.5) {
    Clear-SwapRequests
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $n = (SwapSt A).Swaps
    if (-not $HoldDuring) { & $Setup | Out-Null }
    HoldV A 2300; Start-Sleep -Milliseconds 200; HoldV B 2300; Start-Sleep -Milliseconds 2300
    if ($HoldDuring) { & $Setup | Out-Null }
    $askedAt = $sw.Elapsed.TotalSeconds
    Start-Sleep -Milliseconds ([int]($ClearAfterSec * 1000))
    $during = (SwapSt A).Swaps - $n
    $waits = @(foreach ($i in 'A', 'B') { LinesFrom $i $global:M14Marks[$i] | Select-String 'swap: (waits|this player held.*waits)' | % { "${i}: " + ($_.Line -replace '^.*?coop: swap: ', '') } })
    & $Clear | Out-Null
    $clearedAt = $sw.Elapsed.TotalSeconds
    $ok2 = if ($NoSwapExpected) { $true } else { Wait-Swaps ($n + 1) 12 }
    $swappedAt = $sw.Elapsed.TotalSeconds
    $boxes = @(foreach ($i in 'A', 'B') { LinesFrom $i $global:M14Marks[$i] | Select-String 'coop: swap: refused' | % { "${i}: " + ($_.Line -replace '^.*?coop: swap: ', '') } })
    Clear-SwapRequests # a request that still waits (no swap expected, or none came)
    $ok = ($HoldDuring -or $during -eq 0) -and $boxes.Count -eq 0 -and [bool]$ok2
    [pscustomobject]@{ Case = $Case; Ok = $ok; SwapsWhileBusy = $during; Boxes = ($boxes -join '; '); Waits = ($waits | Select-Object -First 3) -join '; '
        SwapAfterClearSec = if ($NoSwapExpected) { '-' } else { [math]::Round($swappedAt - $clearedAt, 1) }; Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# The camera (re0-inspect camera): the scene's cut, the cut shown (sScrManager +0x1E8), a cut asked for (sRoomControl +0x30)
# and the camera target (sGameInfo +0x58).
# The character change's filter too (veil.h): state (0 off, 1-2 start, 3 frozen frame, 4 fade-in, 5 end; '-' none), alpha.
function CamSt([string]$I) {
    $l = "$(& $Insp -p $I camera)"
    if ($l -match 'room (\S+) cut (-?\d+) shown (-?\d+) asked (-?\d+) target (-?\d+)') {
        $c = [pscustomobject]@{ I = $I; Room = $Matches[1]; Cut = [int]$Matches[2]; Shown = [int]$Matches[3]; Asked = [int]$Matches[4]; Target = [int]$Matches[5]; Filter = '-'; Alpha = 0.0 }
        if ($l -match 'filter (-?\d+) alpha ([-\d.]+)') { $c.Filter = $Matches[1]; $c.Alpha = [double]$Matches[2] }
        $c
    }
}
function CamText($c) { if ($c) { "$($c.Room) cut $($c.Cut) shown $($c.Shown) target $($c.Target)" } else { '-' } }
# Spectating across rooms (spectate.h Away; EnhancedDebugState v5): off / camera / follow / return, our character's room.
function AwaySt([string]$I) { $c = "$(& $Insp -p $I coop)"; if ($c -match 'away (\S+) room (-?\d+) called (\d+)') { [pscustomobject]@{ I = $I; Mode = $Matches[1]; Room = [int]$Matches[2]; Called = [int]$Matches[3]; Label = (SwapSt $I).Label } } }
# The switch-character button's short press (the watch's toggle), and SpectateStart / SpectateStop (bot CoopTest 61).
function WatchPress([string]$I) { HoldV $I 250; Start-Sleep -Milliseconds 450 }
function Spectate([string]$I, [switch]$Stop, [switch]$Waiting) { Act4 $I CoopTest 61 $(if ($Stop) { 0 } else { 1 }) $(if ($Waiting) { 1 } else { 0 }) | Out-Null }
function Wait-Away([string]$I, [string]$Mode, [double]$TimeoutSec = 15) { $d = (Get-Date).AddSeconds($TimeoutSec); while ((Get-Date) -lt $d) { if ((AwaySt $I).Mode -eq $Mode) { return $true }; Start-Sleep -Milliseconds 100 }; $false }
# The swap's camera, in one room and apart: before, each PC's camera follows its own character (shown = the cut at its
# place); after the swap each PC shows the cut the other PC showed for that character at that place (and its scene's cut);
# then the character is moved to the other zone and the camera follows. $Room / zones: tr22 (33), three cuts apart.
function Test-SwapCamera([int]$Room = 33, $Zones = @(@(7739, 130), @(6683, 11))) {
    $rows = @(); $sw = [Diagnostics.Stopwatch]::StartNew()
    Warp-Both $Room A | Out-Null; Wait-Settled 5 | Out-Null
    # (x, z): at the floor height each character stands on after the warp (a teleport off the floor leaves it floating:
    # the camera's zone test is a segment up from the position, it then missed the zones; 17 Dec 2026).
    $y = (PlayersXZ A).controlled.Y; $Zones = @(@($Zones[0][0], $y, $Zones[0][1]), @($Zones[1][0], $y, $Zones[1][1]))
    Tp A $Zones[0][0] $Zones[0][1] $Zones[0][2]; Tp B $Zones[1][0] $Zones[1][1] $Zones[1][2]; Start-Sleep -Milliseconds 1200
    $before = @{ A = CamSt A; B = CamSt B }
    $r = Do-Swap A B; Start-Sleep -Milliseconds 700
    $after = @{ A = CamSt A; B = CamSt B }
    $ok = $r.Ok -and $after.A.Shown -eq $before.B.Shown -and $after.B.Shown -eq $before.A.Shown -and $after.A.Cut -eq $after.A.Shown -and $after.B.Cut -eq $after.B.Shown -and
        $before.A.Shown -ne $before.B.Shown -and $after.A.Target -eq 0 -and $after.B.Target -eq 0
    $asked = @(foreach ($i in 'A', 'B') { LinesFrom $i $global:M14Marks[$i] | Select-String 'camera: cut \d+ asked for' | select -First 1 | % { "${i}: " + ($_.Line -replace '^.*?coop: camera: ', '') } })
    $rows += [pscustomobject]@{ Case = 'one room'; Ok = $ok; Before = "A $(CamText $before.A) | B $(CamText $before.B)"; After = "A $(CamText $after.A) | B $(CamText $after.B)"; Log = $asked -join '; '; Sec = $r.Sec }
    # Follows: each new character to the other zone (where the other PC's camera showed its cut before).
    Tp A $Zones[0][0] $Zones[0][1] $Zones[0][2]; Tp B $Zones[1][0] $Zones[1][1] $Zones[1][2]; Start-Sleep -Milliseconds 1200
    $moved = @{ A = CamSt A; B = CamSt B }
    $rows += [pscustomobject]@{ Case = 'follows after the swap'; Ok = ($moved.A.Shown -eq $before.A.Shown -and $moved.B.Shown -eq $before.B.Shown); Before = ''; After = "A $(CamText $moved.A) | B $(CamText $moved.B)"; Log = ''; Sec = '' }
    # Apart: A in $Room, B in tr07 (31): each warps into the other's room, placed where the other had the character.
    Warp B 7 0; Wait-RoomIn B 7, 31 20 | Out-Null; Wait-Settled 5 | Out-Null; Start-Sleep -Milliseconds 800
    $before = @{ A = CamSt A; B = CamSt B }
    $r = Do-Swap B A; Wait-Settled 8 | Out-Null; Start-Sleep -Milliseconds 1500
    $after = @{ A = CamSt A; B = CamSt B }
    $ok = $r.Ok -and $after.A.Room -eq $before.B.Room -and $after.B.Room -eq $before.A.Room -and $after.A.Shown -eq $before.B.Shown -and $after.B.Shown -eq $before.A.Shown -and
        $after.A.Cut -eq $after.A.Shown -and $after.B.Cut -eq $after.B.Shown
    $asked = @(foreach ($i in 'A', 'B') { LinesFrom $i $global:M14Marks[$i] | Select-String 'camera: cut \d+ asked for|no camera zone holds' | select -First 1 | % { "${i}: " + ($_.Line -replace '^.*?coop: camera: ', '') } })
    $rows += [pscustomobject]@{ Case = 'apart'; Ok = $ok; Before = "A $(CamText $before.A) | B $(CamText $before.B)"; After = "A $(CamText $after.A) | B $(CamText $after.B)"; Log = $asked -join '; '; Sec = $r.Sec }
    "Test-SwapCamera: {0:N1} s" -f $sw.Elapsed.TotalSeconds | Out-Host
    $rows
}
# The place of $I's own character (players view: controlled or partner by name).
function OwnUnit([string]$I, [string]$Name) { $p = PlayersXZ $I; if ($p.controlled.Name -eq $Name) { $p.controlled } elseif ($p.partner.Name -eq $Name) { $p.partner } }
# Spectating across rooms: $S spectates $W (the button's watch, or SpectateStart with -Called), $W goes through $Rooms (warps)
# and one real door (tr07 -> tr06 at the end, -Door); after each, $S's PC must show $W's room with $W's character as its
# controlled unit and the camera on it (target 0, shown cut = scene cut), and $S's own character must stay hidden on $W's PC.
# Then: $W comes into $S's character's room (the follow ends there, the camera watch goes on: target 1, own character where
# it was), leaves again (follow), and $S stops it from another room (back into its room, its character at its place).
function Test-SpectateRooms([string]$S = 'B', [string]$W = 'A', [int[]]$Rooms = @(33, 34, 8), [switch]$Called, [switch]$Door) {
    $rows = @(); $all = [Diagnostics.Stopwatch]::StartNew()
    $sName = (PlayersXZ $S).controlled.Name; $wName = (PlayersXZ $W).controlled.Name
    $sRoom = Room $S; $own0 = OwnUnit $S $sName
    $row = { param($case, $ok, $sec, $note) [pscustomobject]@{ Case = $case; Ok = [bool]$ok; Sec = $sec; S = "$(Room $S) $((AwaySt $S).Mode) cam $(CamText (CamSt $S))"; Note = $note } }
    # Apart first: $W into the first room, then the watch / SpectateStart.
    $t = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    Warp $W $Rooms[0] 0; Wait-Room $W $Rooms[0] 20 | Out-Null
    if ($Called) { Spectate $S -Waiting } else { WatchPress $S }
    $ok = (Wait-Away $S 'follow' 5) -and (Wait-Room $S $Rooms[0] 20)
    Start-Sleep -Milliseconds 600
    $p = PlayersXZ $S; $c = CamSt $S
    $ok = $ok -and $p.controlled.Name -eq $wName -and $c.Target -eq 0 -and $c.Cut -eq $c.Shown
    $rows += & $row "start apart (W in $($Rooms[0]))" $ok ([math]::Round($t.Elapsed.TotalSeconds, 1)) "controlled $($p.controlled.Name); label '$((AwaySt $S).Label)'; on W: $(PartnerLine $W)"
    foreach ($room in $Rooms[1..($Rooms.Count - 1)] + $(if ($Door) { @(7) } else { @() })) {
        $t = [Diagnostics.Stopwatch]::StartNew()
        Warp $W $room 0; Wait-RoomIn $W @($room, $(if ($room -eq 7) { 31 } else { $room })) 20 | Out-Null
        $ok = Wait-RoomIn $S @((Room $W)) 20; Start-Sleep -Milliseconds 500
        $p = PlayersXZ $S; $c = CamSt $S; $wp = (PlayersXZ $W).controlled
        $near = [math]::Abs($p.controlled.X - $wp.X) + [math]::Abs($p.controlled.Z - $wp.Z) -lt 300
        $rows += & $row "W warps into $room" ($ok -and $p.controlled.Name -eq $wName -and $c.Target -eq 0 -and $c.Cut -eq $c.Shown -and $near) ([math]::Round($t.Elapsed.TotalSeconds, 1)) "S follows in $([math]::Round($t.Elapsed.TotalSeconds,1)) s; W at $([int]$wp.X),$([int]$wp.Z), S shows it at $([int]$p.controlled.X),$([int]$p.controlled.Z)"
    }
    if ($Door) {
        # A real door: tr07 -> tr06 (the zone at (4700, 0, 175) facing -x, Action).
        $t = [Diagnostics.Stopwatch]::StartNew(); Mark $S
        Tp $W 4700 0 175 -90; Start-Sleep -Milliseconds 300; Bot $W; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
        $ok = Wait-RoomIn $W 6, 30 20; $ok = $ok -and (Wait-RoomIn $S 6, 30 20)
        try { Skip-Event | Out-Null } catch {}
        $viaDoor = [bool](LinesFrom $S $global:M14Marks[$S] | Select-String 'the other player''s door to .* through it here too')
        $rows += & $row 'W through a door (tr07 -> tr06)' ($ok -and $viaDoor) ([math]::Round($t.Elapsed.TotalSeconds, 1)) "through the door here too: $viaDoor"
    }
    # $W into $S's character's room: the follow ends there; the camera watch goes on; $S's character where it was (within
    # 80: $W's warp arrives at the room's entry, by $S's character, and the players push apart).
    $t = [Diagnostics.Stopwatch]::StartNew()
    Warp $W $sRoom 0; Wait-RoomIn $W @($sRoom) 20 | Out-Null
    $ok = (Wait-Away $S 'camera' 20); Start-Sleep -Milliseconds 800
    $own = OwnUnit $S $sName; $c = CamSt $S; $p = PlayersXZ $S
    $at = [math]::Abs($own.X - $own0.X) + [math]::Abs($own.Z - $own0.Z)
    $rows += & $row "W comes into S's room ($sRoom)" ($ok -and $p.controlled.Name -eq $sName -and $c.Target -eq 1 -and $at -lt 80) ([math]::Round($t.Elapsed.TotalSeconds, 1)) "own at $([int]$own.X),$([int]$own.Z) (was $([int]$own0.X),$([int]$own0.Z)); on W: $(PartnerLine $W)"
    # ... leaves again: follow; $S stops from there: back home, at its place.
    $t = [Diagnostics.Stopwatch]::StartNew()
    Warp $W $Rooms[0] 0; Wait-Room $W $Rooms[0] 20 | Out-Null
    $ok = (Wait-Away $S 'follow' 10) -and (Wait-Room $S $Rooms[0] 20)
    $rows += & $row "W leaves again ($($Rooms[0]))" $ok ([math]::Round($t.Elapsed.TotalSeconds, 1)) ''
    $t = [Diagnostics.Stopwatch]::StartNew(); Start-Sleep -Milliseconds 500
    if ($Called) { Spectate $S -Stop } else { WatchPress $S }
    $ok = (Wait-Away $S 'off' 20) -and (Wait-RoomIn $S @($sRoom) 20); Start-Sleep -Milliseconds 700
    $own = OwnUnit $S $sName; $p = PlayersXZ $S; $c = CamSt $S
    $at = [math]::Abs($own.X - $own0.X) + [math]::Abs($own.Z - $own0.Z)
    $rows += & $row 'stop: back to its character' ($ok -and $p.controlled.Name -eq $sName -and $at -lt 80 -and $c.Target -eq 0 -and $c.Cut -eq $c.Shown) ([math]::Round($t.Elapsed.TotalSeconds, 1)) "own at $([int]$own.X),$([int]$own.Z); label '$((AwaySt $S).Label)'"
    "Test-SpectateRooms ($(if ($Called) { 'SpectateStart' } else { 'the button' })): {0:N1} s" -f $all.Elapsed.TotalSeconds | Out-Host
    $rows
}
# Item 21: dm0b T5's boost (flag 204) makes Billy wait: his PC spectates Rebecca ("Waiting for <name>") and follows her
# into dm02; the panel (Solve-Dm02), its events skipped, sets flag 192 (split 7): Billy is back at his place in dm0b in
# control, and Rebecca's PC spectates him. Both start in dm0b (flags 204/192/197 clear).
function Test-VentWait {
    $rows = @(); $sw = [Diagnostics.Stopwatch]::StartNew(); Ensure-Roles | Out-Null; $R = $RebI; $B = $BilI
    foreach ($f in 10, 192, 197, 196, 284, 54, 204) { Flag A $f 0 }; Flag A 48 1; Invincible A; Invincible B
    Warp $R 97 0; Warp $B 97 0; Wait-Room $R 97 30 | Out-Null; Wait-Room $B 97 30 | Out-Null; Wait-Settled 5 | Out-Null
    Start-Sleep -Milliseconds 300; $own0 = OwnUnit $B 'Billy'; MarkBoth
    $t = [Diagnostics.Stopwatch]::StartNew()
    Flag $R 204 1
    $ok = Wait-Away $B 'camera' 8
    $rows += [pscustomobject]@{ Case = 'flag 204: Billy watches Rebecca in dm0b'; Ok = $ok; Sec = [math]::Round($t.Elapsed.TotalSeconds, 1); Note = "label '$((AwaySt $B).Label)' cam $(CamText (CamSt $B)) state $(GsF $B)" }
    $t = [Diagnostics.Stopwatch]::StartNew()
    Warp $R 88 0; Wait-Room $R 88 20 | Out-Null
    $ok = (Wait-Away $B 'follow' 8) -and (Wait-Room $B 88 20); Start-Sleep -Milliseconds 600
    $p = PlayersXZ $B; $c = CamSt $B
    $rows += [pscustomobject]@{ Case = 'Rebecca into dm02: Billy''s PC follows'; Ok = ($ok -and $p.controlled.Name -eq 'Rebecca' -and $c.Cut -eq $c.Shown -and ((GsFlags $B) -band 0x40) -eq 0); Sec = [math]::Round($t.Elapsed.TotalSeconds, 1); Note = "B room $(Room $B), controlled $($p.controlled.Name), cam $(CamText $c), state $(GsF $B); on R: $(PartnerLine $R)" }
    $t = [Diagnostics.Stopwatch]::StartNew()
    Solve-Dm02 $R | Out-Host
    $d = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $d) {
        $sk = $false; try { $sk = Skip-Event } catch {}
        if ($sk) { continue }
        if ((PhaseNo $B) -eq 11) { CoopSkip $B 1; Start-Sleep -Milliseconds 800; continue }
        if ((Wait-Log $R 'is out of play: spectating' 0.05) -and (AwaySt $B).Mode -eq 'off' -and (Wait-Settled 0.5)) { break }
        Start-Sleep -Milliseconds 200
    }
    Start-Sleep -Milliseconds 800
    $own = OwnUnit $B 'Billy'; $p = PlayersXZ $B
    # Within 80: Rebecca comes back into dm0b by Billy, and the players push apart.
    $at = [math]::Abs($own.X - $own0.X) + [math]::Abs($own.Z - $own0.Z)
    $rows += [pscustomobject]@{ Case = 'the panel (flag 192): Billy back in dm0b'; Ok = ((Room $B) -eq 97 -and $p.controlled.Name -eq 'Billy' -and $at -lt 80 -and (Room $R) -eq 97 -and (Wait-Log $R 'is out of play: spectating' 0.01 -Any)); Sec = [math]::Round($t.Elapsed.TotalSeconds, 1); Note = "B $(Room $B) Billy at $([int]$own.X),$([int]$own.Z) (was $([int]$own0.X),$([int]$own0.Z)); R $(Room $R) $((PlayersXZ $R).controlled.Name); timer $(Timers)" }
    "Test-VentWait: {0:N1} s" -f $sw.Elapsed.TotalSeconds | Out-Host
    $rows
}
# The roles the story routes take for granted ($RebI plays Rebecca, $BilI Billy): a swap back when a test swapped them
# (both in one room, no story split on). Returns whether they are right.
function Ensure-Roles {
    Clear-SwapRequests
    if ((SwapSt $RebI).Plays -eq 'Rebecca') { return $true }
    if ((Room A) -ne (Room B)) { Warp-Both (Room A) A | Out-Null; Wait-Settled 5 | Out-Null }
    $r = Do-Swap A B
    "Ensure-Roles: swapped back ($($r.Sec) s): $RebI plays $((SwapSt $RebI).Plays)" | Out-Host
    (SwapSt $RebI).Plays -eq 'Rebecca'
}
# The veil (veil.h, 17 Dec 2026): the single-player character change's filter and sound around a watch's start and end
# and a swap. The filter on both PCs is sampled (camera view: state 3 the frozen frame, 4 the fade-in) until it is off;
# the log must give: out (the sound effects, the filter) -> the frozen frame (the change runs) -> fade-in -> done.
function Sample-Filter([string[]]$Is, [double]$Sec) {
    $seen = @{}; foreach ($i in $Is) { $seen[$i] = [Collections.Generic.List[string]]::new() }
    $d = (Get-Date).AddSeconds($Sec)
    while ((Get-Date) -lt $d) {
        foreach ($i in $Is) { $v = "$((CamSt $i).Filter)"; if ($seen[$i].Count -eq 0 -or $seen[$i][$seen[$i].Count - 1] -ne $v) { $seen[$i].Add($v) } }
    }
    $seen
}
function VeilLog([string]$I) { @(LinesFrom $I $global:M14Marks[$I] | Select-String 'coop: (veil|watch: watching|swap \d+ done|watch: back)' | % { $_.Line -replace '^.*?coop: ', '' }) }
# The veil's lines in order on $I; $Change: a line that must come after the frozen frame (and before the fade-in).
function VeilOrder([string[]]$Lines, [string]$Change = '') {
    $at = { param($p) for ($k = 0; $k -lt $Lines.Count; $k++) { if ($Lines[$k] -match $p) { return $k } }; -1 }
    $o = & $at 'veil: out'; $f = & $at 'veil: the frozen frame shows'; $i = & $at 'veil: fade-in'; $d = & $at 'veil: done'
    $ok = $o -ge 0 -and $f -gt $o -and $i -gt $f -and $d -gt $i
    if ($ok -and $Change) { $c = & $at $Change; $ok = $c -gt $f -and $c -lt $i }
    $ok
}
function Test-Veil([string]$W = 'A') {
    $rows = @(); $sw = [Diagnostics.Stopwatch]::StartNew(); $O = Other $W
    if ((Room A) -ne (Room B)) { Warp-Both (Room A) A | Out-Null; Wait-Settled 5 | Out-Null }
    $row = { param($case, $ok, $t, $seen, $lines, $other) [pscustomobject]@{ Case = $case; Ok = [bool]$ok; Sec = $t; Filter = ($seen -join ' '); Other = $other; Log = ($lines -join '; ') } }
    # 1. The watch's start in one room: the veil on $W only; the camera on the other's character after it.
    $t = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; WatchPress $W; $s = Sample-Filter @($W, $O) 2.5
    $l = VeilLog $W; $c = CamSt $W
    $rows += & $row "the watch ($W)" ((VeilOrder $l) -and $s[$W] -contains '3' -and $c.Target -eq 1 -and $c.Filter -eq '0' -and -not ($s[$O] -contains '3')) ([math]::Round($t.Elapsed.TotalSeconds, 1)) $s[$W] $l "on $O $($s[$O] -join ' ')"
    # 2. Its end.
    $t = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; WatchPress $W; $s = Sample-Filter @($W) 2.5
    $l = VeilLog $W; $c = CamSt $W
    $rows += & $row "the watch's end ($W)" ((VeilOrder $l) -and $s[$W] -contains '3' -and $c.Target -eq 0 -and $c.Filter -eq '0') ([math]::Round($t.Elapsed.TotalSeconds, 1)) $s[$W] $l ''
    # 3. A swap: on both PCs, the swap after the frozen frame.
    $t = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $r = Do-Swap A B; $s = Sample-Filter @('A', 'B') 2
    $la = VeilLog A; $lb = VeilLog B
    $ok = $r.Ok -and (VeilOrder $la 'swap \d+ done') -and (VeilOrder $lb 'swap \d+ done') -and (CamSt A).Filter -eq '0' -and (CamSt B).Filter -eq '0'
    $rows += & $row 'a swap (both)' $ok ([math]::Round($t.Elapsed.TotalSeconds, 1)) $s['A'] $la "B: $($s['B'] -join ' ') | $($lb -join '; ')"
    "Test-Veil: {0:N1} s" -f $sw.Elapsed.TotalSeconds | Out-Host
    $rows
}
# Item 18: split 5 (Route-Split5: Rebecca caged, her player spectates Billy's Centurion fight): both ask, the roles change
# hands (the Rebecca player plays Billy from where he was, the other spectates, Rebecca stays in the cage), and back.
function Test-SwapHandOver {
    $rows = @(); $sw = [Diagnostics.Stopwatch]::StartNew()
    foreach ($k in 1, 2) {
        $before = Ctl2; $spec = if ((SwapSt A).Label -match '^Spectating') { 'A' } else { 'B' }
        $r = Do-Swap A B; Start-Sleep -Milliseconds 1500
        $after = Ctl2; $specAfter = if ((SwapSt A).Label -match '^Spectating') { 'A' } else { 'B' }
        $rebOnPlayer = OwnUnit (Other $specAfter) 'Rebecca'
        $billy = @{ A = (OwnUnit A 'Billy'); B = (OwnUnit B 'Billy') }
        $gap = [math]::Abs($billy.A.X - $billy.B.X) + [math]::Abs($billy.A.Z - $billy.B.Z)
        $ok = $r.Ok -and $specAfter -ne $spec -and ((SwapSt (Other $specAfter)).Plays -eq 'Billy') -and $gap -lt 200
        $rows += [pscustomobject]@{ Case = "hand-over $k"; Ok = $ok; Sec = $r.Sec; Spectator = "$spec -> $specAfter"; Note = "plays: A $((SwapSt A).Plays) B $((SwapSt B).Plays); Billy A $([int]$billy.A.X),$([int]$billy.A.Z) B $([int]$billy.B.X),$([int]$billy.B.Z); Rebecca on the player's PC at $([int]$rebOnPlayer.X),$([int]$rebOnPlayer.Y),$([int]$rebOnPlayer.Z)"; Log = (@($r.LogA | ? { $_ -match 'done|refused|waits' }) -join '; ') }
    }
    "Test-SwapHandOver: {0:N1} s" -f $sw.Elapsed.TotalSeconds | Out-Host
    $rows
}
# ==== Open items day (16 Dec 2026): room objects the other player's action moves, variant flags, story paths ======
# The room objects (re0-inspect `objects`: arrange type 112 with a unit): id, slot, position, yaw, hide reasons, drawn.
function Objs([string]$I, [int]$Id = -1) { Insp $I objects | ? { $Id -lt 0 -or $_ -match "^obj $Id " } }
function ObjState([string]$I, [int]$Id) {
    $l = Objs $I $Id | Select-Object -First 1
    if ($l -match 'pos \(([-\d.]+),([-\d.]+),([-\d.]+)\) yaw ([-\d.]+) hide 0x([0-9A-F]+) drawn (\d)') {
        [pscustomobject]@{ X = [double]$Matches[1]; Y = [double]$Matches[2]; Z = [double]$Matches[3]; Yaw = [double]$Matches[4]; Hide = [Convert]::ToInt32($Matches[5], 16); Drawn = [int]$Matches[6] }
    }
}
function ObjText($o) { if ($o) { '({0:0},{1:0},{2:0}) yaw {3:0} hide 0x{4:X}' -f $o.X, $o.Y, $o.Z, $o.Yaw, $o.Hide } else { 'none' } }
function ObjSame($a, $b) { $a -and $b -and [math]::Abs($a.X - $b.X) -lt 1 -and [math]::Abs($a.Y - $b.Y) -lt 1 -and [math]::Abs($a.Z - $b.Z) -lt 1 -and [math]::Abs((Norm (($a.Yaw - $b.Yaw) * [math]::PI / 180))) -lt 0.02 -and (($a.Hide -band 2) -eq ($b.Hide -band 2)) }
# Starts trigger $Index of $I's room as if its condition fired there (bot CoopTest 19, through the co-op trigger hook).
function RunTrig([string]$I, [int]$Index) { Act4 $I CoopTest 19 $Index | Out-Null }
# Sets story flags on $I (they sync); $Flags: @{ id = value }.
function Set-Flags([string]$I, [hashtable]$Flags) { foreach ($k in $Flags.Keys) { Flag $I ([int]$k) ([int]$Flags[$k]) }; if ($Flags.Count) { Start-Sleep -Milliseconds 400 } }
# One action with room objects: both in $Room (warped, so the room's setup reads $Flags, set first), $Runner at $Tp
# (x, y, z, yaw) if given, the other at $OtherTp; $Runner starts trigger $Trigger (CoopTest 19); a message or choice
# on the runner is answered with $Keys, events are skipped (Skip-Event). Samples objects $Obj on both every ~250 ms
# until the runner is back in play and its objects have been still for 1.5 s; then both PCs' objects must agree.
# Returns a row: the runner's object before / after, the other PC's distinct states seen (a live move shows several).
function Test-ObjAction([int]$Room, [int]$Trigger, [int[]]$Obj, [string]$Runner = 'A', [hashtable]$Flags = @{}, [double[]]$Tp = @(), [double[]]$OtherTp = @(),
    [string[]]$Keys = @('Enter'), [int]$Entry = 0, [double]$TimeoutSec = 45, [switch]$NoWarp, [string]$Name = '', [int]$Via = -1) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $other = Other $Runner
    Invincible A 1; Invincible B 1   # a long examine in a room with enemies ended in a game over once (ch04)
    Set-Flags A $Flags
    # A warp into the loaded room is refused: -Via first (another room), so the room's setup reads $Flags again.
    if ($Via -ge 0) { Warp-Both $Via A 0 | Out-Null }
    if (-not $NoWarp) { Warp-Both $Room A $Entry | Out-Null }
    if ($Tp.Count -ge 3) { if ($Tp.Count -ge 4) { Tp $Runner $Tp[0] $Tp[1] $Tp[2] $Tp[3] } else { Tp $Runner $Tp[0] $Tp[1] $Tp[2] } }
    if ($OtherTp.Count -ge 3) { if ($OtherTp.Count -ge 4) { Tp $other $OtherTp[0] $OtherTp[1] $OtherTp[2] $OtherTp[3] } else { Tp $other $OtherTp[0] $OtherTp[1] $OtherTp[2] } }
    Start-Sleep -Milliseconds 400
    $before = @{}; foreach ($o in $Obj) { $before[$o] = @{ A = (ObjState A $o); B = (ObjState B $o) } }
    $setup = $sw.Elapsed.TotalSeconds
    MarkBoth; RunTrig $Runner $Trigger
    $seen = @{}; foreach ($o in $Obj) { $seen[$o] = [Collections.Generic.HashSet[string]]::new() }
    $last = @{}; $still = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds($TimeoutSec); $keysSent = 0; $t0 = [Diagnostics.Stopwatch]::StartNew()
    while ((Get-Date) -lt $d) {
        $changed = $false
        foreach ($o in $Obj) {
            $ra = ObjState $Runner $o; $rb = ObjState $other $o
            [void]$seen[$o].Add((ObjText $rb))
            if ((ObjText $ra) -ne $last[$o]) { $changed = $true; $last[$o] = ObjText $ra }
        }
        if ($changed) { $still.Restart() }
        $p = PhaseNo $Runner
        # A message: Enter ends its text, the next one takes the choice's default (yes); $Keys go after the first.
        if (($p -in 2, 5 -or ($p -eq 7 -and ((Insp $Runner ui) -match 'msg vis 1'))) -and $keysSent -lt 20) { if ($keysSent -eq 0) { K Enter 4 $Runner } else { foreach ($k in $Keys) { K $k 4 $Runner } }; $keysSent++; $still.Restart(); continue }
        if ((EventOf $Runner).InEvent -or (EventOf $other).InEvent) { try { Skip-Event | Out-Null } catch { Write-Host $_ }; $still.Restart(); continue }
        if ($t0.Elapsed.TotalSeconds -gt 2.5 -and $still.Elapsed.TotalSeconds -gt 1.5 -and $p -eq 1 -and -not ((Insp $Runner threads) -match "T$Trigger ")) { break }
        Start-Sleep -Milliseconds 150
    }
    $rows = foreach ($o in $Obj) {
        $fa = ObjState A $o; $fb = ObjState B $o
        [pscustomobject]@{ Case = $(if ($Name) { $Name } else { "$(AreaCode $Room) T$Trigger" }); Runner = $Runner; Obj = $o
            Before = ObjText $before[$o][$Runner]; After = ObjText $(if ($Runner -eq 'A') { $fa } else { $fb })
            Other = ObjText $(if ($Runner -eq 'A') { $fb } else { $fa }); OtherSeen = $seen[$o].Count; Agree = (ObjSame $fa $fb)
            Moved = -not (ObjSame $before[$o][$Runner] $(if ($Runner -eq 'A') { $fa } else { $fb })); Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
    }
    $rows
}
function AreaCode([int]$Room) { $st = if ($Room -ge 141) { 'pl', 141 } elseif ($Room -ge 132) { 'bt', 132 } elseif ($Room -ge 99) { 'ch', 99 } elseif ($Room -ge 86) { 'dm', 86 } elseif ($Room -ge 36) { 'sh', 36 } else { 'tr', 0 }; '{0}{1:x2}' -f $st[0], ($Room - $st[1]) }

# One trigger run where both players already are: $Runner starts trigger $Trigger (CoopTest 19), its messages are answered
# (Enter, then $Keys), events skipped; until the runner is back in play with no T$Trigger thread for 1 s. Returns the
# phases each PC went through (distinct "phase N state 0xS" in order), the other PC's samples in a message or menu phase (2, 5), and times.
function Test-Action([int]$Trigger, [string]$Runner = 'A', [string[]]$Keys = @('Enter'), [double]$TimeoutSec = 40, [string]$Name = '') {
    $other = if ($Runner -eq 'A') { 'B' } else { 'A' }; $sw = [Diagnostics.Stopwatch]::StartNew()
    Invincible A 1; Invincible B 1 # the room's enemies (sh0e's lower floor) kill a player who rides into them
    MarkBoth; RunTrig $Runner $Trigger
    $ph = @{ A = [Collections.Generic.List[string]]::new(); B = [Collections.Generic.List[string]]::new() }; $otherMsg = 0; $keysSent = 0
    $d = (Get-Date).AddSeconds($TimeoutSec); $idle = [Diagnostics.Stopwatch]::StartNew(); $done = $false
    while ((Get-Date) -lt $d) {
        foreach ($i in 'A', 'B') { $s = (Phase $i) -replace '.*(phase -?\d+ main state 0x[0-9A-F]+).*', '$1'; if ($ph[$i].Count -eq 0 -or $ph[$i][$ph[$i].Count - 1] -ne $s) { $ph[$i].Add($s) } }
        if ((PhaseNo $other) -in 2, 5) { $otherMsg++ }
        $p = PhaseNo $Runner
        if (($p -in 2, 5 -or ($p -eq 7 -and ((Insp $Runner ui) -match 'msg vis 1'))) -and $keysSent -lt 20) { if ($keysSent -eq 0) { K Enter 4 $Runner } else { foreach ($k in $Keys) { K $k 4 $Runner } }; $keysSent++; $idle.Restart(); Start-Sleep -Milliseconds 250; continue }
        if ((EventOf $Runner).InEvent -or (EventOf $other).InEvent) { try { Skip-Event | Out-Null } catch { Write-Host $_ }; $idle.Restart(); continue }
        if ($p -ne 1 -or ((Insp $Runner threads) -match "T$Trigger ")) { $idle.Restart() }
        if ($sw.Elapsed.TotalSeconds -gt 1.5 -and $idle.Elapsed.TotalSeconds -gt 1.0) { $done = $true; break }
        Start-Sleep -Milliseconds 150
    }
    [pscustomobject]@{ Case = $(if ($Name) { $Name } else { "T$Trigger" }); Runner = $Runner; Done = $done; Keys = $keysSent
        RunnerPhases = ($ph[$Runner] -join ' > '); OtherPhases = ($ph[$other] -join ' > '); OtherInMsg = $otherMsg; Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# Mixed door skip leftover: a TriggerFired in the first ~0.7 s of the late player's door. $First skips its door (~1.5 s),
# $Late takes the full door, pressed $LateSec after $First's press, so $First's tr06 T8 (~1.9 s after its press) reaches
# $Late early in its door. Returns the late PC's door start and the T8 message time (its log), what it did with T8 and
# whether Movie 2 played there.
function Test-EarlyTrigger([string]$First = 'A', [double]$LateSec = 1.2) {
    $late = if ($First -eq 'A') { 'B' } else { 'A' }; $sw = [Diagnostics.Stopwatch]::StartNew()
    Reset-Tr07; Set-DoorSkip $First always; Set-DoorSkip $late off
    Tp $late 4550 0 300 -90 | Out-Null; Tp $First 4700 0 175 -90 | Out-Null; Start-Sleep -Milliseconds 300
    $setup = $sw.Elapsed.TotalSeconds; MarkBoth
    Bot $First; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; $t = [Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Milliseconds ([int]([math]::Max(0, $LateSec * 1000 - 250)))
    Tp $late 4700 0 175 -90 | Out-Null; Bot $late; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; $pressed = $t.Elapsed.TotalSeconds
    Wait-RoomIn $late 6, 30 40 | Out-Null; Start-Sleep -Seconds 2
    $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and ((EventOf A).InEvent -or (EventOf B).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 300 }
    $l = LogSince $late
    $door = $l | ? { $_ -match 'door: tr1f -> tr06' } | Select-Object -First 1; $fired = $l | ? { $_ -match "other player's trigger tr06 T8|replayed from the other player|replay of tr06 T8" } | Select-Object -First 1
    [pscustomobject]@{ First = $First; LatePressedSec = [math]::Round($pressed, 1); LateDoorStart = LogSec $door; T8AtLate = LogSec $fired; T8Late = ($fired -replace '^\[[^\]]+\] coop: story: ', '')
        Movie2Late = [bool]($l | ? { $_ -match 'Movie 2 .*(runs|plays here directly)|direct Movie 2' }); T8OwnLate = @($l | ? { $_ -match 'trigger tr06 T8 .* runs here' }).Count
        Over = [bool]($l | ? { $_ -match 'GameOver|game over' }); End = "A $(Room A) B $(Room B)"; Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# Mixed door skip leftover: a room load other than a door. $First warps into tr06 (entry 1; T8 runs there, flag 73 clear),
# $Late warps in $LateSec later, so T8's TriggerFired reaches it while it loads. Returns what the late PC did with T8.
function Test-WarpTrigger([string]$First = 'A', [double]$LateSec = 0.3) {
    $late = if ($First -eq 'A') { 'B' } else { 'A' }; $sw = [Diagnostics.Stopwatch]::StartNew()
    Reset-Tr07; $setup = $sw.Elapsed.TotalSeconds; MarkBoth
    Act $First WarpRoom -I0 6 -I1 1 | Out-Null; Start-Sleep -Milliseconds ([int]($LateSec * 1000)); Act $late WarpRoom -I0 6 -I1 1 | Out-Null
    Wait-RoomIn $late 6, 30 30 | Out-Null; Start-Sleep -Seconds 2
    $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and ((EventOf A).InEvent -or (EventOf B).InEvent)) { try { Skip-Event | Out-Null } catch {}; Start-Sleep -Milliseconds 300 }
    Start-Sleep -Seconds 1
    $l = LogSince $late; $lf = LogSince $First
    [pscustomobject]@{ First = $First; LateSec = $LateSec; T8Late = (($l | ? { $_ -match "other player's trigger tr06 T8|replayed from the other player|replay of tr06 T8" } | Select-Object -First 1) -replace '^\[[^\]]+\] coop: story: ', '')
        Movie2First = [bool]($lf | ? { $_ -match 'Movie 2 .*runs' }); Movie2Late = [bool]($l | ? { $_ -match 'Movie 2 .*(runs|plays here directly)|direct Movie 2' })
        T8OwnLate = @($l | ? { $_ -match 'trigger tr06 T8 .* runs here' }).Count; Over = [bool]($l + $lf | ? { $_ -match 'GameOver|game over' }); End = "A $(Room A) phase $(PhaseNo A) | B $(Room B) phase $(PhaseNo B)"
        Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# A stalled frame (Open items day, S1.warp-trigger's "T8 run 2"): both in tr06 with flag 73 set, where T8 (type 6, camera
# cut 0) restarts every frame and exits at once. Each PC's process is frozen $Ms (one game frame of $Ms) and resumed, then
# the other's. The restart after the stall is the same streak (the dedupe window counts a frame at most 200 ms): no
# "tr06 T8 ... runs here" after the first second on either PC. Before, the record expired in that frame and T8 went out
# as a new run (and the other PC replayed it). Warps both into tr06 entry 1 unless both are in it with flag 73 set.
function Test-TriggerStall([int]$Ms = 1500) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not ((Room A) -eq 30 -and (Room B) -eq 30 -and (FlagVal A 73) -eq 1 -and (FlagVal B 73) -eq 1)) {
        Flag A 73 1; Flag B 73 1; Start-Sleep -Milliseconds 300
        Act A WarpRoom -I0 6 -I1 1 | Out-Null; Act B WarpRoom -I0 6 -I1 1 | Out-Null
        Wait-RoomIn A 30 30 | Out-Null; Wait-RoomIn B 30 30 | Out-Null
    }
    # Both where Movie 2 leaves Billy (camera cut 0: the guest suppressed T8's restarts there in the failed run): one PC
    # runs the streak, the other suppresses it.
    Tp A 4640 0 203 -90 | Out-Null; Tp B 4590 0 203 -90 | Out-Null; Start-Sleep 1.5; MarkBoth
    $setup = $sw.Elapsed.TotalSeconds
    foreach ($i in 'B', 'A') { Suspend-I $i; Start-Sleep -Milliseconds $Ms; Resume-I $i; Start-Sleep 1.5 }
    $own = @(foreach ($i in 'A', 'B') { LogAfter $i 'trigger tr06 T8 .* runs here' 10 | % { "${i}: $($_ -replace '^\[(?:[\d:.]+\s+)?\s*([\d.]+)\s+\d+\].*', '$1')" } })
    $rep = @(foreach ($i in 'A', 'B') { LogAfter $i 'replayed from the other player' 10 | ? { $_ -match 'tr06 T8' } }).Count
    [pscustomobject]@{ Ms = $Ms; Runs = $own.Count; At = ($own -join ' '); Replays = $rep; End = "A $(Room A) phase $(PhaseNo A) | B $(Room B) phase $(PhaseNo B)"
        Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# ==== Open items day (16 Dec 2026): menus while the world runs, the results' counts, saves without a file =================
# The results' counts of $I (sGameInfo's GameState, +0x38): saves, play time (frames), kills, shots, recoveries.
function Counts([string]$I) {
    $v = @(& $Insp -p $I 'i32 [0xDCBE9C]+0x38 ; f32 [0xDCBE9C]+0x3C ; u16 [0xDCBE9C]+0x4A ; u16 [0xDCBE9C]+0x4C ; u16 [0xDCBE9C]+0x4E' | % { ($_ -split '\s+')[0] })
    [pscustomobject]@{ Saves = [int]$v[0]; Time = [double]$v[1]; Kills = [int]$v[2]; Shots = [int]$v[3]; Recoveries = [int]$v[4]; Line = "saves $($v[0]) kills $($v[2]) shots $($v[3]) rec $($v[4]) time $([int][double]$v[1])" }
}
# The F5 debug menu open (1) or closed (0) on $I, without the focus (bot CoopTest 42).
function DebugMenu([string]$I, [int]$Open) { Act4 $I CoopTest 42 $Open | Out-Null }
# The typewriter of tr04 (tr1c): $I stands at it facing it and presses F: "There is a typewriter." (phase 2). Warps there unless -NoWarp.
function Open-Typewriter([string]$I, [switch]$NoWarp) {
    if (-not $NoWarp -and (Room $I) -ne 28) { Warp $I 4 0; $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and -not ((Room $I) -eq 28 -and (PhaseNo $I) -eq 1)) { Start-Sleep -Milliseconds 150 } }
    Tp $I 2627 0 100 180; Start-Sleep -Milliseconds 300; Bot $I; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null; Wait-Phase $I 2 4
}
# The save screen (phase 6): through the typewriter's messages (an ink ribbon needed), or with -Debug the bot's SaveGame
# (debug action 20, anywhere, no ribbon). Returns when the list shows (uGUISave mode 4).
function Open-SaveScreen([string]$I, [switch]$Debug) {
    if ($Debug) { Bot $I; Send-Re0DebugAction -Action SaveGame | Out-Null }
    $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) { $s = SaveScr $I; if ($s.Mode -eq 4) { return $true }; if ((PhaseNo $I) -eq 2) { K F 4 $I } else { Start-Sleep -Milliseconds 150 } }
    $false
}
# Closes whatever menu phase $I is in (inventory, map, message, save screen, pause menu) with the story's Esc.
function Close-Any([string]$I, [double]$Sec = 8) {
    $d = (Get-Date).AddSeconds($Sec)
    while ((Get-Date) -lt $d) {
        if ((PauseMenuState $I) -eq '1') { CoopSkip $I 1; Start-Sleep -Milliseconds 500; continue }
        $ph = PhaseNo $I; if ($ph -eq 1 -and (MenuOf $I) -eq '-') { return $true }
        if ($ph -in 2, 5, 6, 11) { CoopSkip $I 1 }; Start-Sleep -Milliseconds 400
    }
    $false
}
# One case of a menu phase while the other player walks: $Open (param $M) opens it on $M; then $O walks for 1.2 s ($Act
# instead when given). Read on $M: the menu state, the pause mask, whether the other player's puppet moved there (the world
# runs), the menu player's own movement (must be 0: no input) with W held, the enemy inbox; then it is closed.
function PhaseCase([string]$M, [string]$What, [scriptblock]$Open, [scriptblock]$Act, [switch]$NoClose) {
    $O = Other $M; $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    $opened = & $Open $M; Start-Sleep -Milliseconds 500
    $ph = Phase $M; $menu0 = MenuOf $M; $mask0 = PauseModes $M
    $me0 = (PlayersXZ $M).controlled; $pup0 = (PlayersXZ $M).partner
    Hold W 800 $M
    $note = if ($Act) { "$(& $Act $M $O)" } else { Bot $O; Send-Re0Hold -Keys @('W') -Ms 1200 | Out-Null; '' }
    Start-Sleep -Milliseconds 400
    $me1 = (PlayersXZ $M).controlled; $pup1 = (PlayersXZ $M).partner; $menu1 = MenuOf $M; $mask1 = PauseModes $M; $ib = EnemyInbox $M
    $closed = if ($NoClose) { $null } else { Close-Any $M }
    Start-Sleep -Milliseconds 500
    $bad = @('A', 'B' | % { LogSince $_ | Select-String 'CRASH|ASSERT|fatal' | Select -First 1 | % { "$_" } }) | ? { $_ }
    [pscustomobject]@{ M = $M; What = $What; Opened = $opened; Phase = ($ph -replace '^room \S+ ', '' -replace ' state.*', ''); Menu = "$menu0>$menu1"; Mask = "$mask0>$mask1"
        PuppetMoved = [Math]::Abs($pup1.X - $pup0.X) + [Math]::Abs($pup1.Z - $pup0.Z); Moved = [Math]::Abs($me1.X - $me0.X) + [Math]::Abs($me1.Z - $me0.Z); Inbox = $ib
        Closed = $closed; Up = "$(IsUp A)/$(IsUp B)"; Bad = ($bad -join ' | '); BagsEq = ((BagLine A) -eq (BagLine B)); Note = $note; Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# --- One item box for both players (open items day, 16 Dec 2026; needs a mod with item_box) -------------------------
# A key through the story's injection (CoopTest 43): DirectInput code, state and buffered data (the inventory's command
# lists read the buffered data; the bot's key input doesn't reach them). 0x1C Enter, 0x01 Esc, 0xC8/0xD0/0xCB/0xCD arrows.
function BK([string]$I, [int]$Dik) { Act $I CoopTest 43 $Dik | Out-Null; Start-Sleep -Milliseconds 350 }
# Inventory flow switch (uGUISubMenu +0x2AC next / +0x290 = 7): 1 map, 2 options. Files: +0x290 = 4 (moveFileList).
function Inv-Next([string]$I, [int]$Next) { & $Insp -p $I --write write '[[0xDCEBD0]+0x60]+0x2AC' ('{0:X2}000000' -f $Next) | Out-Null; & $Insp -p $I --write write '[[0xDCEBD0]+0x60]+0x290' '07000000' | Out-Null }
function Open-Files([string]$I) { & $Insp -p $I --write write '[[0xDCEBD0]+0x60]+0x290' '04000000' | Out-Null }
function Open-Box([string]$I) { Bot $I; Send-Re0DebugAction -Action OpenItemBox | Out-Null; Wait-Phase $I 5 4 }
# CoopTest 44: the controlled character's bag slot $Slot into the open box, or with -Out the box's view slot into the bag.
function Box-Move([string]$I, [int]$Slot, [switch]$Out) { Act $I CoopTest 44 ($(if ($Out) { 0x100 } else { 0 }) + $Slot) | Out-Null; Start-Sleep -Milliseconds 300 }
# The box as the last itembox log line shows it ("(n slots) [id x count, ...]").
function BoxLine([string]$I) { (Get-Content "$CoopRoot\$I\enhanced.log" -Tail 6000 | Select-String 'itembox: (closed|opened|replaced|loaded|filled|new game)' | Select -Last 1).Line -replace '^.*itembox: ', '' }
# Inventory combine (open items day): the combine target cursor (uGUISubMenu +0x2B8, state 11) and a combine of bag slot
# $From into $To through the command list (cmd 1 Combine; cmd 2 is the 3D check view, whose arrows rotate the model).
function CombineCur([string]$I) { [int]((& $Insp -p $I 'i32 [[0xDCEBD0]+0x60]+0x2B8') -split '\s+')[0] }
function CurKey([int]$C, [int]$T) { if ([int][Math]::Floor($C / 2) -lt [int][Math]::Floor($T / 2)) { 0xD0 } elseif ([int][Math]::Floor($C / 2) -gt [int][Math]::Floor($T / 2)) { 0xC8 } elseif ($C -lt $T) { 0xCD } else { 0xCB } }
function Inv-Combine([string]$I, [int]$From, [int]$To) {
    if ((InvState $I).State -eq 3) { BK $I 0xD0 }
    for ($k = 0; $k -lt 6 -and (InvState $I).Cur -ne $From; $k++) { BK $I (CurKey (InvState $I).Cur $From) }
    BK $I 0x1C; for ($k = 0; $k -lt 4 -and (InvState $I).Cmd -ne 1; $k++) { BK $I $(if ((InvState $I).Cmd -lt 1) { 0xD0 } else { 0xC8 }) }
    BK $I 0x1C; Start-Sleep -Milliseconds 300
    for ($k = 0; $k -lt 6 -and (CombineCur $I) -ne $To; $k++) { BK $I (CurKey (CombineCur $I) $To) }
    BK $I 0x1C; Start-Sleep -Milliseconds 1500; InvState $I
}
# The options save (op 3, slot 0x15) as leaving the Options list starts it (CoopTest 45; refused unless save_file=).
function Options-Save([string]$I) { Mark $I; Act4 $I CoopTest 45 | Out-Null; Wait-Log $I 'options are saved|CoopTest 45\): refused|didn.t start' 5 }
# ==== Open items day (16 Dec 2026): the live join (the host plays on during the guest's load) ==========
# Test-LiveJoin <What>: both in their own games (Solo-NewGame2; -NoSetup keeps the games), the guest invited, Yes; right
# after the answer the host does <What> while the guest loads: Idle, Walk (W 4 s), Shoot (tr07's enemies at HP 1, shots
# until 3 kills), Warp (the host into tr06 during the load), Event (the host into tr08: Demo 2 starts), Flag (flag 300 set).
# Reports the host's freeze (none expected), how far the host moved meanwhile, the guest's load and its own freeze, and
# Check-Agree after the join (flags, bags, rooms, HP, positions, no new mismatch).
# -Rejoin: from a session (Fresh-Invite: both past Billy's join), the guest quits, starts again and is invited back from
# its title (the mid-game join of a re-formed session).
function Test-LiveJoin([ValidateSet('Idle', 'Walk', 'Shoot', 'Warp', 'Event', 'Flag')][string]$What = 'Walk', [switch]$NoSetup, [switch]$NoAgree, [switch]$Rejoin) {
    $r = [ordered]@{ What = $What; Joined = $false; HostFrozen = $null; HostMoved = $null; GuestLoad = $null; GuestFrozen = $null; JoinSec = $null; Agree = $null; Sec = $null }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if ($Rejoin) {
        if (-not (Proc A) -or -not (Proc B)) { throw 'Test-LiveJoin -Rejoin: needs a session (Fresh-Invite)' }
        MarkBoth; Drop-I B Quit; [void](Wait-SessionEnd A 30); $p = Proc B; if ($p) { [void]$p.WaitForExit(15000) }
        Settle-All 20 @('A') | Out-Null
        Start-DormantI B | Out-Null; Wait-Titles 30 @('B') | Out-Null
    } elseif (-not $NoSetup) { Stop-Both; Set-InviteInis; Start-Dormant | Out-Null; Wait-Titles 30 | Out-Null; Solo-NewGame2 | Out-Null }
    if ($What -eq 'Shoot') { Prep-Fight A | Out-Null }
    if ($What -eq 'Event') { Flag A 73 0 } # tr06 T8 (Movie 2) runs again on the next entry
    $p0 = PlayerPos A; $k0 = @(Enemies A | ? { $_.Hp -gt 0 }).Count
    $t0 = [Diagnostics.Stopwatch]::StartNew(); Invite B A
    $asked = Wait-Log B 'Leave your game and join|guest: connected: the session is live' 15
    if ($asked -match 'Leave your game') { Answer B $true }
    [void](Wait-Log A 'join: (the guest joins|frozen for)' 15)
    switch ($What) {
        'Walk' { Bot A; Send-Re0Input -Keys W -TtlFrames 240 | Out-Null }
        'Shoot' { for ($n = 0; $n -lt 12; $n++) { Shoot A -1 3 1; Start-Sleep -Milliseconds 200 } }
        'Warp' { Warp A $(if ((Room A) -eq 33) { 34 } else { 33 }) 0 }
        'Event' { Warp A 6 1 }
        'Flag' { Flag A 300 1 }
    }
    $d = (Get-Date).AddSeconds(45)
    while ((Get-Date) -lt $d) { if ((Wait-Log B 'join: resumed' 0.01) -and (Wait-Log A 'join: (resumed|the guest is in)' 0.01)) { $r.Joined = $true; break }; Start-Sleep -Milliseconds 100 }
    $r.JoinSec = [math]::Round($t0.Elapsed.TotalSeconds, 1)
    $p1 = PlayerPos A; $r.HostMoved = [math]::Round([math]::Abs($p1.X - $p0.X) + [math]::Abs($p1.Z - $p0.Z))
    $f = Wait-Log A 'freeze: off after ([\d.]+) s \((resumed|the guest)' 0.01; $r.HostFrozen = if ($f -match 'after ([\d.]+) s') { [double]$Matches[1] } else { 0 }
    $f = Wait-Log B 'freeze: off after ([\d.]+) s \(resumed' 0.01; $r.GuestFrozen = if ($f -match 'after ([\d.]+) s') { [double]$Matches[1] } else { -1 }
    $l0 = Wait-Log B 'loading the host''s save record' 0.01; $l1 = Wait-Log B 'session started as guest' 0.01
    if ($l0 -and $l1) { $r.GuestLoad = [math]::Round((LogSec $l1) - (LogSec $l0), 2) }
    if ($What -eq 'Event') { Settle-All 30 | Out-Null }
    if ($What -eq 'Shoot') { $r.What = "Shoot (live enemies $k0 -> $(@(Enemies A | ? { $_.Hp -gt 0 }).Count))" }
    if (-not $NoAgree) { $a = @(Check-Agree 8 3); $r.Agree = if ($a.Count) { $a -join '; ' } else { 'ok' } }
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}

# Split 3 (tr00's "who stays behind?", the brake's timer): from a session past Billy's join, both into tr00 (flags of the
# choice cleared), the choice answered by whichever PC shows it (Enter: the first answer), Demo 13 skipped, until the timer
# runs on both. Rebecca waits, Billy plays. Seconds, or -1.
function Route-Split3([double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invincible A 1; Invincible B 1
    Away-Tr00 'A'; Away-Tr00 'B'; Reset-Tr00; Warp A 0 0; Start-Sleep -Milliseconds 400; Warp B 0 0
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if ((TimerTicks A) -gt 0 -and (TimerTicks B) -gt 0 -and (Wait-Settled 0.2)) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        foreach ($i in 'A', 'B') { if ((PhaseNo $i) -in 2, 5 -and (StateOf $i).Status -notmatch 'chooses') { K Enter 4 $i } }
        if ((EventOf A).InEvent -or (EventOf B).InEvent) { try { Skip-Event | Out-Null } catch {} }
        Start-Sleep -Milliseconds 300
    }
    -1
}

# Open items day (16 Dec 2026): $Guest, in its own game (not linked), at tr04's typewriter's save screen when the invite
# comes. $When: List (the save list open; the question answered Yes by the bot), ListKeys (the same, answered by keys: Left,
# Enter, as a player does, to see whether they reach the save screen under the box), Write (slot 19's save started, the
# invite sent at once: the question and the Yes land while the save worker runs). The list's cursor is put on slot 19 by
# memory before any key (no session yet: no save guard; slot 19 is the only one this pair may write).
function Test-SaveInvite([ValidateSet('List', 'ListKeys', 'Write')][string]$When = 'List', [string]$Guest = 'B', [string]$HostI = 'A', [switch]$NoSetup) {
    $r = [ordered]@{ When = $When; Screen = $null; Outcome = $null; JoinSec = $null; GuestBox = $null; Saved = $null; Notes = ''; Sec = $null }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $NoSetup) { Stop-Both; Set-InviteInis; Start-Dormant | Out-Null; Wait-Titles 30 | Out-Null; Title-ReadSaves $Guest | Out-Null; Solo-NewGame2 | Out-Null }
    $c = if ((WhoLine $Guest) -match ': plays Billy') { 1 } else { 0 }
    if ((Room $Guest) -ne 28) { Warp $Guest 4 0; $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and -not ((Room $Guest) -eq 28 -and (PhaseNo $Guest) -eq 1)) { Start-Sleep -Milliseconds 150 } }
    Act4 $Guest SetBagSlot $c 5 55 2 | Out-Null; Start-Sleep -Milliseconds 400
    Tp $Guest 2627 0 100 180; Start-Sleep -Milliseconds 300; Bot $Guest; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) { $s = SaveScr $Guest; if ($s.Mode -eq 4) { break }; if ((PhaseNo $Guest) -eq 2) { K Enter 4 $Guest } else { Start-Sleep -Milliseconds 100 } }
    if ($s.Mode -ne 4) { $r.Screen = 'no save screen'; return [pscustomobject]$r }
    & $Insp --write -p $Guest ('write 0x{0:X} 12 00 00 00 ; write 0x{1:X} 05 00 00 00' -f ($s.Obj + 0x3D0), ($s.Obj + 0x3D4)) | Out-Null
    $hash0 = SlotHash $Guest 19
    MarkBoth
    if ($When -eq 'Write') {
        K Enter 4 $Guest
        $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and -not (($s = SaveScr $Guest).Mode -eq 5 -and $s.Step -ge 1)) { Start-Sleep -Milliseconds 100 }
        & $Insp --write -p $Guest ('write 0x{0:X} 01 00 00 00' -f ($s.Obj + 0x3D8)) | Out-Null
        K Enter 4 $Guest; Invite $Guest $HostI
    } else { Invite $Guest $HostI }
    $r.Screen = "mode $((SaveScr $Guest).Mode)"
    $asked = Wait-Log $Guest 'Leave your game and join' 10
    $r.Screen += " -> asked: $((SaveScr $Guest).Line)"
    if ($asked) {
        if ($When -eq 'ListKeys') { K Left 4 $Guest; Start-Sleep -Milliseconds 200; K Enter 4 $Guest } else { Answer $Guest $true }
    }
    $t0 = [Diagnostics.Stopwatch]::StartNew(); $d = (Get-Date).AddSeconds(50)
    while ((Get-Date) -lt $d) {
        if (Wait-Log $Guest 'join: resumed' 0.01) { $r.Outcome = 'joined'; break }
        if (Wait-Log $Guest 'join: backed out|couldn''t join|didn''t join|declined' 0.01) { $r.Outcome = 'not joined'; break }
        Start-Sleep -Milliseconds 200
    }
    if (-not $r.Outcome) { $r.Outcome = "STUCK (area $(AreaOf $Guest), mode $((SaveScr $Guest).Mode))" }
    $r.JoinSec = [math]::Round($t0.Elapsed.TotalSeconds, 1)
    Start-Sleep 2; $r.GuestBox = (Dlg $Guest).Text
    $r.Saved = "slot 19 {0}" -f $(if ((SlotHash $Guest 19) -eq $hash0) { 'unchanged' } else { 'WRITTEN' })
    $r.Notes = ((LogAfter $Guest 'going to the title|save manager|save op|typewriter|leftover|box .*closed' 6) -join ' / ')
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}

# Open items day (16 Dec 2026): a re-form whose hand-back reload is held at the title. From a session, $Leaver goes into
# another room (tr21/tr22) and is killed; the stayer reloads itself through the title (SyncReloadWithPartnerAt). As soon
# as the stayer's title shows, it is held in its save step (0x13 -> 0x14 with a minimum time of 100000 frames: as a key at
# "Press any key" would start it, held) for $HoldSec, then released. Before, the reload gave up after 30 s and left the
# player at the title with no game. Result: what the stayer did, the reload time, where its partner ended up.
function Test-ReloadHold([string]$Leaver = 'A', [double]$HoldSec = 40) {
    $stayer = Other $Leaver; $sw = [Diagnostics.Stopwatch]::StartNew()
    $r = [ordered]@{ Leaver = $Leaver; Held = $null; Outcome = $null; Stayer = $null; Notes = ''; Sec = $null }
    if ((Room $Leaver) -eq (Room $stayer)) {
        $to = if ((Room $Leaver) -eq 34) { 33 } else { 34 }; Warp $Leaver $to 0
        $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and ((Room $Leaver) -ne $to -or (PhaseNo $Leaver) -ne 1)) { Start-Sleep -Milliseconds 200 }
        Settle-All 20 | Out-Null; Start-Sleep -Milliseconds 800
    }
    # The reload reaches a ready title in ~0.4 s, quicker than a memory hold can be put in: CoopTest 25 holds it instead
    # (the title counts as busy, as in a held save step).
    Act4 $stayer CoopTest 25 ([int]($HoldSec * 1000)) | Out-Null
    $lv = Who $Leaver; MarkBoth; Drop-I $Leaver Kill
    $d = (Get-Date).AddSeconds(30); while ((Get-Date) -lt $d -and (AreaOf $stayer) -ne 'title') { Start-Sleep -Milliseconds 30 }
    $r.Held = "title after {0:N1} s" -f $sw.Elapsed.TotalSeconds
    Start-Sleep -Milliseconds ([int](($HoldSec - 5) * 1000))
    $r.Notes = "{0} s into the hold: {1}; " -f ($HoldSec - 5), ((LogAfter $stayer 'hand-back' 3) -join ' / ')
    $l = Wait-Log $stayer 'hand-back: reloaded in (\d+) ms' 40
    $r.Outcome = if ($l) { $l -replace '^.*hand-back: ', '' } else { "not reloaded: area $(AreaOf $stayer)" }
    Settle-All 20 @($stayer) | Out-Null
    $s = Who $stayer; $r.Stayer = "{0} in {1}; partner {2} in {3} (left at {4})" -f $s.Ctrl, $s.CtrlRoom, $s.Partner, $s.PartnerRoom, $lv.CtrlRoom
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}

# Open items day (16 Dec 2026): the valve turn needs Rebecca to face the valve (kValveFacing, 80 degrees). In pl18's valve
# phase (flag 377), Rebecca's player ($I) at valve 1's stand point facing away (yaw +90, the stand's facing is -90), then
# 60 degrees off, then facing it: Action each time. Flags 378.. cleared first.
function Test-ValveFacing([string]$I = 'A') {
    $r = [ordered]@{ Away = $null; Off60 = $null; Facing = $null }
    foreach ($f in 378..381) { Flag $I $f 0 }; Start-Sleep -Milliseconds 600
    foreach ($c in @(@('Away', 90), @('Off60', -30), @('Facing', -90))) {
        Mark $I; Tp $I 421.6 2700 -5393.5 $c[1] | Out-Null; Start-Sleep 0.4; Bot $I; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
        $l = Wait-Log $I 'valve 1( \(flag|: Action)' 3
        $r[$c[0]] = if ($l -match 'facing (\d+) degrees away') { "refused ($($Matches[1]) deg)" } elseif ($l -match 'valve 1 \(flag') { 'turn started' } else { 'nothing' }
        if ($r[$c[0]] -eq 'turn started') { [void](Wait-Log $I 'valve 1 turned' 20) }
    }
    [pscustomobject]$r
}

# ==== Open items day: enemy attack effects, grabs (16 Dec 2026, t3/coop-enemies-4) ==========================================
# Fx-Case: Test-Pin in a room (owner A), then what each PC drew: the attack effects and routine spawns B played
# (HitEffect / EffectSpawn log lines, by function), and effect_log's spawn counts by caller on both PCs ($Range: a
# regex on "caller unit", e.g. '0x4D' for Cerberus's code). Needs effect_log=1 (Set-CoopKeep "effect_log=1").
function Fx-Case([string]$Code, [string]$Victim = 'B', [double]$Sec = 15, [string]$Range = '', [int[]]$Types = @(), [double]$VY = [double]::NaN, [switch]$NoWarp) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Test-Pin $Victim A -Sec $Sec -Code $Code -Types $Types -VY $VY -NoWarp:$NoWarp *>&1 | Select-Object -First 1 | Out-Host
    $sent = @(LogAfter A "fx: .* not sent" 1000).Count
    $played = LogAfter B "owner's (attack effect|spawn)" 1000 | % { if ($_ -match '\(type 0x\w+\): (.+?) \((-?\d+)') { "$($Matches[1]) $($Matches[2])" } elseif ($_ -match "spawn at (0x\w+) .*effect (\d+)") { "spawn $($Matches[1]) e$($Matches[2])" } } | Group-Object | % { "$($_.Name) x$($_.Count)" }
    $fa = FxCount A | ? { $Range -eq '' -or $_ -match $Range }; $fb = FxCount B | ? { $Range -eq '' -or $_ -match $Range }
    [pscustomobject]@{ Code = $Code; Victim = $Victim; Sec = [int]$sw.Elapsed.TotalSeconds; NotSent = $sent; PlayedOnB = ($played -join ', '); OwnerFx = ($fa -join ', '); OtherFx = ($fb -join ', ') } | Format-List | Out-String -Width 250
}
function Hex32([int]$v) { ([BitConverter]::GetBytes([int32]$v) | % { $_.ToString('X2') }) -join '' }
# An enemy's routine, sub, step 0 and arg 0 written on its owner: the sub starts from its first step (its checks run).
function Force-Sub([string]$I, [string]$Unit, [int]$R, [int]$S) { & $Insp -p $I --write write "0x$Unit+0x67A4" ((Hex32 $R) + (Hex32 $S) + (Hex32 0) + (Hex32 0)) | Out-Null }
# The first live enemy of $Type on $Owner starts routine 1 sub $Sub with $Victim $Dist in front of it, facing away (a
# grab from behind, the Eliminator's) or toward it (-Facing); $Victim's fight view for $Sec, cut into damage episodes.
function Grab-Force([string]$Owner, [string]$Victim, [int]$Type, [int]$Sub, [double]$Dist = 75, [double]$Sec = 10, [switch]$Facing) {
    $e = Ens $Owner | ? { $_.Type -eq $Type -and $_.Hp -gt 0 } | Select-Object -First 1
    if (-not $e) { return "no live enemy 0x$('{0:X2}' -f $Type)" }
    $yaw = $e.Yaw * [math]::PI / 180
    $vy = if ($Facing) { $e.Yaw + 180 } else { $e.Yaw }
    Tp $Victim ($e.X + $Dist * [math]::Sin($yaw)) $e.Y ($e.Z + $Dist * [math]::Cos($yaw)) $vy; Start-Sleep -Milliseconds 200
    MarkBoth; Force-Sub $Owner $e.Unit 1 $Sub
    $d = Join-Path $env:TEMP "re0-grab-$CoopTag"; New-Item -ItemType Directory -Force $d | Out-Null
    $p = Start-Process -FilePath $Insp -ArgumentList '-p', $Victim, '-t', $Sec, 'sample', 'fight', 50 -RedirectStandardOutput "$d\$Victim.txt" -NoNewWindow -PassThru
    $p.WaitForExit()
    $eps = @(Grab-Episodes "$d\$Victim.txt" 'controlled'); "slot $($e.Slot) sub ${Sub}: $($eps.Count) episode(s)"; $eps | ft -AutoSize | Out-String -Width 200
}
# The player-unit fields (refs) of $I's enemies of $Type every ~100 ms for $Sec: one line per change, with the time
# since the start. P = the partner (after a walk-out: the departed player's parked unit), C = the controlled unit.
function Watch-Refs([string]$I, [int]$Type, [double]$Sec = 8) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $last = @{}
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        foreach ($r in @(Refs $I | ? Type -eq $Type)) { $k = "$($r.R) $($r.Refs)"; if ($last[$r.Slot] -ne $k) { $last[$r.Slot] = $k; "{0,5:N1} s slot {1} r{2} {3}" -f $sw.Elapsed.TotalSeconds, $r.Slot, $r.R, $r.Refs } }
        Start-Sleep -Milliseconds 80
    }
}
# The owner of $Type's room walks out once it targets a player (any field but the last attacker); the stayer's refs
# timeline after its takeover: how long a field keeps the departed player's parked unit (P). Then the owner comes back.
function Retarget-Walk([int]$Type, [int]$OutRoom = 33, [double]$Sec = 6) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = AiOwner; if ($o -eq '-') { return "Retarget-Walk: no owner" }; $s = Other $o
    $room = Room $o; MarkBoth
    "owner ${o}: $(Wait-Targeting $o $Type)"; "owner refs: $((Refs $o | ? Type -eq $Type | % { $_.Refs }) -join ' | ')"
    Warp $o $OutRoom; $t = Wait-Log $s 'took over' 15
    "$s took over: $(if ($t) { $t -replace '.*took over ', '' } else { 'NO TAKEOVER' })"; Watch-Refs $s $Type $Sec
    $re = LogAfter $s 'retarget' 20; if ($re) { $re }
    MarkBoth; Warp $o $room; Wait-Log $o 'took over' 20 | Out-Null; Wait-Settled 5 | Out-Null
    "Retarget-Walk 0x{0:X2}: {1:N1} s, crashes {2}" -f $Type, $sw.Elapsed.TotalSeconds, (Crashes)
}
# The Infected Bat's eight small bats on $I (its array +0x1416C): routine/sub, hp, x/y, and z when -Z; 'asleep' for hp -1.
function Bats([string]$I, [switch]$Brief) {
    $gb = Ens $I | ? Type -eq 0x3C | Select-Object -First 1; if (-not $gb) { return 'no Infected Bat' }
    $b = [Convert]::ToInt64($gb.Unit, 16) + 0x1416C
    $out = foreach ($k in 0..7) {
        $p = (& $Insp -p $I ("u32 0x{0:X}" -f ($b + 4 * $k))) -replace '.*\(0x([0-9A-F]+)\).*', '$1'; $u = [Convert]::ToInt64($p, 16)
        if ($u -eq 0) { 'null'; continue }
        $r = (& $Insp -p $I ("u32 0x{0:X}+0x67A4 ; u32 0x{0:X}+0x67A8 ; i32 0x{0:X}+0x1030 ; f32 0x{0:X}+0x40 ; f32 0x{0:X}+0x44 ; f32 0x{0:X}+0x48" -f $u)) | % { ($_ -split ' ')[0] }
        if ([int]$r[2] -lt 0) { 'asleep' } elseif ($Brief) { 'awake' } else { "r{0}/{1} hp{2} ({3:N0},{4:N0},{5:N0})" -f $r[0], $r[1], $r[2], [double]$r[3], [double]$r[4], [double]$r[5] }
    }
    $out -join ' | '
}
# Samples both PCs' bats every $Ms for $Sec: the times each PC had some awake, and the most awake at once.
function Watch-Bats([double]$Sec = 30, [int]$Ms = 1000) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $lines = @()
    while ($sw.Elapsed.TotalSeconds -lt $Sec) {
        $a = Bats A; $b = Bats B
        $na = ([regex]::Matches($a, 'hp\d')).Count; $nb = ([regex]::Matches($b, 'hp\d')).Count
        if ($na -gt 0 -or $nb -gt 0) { $lines += "{0,5:N1} s A {1} awake, B {2} awake | A {3} || B {4}" -f $sw.Elapsed.TotalSeconds, $na, $nb, $a, $b }
        Start-Sleep -Milliseconds $Ms
    }
    if ($lines) { $lines } else { "no bat awake on either PC in $Sec s" }
}

# ==== The pause menu's Esc and Options, the reload after a death, in co-op (16 Dec 2026, Pause-Menu wiki page) =

# LoaderTest (bot debug action 21): 0 the report ("slot 16 step 0 pause 1 gui 3 row 1/3 opt 2 mgr 3 phase 1": tracked
# slot, reload step, sGamePause and uGUIPause states, our row/rows, the Options step (0 closed, 1 fading out, 2 open,
# 3 fading in), the Options manager's state, the room phase), 1 the game over for the controlled player (queued until a
# playable frame), 2 load slot $Arg (0..19) from the title, 3 forget the tracked slot.
function LoaderTest([string]$I, [int]$Op = 0, [int]$Arg = 0) { (Act $I LoaderTest -I0 $Op -I1 $Arg).Message }
function Wait-LoaderTest([string]$I, [string]$Re, [double]$Sec = 6) {
    $d = (Get-Date).AddSeconds($Sec); while ((Get-Date) -lt $d) { $r = LoaderTest $I; if ($r -match $Re) { return $r }; Start-Sleep -Milliseconds 100 }; "TIMEOUT($Re): $(LoaderTest $I)" }
# The screen fade's alpha (sFade's uGUIFade +0x274), the sound manager's pause byte (+0xED8), move line 22's flags (0x2:
# stopped) and the pause modes: what the pause menu's Options change.
function PauseScr([string]$I) {
    $r = @(& $Insp -p $I 'u32 [[0xDCBEA4]+0x20]+0x274 ; u8 [0xDD20A0]+0xED8 ; u32 [0xE2D434]+0x238 ; u32 [0xE2D434]+0x33D8D0')
    $v = @($r | % { if ($_ -match '\((0x[0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } elseif ($_ -match '=\s*(\d+)') { [uint32]$Matches[1] } else { 0 } })
    'alpha {0} snd {1} l22 0x{2:X} modes 0x{3:X}' -f ($v[0] -shr 24), $v[1], $v[2], $v[3]
}
function PauseOpt([string]$I) { if ((LoaderTest $I) -match 'opt (\d)') { [int]$Matches[1] } else { -1 } }
# The pause menu by Esc (the bot's DirectInput key), then its Options row (Down, Enter) until the list is open.
function Open-PauseEsc([string]$I) {
    for ($k = 0; $k -lt 3 -and (PauseMenuState $I) -ne '1'; $k++) { K Esc 4 $I; $d = (Get-Date).AddSeconds(2); while ((Get-Date) -lt $d -and (PauseMenuState $I) -ne '1') { Start-Sleep -Milliseconds 100 } }
    Wait-LoaderTest $I 'pause 1 gui 3' }
function Open-PauseOptions([string]$I) {
    $r = Open-PauseEsc $I; if ($r -notmatch 'row \d/3') { return "no Options row: $r" }
    if ($r -notmatch 'row 1/3') { K Down 4 $I }; K Enter 4 $I; Wait-LoaderTest $I 'opt 2' 8 }
# The in-game Options list's cursor (its list object +0x29C): 0 Enhanced, 1 Display, 2 Audio, 3 Controls, 4 Brightness,
# 5 Video, 6 Quit Game, 7 Back. Written, Enter picks that row (the list draws its highlight from it too).
function OptListCur([string]$I, [int]$Set = -1) {
    if ($Set -ge 0) { & $Insp -p $I --write write '[[[0xDCEBD0]+0x68]+0x15C]+0x29C' ('{0:X2}000000' -f $Set) | Out-Null }
    (& $Insp -p $I 'i32 [[[0xDCEBD0]+0x68]+0x15C]+0x29C') -replace ' .*', '' }
# ==== The Controls page in co-op (16 Dec 2026 evening feedback, items 5, 11, 19: Options Menu wiki page) ==========
# The Options manager on screen, as an inspector expression: the title's (its object +0x260) or the in-game one (sSubMenu
# +0x68). Its state (+0x54): 3 the list, 8/9 the Controls page opening/open.
function OptMgr([string]$I) { if ((AreaOf $I) -eq 'title') { $o = TitleObj $I; if ($o) { return ('[0x{0:X}+0x260]' -f $o) } }; '[[0xDCEBD0]+0x68]' }
function OptMgrState([string]$I) { [int]((& $Insp -p $I "i32 $(OptMgr $I)+0x54") -replace ' .*', '') }
# The pause menu's Options, then the Controls page (list row 3) until the manager waits on it (state 9).
function Open-PauseControls([string]$I) {
    $r = Open-PauseOptions $I; if ($r -notmatch 'opt 2') { return "no Options: $r" }
    Open-ListControls $I
}
# From the Options list (manager state 3): the cursor on Controls (row 3, read back before Enter: an Enter before the
# write lands picks another page), then Enter until the page is open (state 9).
function Open-ListControls([string]$I) {
    $cur = "[$(OptMgr $I)+0x15C]+0x29C" # the list's cursor
    for ($k = 0; $k -lt 3 -and (OptMgrState $I) -ne 9; $k++) {
        $d = (Get-Date).AddSeconds(3)
        while ((Get-Date) -lt $d) {
            if ((OptMgrState $I) -eq 3) { & $Insp -p $I --write write $cur '03000000' | Out-Null; if (((& $Insp -p $I "i32 $cur") -replace ' .*', '') -eq '3') { break } }
            Start-Sleep -Milliseconds 150
        }
        K Enter 6 $I; $d = (Get-Date).AddSeconds(3); while ((Get-Date) -lt $d -and (OptMgrState $I) -ne 9) { Start-Sleep -Milliseconds 100 }
    }
    "manager state $(OptMgrState $I)"
}
# The control types: sGameConfig's (+0x34, saved in data0.bin), the pads' (sGamePad +0xBA0/+0xBA4), the keyboard type
# (+0xBB8), and whether player 1's controls slot (+0xC24) holds the no-input pad (sGamePad +0xC34: the co-op menu's
# pad block) or the game's own.
function ControlTypes([string]$I) {
    $v = @(& $Insp -p $I 'i32 [0xDCC06C]+0x34 ; i32 [0xE2D7C8]+0xBA0 ; i32 [0xE2D7C8]+0xBA4 ; i32 [0xE2D7C8]+0xBB8 ; u32 [0xE2D7C8]+0xC24 ; u32 0xE2D7C8' | % { if ($_ -match '\((0x[0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } elseif ($_ -match '^\s*(-?\d+)') { [int64]$Matches[1] } else { -1 } })
    $slot = if ($v[4] -eq $v[5] + 0xC34) { 'no-input pad' } else { 'game' }
    "config $($v[0]) pads $($v[1])/$($v[2]) keyboard $($v[3]) slot $slot"
}
# On the open Controls page: its gamepad view (state 3), the type row (0), then Right ($Steps > 0) or Left, one press
# each; the page calls sGameConfig::setControlType on each (its job thread). The page opens on the keyboard view
# (state 4) when the last input was the keyboard, and the bot's keys are.
function Step-PageControlType([string]$I, [int]$Steps) {
    $page = "[$(OptMgr $I)+0x168]"
    & $Insp -p $I --write write "$page+0x270" '00000000' | Out-Null # the view the page goes back to (0 the gamepad's)
    & $Insp -p $I --write write "$page+0x268" '03000000' | Out-Null
    & $Insp -p $I --write write "$page+0x26C" '00000000' | Out-Null
    $key = if ($Steps -gt 0) { 'Right' } else { 'Left' }
    for ($k = 0; $k -lt [Math]::Abs($Steps); $k++) { K $key 4 $I; Start-Sleep -Milliseconds 700 }
    (& $Insp -p $I "i32 $page+0x274") -replace ' .*', ''
}
# Esc until the Controls page closed (its applyParam ran) and the list waits again (state 3).
function Leave-Controls([string]$I) {
    for ($k = 0; $k -lt 4 -and (OptMgrState $I) -ne 3; $k++) { K Esc 6 $I; $d = (Get-Date).AddSeconds(3); while ((Get-Date) -lt $d -and (OptMgrState $I) -ne 3) { if (-not (Proc $I)) { return 'GONE' }; Start-Sleep -Milliseconds 100 } }
    "manager state $(OptMgrState $I)"
}

# Quit Game on $I through the pause menu or its Options (Yes in the dialog); 10 s later where both are.
function Quit-Case([string]$I, [ValidateSet('pause', 'options')][string]$Via) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth
    # Each key waits for its effect (at ~5 fps, ted-inspiron, keys sent back to back were lost).
    if ($Via -eq 'options') {
        [void](Open-PauseOptions $I); $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and ((OptMgrState $I) -ne 3 -or (OptListCur $I 6) -ne '6')) { Start-Sleep -Milliseconds 150 }
    } else {
        [void](Open-PauseEsc $I)
        for ($k = 0; $k -lt 4 -and (LoaderTest $I) -notmatch 'row 2/3'; $k++) { K Down 6 $I; $d = (Get-Date).AddSeconds(2); while ((Get-Date) -lt $d -and (LoaderTest $I) -notmatch 'row 2/3') { Start-Sleep -Milliseconds 150 } }
    }
    for ($k = 0; $k -lt 3 -and (Dlg $I).Open -ne 1; $k++) { K Enter 8 $I; $d = (Get-Date).AddSeconds(4); while ((Get-Date) -lt $d -and (Dlg $I).Open -ne 1) { Start-Sleep -Milliseconds 150 } }
    K Left 8 $I; Start-Sleep -Milliseconds 1500; K Enter 8 $I
    $d = (Get-Date).AddSeconds(15); while ((Get-Date) -lt $d -and (AreaOf $I) -eq 'game') { Start-Sleep -Milliseconds 100 }
    $t = $sw.Elapsed.TotalSeconds; Start-Sleep 10
    "$I quit via ${Via}: left the game at {0:N1} s; now $I $(AreaOf $I), other $(AreaOf (Other $I)) room $(Room (Other $I)) | $(PauseScr $I)" -f $t
}
# After a game over: both left the game and play again (or $Sec passed); the PCs compared, hard resyncs and asserts counted.
function Wait-Reloaded([Diagnostics.Stopwatch]$Sw, [double]$Sec = 90) {
    $d = (Get-Date).AddSeconds($Sec); $left = @{}
    while ((Get-Date) -lt $d) { foreach ($i in 'A', 'B') { if ((AreaOf $i) -ne 'game') { $left[$i] = 1 } }; if ($left.Count -eq 2 -and (AreaOf A) -eq 'game' -and (AreaOf B) -eq 'game' -and (Wait-Settled 0.2)) { break }; Start-Sleep -Milliseconds 150 }
    $r = Check-Agree 4 1
    "both play {0:N1} s, rooms $(Room A)/$(Room B), agree [$($r -join ' ; ')], hard resync $(@('A','B' | % { LogSince $_ | Select-String 'hard resync' }).Count), asserts $(@('A','B' | % { LogSince $_ | Select-String 'CRASH|ASSERT' }).Count)" -f $Sw.Elapsed.TotalSeconds
}
# $V's game over (LoaderTest 1) with the host's tracked slot: both reload it and play on. -NoSlot forgets it first
# (both titles open their menus, as before the reload).
function Reload-Case([string]$V, [switch]$NoSlot) {
    if ($NoSlot) { [void](LoaderTest A 3); Start-Sleep -Milliseconds 300 }
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; [void](LoaderTest $V 1)
    if ($NoSlot) { $d = (Get-Date).AddSeconds(40); while ((Get-Date) -lt $d -and -not ((AreaOf A) -eq 'title' -and (AreaOf B) -eq 'title' -and (LogSince B | Select-String 'title hold ends'))) { Start-Sleep -Milliseconds 200 }
        return "titles after {0:N1} s: A 0x{1:X} B 0x{2:X}" -f $sw.Elapsed.TotalSeconds, (TitleState A).State, (TitleState B).State }
    Wait-Reloaded $sw
}

# ==== Follow-ups (16 Dec 2026): the item box one player's at a time, the blank-mirror guard, push blocks ==========================
# Item box lock tests (follow-ups, 16 Dec 2026). Item $Id (default 32, handgun ammo) is the one item both want.
# Box mode (item_box=box, a mod with the box rooms): with $global:BoxPointTrig set (tr04's box examine is T5), the box is
# asked for by the room's own box trigger (CoopTest 19: its lid, then save_point id | 0x80 asks for the lock), else by
# CoopTest 46. $global:BoxWaitMs: how long a case waits for the boxes to open (the lid takes ~1 s first).
$global:BoxPointTrig = -1; $global:BoxWaitMs = 1500
function Box-Lock([string]$I) { if ($global:BoxPointTrig -ge 0) { RunTrig $I $global:BoxPointTrig } else { Act4 $I CoopTest 46 | Out-Null } }
# On $I: how many stacks of $Id are in Rebecca's bag, Billy's bag and the box (as $I's log last showed it).
function ItemCount([string]$I, [int]$Id = 32) {
    $bags = BagLine $I; $nb = ([regex]::Matches($bags, "(?<![0-9])${Id}x\d+")).Count
    $box = BoxLine $I; $nx = ([regex]::Matches($box, "(?<![0-9])${Id}:\d+")).Count
    [pscustomobject]@{ I = $I; Bags = $nb; Box = $nx; Total = $nb + $nx }
}
function BoxOpenNow([string]$I) { (PhaseNo $I) -eq 5 }
# The view slot of item $Id in $I's open box (0..5), from its last "opened" line; -1 none.
function BoxSlotOf([string]$I, [int]$Id = 32) {
    $l = (Get-Content "$CoopRoot\$I\enhanced.log" -Tail 4000 | Select-String 'itembox: opened' | Select -Last 1).Line
    if ($l -notmatch '\[([^\[\]]*)\]\s*$') { return -1 }; $items = @($Matches[1] -split ' ' | ?{ $_ })
    for ($k = 0; $k -lt $items.Count -and $k -lt 6; $k++) { if ($items[$k] -like "${Id}:*") { return $k } }; -1
}
# The bag slot of $Id in $I's own character's bag (the controlled one: Rebecca on A, Billy on B here).
function BagSlotOf([string]$I, [int]$Id = 32) {
    $who = if ($I -eq 'A') { 'Rebecca' } else { 'Billy' }
    $l = (Insp $I bag | Select-String "^$who").Line; if ($l -notmatch 'slots (.*) personal') { return -1 }
    $s = @($Matches[1] -split ' ' | ?{ $_ }); for ($k = 0; $k -lt $s.Count; $k++) { if ($s[$k] -like "${Id}x*") { return $k } }; -1
}
# One case: $First asks for the box, $Second asks $GapMs later (-1: not at all). The one whose box opened takes item
# $Id; then $Second tries again after the first closed. Returns who opened, notes, counts on both PCs (Ok: one opened,
# and both PCs still have as many stacks of $Id as before, in bags and box, with the same bags).
function Test-BoxLock([string]$First, [string]$Second, [int]$GapMs = 0, [int]$Id = 32, [switch]$NoRetry) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $before = (ItemCount A $Id).Total; MarkBoth
    Box-Lock $First; if ($GapMs -gt 0) { Start-Sleep -Milliseconds $GapMs }; if ($GapMs -ge 0) { Box-Lock $Second }
    Start-Sleep -Milliseconds $global:BoxWaitMs
    $openF = BoxOpenNow $First; $openS = BoxOpenNow $Second
    $taker = if ($openF) { $First } elseif ($openS) { $Second } else { $null }
    $took = $false
    if ($taker) { $slot = BoxSlotOf $taker $Id; if ($slot -ge 0) { Box-Move $taker $slot -Out; $took = $true } }
    # The other one, if it opened too (the old dupe), takes the same item.
    $both = $openF -and $openS
    if ($both) { $o = Other $taker; $slot = BoxSlotOf $o $Id; if ($slot -ge 0) { Box-Move $o $slot -Out } }
    Start-Sleep -Milliseconds 500
    foreach ($i in $First, $Second) { if (BoxOpenNow $i) { Close-Any $i | Out-Null } }
    Start-Sleep -Milliseconds 800
    $notes = @('A', 'B' | % { $n = (LogSince $_ | Select-String 'item box: (the other player is using it|the host didn.t answer)' | Measure-Object).Count; "${_}:$n" }) -join ' '
    $ca = ItemCount A $Id; $cb = ItemCount B $Id
    [pscustomobject]@{ Case = "$First then $Second ($GapMs ms)"; Opened = "$(if ($openF) { $First })$(if ($openS) { $Second })"; Took = $took; Notes = $notes
        A = "bags $($ca.Bags) box $($ca.Box)"; B = "bags $($cb.Bags) box $($cb.Box)"; Ok = (-not $both -and $ca.Total -eq $before -and $cb.Total -eq $before -and ((BagLine A) -eq (BagLine B)))
        Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# Puts item $Id from $I's own bag back into the box through the lock.
function Box-PutBack([string]$I, [int]$Id = 32) {
    Box-Lock $I; if (-not (Wait-Phase $I 5 6)) { return "Box-PutBack: $I's box didn't open" }; Start-Sleep -Milliseconds 600
    $slot = BagSlotOf $I $Id; if ($slot -ge 0) { Box-Move $I $slot }; Start-Sleep -Milliseconds 400; Close-Any $I | Out-Null; Start-Sleep -Milliseconds 700
    "put back from $I (bag slot $slot): A $(BoxLine A) | B $(BoxLine B)"
}
# A save at tr04's typewriter into list slot $SlotIdx (0-based) of $I's save screen, ink ribbon given. Returns the save
# screen's last line and the log's save lines.
function TwSave([string]$I, [int]$SlotIdx = 17, [int]$Char = 0) {
    if ((Room $I) -ne 28) { Warp $I 4 0; $d = (Get-Date).AddSeconds(25); while ((Get-Date) -lt $d -and -not ((Room $I) -eq 28 -and (PhaseNo $I) -eq 1)) { Start-Sleep -Milliseconds 150 } }
    Act4 $I SetBagSlot $Char 5 55 2 | Out-Null; Start-Sleep -Milliseconds 400
    Tp $I 2627 0 100 180; Start-Sleep -Milliseconds 300; Bot $I; Send-Re0Input -Keys F -TtlFrames 6 | Out-Null
    $d = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $d) { $s = SaveScr $I; if ($s.Mode -eq 4) { break }; if ((PhaseNo $I) -eq 2) { K Enter 4 $I } else { Start-Sleep -Milliseconds 100 } }
    if ($s.Mode -ne 4) { return "no save screen ($((SaveScr $I).Line))" }
    & $Insp --write -p $I ('write 0x{0:X} {1:X2} 00 00 00 ; write 0x{2:X} 05 00 00 00' -f ($s.Obj + 0x3D0), $SlotIdx, ($s.Obj + 0x3D4)) | Out-Null
    K Enter 4 $I
    $d = (Get-Date).AddSeconds(5); while ((Get-Date) -lt $d -and -not (($s = SaveScr $I).Mode -eq 5 -and $s.Step -ge 1)) { Start-Sleep -Milliseconds 100 }
    & $Insp --write -p $I ('write 0x{0:X} 01 00 00 00' -f ($s.Obj + 0x3D8)) | Out-Null
    K Enter 4 $I; Start-Sleep 3
    "screen: $((SaveScr $I).Line)"
}
function FileHash([string]$P) { if (Test-Path $P) { (Get-FileHash $P -Algorithm SHA1).Hash.Substring(0, 12) } else { 'none' } }

# A pushable crate (sh0f, warp 51: obj 3 at (496, 600, 2280), pushed along x). Its position on $I.
function CratePos([string]$I, [int]$Id = 3) { $l = Objs $I $Id | Select-Object -First 1; if ($l -match 'pos \(([-\d.]+),([-\d.]+),([-\d.]+)\)') { , [double[]]@($Matches[1], $Matches[2], $Matches[3]) } }
# Puts $I against the crate's side to push it $Dir (-x from its +x side, +x from its -x side) and starts holding the
# movement key that pushes it that way there (camera-relative controls: PushKey) for $Ms (bot input; returns at once).
$script:PushKeys = @{}
function Start-Push([string]$I, [ValidateSet('-x', '+x')][string]$Dir, [int]$Ms = 2000, [int]$Id = 3, [string]$Key = '', [double]$DZ = 0) {
    $c = CratePos $I $Id
    $s = if ($Dir -eq '-x') { 1 } else { -1 }
    if (-not $Key) { $Key = $script:PushKeys["$I$Dir"] }
    Tp $I ($c[0] + $s * 124) $c[1] ($c[2] + $DZ) (-90 * $s)
    Start-Sleep -Milliseconds 250
    Bot $I; Send-Re0Input -Keys $Key -TtlFrames ([Math]::Min(300, [int]($Ms * 60 / 1000))) | Out-Null
}
# The key that pushes the crate $Dir for $I (found once per process and cached): each of S, W, A, D is held from the
# push spot until one moves the crate (a real push, which is fine: callers read the crate afterwards).
function PushKey([string]$I, [ValidateSet('-x', '+x')][string]$Dir, [int]$Id = 3) {
    if ($script:PushKeys["$I$Dir"]) { return $script:PushKeys["$I$Dir"] }
    foreach ($k in 'S', 'W', 'A', 'D') {
        $c0 = CratePos $I $Id
        Start-Push $I $Dir 2500 $Id $k
        Start-Sleep -Milliseconds 2700
        $c1 = CratePos $I $Id
        if ([Math]::Abs($c1[0] - $c0[0]) -gt 1) { $script:PushKeys["$I$Dir"] = $k; return $k }
    }
    $script:PushKeys["$I$Dir"] = 'W'; 'W'
}
# One push case in sh0f (both players there, joined): $Pusher pushes the crate $Dir; the other player meanwhile
# watches (none), is in the inventory (inv), or pushes the same crate from the other side (both) or beside it the same way
# (same; for both and same its key must be known,
# from an earlier case of that player and direction). Then the crate on both PCs: pass when the two agree (within 1 unit)
# and it moved (or both pushed).
function Test-Push([string]$Pusher = 'A', [ValidateSet('-x', '+x')][string]$Dir = '-x', [ValidateSet('none', 'inv', 'both', 'same')][string]$Other = 'none', [int]$Ms = 2000, [int]$Id = 3) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $o = if ($Pusher -eq 'A') { 'B' } else { 'A' }
    if ($Other -notin 'both', 'same') { Tp $o 250 600 2650 } # out of the crate's way (a push stops at the other player's character)
    PushKey $Pusher $Dir $Id | Out-Null
    Start-Sleep -Milliseconds 600
    $before = CratePos $Pusher $Id
    if ($Other -eq 'inv') { Open-Inv $o | Out-Null }
    if ($Other -eq 'same') {
        Start-Push $Pusher $Dir $Ms $Id '' -40; Start-Push $o $Dir $Ms $Id $script:PushKeys["$o$Dir"] 40
    }
    else { Start-Push $Pusher $Dir $Ms $Id }
    if ($Other -eq 'both') { Start-Push $o $(if ($Dir -eq '-x') { '+x' } else { '-x' }) $Ms $Id }
    Start-Sleep -Milliseconds ($Ms + 1600) # the push, the last slide and the host's grace (kPushGraceMs)
    $menu = if ($Other -eq 'inv') { "$o's menu $(MenuOf $o)" } else { '' }
    if ($Other -eq 'inv') { Close-Menu $o | Out-Null; Start-Sleep -Milliseconds 300 }
    $a = CratePos 'A' $Id; $b = CratePos 'B' $Id
    $same = [Math]::Abs($a[0] - $b[0]) -lt 1 -and [Math]::Abs($a[2] - $b[2]) -lt 1
    $moved = [Math]::Abs($a[0] - $before[0]) -gt 1 -or [Math]::Abs($a[2] - $before[2]) -gt 1
    '{0}: {1} pushes {2}, other {3}: crate {4:N1} -> A {5:N1} B {6:N1} {7} ({8:N1} s){9}' -f $(if ($same -and ($moved -or $Other -in 'both', 'same')) { 'PASS' } else { 'FAIL' }), $Pusher, $Dir, $Other, $before[0], $a[0], $b[0], $menu, $sw.Elapsed.TotalSeconds, $(if (-not $moved) { ' (not moved)' } else { '' })
}
# A crate pushed while the other player is in another room (tr21) and that player comes back: the pusher's PC sends it
# again (ResendRoomCrates), and the newcomer's crate is where the pusher's is, not where the room starts it.
function Test-PushRoomReturn([string]$Pusher = 'A', [ValidateSet('-x', '+x')][string]$Dir = '-x', [int]$Id = 3) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $o = if ($Pusher -eq 'A') { 'B' } else { 'A' }
    PushKey $Pusher $Dir $Id | Out-Null
    Warp $o 33; Wait-Room $o 33 20 | Out-Null
    Start-Push $Pusher $Dir 3000 $Id; Start-Sleep -Milliseconds 3500
    $pp = CratePos $Pusher $Id
    Warp $o 51; Wait-Room $o 51 20 | Out-Null; Start-Sleep -Milliseconds 1800 # kRoomCratesDelayMs and the send
    $a = CratePos 'A' $Id; $b = CratePos 'B' $Id
    '{0}: {1} pushed while {2} was away, {2} came back: A {3:N1} B {4:N1} (the pusher had {5:N1}) ({6:N1} s)' -f $(if ([Math]::Abs($a[0] - $b[0]) -lt 1 -and [Math]::Abs($a[0] - $pp[0]) -lt 1) { 'PASS' } else { 'FAIL' }), $Pusher, $o, $a[0], $b[0], $pp[0], $sw.Elapsed.TotalSeconds
}
# Every push case (both joined in sh0f: Warp-Both 51). The keys found are cached in this process; S / D were the ones
# on 16 Dec 2026 (-x / +x, both players).
function Test-PushAll {
    foreach ($c in @(@('A', '-x', 'none'), @('B', '+x', 'none'), @('B', '-x', 'none'), @('A', '+x', 'none'), @('A', '-x', 'inv'), @('B', '+x', 'inv'),
            @('A', '-x', 'both'), @('B', '-x', 'both'), @('A', '-x', 'same'), @('B', '+x', 'same'), @('A', '+x', 'same'), @('B', '-x', 'same'))) {
        Test-Push $c[0] $c[1] $c[2] 3000
    }
    Test-PushRoomReturn 'A' '-x'; Test-PushRoomReturn 'B' '+x'
}

# ==== Open items day: Marcus's leeches, the Centurion's Rebecca, the last effects and grabs (16 Dec 2026, t3/coop-enemies-5) ====
# Marcus's five leech slots (+0x73AC, stride 0x10) on $I: per slot its routine/sub, hp, x/y/z, act flag (P = 0xFFFF, parked in
# him) and Marcus's hide bit (H). One inspector call. Objects: Idx, Unit, R, Sub, Hp, X, Y, Z, Parked, Hidden.
function MarcusLeeches([string]$I) {
    $m = Ens $I | ? { $_.Type -eq 0x43 -and $_.Slot -ge 0 } | Select-Object -First 1; if (-not $m) { return }
    $u = [Convert]::ToInt64($m.Unit, 16)
    $ptrs = @(& $Insp -p $I ((0..4 | % { "u32 0x{0:X}" -f ($u + 0x73AC + 0x10 * $_) }) -join ' ; ') | % { [Convert]::ToInt64(($_ -replace '.*\(0x([0-9A-F]+)\).*', '$1'), 16) })
    foreach ($k in 0..4) {
        $p = $ptrs[$k]; if ($p -eq 0) { continue }
        $r = @(& $Insp -p $I ("u32 0x{0:X}+0x67A4 ; u32 0x{0:X}+0x67A8 ; i32 0x{0:X}+0x1030 ; f32 0x{0:X}+0x40 ; f32 0x{0:X}+0x44 ; f32 0x{0:X}+0x48 ; u32 0x{0:X}+0x67C4 ; u32 0x{0:X}+0xFC8" -f $p) | % { ("$_" -split '\s+')[0] })
        [pscustomobject]@{ Idx = $k; Unit = '{0:X8}' -f $p; R = [int]$r[0]; Sub = [int]$r[1]; Hp = [int]$r[2]; X = [int][double]$r[3]; Y = [int][double]$r[4]; Z = [int][double]$r[5]
            Parked = ([int64]$r[6] -eq 0xFFFF); Hidden = (([int64]$r[7] -band 2) -ne 0) }
    }
}
function LeechLine([string]$I) { (@(MarcusLeeches $I) | % { "#{0} r{1}/{2} hp{3} ({4},{5},{6}){7}{8}" -f $_.Idx, $_.R, $_.Sub, $_.Hp, $_.X, $_.Y, $_.Z, $(if ($_.Parked) { ' P' } else { '' }), $(if ($_.Hidden) { ' H' } else { '' }) }) -join ' | ' }
# Marcus in $Code (sh05 by default) armed, both warped in (A first: A owns), $Victim placed next to him, his leech armour (+0x6AB4)
# set to 3 and one shot from A: his pieces fly and the leeches are thrown. Then both PCs' leech slots every ~0.6 s for $Sec:
# per slot the owner's and the other PC's place, and the distance; then the hits from a leech each PC applied.
function Leech-Case([string]$Code = 'sh05', [string]$Victim = 'B', [double]$Sec = 20, [switch]$NoWarp) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    if (-not $NoWarp) { Arm-Room $Code -Types 0x43 | Out-Null; Warp-Both $id | Out-Host; Skip-All 10 1 | Out-Null }
    Hp-Floor
    $m = Ens A | ? { $_.Type -eq 0x43 -and $_.Hp -gt 0 } | Select-Object -First 1; if (-not $m) { return "Leech-Case: no live Marcus on A" }
    $far = Other $Victim
    Tp $Victim ($m.X + 60) $m.Y $m.Z; Tp $far ($m.X - 250) $m.Y $m.Z
    & $Insp -p A --write write "0x$($m.Unit)+0x6AB4" (Hex32 3) | Out-Null
    MarkBoth; Shoot A $m.Slot 3 1
    $t = [Diagnostics.Stopwatch]::StartNew(); $out = @()
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        $a = @(MarcusLeeches A); $b = @(MarcusLeeches B)
        $cells = foreach ($k in 1..4) {
            $x = $a | ? Idx -eq $k; $y = $b | ? Idx -eq $k
            if (-not $x -and -not $y) { continue }
            $d = if ($x -and $y) { [int][math]::Sqrt(($x.X - $y.X) * ($x.X - $y.X) + ($x.Z - $y.Z) * ($x.Z - $y.Z)) } else { '-' }
            "#$k A " + $(if ($x) { "r$($x.R)/$($x.Sub) hp$($x.Hp)$(if ($x.Parked) { 'P' })" } else { 'none' }) + " B " + $(if ($y) { "r$($y.R)/$($y.Sub) hp$($y.Hp)$(if ($y.Parked) { 'P' })" } else { 'none' }) + " d$d"
        }
        $out += "{0,5:N1} s {1}" -f $t.Elapsed.TotalSeconds, ($cells -join ' | ')
        Start-Sleep -Milliseconds 300
    }
    $out | Select-Object -Unique
    "A: $(@(LogAfter A 'leech|child 0x41' 8) -join ' / ')"
    "B: $(@(LogAfter B 'leech #|child 0x41|leeches made' 12) -join ' / ')"
    "Leech-Case {0}: {1:N1} s, crashes {2}" -f $Code, $sw.Elapsed.TotalSeconds, (Crashes)
}
# Marcus's leeches on both PCs sampled together (two 33 ms samplers, wall clock): for each of the other PC's leech samples, the
# owner's same slot at the same time minus a lag (0..500 ms, nearest sample); per slot the mean and max distance at the best lag.
function Leech-Drift([double]$Sec = 6, [string]$Owner = 'A') {
    $o = $Owner; $p = Other $Owner
    $mo = @{}; MarcusLeeches $o | % { $mo["0x$($_.Unit)"] = $_.Idx }; $mp = @{}; MarcusLeeches $p | % { $mp["0x$($_.Unit)"] = $_.Idx }
    $dir = Join-Path $env:TEMP "re0-ldrift-$CoopTag"; New-Item -ItemType Directory -Force $dir | Out-Null
    $pa = Start-Process -FilePath $Insp -ArgumentList '-p', $o, '-t', $Sec, 'sample', 'enemies', '33' -RedirectStandardOutput "$dir\o.txt" -NoNewWindow -PassThru
    $pb = Start-Process -FilePath $Insp -ArgumentList '-p', $p, '-t', $Sec, 'sample', 'enemies', '33' -RedirectStandardOutput "$dir\p.txt" -NoNewWindow -PassThru
    $pa.WaitForExit(); $pb.WaitForExit()
    $parse = { param($f, $map) foreach ($l in Get-Content $f) { if ($l -match '^(\d+) #\d+\s+type 0x41 .* hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) .* unit (0x[0-9A-F]+)') { $k = $map[$Matches[6]]; if ($null -ne $k) { [pscustomobject]@{ T = [long]$Matches[1]; I = $k; Hp = [int]$Matches[2]; X = [int]$Matches[3]; Z = [int]$Matches[5] } } } } }
    $so = @(& $parse "$dir\o.txt" $mo); $sp = @(& $parse "$dir\p.txt" $mp)
    foreach ($k in ($sp | Select-Object -ExpandProperty I -Unique | Sort-Object)) {
        $oo = @($so | ? I -eq $k); $pp = @($sp | ? I -eq $k); if (-not $oo) { "#${k}: no owner samples"; continue }
        $best = $null
        foreach ($lag in 0, 100, 200, 300, 400, 500) {
            $ds = foreach ($s in $pp) { $t = $s.T - $lag; $n = $oo | Sort-Object { [math]::Abs($_.T - $t) } | Select-Object -First 1; [math]::Sqrt(($n.X - $s.X) * ($n.X - $s.X) + ($n.Z - $s.Z) * ($n.Z - $s.Z)) }
            $m = ($ds | Measure-Object -Average -Maximum); if (-not $best -or $m.Average -lt $best.Mean) { $best = [pscustomobject]@{ Lag = $lag; Mean = [int]$m.Average; Max = [int]$m.Maximum } }
        }
        "#{0}: {1} samples, best lag {2} ms: mean {3} max {4} (hp owner {5} / here {6})" -f $k, $pp.Count, $best.Lag, $best.Mean, $best.Max, $oo[-1].Hp, $pp[-1].Hp
    }
}

# The Centurion's captive Rebecca (0x3B, its +0x6C98, hung from its joint 7) on $I: her layer-0 motion and frame, the
# Centurion's routine/sub and motion, her world place (+0xE0). Split 5 (Route-Split5).
function Captive([string]$I) {
    $c = Ens $I | ? { $_.Type -eq 0x3A -and $_.Slot -ge 0 } | Select-Object -First 1; if (-not $c) { return 'no Centurion' }
    $p = (& $Insp -p $I "u32 0x$($c.Unit)+0x6C98") -replace '.*\((0x[0-9A-F]+)\).*', '$1'; if ($p -eq '0x00000000') { return "C r$($c.R)/$($c.Sub) m$($c.Motion): no captive" }
    $v = @(& $Insp -p $I ("u16 {0}+0x4A4 ; f32 {0}+0x4EC ; f32 {0}+0xE0 ; f32 {0}+0xE4 ; f32 {0}+0xE8 ; u32 {0}+0xC" -f $p) | % { ("$_" -split '\s+')[0] })
    "C r{0}/{1} m{2} hp{3} | 3B m{4:X2} f{5:N0} at ({6:N0},{7:N0},{8:N0}){9}" -f $c.R, $c.Sub, $c.Motion, $c.Hp, [int]$v[0], [double]$v[1], [double]$v[2], [double]$v[3], [double]$v[4], $(if (([int64]$v[5] -band 0x4000) -eq 0) { ' hidden' } else { '' })
}
# Both PCs' captive Rebecca every ~0.7 s for $Sec, after forcing the Centurion's Rebecca attack (routine 1 sub 4) on its owner
# unless -NoForce. One line per sample: A | B.
function Captive-Watch([double]$Sec = 10, [switch]$NoForce) {
    $o = AiOwner
    if (-not $NoForce -and $o -ne '-') { $c = Ens $o | ? { $_.Type -eq 0x3A -and $_.Slot -ge 0 } | Select-Object -First 1; if ($c) { Force-Sub $o $c.Unit 1 4 } }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $Sec) { "{0,5:N1} s owner {1} | A {2} | B {3}" -f $sw.Elapsed.TotalSeconds, $o, (Captive A), (Captive B); Start-Sleep -Milliseconds 500 }
}

# The Lurker in any of its rooms (pl0f behaviours 0-2, pl0a 3-4, pl0c 5, pl16 6-7; 0x451B80 picks one by room and
# +0x6D94 / +0x6D98). State 0 comes up once per behaviour (done mask +0x6E20) by the behaviour's gate (+0x6D24 + 4 b):
# 0x2000 always, 0x4000 never, else a 1-in-N roll (MtRandom::nrand), so a warp in usually leaves it in its dead-end
# state 26. Lurker-Room forces gate bit 0x2000 for $Beh on $Owner, clears the done mask and state, puts $Victim on the
# behaviour's trigger point (+0x6AD0 + 16 b, room-local) and, once it is up (state 6/7), at room-local $Back (the
# swallow wants a target in front of it, on its level, more than 310 away); the other player at room-local $FarPos (else 400 along x from the trigger). Log of its states and the victim's think.
function Lurker-Room([string]$Code, [int]$RoomId, [int]$Beh, [string]$Victim = 'B', [string]$Owner = 'A', [double[]]$Back = @(), [double[]]$FarPos = @(), [double]$Sec = 20,
                     [switch]$NoWarp, [switch]$NoStruggle) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if (-not $NoWarp) { Arm-Room $Code | Out-Null; Warp-Both $RoomId $Owner | Out-Null; Start-Sleep 1 }
    $far = if ($Victim -eq 'A') { 'B' } else { 'A' }
    Act4 $Victim CoopTest 17 900 999 $(if ($NoStruggle) { 0 } else { 1 }) | Out-Null; Act4 $far CoopTest 17 900 999 1 | Out-Null
    $l = LurkerState $Owner; if (-not $l) { return "no Lurker" }
    $g = [int64](("$(& $Insp -p $Owner ('u32 0x{0}+0x{1:X}' -f $l.Unit, (0x6D24 + 4 * $Beh)))" -split '\s+')[0])
    & $Insp -p $Owner --write write ('0x{0}+0x{1:X}' -f $l.Unit, (0x6D24 + 4 * $Beh)) (Hex32 ($g -bor 0x2000)) | Out-Null
    & $Insp -p $Owner --write write "0x$($l.Unit)+0x6E20" '00000000' | Out-Null; & $Insp -p $Owner --write write "0x$($l.Unit)+0x6DC4" '00000000' | Out-Null
    $o = @(& $Insp -p $Owner 'f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x20 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x24 ; f32 [[[0xDCBF3C]+0x2C]+0xFF4]+0x28' | % { [double](("$_" -split '\s+')[0]) })
    $tr = 0x6AD0 + 0x10 * $Beh
    $tx = @(& $Insp -p $Owner ('f32 0x{0}+0x{1:X} ; f32 0x{0}+0x{2:X} ; f32 0x{0}+0x{3:X}' -f $l.Unit, $tr, ($tr + 4), ($tr + 8)) | % { [double](("$_" -split '\s+')[0]) })
    "Lurker-Room {0} beh {1}: gate 0x{2:X} -> 0x{3:X}, trigger local ({4}, {5}, {6})" -f $Code, $Beh, $g, ($g -bor 0x2000), $tx[0], $tx[1], $tx[2]
    MarkBoth
    if ($FarPos.Count -ge 3) { Tp $far ($o[0] + $FarPos[0]) ($o[1] + $FarPos[1]) ($o[2] + $FarPos[2]) } else { Tp $far ($o[0] + $tx[0] + 400) ($o[1] + $tx[1]) ($o[2] + $tx[2]) }
    Tp $Victim ($o[0] + $tx[0]) ($o[1] + $tx[1]) ($o[2] + $tx[2])
    $t = [Diagnostics.Stopwatch]::StartNew(); $moved = $Back.Count -lt 3; $last = ''
    while ($t.Elapsed.TotalSeconds -lt $Sec) {
        $l = LurkerState $Owner; if (-not $l) { break }
        $k = "R{0}/{1} state {2} hp {3} ({4},{5},{6}) yaw {7} | {8} think {9}" -f $l.R, $l.Sub, $l.State, $l.Hp, $l.X, $l.Y, $l.Z, $l.Yaw, $Victim, "$(Think $Victim)"
        if ($k -ne $last) { $last = $k; "{0,5:N1} s {1}" -f $t.Elapsed.TotalSeconds, $k }
        if (-not $moved -and $l.State -ge 6 -and $l.State -le 7) { Tp $Victim ($o[0] + $Back[0]) ($o[1] + $Back[1]) ($o[2] + $Back[2]); $moved = $true; "  $Victim to local ($($Back -join ', '))" }
        if ($l.State -eq 26 -and $t.Elapsed.TotalSeconds -gt 2) { break }
        if ((PhaseNo $Victim) -ne 1) { break }
        Start-Sleep -Milliseconds 250
    }
    "Lurker-Room: {0:N1} s" -f $sw.Elapsed.TotalSeconds
    LogAfter $Owner 'type 0x30|pulls' 8; LogAfter $Victim 'from slot .*0x30|pull|grab' 8
}
# ==== Open items day (16 Dec 2026), robustness: asserts and resync leftovers ===========================================
# The guest's partner AI at a resync into a spectate (cPlayerSubThink.cpp:1867): B swaps to Rebecca, both go to tr1f
# (its zombies), split 5's cage flags (178 = 1, 177 = 0) make B spectate after a resync; then B's parked own unit must
# not run the AI (its routine stays put) and no assert. ~80 s from nothing, ~15 s on a running pair.
function Test-SpectateResyncAi([switch]$Fresh, [switch]$NoSwap, [int]$Room = 7) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if ($Fresh -or -not ((Proc A) -and (Proc B))) { Fresh-Pair | Select-Object -Last 1 | Out-Host }
    if (-not $NoSwap -and (Ctl2)[1].Plays -ne 'Rebecca') { $r = Do-Swap A B; "swap $($r.Ok) $($r.Sec) s" | Out-Host }
    Flag A 64 1; Warp-Both $Room A 0 | Out-Host
    MarkBoth; Flag A 178 1; Flag A 177 0; Start-Sleep 1; Resync B
    $ok = Wait-Log B 'join: resumed with the host' 30
    $ai = 1..3 | % { Start-Sleep -Milliseconds 500; (& $Insp -p B 'u32 [[[0xDCBF3C]+0x3C]+0x67B8]+0xD0 ; u32 [[[0xDCBF3C]+0x3C]+0x67B8]+0xD4' | % { $_ -replace ' .*' }) -join '/' }
    Start-Sleep 3
    [pscustomobject]@{ Resync = [bool]$ok; ParkedAi = ($ai -join ' '); Crashes = (Crashes); Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
        Log = @(LinesFrom B $global:M14Marks.B | Select-String 'GAME ASSERT|partner is now|parked|starts again from routine 0' | % { $_.Line -replace '^.*?coop: ', '' }) }
}
# A type 6 trigger's streak across a stretch where the room isn't in its Main phase (Mixed door skip's leftover): both in
# tr06 (entry 1, camera cut 0, flag 73 set so T8 exits at once), the inventory open on A for $MenuSec; how often A sent
# tr06 T8 before / after the menu. Fixed: 1 / 0 (the streak goes on); before: a second send after the menu.
function Test-TriggerAfterMenu([double]$MenuSec = 2.5) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Flag A 73 1; Flag B 73 1; Warp-Both 6 A 1 | Out-Null; Start-Sleep 1.5
    $re = 'trigger tr06 T8 .*(sent to the other player|runs here)'
    $before = LogCount A $re
    MarkBoth; [void](Open-Inv A); Start-Sleep -Milliseconds ([int]($MenuSec * 1000)); [void](Close-Menu A); Start-Sleep 2
    [pscustomobject]@{ SentBefore = $before; SentAfterMenu = (LogCount A $re); Repeats = ((& $Insp -p A coop) -replace '.*?(repeats? \d+).*', '$1'); Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
        Log = @(LinesFrom A $global:M14Marks.A | Select-String 'tr06 T8' | select -First 4 | % { $_.Line -replace '^.*?coop: ', '' }) }
}
# Resync audit (Open items day, robustness): every resync / mismatch line in $I's log since the mark, grouped by kind
# (numbers stripped), plus the sync counters' change (mismatches, blocks received, requests) between the first and the
# last stats line. -Lines: the raw lines too.
function Audit-Counts([string]$I, [switch]$Lines) {
    $l = @(LogSince $I)
    $stats = @($l | ? { $_ -match 'coop: sync: sent \d+ received' })
    $num = { param($s, $re) if ($s -match $re) { [int]$Matches[1] } else { 0 } }
    $d = if ($stats.Count -ge 1) { $f = $stats[0]; $e = $stats[-1]
        'mismatches {0} -> {1}, blocks received {2} -> {3}, requests {4} -> {5}' -f (& $num $f 'mismatches (\d+)'), (& $num $e 'mismatches (\d+)'), (& $num $f 'blocks sent \d+ received (\d+)'), (& $num $e 'blocks sent \d+ received (\d+)'), (& $num $f 'requests (\d+)'), (& $num $e 'requests (\d+)') } else { 'no stats line' }
    $hits = @($l | ? { $_ -match '(resync|mismatch|desync|hashes differ|roster of .*(missing [1-9]|extra [1-9])|GAME ASSERT|CRASH)' -and $_ -notmatch 'coop: sync: sent \d+ received|coop: net connected|roster of .*\(ok\)' })
    $kinds = $hits | % { ($_ -replace '^\[[^\]]*\]\s*', '' -replace '(first differing hashed byte per node \(~: raw only\)):.*', '$1' -replace '\d+(\.\d+)?', '#') } | Group-Object | Sort-Object Count -Descending | % { '{0,3} x {1}' -f $_.Count, $_.Name.Substring(0, [Math]::Min(170, $_.Name.Length)) }
    [pscustomobject]@{ I = $I; Counters = $d; Kinds = @($kinds); Raw = $(if ($Lines) { $hits } else { @() }) }
}
# A medium session for the audit: from a joined pair, pickups and doors in tr07/tr06, then warps through rooms in every
# area (each entry's events skipped), a few kills, a menu on each PC and one guest resync; then the counts on both PCs.
$global:AuditRoute = @(6, 8, 9, 12, 36, 40, 44, 50, 86, 96, 103, 151, 156)
function Audit-Session([int[]]$Route = $global:AuditRoute, [int[]]$KillIn = @(12, 40, 86), [int]$ResyncAt = 44) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $steps = @(); $m0 = @{ A = $global:M14Marks.A; B = $global:M14Marks.B }
    Invincible A 1; Invincible B 1; Hp-Floor
    foreach ($i in 'A', 'B') { if ((Room $i) -notin 7, 31) { Warp $i 7 0; Wait-RoomIn $i 7, 31 20 | Out-Null } }
    Settle-All 10 | Out-Null; Clear-Bottles
    $p = @(Pickup-Case A @('A') 0; Pickup-Case B @('B') 1)
    $steps += "pickups: $(($p | % { "$($_.Takers):$(if ($_.Ok) { 'ok' } else { 'FAIL' })" }) -join ' ') ({0:N0} s)" -f $sw.Elapsed.TotalSeconds
    $steps += "doors tr07 -> tr06: $(Soak-Doors) ({0:N0} s)" -f $sw.Elapsed.TotalSeconds
    $k = 0
    foreach ($r in $Route) {
        $owner = if ($k++ % 2) { 'B' } else { 'A' }
        $w = Warp-Both $r $owner 0; Settle-All 20 | Out-Null
        $note = "$r ($(Room A)/$(Room B))"
        if ($KillIn -contains $r) {
            $k0 = (Kills A) + (Kills B)
            foreach ($j in 1..3) { Shoot A -1 9 3; Start-Sleep -Milliseconds 500; Shoot B -1 9 3; Start-Sleep -Milliseconds 500 }
            Start-Sleep 1; $note += " kills +$((Kills A) + (Kills B) - $k0)"
        }
        if ($r -eq $Route[3]) { $note += " menus A $([bool](Open-Inv A)) $(Start-Sleep 1.5; [bool](Close-Menu A)) B $([bool](Open-Map B)) $(Start-Sleep 1.5; [bool](Close-Menu B))" }
        if ($r -eq $ResyncAt) { Mark B; Resync B; $note += " resync $([bool](Wait-Log B 'join: resumed with the host' 40))"; Settle-All 15 | Out-Null }
        $steps += "$note ({0:N0} s)" -f $sw.Elapsed.TotalSeconds
    }
    Start-Sleep 6
    $agree = Check-Agree 4 1
    $global:M14Marks.A = $m0.A; $global:M14Marks.B = $m0.B   # the warps moved the marks: counted from the start
    [pscustomobject]@{ Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1); Steps = $steps; Agree = ($agree -join ' ; '); A = (Audit-Counts A); B = (Audit-Counts B) }
}
# Billy's arrange node across the cable car and the pl0f reunion (resync audit; M6c's sh00 resync): Route-CableCar, then
# Rebecca's player to pl0f entry 0 (T4: Movie 31, the respawn, TraceOn); every resync / hash difference on both PCs.
function Test-CableCarNodes {
    $sw = [Diagnostics.Stopwatch]::StartNew(); MarkBoth; $m0 = @{ A = $global:M14Marks.A; B = $global:M14Marks.B }
    Route-CableCar | Out-Host
    Warp $RebI 156 0; $d = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $d) { if (-not (Skip-Event)) { if ((Room A) -eq 156 -and (Room B) -eq 156 -and (Wait-Settled 0.5) -and (LogSince $BilI | Select-String 'Billy plays again')) { break } }; Start-Sleep -Milliseconds 300 }
    Start-Sleep 8; $global:M14Marks.A = $m0.A; $global:M14Marks.B = $m0.B
    [pscustomobject]@{ Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1); Crashes = (Crashes); Agree = ((Check-Agree 2 0) -join ' ; ')
        A = @(LogSince A | Select-String 'hashes differ|room \w+ resync|arrange node \d+ moved' | % { $_.Line -replace '^.*?coop: ', '' })
        B = @(LogSince B | Select-String 'hashes differ|room \w+ resync|arrange node \d+ moved' | % { $_.Line -replace '^.*?coop: ', '' }) }
}
# The guest's timer against the host's at the same wall-clock instants (M12's "~1 frame above"): `sample timer` on both
# games at once ($Ms apart, $Sec long); each guest sample against the host's value at that instant (the last host sample
# before it, plus the ticks elapsed since at 30/s). Mean / median of guest - host in ticks and frames (1 frame = 0.5 tick).
function Timer-Offset([double]$Sec = 6, [int]$Ms = 2) {
    $dir = Join-Path $env:TEMP "re0-timer-$CoopTag"; New-Item -ItemType Directory -Force $dir | Out-Null
    $pa = Start-Process -FilePath $Insp -ArgumentList '-p', 'A', '-t', $Sec, 'sample', 'timer', $Ms -RedirectStandardOutput "$dir\a.txt" -NoNewWindow -PassThru
    $pb = Start-Process -FilePath $Insp -ArgumentList '-p', 'B', '-t', $Sec, 'sample', 'timer', $Ms -RedirectStandardOutput "$dir\b.txt" -NoNewWindow -PassThru
    $pa.WaitForExit(); $pb.WaitForExit()
    $read = { param($f) @(Get-Content $f | % { if ($_ -match '^(\d+) timer (-?[\d.E+-]+)$') { [pscustomobject]@{ T = [long]$Matches[1]; V = [double]$Matches[2] } } }) }
    $a = & $read "$dir\a.txt"; $b = & $read "$dir\b.txt"
    # The host's value changes once a frame: its change instants (the first sample of each value).
    $steps = @(); $last = $null; foreach ($s in $a) { if ($s.V -ne $last) { $steps += $s; $last = $s.V } }
    $d = @(); $j = 0
    foreach ($s in $b) {
        while ($j + 1 -lt $steps.Count -and $steps[$j + 1].T -le $s.T) { $j++ }
        if ($steps.Count -eq 0 -or $steps[$j].T -gt $s.T -or $s.V -le 0) { continue }
        $d += $s.V - $steps[$j].V
    }
    if ($d.Count -eq 0) { return "Timer-Offset: no samples (A $($a.Count), B $($b.Count))" }
    $sorted = $d | Sort-Object; $mean = ($d | Measure-Object -Average).Average; $med = $sorted[[int]($sorted.Count / 2)]
    "Timer-Offset: {0} guest samples, host steps {1} ({2:N1} ms apart); guest - host mean {3:N3} ticks ({4:N2} frames), median {5:N3} ({6:N2} frames)" -f $d.Count, $steps.Count, (($steps[-1].T - $steps[0].T) / [math]::Max(1, $steps.Count - 1)), $mean, ($mean / 0.5), $med, ($med / 0.5)
}
# ==== Open items day, leftovers (16 Dec 2026): the other player's item screen, puppet reads, re-forms, box mode ==============
# The item a run gives the other player's character after its skipped CharChange2 (ItemFetch): pl0c T4 (the partner on the
# lift fetches item 76; flags 254 = 1, 255 = 0) or pl14 T4 (item 129 after Demo 113; flag 261 = 0). Both warped in (via
# $Via, so the room's set-up reads the flags), $Runner at its examine zone, the other at $OtherZone; $Runner starts the
# trigger (CoopTest 19). The runner's messages and choices take Enter; the other PC's item screen (phase 5) takes Enter
# ($Decline: Esc, the item isn't taken). Returns where the item went (each PC's two bags) and the flag.
function Test-Fetch([string]$Runner = 'A', [string]$Code = 'pl0c', [int]$Trigger = 4, [int]$Item = 76, [int]$Flag = 255, [hashtable]$Flags = @{ 254 = 1; 255 = 0 },
    [int]$RunnerZone = 2, [int]$OtherZone = 4, [int]$Via = 152, [switch]$Decline, [switch]$NoWarp, [double]$TimeoutSec = 60) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $other = Other $Runner; $room = (Zone $Code 0).RoomId
    Invincible A 1; Invincible B 1
    Set-Flags A $Flags
    if (-not $NoWarp) { Warp-Both $Via A 0 | Out-Null; Warp-Both $room A 0 | Out-Null }
    TpZone $Runner $Code $RunnerZone | Out-Null; TpZone $other $Code $OtherZone | Out-Null
    Start-Sleep -Milliseconds 700
    $before = @{ A = BagLine A; B = BagLine B }; $setup = $sw.Elapsed.TotalSeconds
    MarkBoth; RunTrig $Runner $Trigger
    $d = (Get-Date).AddSeconds($TimeoutSec); $keys = 0; $otherScreen = 0; $idle = [Diagnostics.Stopwatch]::StartNew(); $t0 = [Diagnostics.Stopwatch]::StartNew()
    while ((Get-Date) -lt $d) {
        if ((PhaseNo $other) -eq 5) { $otherScreen++; K $(if ($Decline) { 'Esc' } else { 'Enter' }) 4 $other; Start-Sleep -Milliseconds 350; $idle.Restart(); continue }
        $p = PhaseNo $Runner
        if (($p -in 2, 5 -or ($p -eq 7 -and ((Insp $Runner ui) -match 'msg vis 1'))) -and $keys -lt 20) { K Enter 4 $Runner; $keys++; Start-Sleep -Milliseconds 300; $idle.Restart(); continue }
        if ((EventOf $Runner).InEvent -or (EventOf $other).InEvent) { try { Skip-Event | Out-Null } catch { Write-Host $_ }; $idle.Restart(); continue }
        if ($p -ne 1 -or ((Insp $Runner threads) -match "T$Trigger ")) { $idle.Restart() }
        if ($t0.Elapsed.TotalSeconds -gt 2 -and $idle.Elapsed.TotalSeconds -gt 1.5) { break }
        Start-Sleep -Milliseconds 150
    }
    Start-Sleep -Milliseconds 800 # the bag sync
    $after = @{ A = BagLine A; B = BagLine B }
    $who = { param($l) (($l -split ' / ') | ? { $_ -match "(?<![0-9])${Item}x\d+" } | % { ($_ -split '\s+')[0] }) -join '+' }
    [pscustomobject]@{ Case = "$Code T$Trigger"; Runner = $Runner; Decline = [bool]$Decline; OtherScreen = $otherScreen; Keys = $keys
        ItemOnA = (& $who $after.A); ItemOnB = (& $who $after.B); BagsAgree = ($after.A -eq $after.B)
        Flag = "$((& $Insp -p A "flags $Flag") -replace '.*= ', '')/$((& $Insp -p B "flags $Flag") -replace '.*= ', '')"
        FetchLog = ((Log $other 400 'item screen opens here|item \d+ for the other player') | Select-Object -Last 2) -join ' | '
        Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# pl0d T9 (camera cut 2, PlayerAuto): flag 269 cleared while the partner isn't in the area, room local flag 0 set while
# the partner's motion (+0x4A4, player_check_animno 0x30000) is 51/52; pl0d T6 (the fence, zone 4) refuses with it.
# P0d-State: $I's camera cut, flag 269 and room local flag 0 ([0xDCBEBC]+0x58 bit 0), its controlled unit's position.
function P0d-State([string]$I) {
    $f = (& $Insp -p $I 'flags 269') -replace '.*= ', ''; $l = [uint32]((& $Insp -p $I 'u32 [0xDCBEBC]+0x58') -replace ' .*', '')
    $p = PlayerPos $I; "$I cut $(Cut $I) f269 $f local0 $($l -band 1) pos ($($p.X),$($p.Y),$($p.Z))"
}
# $I teleported to each spot (world x, y, z), then both PCs' P0d-State.
function P0d-Probe([string]$I, [object[]]$Spots, [int]$SettleMs = 700) {
    foreach ($s in $Spots) { Tp $I $s[0] $s[1] $s[2]; Start-Sleep -Milliseconds $SettleMs; "[$($s -join ',')] $(P0d-State A) | $(P0d-State B)" }
}
# ==== Open items day (16 Dec 2026), partner checks: TraceCheck / InRoomCheck at the doors out of a room ==================
# sh12 T4 / dm0a T4 (the doors out) clean their room up (flag 411, BGM flag 22; flag 394) when the partner isn't in the room
# or follows (TraceCheck); the doors into tr08 clear the per-PC flag 103 unless the partner is in tr08 (InRoomCheck).
# Test-LeaveDoor: $Leaver in $Room starts door trigger $Trigger (CoopTest 19); the other player is in $Room (-OtherIn) or in
# $OtherRoom (warped first). $Flags are set first (on $FlagOn, synced unless per PC), then $Watch is sampled on both PCs
# until the leaver is playable in another room. Returns each watched flag's values seen (distinct, in order) per PC.
function FlagVal([string]$I, [int]$Id) { $l = & $Insp -p $I "flags $Id"; if ("$l" -match '= (\d+)') { [int]$Matches[1] } else { -1 } }
function Test-LeaveDoor([int]$Room, [int]$Trigger, [string]$Leaver = 'A', [int]$OtherRoom = -1, [hashtable]$Flags = @{}, [int[]]$Watch = @(),
    [string]$FlagOn = '', [int]$Entry = 0, [double[]]$LeaverTp = @(), [double]$TimeoutSec = 25, [string]$Name = '') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $other = Other $Leaver; if (-not $FlagOn) { $FlagOn = $Leaver }
    Invincible A 1; Invincible B 1
    if ((Room $Leaver) -ne $Room -or ((Room $other) -ne $Room -and $OtherRoom -lt 0)) { Warp-Both $Room $Leaver $Entry | Out-Null }
    if ($OtherRoom -ge 0 -and (Room $other) -ne $OtherRoom) { Warp $other $OtherRoom 0; Wait-Room $other $OtherRoom 25 | Out-Null; Wait-Settled 5 | Out-Null }
    if ($LeaverTp.Count -ge 3) { Tp $Leaver $LeaverTp[0] $LeaverTp[1] $LeaverTp[2] }
    foreach ($k in $Flags.Keys) { foreach ($i in @($FlagOn -split ',')) { Flag $i ([int]$k) ([int]$Flags[$k]) } }; Start-Sleep -Milliseconds 600
    $seen = @{}; foreach ($i in 'A', 'B') { foreach ($f in $Watch) { $seen["$i$f"] = [Collections.Generic.List[int]]::new(); $seen["$i$f"].Add((FlagVal $i $f)) } }
    $setup = $sw.Elapsed.TotalSeconds; MarkBoth; RunTrig $Leaver $Trigger
    $d = (Get-Date).AddSeconds($TimeoutSec); $left = $null
    while ((Get-Date) -lt $d) {
        foreach ($i in 'A', 'B') { foreach ($f in $Watch) { $v = FlagVal $i $f; $l = $seen["$i$f"]; if ($l[$l.Count - 1] -ne $v) { $l.Add($v) } } }
        if (-not $left -and (Room $Leaver) -notin $Room, -1 -and (PhaseNo $Leaver) -eq 1) { $left = [Diagnostics.Stopwatch]::StartNew() }
        if ($left -and $left.Elapsed.TotalSeconds -gt 1.5) { break }
    }
    $code = { param($i) ((Phase $i) -replace '^room (\S+).*', '$1') }
    [pscustomobject]@{ Case = $(if ($Name) { $Name } else { "room $Room T$Trigger" }); Leaver = $Leaver; Other = "$(& $code $other)"; LeaverNow = "$(& $code $Leaver)"
        Flags = ($Watch | % { "$_ A " + ($seen["A$_"] -join '>') + " B " + ($seen["B$_"] -join '>') }) -join '; '
        Log = ((Log $Leaver 300 "story: (TraceCheck|InRoomCheck|SubAreaCheck)") | Select-Object -Last 2 | % { $_ -replace '^\[[^\]]*\]\s*', '' }) -join ' | '
        Setup = [math]::Round($setup, 1); Total = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# ==== The regression suite (16 Dec 2026): Run-Regression [-Quick] (tools/coop-regression.ps1) ====
# ==== A hung game's main thread (regression suite, 16 Dec 2026): where it is, without a debugger ====
# Thread-Stack $I [-Tid n] [-Samples 3]: the thread's EIP and the stack's return candidates (dwords on the stack that point
# into re0hd.exe or dinput8.dll), as module+offset, a few samples 200 ms apart. The thread is suspended for each read
# (microseconds). -Tid: the log's thread id (the second number of each line; the game's main thread logs most); default
# the thread with the most CPU time. Only this pair's processes.
if (-not ('Re0Stack' -as [type])) {
    Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices; using System.Text; using System.Collections.Generic;
public static class Re0Stack {
    [DllImport("kernel32")] static extern IntPtr OpenThread(int access, bool inherit, int tid);
    [DllImport("kernel32")] static extern IntPtr OpenProcess(int access, bool inherit, int pid);
    [DllImport("kernel32")] static extern int Wow64SuspendThread(IntPtr h);
    [DllImport("kernel32")] static extern int ResumeThread(IntPtr h);
    [DllImport("kernel32")] static extern bool Wow64GetThreadContext(IntPtr h, byte[] ctx);
    [DllImport("kernel32")] static extern bool ReadProcessMemory(IntPtr h, IntPtr addr, byte[] buf, int size, out IntPtr read);
    [DllImport("kernel32")] static extern bool CloseHandle(IntPtr h);
    [DllImport("psapi")] static extern bool EnumProcessModulesEx(IntPtr h, IntPtr[] mods, int cb, out int needed, int filter);
    [DllImport("psapi", CharSet = CharSet.Unicode)] static extern int GetModuleBaseNameW(IntPtr h, IntPtr mod, StringBuilder name, int size);
    [DllImport("psapi")] static extern bool GetModuleInformation(IntPtr h, IntPtr mod, out MODINFO info, int cb);
    [StructLayout(LayoutKind.Sequential)] struct MODINFO { public IntPtr Base; public int Size; public IntPtr Entry; }
    public static string Sample(int pid, int tid, int depthBytes) {
        IntPtr hp = OpenProcess(0x0410, false, pid); IntPtr ht = OpenThread(0x004A, false, tid);
        if (hp == IntPtr.Zero || ht == IntPtr.Zero) return "open failed " + Marshal.GetLastWin32Error();
        try {
            var mods = new List<Tuple<string, long, long>>(); var arr = new IntPtr[512]; int need;
            if (EnumProcessModulesEx(hp, arr, arr.Length * IntPtr.Size, out need, 1))
                for (int i = 0; i < need / IntPtr.Size && i < arr.Length; i++) {
                    var sb = new StringBuilder(260); GetModuleBaseNameW(hp, arr[i], sb, 260); MODINFO mi;
                    GetModuleInformation(hp, arr[i], out mi, Marshal.SizeOf(typeof(MODINFO)));
                    string n = sb.ToString().ToLowerInvariant();
                    if (n == "re0hd.exe" || n == "dinput8.dll" || n == "ntdll.dll" || n == "kernelbase.dll" || n == "kernel32.dll" || n == "steam_api.dll")
                        mods.Add(Tuple.Create(n, mi.Base.ToInt64(), (long)mi.Size));
                }
            Func<long, string> name = a => { foreach (var m in mods) if (a >= m.Item2 && a < m.Item2 + m.Item3) return m.Item1 == "re0hd.exe" ? "0x" + a.ToString("X") : m.Item1 + "+0x" + (a - m.Item2).ToString("X"); return null; };
            var ctx = new byte[716]; BitConverter.GetBytes(0x10007).CopyTo(ctx, 0);
            if (Wow64SuspendThread(ht) < 0) return "suspend failed";
            bool ok; try { ok = Wow64GetThreadContext(ht, ctx); } finally { ResumeThread(ht); }
            if (!ok) return "context failed " + Marshal.GetLastWin32Error();
            long eip = BitConverter.ToUInt32(ctx, 184), esp = BitConverter.ToUInt32(ctx, 196);
            var sbo = new StringBuilder("eip " + (name(eip) ?? "0x" + eip.ToString("X")) + " |");
            var buf = new byte[depthBytes]; IntPtr rd;
            if (ReadProcessMemory(hp, new IntPtr(esp), buf, buf.Length, out rd))
                for (int o = 0; o + 4 <= rd.ToInt64(); o += 4) { long v = BitConverter.ToUInt32(buf, o); string s = name(v); if (s != null) sbo.Append(" " + s); }
            return sbo.ToString();
        } finally { CloseHandle(ht); CloseHandle(hp); }
    }
}
"@
}
function Thread-Stack([string]$I, [int]$Tid = 0, [int]$Samples = 3, [int]$Bytes = 1024) {
    $p = Proc $I; if (-not $p) { return "$I not running" }
    if (-not $Tid) { $p.Refresh(); $Tid = ($p.Threads | Sort-Object { $_.TotalProcessorTime } -Descending | Select-Object -First 1).Id }
    for ($k = 0; $k -lt $Samples; $k++) { "tid ${Tid}: $([Re0Stack]::Sample($p.Id, $Tid, $Bytes))"; Start-Sleep -Milliseconds 200 }
}
# The log's main thread id of $I (the thread of its last story, sync or warp line: the game's thread).
function MainTid([string]$I) { $l = Get-Content "$CoopRoot\$I\enhanced.log" -Tail 5000 | Select-String 'coop: (story|sync): |debug: warp to' | Select-Object -Last 1; if ("$l" -match '^\[(?:[\d:.]+\s+)?\s*[\d.]+\s+(\d+)\]') { [int]$Matches[1] } else { 0 } }
# Frames of $I advance (its frame counter over $Ms): $false = its game thread stands still.
function FrameNo([string]$I) { if ("$(& $Insp -p $I coop)" -match 'frame (\d+)') { [int64]$Matches[1] } else { -1 } }
function FramesMove([string]$I, [int]$Ms = 400) { $f0 = FrameNo $I; Start-Sleep -Milliseconds $Ms; (FrameNo $I) -gt $f0 }
# ==== The regression suite (16 Dec 2026): Run-Regression [-Quick] (tools/coop-regression.ps1) ====
. (Join-Path $PSScriptRoot 'coop-regression.ps1')
# ==== Open items day (16 Dec 2026), the spectating label: sampled every 50 ms through a case ============================
# Start-LabelSample $Tag: re0-inspect `sample coop 50` on A and B in the background (artifacts\coop-label\<tag>-<I>.txt);
# LabelMark 'name' marks a moment (the samplers' clock: .NET ticks / 10000, UTC); Stop-LabelSample; LabelSegments $Tag $I:
# one row per marked stretch: the alpha's min / max, and while the label is wanted (EnhancedDebugState v4 labelInputs bit
# 16) past its fade-in: WantMin / WantMax, and Drops (wanted 1 -> 0: a real end, or a bug). Inputs: the labelInputs seen
# (1 session, 2 the story's roles spectate, 4 the watch, 8 a story session, 16 wanted, 32 the flags' roles spectate).
# Rejoin-LabelSampled: Rejoin-BLan with B's sampler restarted for its new process.
$LabelDir = Join-Path $repo 'artifacts\coop-label'
$global:LabelProcs = @()
function LabelNow { [int64]([DateTime]::UtcNow.Ticks / 10000) }
function Start-LabelSampler([string]$I, [string]$Out, [int]$Sec = 1800) {
    $global:LabelProcs += Start-Process -FilePath $Insp -ArgumentList @('-p', $I, '-t', "$Sec", 'sample', 'coop', '50') -RedirectStandardOutput $Out -NoNewWindow -PassThru
}
function Start-LabelSample([string]$Tag) {
    Stop-LabelSample; New-Item -ItemType Directory -Force $LabelDir | Out-Null
    $global:LabelTag = $Tag; Set-Content (Join-Path $LabelDir "$Tag-marks.txt") ''
    foreach ($i in 'A', 'B') { Start-LabelSampler $i (Join-Path $LabelDir "$Tag-$i.txt") }
    LabelMark 'start'
}
function Stop-LabelSample { foreach ($p in $global:LabelProcs) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }; $global:LabelProcs = @() }
function LabelMark([string]$Name) { Add-Content (Join-Path $LabelDir "$LabelTag-marks.txt") "$(LabelNow) $Name"; Write-Host ("[{0:HH:mm:ss.f}] {1}" -f (Get-Date), $Name) }
function Read-LabelSamples([string]$Tag, [string]$I) {
    $files = @(Join-Path $LabelDir "$Tag-$I.txt") + @(Get-ChildItem $LabelDir -Filter "$Tag-$I-*.txt" -ErrorAction SilentlyContinue | % FullName)
    $s = @($files | ? { Test-Path $_ } | % { Get-Content $_ } | % {
        if ($_ -match '^(\d+) coop: frame (\d+) \| net (\S+).*?\| story (on|off)( spectating)?.*label "([^"]*)" alpha ([-\d.]+).*label inputs 0x([0-9A-F]+)') {
            [pscustomobject]@{ T = [int64]$Matches[1]; Frame = [int]$Matches[2]; Net = $Matches[3]; Story = $Matches[4]; Label = $Matches[6]; A = [double]$Matches[7]; In = [Convert]::ToInt32($Matches[8], 16) }
        } } | Sort-Object T)
    $up = $false; $last = -1; $prev = $null
    foreach ($x in $s) {
        if ($x.Frame -lt $last) { $up = $false }; $last = $x.Frame
        if (($x.In -band 16) -eq 0) { $up = $false } elseif ($x.A -ge 0.95) { $up = $true }
        $x | Add-Member Ok ($up -and ($x.In -band 16) -ne 0) -Force
        $x | Add-Member Drop ($null -ne $prev -and ($prev.In -band 16) -ne 0 -and ($x.In -band 16) -eq 0) -Force
        $prev = $x
    }
    $s
}
function LabelSegments([string]$Tag, [string]$I) {
    $s = @(Read-LabelSamples $Tag $I)
    $ev = @(Get-Content (Join-Path $LabelDir "$Tag-marks.txt") | ? { $_ } | % { $p = $_ -split ' ', 2; [pscustomobject]@{ T = [int64]$p[0]; Name = $p[1] } })
    for ($k = 0; $k -lt $ev.Count; $k++) {
        $t1 = if ($k + 1 -lt $ev.Count) { $ev[$k + 1].T } else { [int64]::MaxValue }
        $seg = @($s | ? { $_.T -ge $ev[$k].T -and $_.T -lt $t1 }); if ($seg.Count -eq 0) { continue }
        $w = @($seg | ? { $_.Ok }); $m = $seg | Measure-Object A -Minimum -Maximum
        [pscustomobject]@{ I = $I; Event = $ev[$k].Name; Sec = [math]::Round(($seg[-1].T - $seg[0].T) / 1000, 1); N = $seg.Count
            Min = [math]::Round($m.Minimum, 2); Max = [math]::Round($m.Maximum, 2)
            WantMin = $(if ($w.Count) { [math]::Round(($w | Measure-Object A -Minimum).Minimum, 2) } else { '-' })
            WantMax = $(if ($w.Count) { [math]::Round(($w | Measure-Object A -Maximum).Maximum, 2) } else { '-' })
            Drops = @($seg | ? { $_.Drop }).Count; Inputs = (($seg | % { '{0:X2}' -f $_.In } | Get-Unique) -join '>') }
    }
}
function Rejoin-LabelSampled([int]$Room, [double]$TimeoutSec = 90) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Stop-I B; Set-Bot B $true; Start-I B "--join 127.0.0.1:$CoopPort --name B"; $global:M14Marks['B'] = 0
    $d0 = (Get-Date).AddSeconds(30); while ((Get-Date) -lt $d0 -and -not (Proc B)) { Start-Sleep -Milliseconds 100 }
    Start-Sleep -Milliseconds 1500
    Start-LabelSampler B (Join-Path $LabelDir "$LabelTag-B-$(@(Get-ChildItem $LabelDir -Filter "$LabelTag-B-*.txt").Count + 1).txt")
    $d = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $d) {
        if (-not (Proc B)) { return -1 }
        $p = PhaseNo B
        if ((Room B) -in @($Room, (Room A)) -and $p -eq 1) { return [math]::Round($sw.Elapsed.TotalSeconds, 1) }
        if ($p -in 10, 12, 13) { try { CoopSkip B 1 } catch {} }
        $t = TitleState B; if ($t -and $t.State -lt 7) { try { CoopSkip B 1 } catch {} }
        Start-Sleep -Milliseconds 200
    }
    -1
}

# Session feedback 16 Dec 2026, items 20 and 15, sh15's two Plague Crawlers (room 57; $OutRoom 65 sh1d next door).
# (1) Both in, the host owning: the guest kills crawler 1 with weapon $Weapon (the shotgun: a death sub of the dead
#     table that faces the attacker, 0x43EC30); its hit goes to the owner and its puppet plays the owner's death. The
#     guest crashed there at 0x522AF0 (uEnemy2c +0x6A50 null). Its +0x6A50 is read on the guest.
# (2) The host leaves; the guest owns the room and kills crawler 2 itself. Both corpses rest.
# (3) The host comes back (the room becomes the host's: the guest hands it over) with samplers on both from before
#     the warp: on the guest, the corpses (now puppets) must not move; on the host, from its first sample in the
#     room, the crawlers must lie where the guest's do, dead, with no motion change after.
# -Door: in (3) the host comes in through sh1d's door (T5, door skip always, as in the session) instead of a warp; a
# phase sampler on the host gives the phase of each of its changes.
function Test-CrawlerCorpses([int]$Room = 57, [int]$OutRoom = 65, [int]$Weapon = 4, [double]$SampleSec = 7, [switch]$Door) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $r = [ordered]@{}
    Hp-Floor; Invincible A 1; Invincible B 1
    if ((Room A) -eq $Room -or (Room B) -eq $Room) { Warp A $OutRoom; Warp B $OutRoom; Wait-Settled 8 | Out-Null; Start-Sleep 1 }
    $r.Enter = Warp-Both $Room 'A'
    $live = @(Ens A | ? { $_.Type -eq 0x2C -and $_.Hp -gt 0 } | Sort-Object Slot)
    if ($live.Count -lt 2) { $r.Note = "live crawlers on A: $($live.Count)"; return [pscustomobject]$r }
    $s1 = $live[0].Slot; $s2 = $live[1].Slot
    # (1)
    MarkBoth; $shots = 0
    while ($shots -lt 6 -and @(Ens A | ? { $_.Slot -eq $s1 -and $_.Hp -gt 0 }).Count -gt 0) { Shoot B $s1 $Weapon 0; $shots++; Start-Sleep -Milliseconds 700 }
    Start-Sleep 2.5
    $dies = LogAfter B "puppet slot $s1 dies" 1
    $e1 = @(Ens B | ? { $_.Slot -eq $s1 })[0]
    $hitBy = if ($e1) { (& $Insp -p B "u32 0x$($e1.Unit)+0x6A50") -replace '\s.*', '' } else { '-' }
    $r.Kill1 = "slot $s1, $shots shot(s): B $(if ($dies) { $dies -replace '.*dies ', 'dies ' } else { 'NO DEATH COPY' }); B's +0x6A50 $hitBy; B r$($e1.R)/$($e1.Sub) hp $($e1.Hp) m$($e1.Motion); crashes $(Crashes)"
    if (-not (Proc B)) { return [pscustomobject]$r }
    # (2)
    Warp A $OutRoom; Wait-Log A 'room=' 25 | Out-Null; Wait-Log B "took over" 15 | Out-Null; Start-Sleep 1
    $shots = 0
    while ($shots -lt 6 -and @(Ens B | ? { $_.Slot -eq $s2 -and $_.Hp -gt 0 }).Count -gt 0) { Shoot B $s2 $Weapon 0; $shots++; Start-Sleep -Milliseconds 700 }
    Start-Sleep 4
    $r.Kill2 = "slot $s2 by B as owner, $shots shot(s): " + ((Ens B | ? { $_.Type -eq 0x2C } | % { "s$($_.Slot) r$($_.R)/$($_.Sub) hp$($_.Hp) ($($_.X),$($_.Y),$($_.Z)) m$($_.Motion)" }) -join '; ')
    # (3)
    if ($Door) { Warp A $OutRoom 1; Wait-Log A 'room=' 25 | Out-Null; Wait-Settled 8 @('A') | Out-Null; Set-DoorSkip A always; Start-Sleep 0.5 }
    $dir = Join-Path $env:TEMP "re0-corpses-$CoopTag"; New-Item -ItemType Directory -Force $dir | Out-Null
    $pa = Start-Process -FilePath $Insp -ArgumentList '-p', 'A', '-t', $SampleSec, 'sample', 'enemies', '16' -RedirectStandardOutput "$dir\A.txt" -NoNewWindow -PassThru
    $pb = Start-Process -FilePath $Insp -ArgumentList '-p', 'B', '-t', $SampleSec, 'sample', 'enemies', '16' -RedirectStandardOutput "$dir\B.txt" -NoNewWindow -PassThru
    $pp = Start-Process -FilePath $Insp -ArgumentList '-p', 'A', '-t', $SampleSec, 'sample', 'phase', '16' -RedirectStandardOutput "$dir\Aphase.txt" -NoNewWindow -PassThru
    Start-Sleep -Milliseconds 400; MarkBoth
    if ($Door) { RunTrig A 5 } else { Warp A $Room }
    $pa.WaitForExit(); $pb.WaitForExit(); $pp.WaitForExit()
    $phases = @(Get-Content "$dir\Aphase.txt" | % { if ($_ -match '^(\d+) .*phase (-?\d+) (\S+)') { [pscustomobject]@{ T = [long]$Matches[1]; P = "$($Matches[2]) $($Matches[3])" } } })
    $phaseAt = { param($t) $p = '?'; foreach ($x in $phases) { if ($x.T -le $t) { $p = $x.P } else { break } }; $p }
    $parse = { param($f) foreach ($l in Get-Content $f) {
            if ($l -match '^(\d+) #\d+\s+type 0x2C room (\S+)\s+routine (-?\d+)/(-?\d+)/(-?\d+) .* hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) motion 0x([0-9A-F]+) f ([-\d.]+) .* slot (-?\d+)') {
                [pscustomobject]@{ T = [long]$Matches[1]; Room = $Matches[2]; R = "$($Matches[3])/$($Matches[4])/$($Matches[5])"; Hp = [int]$Matches[6]; P = "$($Matches[7]),$($Matches[8]),$($Matches[9])"; M = $Matches[10]; F = [double]$Matches[11]; Slot = [int]$Matches[12] } } } }
    foreach ($i in 'A', 'B') {
        $rows = @(& $parse "$dir\$i.txt" | ? { $_.Slot -in $s1, $s2 }); $t0 = if ($rows) { $rows[0].T } else { 0 }
        $r["Samples$i"] = foreach ($s in $s1, $s2) {
            $last = ''; $chg = foreach ($q in ($rows | ? { $_.Slot -eq $s })) { $k = "$($q.R) hp$($q.Hp) ($($q.P)) m$($q.M)"; if ($k -ne $last) { $last = $k; "{0:N2}s {1}{2}" -f (($q.T - $t0) / 1000.0), $k, $(if ($i -eq 'A') { " [phase $(& $phaseAt $q.T)]" } else { '' }) } }
            "s${s}: " + ($chg -join ' | ') }
    }
    $r.LogB = @(LogAfter B "slot ($s1|$s2) (was dead here|dies|corpse|is still|got back)" 8)
    $r.LogA = @(LogAfter A "take over slot ($s1|$s2)|slot ($s1|$s2) (was dead here|dies|corpse)|slot ($s1|$s2) .*coming into" 8)
    $r.PhasesA = (($phases | % -Begin { $l = '' } -Process { if ($_.P -ne $l) { $l = $_.P; "{0:N2}s {1}" -f (($_.T - $phases[0].T) / 1000.0), $_.P } }) -join ' | ')
    $r.Crashes = Crashes
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}

# The host comes into a room the guest runs alone ($Code, armed with Arm-Room -Types $Types; the guest first, $SoloSec
# of its AI): with samplers on both, the guest's units, now puppets, must not jump. Jump = the largest step between two
# samples (16 ms) of a slot after the host's warp; the open item of sh16's leeches (one jumped ~280 units on the guest)
# came from the host's first batch, sent before its takeover was written (its fresh spawns).
function Test-HostEnters([string]$Code = 'sh16', [int[]]$Types = @(0x40), [int]$OutRoom = 57, [double]$SoloSec = 3, [double]$SampleSec = 5) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $r = [ordered]@{ Code = $Code }
    $id = (Get-Content "$repo\data\rooms\$Code.json" -Raw | ConvertFrom-Json).roomId
    Hp-Floor; Invincible A 1; Invincible B 1; Arm-Room $Code -Types $Types | Out-Null
    if ((Room A) -eq $id -or (Room B) -eq $id) { Warp A $OutRoom; Warp B $OutRoom; Wait-Settled 8 | Out-Null; Start-Sleep 1 }
    MarkBoth; Warp B $id; Wait-Log B 'room=' 25 | Out-Null; Wait-Settled 8 @('B') | Out-Null; Start-Sleep $SoloSec
    $r.Guest = (& $Insp -p B coop) -replace '.*(AI:\S+ \d+).*', '$1'
    $dir = Join-Path $env:TEMP "re0-hostenters-$CoopTag"; New-Item -ItemType Directory -Force $dir | Out-Null
    $pb = Start-Process -FilePath $Insp -ArgumentList '-p', 'B', '-t', $SampleSec, 'sample', 'enemies', '16' -RedirectStandardOutput "$dir\B.txt" -NoNewWindow -PassThru
    Start-Sleep -Milliseconds 300; MarkBoth; Warp A $id; $pb.WaitForExit()
    $rows = foreach ($l in Get-Content "$dir\B.txt") {
        if ($l -match '^(\d+) #\d+\s+type 0x([0-9A-F]+) .* hp\s+(-?\d+) pos \(([-\d]+),([-\d]+),([-\d]+)\) .* slot (-?\d+)') {
            $t = [Convert]::ToInt32($Matches[2], 16); if ($t -lt 0x10 -or $t -gt 0x6F) { continue }
            [pscustomobject]@{ T = [long]$Matches[1]; Hp = [int]$Matches[3]; X = [double]$Matches[4]; Z = [double]$Matches[6]; Slot = [int]$Matches[7] } } }
    $jumps = foreach ($g in ($rows | Group-Object Slot)) {
        $max = 0; $prev = $null
        foreach ($q in $g.Group) { if ($prev) { $d = [math]::Sqrt(($q.X - $prev.X) * ($q.X - $prev.X) + ($q.Z - $prev.Z) * ($q.Z - $prev.Z)); if ($d -gt $max) { $max = $d } }; $prev = $q }
        [pscustomobject]@{ Slot = [int]$g.Name; Max = [math]::Round($max) } }
    $r.Units = @($jumps).Count
    $r.MaxStep = (($jumps | Sort-Object Max -Descending | Select-Object -First 4 | % { "s$($_.Slot) $($_.Max)" }) -join ', ')
    $r.TookOver = (LogAfter A 'took over' 1) -replace '.*took over ', ''
    $r.Crashes = Crashes
    $r.Sec = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    [pscustomobject]$r
}

# ==== Inventory, map and outfit (16 Dec 2026 feedback 7, 8, 9, 13; branch t3/coop-a2-inventory) =====================
# Exchange's permit is sPlayer check 8 (0x4EC1E0 case 8, wiki Co-op "Inventory, map and outfit"): story flag 48 on and 55 off,
# the partner think's +0xE0 bit 2, the two units within 300 (3D), both thinks idle (status 0, action outside 7..13). Block is
# the open inventory's copy (uGUISubMenu +0x28B, setupPermit; 0 offers Exchange; -1: no inventory GUI).
function ExchangeWhy([string]$I) {
    $u = '[[0xDCBF3C]+0x2C]'; $p = '[[0xDCBF3C]+0x3C]'
    $r = @(& $Insp -p $I ("flags 48 ; flags 55 ; f32 $u+0x40 ; f32 $u+0x44 ; f32 $u+0x48 ; f32 $p+0x40 ; f32 $p+0x44 ; f32 $p+0x48 ; " +
        "i32 [$u+0x67B8]+0x8 ; i32 [$u+0x67B8]+0xC ; i32 [$p+0x67B8]+0x8 ; i32 [$p+0x67B8]+0xC ; u32 [$p+0x67B8]+0xE0 ; " +
        "i32 [0xDCEBD0]+0x2C ; u8 [[0xDCEBD0]+0x60]+0x28B"))
    $v = @($r | % { if ($_ -match '= (-?\d+)\s*$') { $Matches[1] } else { ($_ -split '\s+')[0] } })
    if ($v.Count -lt 15) { return [pscustomobject]@{ I = $I; Raw = ($r -join ' | ') } }
    $f = @($v[2..7] | % { [double]$_ }); $d = [math]::Sqrt([math]::Pow($f[0] - $f[3], 2) + [math]::Pow($f[1] - $f[4], 2) + [math]::Pow($f[2] - $f[5], 2))
    $e0 = [uint32]($v[12] -replace '\D.*', ''); $ms = [int]$v[8]; $ma = [int]$v[9]; $ps = [int]$v[10]; $pa = [int]$v[11]
    $why = @(); if ($v[0] -ne '1') { $why += 'flag48' }; if ($v[1] -ne '0') { $why += 'flag55' }; if (($e0 -band 4) -eq 0) { $why += 'partnerE0' }
    if ($d -gt 300) { $why += 'far' }; if ($ms -ne 0 -or ($ma -ge 7 -and $ma -lt 14)) { $why += "main $ms/$ma" }; if ($ps -ne 0 -or ($pa -ge 7 -and $pa -lt 14)) { $why += "partner $ps/$pa" }
    $block = if ([int]$v[13] -eq 6) { [int]$v[14] } else { -1 }
    [pscustomobject]@{ I = $I; Dist = [int]$d; Main = "$ms/$ma"; Partner = "$ps/$pa"; E0 = ('0x{0:X}' -f $e0); Block = $block; Why = $(if ($why) { $why -join ',' } else { 'offered' }) }
}
# Each character's selected outfit on $I (sPlayerCostume *0xDCC00C: Rebecca's current costume at +0x54, Billy's at +0x60, the
# id its first byte) and the two units' models (uCharaBase +0xF0).
function Outfits([string]$I) {
    $r = @(& $Insp -p $I 'u8 [0xDCC00C]+0x54 ; u8 [0xDCC00C]+0x60 ; u32 [[0xDCBF3C]+0x2C]+0xF0 ; u32 [[0xDCBF3C]+0x3C]+0xF0')
    $v = @($r | % { if ($_ -match '\(0x([0-9A-F]+)\)') { $Matches[1] } else { ($_ -split '\s+')[0] } })
    [pscustomobject]@{ I = $I; Rebecca = [int]$v[0]; Billy = [int]$v[1]; CtrlModel = $v[2]; PartnerModel = $v[3] }
}
# The open map's partner marker on $I (sSubMenu +0x64 uMapManager: +0x30 state 5 open, +0x48 floor, +0x94 uGUIMapCommon with the
# markers at +0x128C Rebecca / +0x1290 Billy; cGUIInstNull +0xA0/+0xA4 the position). $Who: the partner's name.
function MapMarker([string]$I, [string]$Who) {
    $o = if ($Who -eq 'Rebecca') { '0x128C' } else { '0x1290' }; $m = '[[0xDCEBD0]+0x64]'
    $r = @(& $Insp -p $I "i32 $m+0x30 ; i32 $m+0x48 ; f32 [[$m+0x94]+$o]+0xA0 ; f32 [[$m+0x94]+$o]+0xA4")
    $v = @($r | % { ($_ -split '\s+')[0] })
    [pscustomobject]@{ I = $I; State = $v[0]; Floor = $v[1]; X = $v[2]; Y = $v[3] }
}
# Native trade on $I (bot CoopTest 54): its controlled character's grid slot $Own and the partner's slot $Partner, as the
# inventory's Exchange (sItem::trade 0x4DDFC0).
function Trade([string]$I, [int]$Own, [int]$Partner) { Act4 $I CoopTest 54 $Own $Partner | Out-Null }
# Selects outfit $Id for $I's controlled character (bot CoopTest 55; it loads at the next playable frame).
function Set-Outfit([string]$I, [int]$Id) { Act4 $I CoopTest 55 $Id | Out-Null }
# Waits until both PCs show the same two bags (BagLine) for 0.6 s; the line, or $null on timeout.
function Wait-BagsAgree([double]$TimeoutSec = 8) {
    $d = (Get-Date).AddSeconds($TimeoutSec); $since = $null
    while ((Get-Date) -lt $d) {
        $a = BagLine A; $b = BagLine B
        if ($a -and $a -eq $b) { if (-not $since) { $since = Get-Date } elseif (((Get-Date) - $since).TotalMilliseconds -ge 600) { return $a } } else { $since = $null }
        Start-Sleep -Milliseconds 150
    }
    $null
}
# The outfits registered for each character on $I (sPlayerCostume: Rebecca's list at +0x24..+0x28, Billy's at +0x30..+0x34, 12-byte
# entries, the id their first byte; setCostume refuses an id not in the list). DLC outfits register only when Steam says they are owned.
function OutfitList([string]$I) {
    $o = [ordered]@{ I = $I }
    foreach ($c in @(@('Rebecca', 0x24), @('Billy', 0x30))) {
        $r = @(& $Insp -p $I ('u32 [0xDCC00C]+0x{0:X} ; u32 [0xDCC00C]+0x{1:X}' -f $c[1], ($c[1] + 4)))
        $v = @($r | % { if ($_ -match '\(0x([0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } else { 0 } })
        $ids = @(); for ($p = $v[0]; $p -lt $v[1] -and $ids.Count -lt 32; $p += 12) { $ids += [int]((& $Insp -p $I ('u8 0x{0:X}' -f $p)) -split '\s+')[0] }
        $o[$c[0]] = $ids -join ','
    }
    [pscustomobject]$o
}

# ==== Alt only for Alt+Enter; Esc does what Alt did (enhanced/display.cpp FilterGameKeyboard) ==================
# The game's keyboard: sKeyboard (0xE2E148) +0x120 on, +0x160 trigger. Word 0: VK_ESCAPE 0x08000000, VK_MENU 0x40000,
# VK_RETURN 0x2000; word 5 (+0x134): VK_LMENU/VK_RMENU 0x30. With the filter Alt never shows.
function KbWords([string]$I) { $v = @(& $Insp -p $I 'u32 [0xE2E148]+0x120 ; u32 [0xE2E148]+0x134' | % { if ($_ -match '\(0x([0-9A-F]+)\)') { [Convert]::ToUInt32($Matches[1], 16) } else { [uint32]0 } }); [pscustomobject]@{ On0 = $v[0]; On5 = $v[1] } }
# The keyboard while $Keys are held (bot DirectInput keys, 40 frames, read 0.3 s in): 'Alt' 0/0 'Esc' 1/0.
function KbHeld([string]$I, [string[]]$Keys) {
    Bot $I; Send-Re0Input -Keys $Keys -TtlFrames 40 | Out-Null; Start-Sleep -Milliseconds 300; $k = KbWords $I; Start-Sleep -Milliseconds 500
    'alt {0}/{1} esc {2} enter {3}' -f [int](($k.On0 -band 0x40000) -ne 0), [int](($k.On5 -band 0x30) -ne 0), [int](($k.On0 -band 0x08000000) -ne 0), [int](($k.On0 -band 0x2000) -ne 0)
}
# Alt then Esc in one menu of $I (room main phase 1 to start): 'inv' (phase 5), 'map' (11) or 'pause' (sGamePause 1).
# Returns what each press left: the phase or pause state after Alt (must be unchanged) and after Esc (closed, and the
# pause menu not opened by the same press).
function AltEsc-Case([string]$I, [ValidateSet('inv', 'map', 'pause')][string]$Menu) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $st = { $g = if ((PhaseNo $I) -eq 5) { " gui $((InvState $I).State)" } else { '' }; "ph $(PhaseNo $I) pause $(PauseMenuState $I)$g" }
    $open = switch ($Menu) { 'inv' { Open-Inv $I } 'map' { Open-Map $I } 'pause' { [void](Open-PauseEsc $I); (PauseMenuState $I) -eq '1' } }
    Start-Sleep -Milliseconds 400; $s0 = & $st
    K Alt 8 $I; Start-Sleep -Milliseconds 400; $s1 = & $st
    # Esc until it is closed (at most twice: a menu still opening may take the first one as something else).
    $esc = @(); for ($k = 0; $k -lt 2 -and -not ((PhaseNo $I) -eq 1 -and (PauseMenuState $I) -eq '0'); $k++) {
        K Esc 6 $I; $d = (Get-Date).AddSeconds(2.5); while ((Get-Date) -lt $d -and -not ((PhaseNo $I) -eq 1 -and (PauseMenuState $I) -eq '0')) { Start-Sleep -Milliseconds 100 }
        $esc += & $st }
    Start-Sleep -Milliseconds 700; $s2 = & $st
    [pscustomobject]@{ Menu = $Menu; Opened = $open; Open = $s0; AfterAlt = $s1; Esc = ($esc -join ' / '); Then = $s2; Sec = [Math]::Round($sw.Elapsed.TotalSeconds, 1) }
}
# In plain play: Alt opens no pause menu (the game's own key was Alt).
function AltPlay-Case([string]$I) { $p0 = PauseMenuState $I; K Alt 8 $I; Start-Sleep -Milliseconds 500; "pause $p0 -> $(PauseMenuState $I) (phase $(PhaseNo $I))" }
# A running event or movie on $I: Alt held 1 s skips nothing (its key unchanged), Esc skips it (key changes; two tries,
# a demo ignores Esc in its fade-in).
function AltEsc-Skip([string]$I) {
    $k0 = (EventOf $I).Key; Hold Alt 1000 $I; Start-Sleep -Milliseconds 600; $k1 = (EventOf $I).Key
    $k2 = $k1; $tries = 0
    while ($tries -lt 2 -and $k2 -eq $k1) {
        $tries++; K Esc 6 $I; $d = (Get-Date).AddSeconds(2.5); while ((Get-Date) -lt $d -and (EventOf $I).Key -eq $k1) { Start-Sleep -Milliseconds 100 }
        $k2 = (EventOf $I).Key
    }
    [pscustomobject]@{ Before = $k0; AfterAlt = $k1; AfterEsc = $k2; EscTries = $tries }
}

# ==== Together doors: both players action the door (17 Dec 2026, story::DoorHandshake) =========================
# Ted: "like RE5: one player actions the door, it then goes into a waiting-for-the-other-player state. They can cancel
# out of it, or wait for the other player to also action the door." Each Door-* case starts settled, logs its steps
# with the time and returns a row (Case, Pass, Sec, Detail); $global:DoorRows keeps them.
$global:DoorRows = @()
function Door-Row([string]$Case, [bool]$Pass, [double]$Sec, [string]$Detail) {
    $r = [pscustomobject]@{ Case = $Case; Pass = $Pass; Sec = [math]::Round($Sec, 1); Detail = $Detail }
    $global:DoorRows += $r; Write-Host ("[{0}] {1} {2:N1} s: {3}" -f $(if ($Pass) { 'PASS' } else { 'FAIL' }), $Case, $Sec, $Detail); $r
}
function Door-Step([string]$What) { Write-Host ("  {0:HH:mm:ss.f} {1}" -f (Get-Date), $What) }
# The top-centre label on $I as drawn ("Waiting for <name>", "<name> is waiting for you", "Spectating <name>", "").
function DoorLabel([string]$I) { $s = SwapSt $I; if ($s) { $s.Label } else { '?' } }
# $I's character moved since $From (x/z, from PlayersXZ) after W held for $Frames.
function Door-Moves([string]$I, [int]$Frames = 20) {
    $a = (PlayersXZ $I).controlled; Bot $I; Send-Re0Input -Keys W -TtlFrames $Frames | Out-Null; Start-Sleep -Milliseconds ([int]($Frames * 17 + 300))
    $b = (PlayersXZ $I).controlled; [int][math]::Sqrt([math]::Pow($b.X - $a.X, 2) + [math]::Pow($b.Z - $a.Z, 2))
}
# Both in tr02 (tr1b): the key card door unlocked (flag 0, or locked with -Locked), Movie 6 seen (390), before the brake
# (121, 113, 108 clear), no timer; $P by the door, the other at the car's far end.
# A pause menu left open (a failed case): closed first.
function Door-ClosePause { foreach ($i in 'A', 'B') { if ((PauseMenuState $i) -eq '1') { Door-Step "$i's pause menu is open: Esc"; K Esc 4 $i } } }
function Door-Tr02Setup([string]$P, [switch]$Locked) {
    Door-ClosePause; Settle-All 30 | Out-Null; Invincible A 1; Invincible B 1; Stop-Timer
    foreach ($kv in @{ 0 = $(if ($Locked) { 0 } else { 1 }); 390 = 1; 121 = 0; 113 = 0; 108 = 0 }.GetEnumerator()) { Flag A $kv.Key $kv.Value }
    Start-Sleep -Milliseconds 300
    if ((Room A) -notin 2, 27 -or (Room B) -notin 2, 27) { Door-Step 'warp both to tr02'; Warp-Both 2 A 0 | Out-Null; Settle-All 20 | Out-Null }
    $o = Other $P; Tp $P 1900 0 150 90; Tp $o 3080 0 185 -90; Start-Sleep -Milliseconds 500
}
# After a together door case: both settled; out of tr00 with the brake state back if a case went on into it (tr01 T1
# is an action now: nothing starts on the arrival in tr01).
function Door-AfterTr01 {
    Settle-All 20 | Out-Null
    if ((Room A) -eq 0 -or (Room B) -eq 0) { Away-Tr00 A; Away-Tr00 B; Reset-Tr00 }
}
# The key card door (tr02 T1, a Check door): $P actions it first and waits (label, held still); the other one sees
# "<name> is waiting for you", comes close (nothing happens), actions it too: both into tr01:1 (then tr01 T1, tr00).
function Door-Tr02([string]$P = 'A') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = Other $P
    Door-Tr02Setup $P; MarkBoth
    Door-Step "$P actions the key card door"; RunTrig $P 1
    $ready = Wait-Log $P 'together door tr02 T1: this player actioned it and is ready there' 5
    $seen = Wait-Log $o 'together door tr02 T1: the other player actioned it and is ready there' 5
    Start-Sleep -Milliseconds 700
    $lp = DoorLabel $P; $lo = DoorLabel $o; $moved = Door-Moves $P
    Door-Step "$o comes close: nothing may happen"; Tp $o 2010 0 160 90; Start-Sleep -Milliseconds 2000
    $still = (Room $P) -in 2, 27 -and (Room $o) -in 2, 27 -and -not (Wait-Log A 'tr02 T1: both players actioned it' 0.1)
    Door-Step "$o actions it too"; RunTrig $o 1
    $go = Wait-Log A 'together door tr02 T1: both players actioned it: this PC''s run goes through' 5
    $thr = Wait-Log B 'together door tr02 T1: both players actioned it: the other player''s run takes this player through' 5
    $in = (Wait-RoomIn A 1, 0 20) -and (Wait-RoomIn B 1, 0 20)
    $pulled = Wait-Log B 'pulled into tr01:1 \(door' 3
    $r = Door-Row "key card door, $P first" ([bool]$ready -and [bool]$seen -and $lp -match '^Waiting for ' -and $lo -match ' is waiting for you$' -and $moved -lt 5 -and $still -and [bool]$go -and [bool]$thr -and $in -and [bool]$pulled) $sw.Elapsed.TotalSeconds `
        "ready $([bool]$ready), seen $([bool]$seen), labels '$lp' / '$lo', moved $moved, nothing when close $still, go $([bool]$go), guest through $([bool]$thr), guest pulled $([bool]$pulled), rooms $(Room A)/$(Room B)"
    Door-Step 'settle'; Door-AfterTr01; $r
}

# A cancel: $P actions the door, then cancels ($How: Esc, or the switch-character button): free to move, no label on
# either PC, no pause menu, no message; then the other one actions it (now it waits) and $P again: both through.
function Door-Cancel([string]$P = 'B', [ValidateSet('Esc', 'Button')][string]$How = 'Esc') {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $o = Other $P
    Door-Tr02Setup $P; Tp $o 2010 0 160 90; Start-Sleep -Milliseconds 300; MarkBoth
    Door-Step "$P actions the door"; RunTrig $P 1
    $ready = Wait-Log $P 'together door tr02 T1: this player actioned it and is ready there' 5; Start-Sleep -Milliseconds 500
    Door-Step "$P cancels ($How)"
    if ($How -eq 'Esc') { K Esc 4 $P } else { HoldV $P 200 }
    $cx = Wait-Log $P 'together door tr02 T1: cancelled' 4
    $ended = Wait-Log $P 'tr02 T1: cancelled: script ends here' 3
    $oseen = Wait-Log $o 'together door tr02 T1: the other player''s cancelled' 3
    Start-Sleep -Milliseconds 1300
    $lp = DoorLabel $P; $lo = DoorLabel $o; $pause = PauseMenuState $P; $ph = PhaseNo $P; $moved = Door-Moves $P 15
    Door-Step "$o actions it (it waits now), then $P"; Tp $P 1950 0 160 90; Start-Sleep -Milliseconds 300; RunTrig $o 1
    $owait = Wait-Log $o 'together door tr02 T1: this player actioned it and is ready there' 5; Start-Sleep -Milliseconds 500; $lp2 = DoorLabel $P
    RunTrig $P 1
    $in = (Wait-RoomIn A 1, 0 20) -and (Wait-RoomIn B 1, 0 20)
    $r = Door-Row "cancel ($How, $P)" ([bool]$ready -and [bool]$cx -and [bool]$ended -and [bool]$oseen -and $lp -notmatch 'Waiting' -and $lo -notmatch 'waiting' -and $pause -ne '1' -and $ph -eq 1 -and $moved -ge 5 -and [bool]$owait -and $lp2 -match ' is waiting for you$' -and $in) $sw.Elapsed.TotalSeconds `
        "ready $([bool]$ready), cancelled $([bool]$cx), script ended $([bool]$ended), $o saw it $([bool]$oseen), labels after '$lp' / '$lo', pause menu $pause, phase $ph, moved $moved, then $o waits $([bool]$owait) ('$lp2' on $P), both through $in ($(Room A)/$(Room B))"
    Door-Step 'settle'; Door-AfterTr01; $r
}

# Both action the door in the same frame (as near as the bot gets): one go, both through.
function Door-Same {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Door-Tr02Setup A; Tp B 2010 0 160 90; Start-Sleep -Milliseconds 300; MarkBoth
    Door-Step 'both action the door'; RunTrig A 1; RunTrig B 1
    $in = (Wait-RoomIn A 1, 0 20) -and (Wait-RoomIn B 1, 0 20)
    $gos = (LinesAfterMarkD A 'tr02 T1: both players actioned it: this PC''s run goes through').Count
    $r = Door-Row 'both at once' ($in -and $gos -eq 1) $sw.Elapsed.TotalSeconds "both through $in ($(Room A)/$(Room B)), host go lines $gos"
    Door-Step 'settle'; Door-AfterTr01; $r
}
function LinesAfterMarkD([string]$I, [string]$Re) { $l = Get-Content "$CoopRoot\$I\enhanced.log" -ReadCount 0; $from = [int]$global:M14Marks[$I]; @(for ($k = $from; $k -lt $l.Count; $k++) { if ($l[$k] -match $Re) { $l[$k] } }) }

# The race: B waits; A actions the door and B cancels at once. Either both go through, or A waits with B free (never
# one through alone or both stuck). A's wait is cancelled after.
function Door-Race {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Door-Tr02Setup B; Tp A 2010 0 160 90; Start-Sleep -Milliseconds 300; MarkBoth
    RunTrig B 1; Wait-Log B 'together door tr02 T1: this player actioned it and is ready there' 5 | Out-Null; Start-Sleep -Milliseconds 400
    Door-Step 'A actions, B cancels at once'; RunTrig A 1; HoldV B 200
    Start-Sleep -Milliseconds 2500
    $ra = Room A; $rb = Room B; $la = DoorLabel A; $lb = DoorLabel B
    $through = $ra -in 1, 0 -and $rb -in 1, 0
    $awaits = $ra -in 2, 27 -and $rb -in 2, 27 -and $la -match '^Waiting for ' -and $lb -match ' is waiting for you$'
    $r = Door-Row 'race: B cancels as A actions' ($through -or $awaits) $sw.Elapsed.TotalSeconds "rooms $ra/$rb, labels '$la' / '$lb': $(if ($through) { 'both went through' } elseif ($awaits) { 'A waits, B free' } else { 'neither' })"
    if ($awaits) { HoldV A 200; Start-Sleep -Milliseconds 800 }
    if ($through) { Door-AfterTr01 }
    $r
}

# Locked: the key card door before the card (flag 0 clear): no ready state, the game's own message.
function Door-Locked {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Door-Tr02Setup A -Locked; MarkBoth
    RunTrig A 1; Start-Sleep -Milliseconds 1500
    $ready = Wait-Log A 'together door tr02 T1: this player actioned it' 0.1; $ph = PhaseNo A; $la = DoorLabel A
    Answer-Choice A; Start-Sleep -Milliseconds 400
    $r = Door-Row 'locked door: the game''s message' (-not $ready -and $ph -eq 2 -and $la -notmatch 'Waiting') $sw.Elapsed.TotalSeconds "ready $([bool]$ready), phase $ph (2: message), label '$la'"
    Flag A 0 1; $r
}

# tr01 T1 (a Start door): both in tr01, A actions it (waits; the trigger doesn't start), B actions it: the host's
# trigger runs, both into tr00, Demo 29 on both.
function Door-Tr01 {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Door-ClosePause; Settle-All 30 | Out-Null; Invincible A 1; Invincible B 1; Stop-Timer; Flag A 121 0; Start-Sleep -Milliseconds 300
    if ((Room A) -ne 1 -or (Room B) -ne 1) { Door-Step 'warp both to tr01'; Warp-Both 1 A 0 | Out-Null; Settle-All 20 | Out-Null }
    Tp A 1580 0 190 90; Tp B 520 0 190 90; Start-Sleep -Milliseconds 500; MarkBoth
    Door-Step 'A actions tr01 T1'; RunTrig A 1
    $ready = Wait-Log A 'together door tr01 T1: this player actioned it and is ready there' 5; Start-Sleep -Milliseconds 800
    $la = DoorLabel A; $lb = DoorLabel B; $noRun = -not (Wait-Log A 'tr01 T1.*runs here' 0.1) -and (Room A) -eq 1
    Door-Step 'B actions it too'; Tp B 1480 0 200 90; Start-Sleep -Milliseconds 300; RunTrig B 1
    $go = Wait-Log A 'together door tr01 T1: both players actioned it' 5
    $d = (Get-Date).AddSeconds(20); while ((Get-Date) -lt $d -and -not ((Room A) -eq 0 -and (Room B) -eq 0)) { Start-Sleep -Milliseconds 100 }
    $in = (Room A) -eq 0 -and (Room B) -eq 0 # the room only: Demo 29 plays now (not phase 1)
    $da = Wait-Log A 'Demo 29 in tr00.*(runs|plays here directly)' 20; $db = Wait-Log B 'Demo 29 in tr00.*(runs|plays here directly)' 20
    $r = Door-Row 'tr01 T1 (Start door)' ([bool]$ready -and $la -match '^Waiting for ' -and $lb -match ' is waiting for you$' -and $noRun -and [bool]$go -and $in -and [bool]$da -and [bool]$db) $sw.Elapsed.TotalSeconds `
        "ready $([bool]$ready), labels '$la' / '$lb', trigger held $noRun, go $([bool]$go), rooms $(Room A)/$(Room B), Demo 29 A $([bool]$da) B $([bool]$db)"
    Door-Step 'settle'; Door-AfterTr01; $r
}

# sh1f T4 (the Main Hall, a Check door after the ladder's choice): A actions it and answers; B, in sh1e, sees "<name> is
# waiting for you" there; B comes and actions it: both into sh00:3, Movie 13 on both (skipped).
function Door-Hall {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Invincible A 1; Invincible B 1
    Door-ClosePause; Settle-All 30 | Out-Null; Flag A 158 0; Start-Sleep -Milliseconds 300
    Warp A 67 0; Warp B 66 0; Wait-Room A 67 25 | Out-Null; Wait-Room B 66 25 | Out-Null; Settle-All 20 | Out-Null; MarkBoth
    Door-Step 'A actions sh1f T4 and answers the choice'; RunTrig A 4; Start-Sleep -Milliseconds 800; Answer-Choice A
    $ready = Wait-Log A 'together door sh1f T4: this player actioned it and is ready there' 6; Start-Sleep -Milliseconds 800
    $la = DoorLabel A; $lb = DoorLabel B
    Door-Step 'B comes into sh1f and actions it'; $pa = (PlayersXZ A).controlled; Warp B 67 0; Wait-Room B 67 20 | Out-Null; Settle-All 10 @('B') | Out-Null
    RunTrig B 4; Start-Sleep -Milliseconds 800; Answer-Choice B
    $go = Wait-Log A 'together door sh1f T4: both players actioned it' 8
    $d = (Get-Date).AddSeconds(15); while ((Get-Date) -lt $d -and -not ((Room A) -in 36, 46, 77 -and (Room B) -in 36, 46, 77)) { Start-Sleep -Milliseconds 100 }
    $in = (Room A) -in 36, 46, 77 -and (Room B) -in 36, 46, 77
    $ma = Wait-Log A 'Movie 13 in sh00.*(runs|plays here directly)' 15; $mb = Wait-Log B 'Movie 13 in sh00.*(runs|plays here directly)' 15
    Skip-All 30 1 | Out-Null
    Door-Row 'sh1f T4 into the Main Hall' ([bool]$ready -and $la -match '^Waiting for ' -and $lb -match ' is waiting for you$' -and [bool]$go -and $in -and [bool]$ma -and [bool]$mb) $sw.Elapsed.TotalSeconds `
        "ready $([bool]$ready), labels '$la' / '$lb' (B in another room), go $([bool]$go), rooms $(Room A)/$(Room B), Movie 13 A $([bool]$ma) B $([bool]$mb)"
}

# dm02 T5, Rebecca's fall (story::TogetherEvents Watch) with A1's vent wait (Billy's PC follows Rebecca into dm02 from
# flag 204 and is back in dm0b at the panel's flag 192): Movie 17, Demo 57 and Movie 18 play on Billy's PC too, and Billy
# ends in dm0b. Test-VentWait's route, then the logs.
function Door-Fall {
    $sw = [Diagnostics.Stopwatch]::StartNew(); Door-ClosePause; Settle-All 20 | Out-Null
    $rows = Test-VentWait
    $b = $BilI
    $m17 = Wait-Log $b 'Movie 17 in dm02.*(runs|plays here directly)' 1; $d57 = Wait-Log $b 'Demo 57 in dm02.*(runs|plays here directly)' 1
    $m18 = Wait-Log $b 'Movie 18 in dm02.*(runs|plays here directly)' 1
    $vent = @($rows | ? { -not $_.Ok }).Count -eq 0
    Door-Row 'dm02 T5 fall with the vent wait' ([bool]$m17 -and [bool]$d57 -and [bool]$m18 -and (Room $b) -eq 97) $sw.Elapsed.TotalSeconds `
        "on Billy's PC: Movie 17 $([bool]$m17), Demo 57 $([bool]$d57), Movie 18 $([bool]$m18); Billy in $(Room $b); Test-VentWait rows ok $vent ($((@($rows | % { "$($_.Case): $($_.Ok)" })) -join '; '))"
}
