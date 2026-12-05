# Run in the interactive desktop session you want to test.
param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference = 'Stop'
$binary = (Resolve-Path -LiteralPath $Executable).Path
if (Get-Process -Name 'macOS-for-Windows' -ErrorAction SilentlyContinue) {
    throw 'Close existing overlay sessions before running the lifecycle test.'
}

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class ShellSnapshot {
    [StructLayout(LayoutKind.Sequential)] public struct Rect {
        public int L,T,R,B;
        public override string ToString() {return String.Format("{0},{1},{2},{3}",L,T,R,B);}
    }
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct MonitorInfo {
        public int Size; public Rect Bounds, Work; public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)] public string Name;
    }
    delegate bool MonitorCallback(IntPtr m, IntPtr dc, IntPtr r, IntPtr data);
    [DllImport("user32")] static extern bool EnumDisplayMonitors(IntPtr dc,IntPtr r,MonitorCallback cb,IntPtr data);
    [DllImport("user32",CharSet=CharSet.Unicode)] static extern bool GetMonitorInfoW(IntPtr m,ref MonitorInfo info);
    [DllImport("user32",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr p,IntPtr prev,string cls,string title);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr hwnd,out int pid);
    [DllImport("user32")] static extern bool PostMessageW(IntPtr hwnd,uint msg,UIntPtr wParam,IntPtr lParam);
    [DllImport("user32")] static extern int GetWindowRgn(IntPtr hwnd,IntPtr region);
    [DllImport("gdi32")] static extern IntPtr CreateRectRgn(int x,int y,int r,int b);
    [DllImport("gdi32")] static extern int GetRgnBox(IntPtr region,out Rect bounds);
    [DllImport("gdi32")] static extern bool DeleteObject(IntPtr handle);
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr dpi);
    [DllImport("shcore")] static extern int GetDpiForMonitor(IntPtr m,int type,out uint x,out uint y);
    [StructLayout(LayoutKind.Sequential)] struct Counters {
        public uint Size,Faults;
        public UIntPtr PeakWS,WS,PeakPaged,Paged,PeakNonPaged,NonPaged,Pagefile,PeakPagefile,Private,PrivateWS;
        public ulong SharedCommit;
    }
    [DllImport("psapi")] static extern bool GetProcessMemoryInfo(IntPtr process,out Counters info,uint size);
    public static long PrivateResident(IntPtr process) {
        Counters c;
        return GetProcessMemoryInfo(process,out c,(uint)Marshal.SizeOf(typeof(Counters))) ? (long)c.PrivateWS.ToUInt64() : -1;
    }
    public static string[] Displays() {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            var rows=new List<string>();
            if (!EnumDisplayMonitors(IntPtr.Zero,IntPtr.Zero,delegate(IntPtr m,IntPtr dc,IntPtr r,IntPtr data) {
                var info=new MonitorInfo(); info.Size=Marshal.SizeOf(typeof(MonitorInfo));
                if (!GetMonitorInfoW(m,ref info)) return false;
                uint x,y; GetDpiForMonitor(m,0,out x,out y);
                rows.Add(String.Format("{0} bounds={1} work={2} dpi={3}",info.Name,info.Bounds,info.Work,x));
                return true;
            },IntPtr.Zero)) throw new Exception("Monitor enumeration failed");
            rows.Sort(); return rows.ToArray();
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static string[] Bars() {
        var rows=new List<string>();
        foreach(string cls in new[]{"Shell_TrayWnd","Shell_SecondaryTrayWnd"}) {
            IntPtr h=IntPtr.Zero;
            while((h=FindWindowExW(IntPtr.Zero,h,cls,null))!=IntPtr.Zero)
                rows.Add(cls+" "+h+" "+IsWindowVisible(h));
        }
        rows.Sort(); return rows.ToArray();
    }
    public static int Widgets(int pid,string title) {
        int count=0; IntPtr h=IntPtr.Zero;
        while((h=FindWindowExW(IntPtr.Zero,h,"macOS-for-Windows.Overlay",title))!=IntPtr.Zero) {
            int owner; GetWindowThreadProcessId(h,out owner); if(owner==pid) ++count;
        }
        return count;
    }
    public static IntPtr Island(int pid) {
        IntPtr h=IntPtr.Zero;
        while((h=FindWindowExW(IntPtr.Zero,h,"macOS-for-Windows.Overlay","Dynamic Island"))!=IntPtr.Zero) {
            int owner; GetWindowThreadProcessId(h,out owner); if(owner==pid) return h;
        }
        return IntPtr.Zero;
    }
    public static int InputWidth(IntPtr hwnd) {
        IntPtr region=CreateRectRgn(0,0,0,0);
        try {
            Rect box;
            if(GetWindowRgn(hwnd,region)==0 || GetRgnBox(region,out box)==0) return 0;
            return box.R-box.L;
        } finally { DeleteObject(region); }
    }
    public static void ClickHeader(IntPtr hwnd) {
        if(!PostMessageW(hwnd,0x0202,UIntPtr.Zero,new IntPtr((10<<16)|100)))
            throw new Exception("Could not send header click");
    }
}
'@
function Wait-Until([scriptblock]$Condition, [string]$Failure) {
    $limit = [Diagnostics.Stopwatch]::StartNew()
    do {
        if (& $Condition) { return }
        Start-Sleep -Milliseconds 80
    } while ($limit.Elapsed.TotalSeconds -lt 15)
    throw $Failure
}
$beforeDisplays = @([ShellSnapshot]::Displays())
$beforeBars = @([ShellSnapshot]::Bars())
if (!$beforeDisplays.Count -or !$beforeBars.Count) { throw 'An interactive Explorer desktop is required.' }
$beforeDisplays
$beforeBars
foreach ($mode in 'graceful','forced') {
    $ui = Start-Process -FilePath $binary -PassThru -WindowStyle Hidden
    try {
        Wait-Until {
            if ($ui.HasExited) { throw "UI exited during startup ($($ui.ExitCode))." }
            ([ShellSnapshot]::Widgets($ui.Id,'Dock') -eq $beforeDisplays.Count) -and
            ([ShellSnapshot]::Widgets($ui.Id,'Dynamic Island') -gt 0) -and
            !(@([ShellSnapshot]::Bars()) -match ' True$')
        } 'Widgets or taskbar recovery did not become ready.'
        $session = @(Get-Process -Name 'macOS-for-Windows' | Where-Object SessionId -eq $ui.SessionId)
        if ($session.Count -ne 2) { throw 'Expected a UI and one recovery process.' }
        [ShellSnapshot]::Displays()
        $island = [ShellSnapshot]::Island($ui.Id)
        $compact = [ShellSnapshot]::InputWidth($island)
        if ($compact -le 0) { throw 'Island has no input region.' }
        [ShellSnapshot]::ClickHeader($island)
        Wait-Until { [ShellSnapshot]::InputWidth($island) -gt $compact } 'Island did not expand.'
        [ShellSnapshot]::ClickHeader($island)
        Wait-Until { [ShellSnapshot]::InputWidth($island) -eq $compact } 'Island did not collapse.'
        Start-Sleep -Seconds 4
        $cpuBefore = @($session | ForEach-Object { $_.Refresh(); $_.TotalProcessorTime.TotalMilliseconds })
        $interval = [Diagnostics.Stopwatch]::StartNew()
        Start-Sleep -Seconds 8
        $totalCpu = 0.0
        $ws = 0L
        $privateWs = 0L
        for ($i=0; $i -lt $session.Count; $i++) {
            $session[$i].Refresh()
            $totalCpu += $session[$i].TotalProcessorTime.TotalMilliseconds - $cpuBefore[$i]
            $ws += $session[$i].WorkingSet64
            $resident = [ShellSnapshot]::PrivateResident($session[$i].Handle)
            if ($resident -lt 0) { throw 'Working-set query failed.' }
            $privateWs += $resident
            '  PID {0}: {1:N1} MiB working set; {2:N1} MiB private commit' -f $session[$i].Id,($session[$i].WorkingSet64/1MB),($session[$i].PrivateMemorySize64/1MB)
        }
        '{0} mode, {1:N1} MiB summed working set, {2:N2}% of one CPU during {3:N1}s' -f $mode,($ws/1MB),(100*$totalCpu/$interval.Elapsed.TotalMilliseconds),$interval.Elapsed.TotalSeconds
        'Combined private working set: {0:N1} MiB' -f ($privateWs/1MB)
        if ($mode -eq 'forced') { $ui.Kill() }
        else {
            $quit = Start-Process -FilePath $binary -ArgumentList '--quit' -WindowStyle Hidden -PassThru
            if (!$quit.WaitForExit(20000) -or $quit.ExitCode) { throw 'Graceful exit failed.' }
        }
        if (!$ui.WaitForExit(10000)) { throw 'UI did not exit.' }
        Wait-Until {
            !(@($session | Where-Object { !$_.HasExited }).Count) -and
            !(@(Compare-Object $beforeBars @([ShellSnapshot]::Bars())).Count) -and
            !(@(Compare-Object $beforeDisplays @([ShellSnapshot]::Displays())).Count)
        } 'Taskbar visibility, work areas or recovery process lifetime differed after exit.'
        if ($ws -ge 50000000) { throw "Summed working sets exceeded the 50 MB budget: $ws bytes." }
        "PASS $mode exit"
    } finally {
        if (!$ui.HasExited) {
            $quit = Start-Process -FilePath $binary -ArgumentList '--quit' -WindowStyle Hidden -PassThru
            $null = $quit.WaitForExit(17000)
            if (!$ui.HasExited) { $ui.Kill(); $null = $ui.WaitForExit(10000) }
        }
    }
}
