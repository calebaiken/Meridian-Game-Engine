# Start a new hidden, blank instance, let it settle and close only that process's window.
param([string]$Editor=(Join-Path $PSScriptRoot '..\bin\Meridian.exe'))
$ErrorActionPreference='Stop'
if(-not ('MeridianWindowProbe' -as [type])){
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class MeridianWindowProbe {
    private delegate bool Visit(IntPtr h, IntPtr unused);
    [DllImport("user32.dll")] private static extern bool EnumWindows(Visit f, IntPtr p);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr h, StringBuilder text, int len);
    [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public static IntPtr Find(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, p) => {
            uint id;
            GetWindowThreadProcessId(h, out id);
            if (id == pid) {
                var text = new StringBuilder(128);
                GetClassName(h, text, 128);
                if (text.ToString() == "MeridianStudio") { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static void Close(uint pid) {
        IntPtr h = Find(pid);
        if (h != IntPtr.Zero) PostMessage(h, 0x10, IntPtr.Zero, IntPtr.Zero);
    }
}
'@
}
$exe=Get-Item -LiteralPath $Editor
$p=Start-Process -WindowStyle Hidden -FilePath $exe.FullName -PassThru
try {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    while([MeridianWindowProbe]::Find($p.Id) -eq [IntPtr]::Zero) {
        if($p.HasExited -or $timer.Elapsed.TotalSeconds -gt 15){throw 'Editor window did not initialize'}
        Start-Sleep -Milliseconds 100
    }
    Start-Sleep -Seconds 4
    $p.Refresh()
    $cpu=$p.TotalProcessorTime
    $timer.Restart()
    Start-Sleep -Seconds 6
    $p.Refresh()
    if($p.HasExited){throw 'Editor closed during measurement'}
    [pscustomobject]@{
        BinaryBytes=$exe.Length
        ProcessId=$p.Id
        Host='Win32 hidden blank editor'
        IntervalSeconds=$timer.Elapsed.TotalSeconds
        CpuSeconds=($p.TotalProcessorTime-$cpu).TotalSeconds
        WorkingSetMiB=[math]::Round($p.WorkingSet64 / 1MB,2)
        PrivateBytesMiB=[math]::Round($p.PrivateMemorySize64 / 1MB,2)
    } | ConvertTo-Json
} finally {
    if(-not $p.HasExited){[MeridianWindowProbe]::Close($p.Id)}
    if(-not $p.WaitForExit(5000)){throw 'Probe window did not respond to WM_CLOSE'}
}
