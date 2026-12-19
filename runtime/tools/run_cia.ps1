# Runs a VxAce3DS CIA in Azahar with its window hidden, then prints the runtime log.
#   run_cia.ps1 -Cia <file.cia> -Title <title id low, e.g. 0eb31200> [-Seconds 300] [-Until "Script error"] [-Tail 80]
#               [-ShotAt 70,100 [-ShotName shot]]   screenshots of the Azahar window alone, next to this script
# -Gdb <port> starts Azahar's GDB stub there (RpgMV3DS/runtime/tools/pc_sample.py samples where the CPU is).
# Without -Cia it boots the title that is already installed. To press buttons, write
# %APPDATA%\Azahar\sdmc\rpgcia\vxace3ds\autoinput.txt (see controls.c): Azahar ignores keys sent to a hidden window.
# Shares the machine with other agents' Azahar runs: it only stops the Azahar processes it started
# (by process id) and doesn't touch Azahar's settings file, so sound stays at the user's setting.
param([string]$Cia = "", [Parameter(Mandatory)][string]$Title, [int]$Seconds = 300, [string]$Until = "Script error", [int]$Tail = 80, [int[]]$ShotAt = @(), [string]$ShotName = "shot", [int]$Gdb = 0)

$azahar = "C:\Modding\3ds\Azahar\azahar.exe"
$logs = "$env:APPDATA\Azahar\sdmc\rpgcia\logs"
# The runtime logs to rpgcia\logs\<build label>\log.txt. This run's log is the newest one written since
# the start by this engine (another agent's run may be writing its own).
function Find-RunLog([datetime]$Since) {
    Get-ChildItem "$logs\*\log.txt" -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $Since } |
        Sort-Object LastWriteTime -Descending |
        Where-Object { (Get-Content $_.FullName -TotalCount 2) -match 'VxAce3DS runtime' } |
        Select-Object -First 1 -ExpandProperty FullName
}
$log = $null
$appGlob = "$env:APPDATA\Azahar\sdmc\Nintendo 3DS\*\*\title\00040000\$Title\content\*.app"

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class AzWinVxRun {
    public delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint flags);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern int GetWindowTextLength(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
    public struct RECT { public int L, T, R, B; }
    // The emulator window: titled "Azahar <version> | <game>" (not the Secondary Window or a dialog)
    public static IntPtr MainWin(int pid) {
        IntPtr best = IntPtr.Zero;
        EnumWindows((h, p) => {
            uint wpid; GetWindowThreadProcessId(h, out wpid);
            if (wpid == (uint)pid) {
                var t = new System.Text.StringBuilder(256); GetWindowText(h, t, 256); string s = t.ToString();
                if (s.StartsWith("Azahar ") && s.Contains(" | ") && !s.Contains("Secondary")) { best = h; }
            }
            return true;
        }, IntPtr.Zero);
        return best;
    }
    // Shows the window off-screen without activating it, and saves a picture of it alone (PrintWindow, flag 3).
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static bool Shot(int pid, string path) {
        SetProcessDPIAware();   // window sizes in real pixels, as Azahar draws them (else shots are cut off with display scaling)
        IntPtr h = MainWin(pid);
        if (h == IntPtr.Zero) return false;
        SetWindowPos(h, new IntPtr(1), 0, 0, 820, 1060, 0x0010 | 0x0040);   // HWND_BOTTOM, NOACTIVATE|SHOWWINDOW: behind every other window
        System.Threading.Thread.Sleep(1500);
        RECT r; GetWindowRect(h, out r);
        using (var bmp = new System.Drawing.Bitmap(r.R - r.L, r.B - r.T)) {
            using (var g = System.Drawing.Graphics.FromImage(bmp)) {
                IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 3); g.ReleaseHdc(dc);
            }
            bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
        }
        ShowWindow(h, 0);
        return true;
    }
    public static int HideAll(int pid) {
        int n = 0;
        EnumWindows((h, p) => {
            uint wpid; GetWindowThreadProcessId(h, out wpid);
            if (wpid == (uint)pid && IsWindowVisible(h)) { ShowWindow(h, 0); n++; }
            return true;
        }, IntPtr.Zero);
        return n;
    }
}
"@ -ReferencedAssemblies System.Drawing
if (-not ("AzWinVxRun" -as [type])) { "Window helper failed to compile: not starting Azahar."; exit 1 }

$mine = @()
try {
    if ($Cia) {
        # Azahar installs, then waits on a dialog nobody sees: wait until this title's file stops growing.
        $since = Get-Date
        $inst = Start-Process $azahar -ArgumentList "-i `"$((Resolve-Path $Cia).Path)`"" -WindowStyle Hidden -PassThru
        $mine += $inst
        $app = $null; $lastSize = -1; $stable = 0
        while (((Get-Date) - $since).TotalSeconds -lt 600) {
            Start-Sleep -Seconds 2
            [void][AzWinVxRun]::HideAll($inst.Id)
            $app = Get-ChildItem $appGlob -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $since } |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1
            if ($inst.HasExited) { break }
            if ($app) {
                if ($app.Length -eq $lastSize) { $stable++ } else { $stable = 0; $lastSize = $app.Length }
                if ($stable -ge 3) { break }
            }
        }
        if (-not $inst.HasExited) { Stop-Process -Id $inst.Id -Force; Start-Sleep -Milliseconds 500 }
        if (-not $app) { "Installing the CIA failed: title $Title wasn't (re)installed."; exit 1 }
        "Installed $($app.FullName) ($([int]($app.Length / 1MB)) MB) in $([int]((Get-Date) - $since).TotalSeconds) s."
    }
    $app = Get-ChildItem $appGlob -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $app) { "Title $Title isn't installed in Azahar."; exit 1 }
    $start = Get-Date
    $proc = Start-Process $azahar -ArgumentList "$(if ($Gdb) { "-g $Gdb " })`"$($app.FullName)`"" -WindowStyle Hidden -PassThru
    $mine += $proc
    $shots = [System.Collections.ArrayList]@($ShotAt)
    while (((Get-Date) - $start).TotalSeconds -lt $Seconds -and -not $proc.HasExited) {
        $t = ((Get-Date) - $start).TotalSeconds
        if ($shots.Count -gt 0 -and $t -ge $shots[0]) {
            $file = "$PSScriptRoot\$ShotName-$($shots[0]).png"
            if ([AzWinVxRun]::Shot($proc.Id, $file)) { "Screenshot: $file" }
            $shots.RemoveAt(0)
            continue
        }
        [void][AzWinVxRun]::HideAll($proc.Id)
        Start-Sleep -Milliseconds 500
        if ($shots.Count -gt 0) { continue }
        if (-not $log) { $log = Find-RunLog $start }
        if ($Until -and $log -and (Select-String -Path $log -Pattern $Until -SimpleMatch -Quiet)) { break }
    }
    if ($proc.HasExited) { "Azahar exited by itself (code $($proc.ExitCode)) - possibly closed by another script." }
    "Ran for $([int]((Get-Date) - $start).TotalSeconds) s."
}
finally {
    foreach ($p in $mine) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
}
if (-not $log -and $start) { $log = Find-RunLog $start }
if ($log) { "Log: $log"; Get-Content $log -Tail $Tail } else { "No runtime log: see $env:APPDATA\Azahar\log\azahar_log.txt" }
