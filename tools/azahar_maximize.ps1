# Keeps Azahar's main window maximized (not full screen) while a test runs.
# Azahar restores its last saved geometry, which can come up as a small dialog-sized window;
# a background job finds the process's top-level "Azahar" window and maximizes it whenever
# it is not, for the first $Secs seconds after launch.
function Start-AzaharMaximize([int]$ProcId, [int]$Secs = 120) {
    Start-Job -ArgumentList $ProcId, $Secs -ScriptBlock {
        param($procId, $secs)
        Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class NfsugMax {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    public static int Run(uint want) {
        int n = 0;
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid != want || !IsWindowVisible(h)) return true;
            var sb = new StringBuilder(256); GetWindowText(h, sb, 256);
            if (sb.ToString().StartsWith("Azahar") && !IsZoomed(h)) { ShowWindowAsync(h, 3); n++; }
            return true;
        }, IntPtr.Zero);
        return n;
    }
}
"@
        $end = (Get-Date).AddSeconds($secs)
        while ((Get-Date) -lt $end) {
            if (-not (Get-Process -Id $procId -ErrorAction SilentlyContinue)) { break }
            [void][NfsugMax]::Run([uint32]$procId)
            Start-Sleep -Milliseconds 500
        }
    } | Out-Null
}
