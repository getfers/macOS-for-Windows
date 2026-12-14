# Run in the interactive desktop session you want to test.
param([Parameter(Mandatory)][string]$Executable, [switch]$TestTrayOverflow)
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
    [DllImport("user32")] static extern bool ShowWindow(IntPtr hwnd,int cmd);
    [DllImport("user32")] static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
    public static void PressWin(byte key) {
        keybd_event(key,0,1,UIntPtr.Zero);
        keybd_event(key,0,1,UIntPtr.Zero);
        keybd_event(key,0,3,UIntPtr.Zero);
    }
    public static void PressCtrlEscape() {
        keybd_event(0x11,0,0,UIntPtr.Zero);
        keybd_event(0x1b,0,0,UIntPtr.Zero);
        keybd_event(0x1b,0,2,UIntPtr.Zero);
        keybd_event(0x11,0,2,UIntPtr.Zero);
    }
    [StructLayout(LayoutKind.Sequential)] struct AppBarData {
        public uint Size; public IntPtr Window; public uint Callback,Edge; public Rect Rect; public IntPtr State;
    }
    [DllImport("shell32")] static extern UIntPtr SHAppBarMessage(uint message,ref AppBarData data);
    public static ulong TaskbarState() {
        var data=new AppBarData();data.Size=(uint)Marshal.SizeOf(typeof(AppBarData));
        return SHAppBarMessage(4,ref data).ToUInt64();
    }
    public static void RevealBars() {
        foreach(string cls in new[]{"Shell_TrayWnd","Shell_SecondaryTrayWnd"}) {
            IntPtr h=IntPtr.Zero;
            while((h=FindWindowExW(IntPtr.Zero,h,cls,null))!=IntPtr.Zero) ShowWindow(h,8);
        }
    }
    [DllImport("user32")] static extern IntPtr WindowFromPoint(Point pt);
    public static void ClickDockLauncher(int pid) {
        IntPtr h=IntPtr.Zero;
        while((h=FindWindowExW(IntPtr.Zero,h,"macOS-for-Windows.Overlay","Панель приложений"))!=IntPtr.Zero) {
            int owner; GetWindowThreadProcessId(h,out owner);
            if(owner==pid) {
                var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
                if(GetMonitorInfoW(MonitorFromWindow(h,0),ref info)) {
                    SetCursorPos((info.Bounds.L+info.Bounds.R)/2,info.Bounds.B-1);
                    System.Threading.Thread.Sleep(400);
                }
                Rect bounds;
                if(IsWindowVisible(h) && GetWindowRect(h,out bounds) && SetCursorPos(bounds.L+(int)(25*GetDpiForWindow(h)/96),bounds.B-(int)(28*GetDpiForWindow(h)/96))) {
                    System.Threading.Thread.Sleep(60);
                    Point p=Cursor();
                    if(WindowFromPoint(p)!=h || Math.Abs(p.X-bounds.L-25*GetDpiForWindow(h)/96)>2)
                        throw new Exception("Launcher click would miss the Dock.");
                    mouse_event(2,0,0,0,UIntPtr.Zero);
                    mouse_event(4,0,0,0,UIntPtr.Zero);
                    return;
                }
            }
        }
        throw new Exception("No visible Dock launcher");
    }
    public static bool OverflowVisible() {
        foreach(var name in new[]{"TopLevelWindowForOverflowXamlIsland","NotifyIconOverflowWindow"})
            if(IsWindowVisible(FindWindowExW(IntPtr.Zero,IntPtr.Zero,name,null))) return true;
        return false;
    }
    public static bool AppTrayVisible() {
        return IsWindowVisible(FindWindowExW(IntPtr.Zero,IntPtr.Zero,
            "macOS-for-Windows.Overlay","Фоновые приложения"));
    }
    public delegate bool WindowVisitor(IntPtr hwnd,IntPtr data);
    [DllImport("user32")] static extern bool EnumWindows(WindowVisitor visitor,IntPtr data);
    [DllImport("dwmapi")] static extern int DwmGetWindowAttribute(IntPtr hwnd,int attribute,out int state,int bytes);
    public static bool NativeStartVisible(int pid) {
        bool visible=false;
        if(pid==0) return false;
        EnumWindows(delegate(IntPtr hwnd,IntPtr data) {
            int process,cloaked;GetWindowThreadProcessId(hwnd,out process);
            if(process!=pid || !IsWindowVisible(hwnd)) return true;
            if(DwmGetWindowAttribute(hwnd,14,out cloaked,4)==0 && cloaked!=0) return true;
            visible=true;return false;
        },IntPtr.Zero);
        return visible;
    }
    public static void ToggleTray() {
        var h=FindWindowExW(IntPtr.Zero,IntPtr.Zero,"macOS-for-Windows.Session.1",null);
        if(!PostMessageW(h,0x0111,new UIntPtr(107),IntPtr.Zero)) throw new Exception("Tray command failed.");
    }
    public static IntPtr Launcher() {
        var h=FindWindowExW(IntPtr.Zero,IntPtr.Zero,"macOS-for-Windows.Launcher",null);
        return IsWindowVisible(h)?h:IntPtr.Zero;
    }
    public static void CloseLauncher(IntPtr h) {PostMessageW(h,0x0100,(UIntPtr)27,IntPtr.Zero);}
    [DllImport("user32")] static extern int GetWindowRgn(IntPtr hwnd,IntPtr region);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr hwnd,out Rect bounds);
    [DllImport("user32")] static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32")] static extern IntPtr MonitorFromWindow(IntPtr hwnd,uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct Point {public int X,Y;}
    [DllImport("user32")] public static extern bool SetCursorPos(int x,int y);
    [DllImport("user32")] static extern bool GetCursorPos(out Point point);
    [DllImport("user32")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    public static Point Cursor() {Point p;GetCursorPos(out p);return p;}
    public static bool MoveCursor(bool primary) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            bool found=false;
            EnumDisplayMonitors(IntPtr.Zero,IntPtr.Zero,delegate(IntPtr m,IntPtr dc,IntPtr r,IntPtr data) {
                var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
                if(!GetMonitorInfoW(m,ref info) || ((info.Flags&1)!=0)!=primary) return true;
                found=SetCursorPos((info.Bounds.L+info.Bounds.R)/2,(info.Bounds.T+info.Bounds.B)/2);
                return false;
            },IntPtr.Zero);
            return found;
        } finally {SetThreadDpiAwarenessContext(old);}
    }
    public static bool ActiveDockOnPrimary(bool primary) {
        var dock=FindWindowExW(IntPtr.Zero,IntPtr.Zero,"macOS-for-Windows.Overlay","Панель приложений");
        var island=FindWindowExW(IntPtr.Zero,IntPtr.Zero,"macOS-for-Windows.Overlay","Динамический остров");
        var monitor=MonitorFromWindow(dock,0);
        var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
        Rect bounds;
        return monitor!=IntPtr.Zero && monitor==MonitorFromWindow(island,0) &&
               GetMonitorInfoW(monitor,ref info) && ((info.Flags&1)!=0)==primary &&
               GetWindowRect(dock,out bounds) && Math.Abs((bounds.L+bounds.R)-(info.Bounds.L+info.Bounds.R))<=2;
    }
    [DllImport("gdi32")] static extern IntPtr CreateRectRgn(int x,int y,int r,int b);
    [DllImport("gdi32")] static extern int GetRgnBox(IntPtr region,out Rect bounds);
    [DllImport("gdi32")] static extern bool PtInRegion(IntPtr region,int x,int y);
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
                rows.Add(String.Format("{0} bounds={1} work={2} dpi={3} primary={4}",info.Name,info.Bounds,info.Work,x,info.Flags&1));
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
        while((h=FindWindowExW(IntPtr.Zero,h,"macOS-for-Windows.Overlay","Динамический остров"))!=IntPtr.Zero) {
            int owner; GetWindowThreadProcessId(h,out owner); if(owner==pid) return h;
        }
        return IntPtr.Zero;
    }
    [DllImport("user32")] static extern bool GetWindowDisplayAffinity(IntPtr hwnd,out uint value);
    public static int WindowWidth(IntPtr hwnd) {
        Rect box;
        return GetWindowRect(hwnd,out box)?box.R-box.L:0;
    }
    public static bool FullScreenLauncher(IntPtr hwnd) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        var region=CreateRectRgn(0,0,0,0);
        try {
            Rect launcher;
            uint affinity;
            var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
            return GetWindowRect(hwnd,out launcher) && GetWindowRgn(hwnd,region)==0 &&
                   GetWindowDisplayAffinity(hwnd,out affinity) && affinity==0x11 &&
                   GetMonitorInfoW(MonitorFromWindow(hwnd,0),ref info) && launcher.Equals(info.Bounds);
        } finally { DeleteObject(region); SetThreadDpiAwarenessContext(old); }
    }
    public static void ClickCoverControl(IntPtr hwnd) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            Rect box;GetWindowRect(hwnd,out box);
            uint dpi=GetDpiForWindow(hwnd);
            // A maximized foreground window makes the compact Island slide away
            // from the pointer. Follow the button until it accepts hit tests.
            for(int i=0;i<30;i++) {
                GetWindowRect(hwnd,out box);
                int x=box.R-(int)(18*dpi/96),y=box.T+(int)(13*dpi/96);
                SetCursorPos(x,y);
                System.Threading.Thread.Sleep(45);
                Point p=Cursor();
                Rect settled;GetWindowRect(hwnd,out settled);
                if(p.X!=x || p.Y!=y || settled.R!=box.R || WindowFromPoint(p)!=hwnd) continue;
                int point=((p.Y-settled.T)<<16)|(p.X-settled.L);
                PostMessageW(hwnd,0x0200,UIntPtr.Zero,new IntPtr(point));
                PostMessageW(hwnd,0x0202,UIntPtr.Zero,new IntPtr(point));
                return;
            }
            throw new Exception("Island cover button did not become interactive.");
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static bool SquareCover(IntPtr hwnd) {
        Rect box;
        return GetWindowRect(hwnd,out box) && box.R-box.L==box.B-box.T &&
               Math.Abs((box.R-box.L)*96-280*GetDpiForWindow(hwnd))<=96;
    }
    public static bool CollapsedIsland(IntPtr hwnd) {
        Rect box;
        var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            return GetWindowRect(hwnd,out box) && GetMonitorInfoW(MonitorFromWindow(hwnd,0),ref info) &&
                   (Math.Abs((box.R-box.L)*96-182*GetDpiForWindow(hwnd))<=96 &&
                    Math.Abs((box.B-box.T)*96-32*GetDpiForWindow(hwnd))<=96 &&
                    Math.Abs((box.T-info.Bounds.T)*96-6*GetDpiForWindow(hwnd))<=96 &&
                    Math.Abs((box.L+box.R)-(info.Bounds.L+info.Bounds.R))<=2);
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static void NavigateLauncher(IntPtr h,bool all) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            Rect r;GetWindowRect(h,out r);
            double dpi=GetDpiForWindow(h)/96.0,w=(r.R-r.L)/dpi,hgt=(r.B-r.T)/dpi;
            double x=all?(w+Math.Min(w*.88,1160))/2-54:w*.06+45;
            double y=all?Math.Max(86,hgt*.09)+15:61;
            var point=new IntPtr(((int)(y*dpi)<<16)|(int)(x*dpi));
            PostMessageW(h,0x0201,(UIntPtr)1,point);
            PostMessageW(h,0x0202,UIntPtr.Zero,point);
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static void ClickLauncherBackground(IntPtr hwnd) {
        PostMessageW(hwnd,0x0202,UIntPtr.Zero,new IntPtr((8<<16)|8));
    }
    public static bool Visible(IntPtr h) {return IsWindowVisible(h);}
    public static void OpenPlayer(IntPtr h) {
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            Rect box;GetWindowRect(h,out box);
            uint dpi=GetDpiForWindow(h);
            int point=((int)(13*dpi/96)<<16)|(int)(50*dpi/96);
            PostMessageW(h,0x0202,UIntPtr.Zero,new IntPtr(point));
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static void LeaveIsland(IntPtr h) {
        var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
        var old=SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            if(GetMonitorInfoW(MonitorFromWindow(h,0),ref info))
                SetCursorPos((info.Bounds.L+info.Bounds.R)/2,(info.Bounds.T+info.Bounds.B)/2);
        } finally { SetThreadDpiAwarenessContext(old); }
    }
    public static void ClickIsland(IntPtr h) {PostMessageW(h,0x0202,UIntPtr.Zero,new IntPtr((10<<16)|50));}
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
$beforeState = [ShellSnapshot]::TaskbarState()
if (!$beforeDisplays.Count -or !$beforeBars.Count) { throw 'An interactive Explorer desktop is required.' }
$beforeDisplays
$beforeBars
$cursorBefore=[ShellSnapshot]::Cursor()
try {
foreach ($mode in 'graceful','forced') {
    if(![ShellSnapshot]::MoveCursor($true)) {throw 'Failed to place the cursor on the primary display.'}
    $ui = Start-Process -FilePath $binary -PassThru -WindowStyle Hidden
    try {
        Wait-Until {
            if ($ui.HasExited) { throw "UI exited during startup ($($ui.ExitCode))." }
            ([ShellSnapshot]::Widgets($ui.Id,'Панель приложений') -eq 1) -and
            ([ShellSnapshot]::Widgets($ui.Id,'Строка меню') -eq 0) -and
            ([ShellSnapshot]::Widgets($ui.Id,'Виджет') -eq 0) -and
            ([ShellSnapshot]::Widgets($ui.Id,'Динамический остров') -eq 1) -and
            !(@([ShellSnapshot]::Bars()) -match ' True$')
        } 'Widgets or taskbar recovery did not become ready.'
        $session = @(Get-Process -Name 'macOS-for-Windows' | Where-Object SessionId -eq $ui.SessionId)
        if ($session.Count -ne 2) { throw 'Expected a UI and one recovery process.' }
        $island = [ShellSnapshot]::Island($ui.Id)
        Wait-Until { [ShellSnapshot]::Visible($island) } 'Compact Island did not appear at startup.'
        $full = @([ShellSnapshot]::Displays())
        $full
        if (@($full -notmatch 'bounds=([^ ]+) work=\1 .*primary=').Count) {throw 'A display work area is not full.'}
        if ([ShellSnapshot]::TaskbarState() -ne $beforeState) { throw 'Global Explorer autohide changed.' }
        [ShellSnapshot]::RevealBars()
        Wait-Until { !(@([ShellSnapshot]::Bars()) -match ' True$') } 'Explorer reveal was not suppressed.'
        $compact = [ShellSnapshot]::WindowWidth($island)
        if ($compact -lt 100 -or ![ShellSnapshot]::CollapsedIsland($island)) {
            throw 'Expected a centered 182 by 32 DIP Island.'
        }
        [ShellSnapshot]::OpenPlayer($island)
        Wait-Until { [ShellSnapshot]::WindowWidth($island) -ge 1.8*$compact } 'The music controls button did not open the Island.'
        [ShellSnapshot]::ClickIsland($island)
        Wait-Until { [ShellSnapshot]::WindowWidth($island) -eq $compact } 'Second click did not collapse the Island.'
        [ShellSnapshot]::ClickCoverControl($island)
        Wait-Until { [ShellSnapshot]::SquareCover($island) } 'Cover control did not expand the Island into a square.'
        [ShellSnapshot]::ClickCoverControl($island)
        Wait-Until { [ShellSnapshot]::WindowWidth($island) -eq $compact } 'Cover control did not return to the compact Island.'
        [ShellSnapshot]::LeaveIsland($island)
        if($TestTrayOverflow) {
            [ShellSnapshot]::ToggleTray()
            Wait-Until { [ShellSnapshot]::AppTrayVisible() } 'Glass tray did not open.'
            if([ShellSnapshot]::OverflowVisible()) {throw 'Native tray overflow opened over the glass tray.'}
            [ShellSnapshot]::ToggleTray()
            Wait-Until { ![ShellSnapshot]::AppTrayVisible() } 'Glass tray did not close.'
        }
        [ShellSnapshot]::ClickDockLauncher($ui.Id)
        Wait-Until { [ShellSnapshot]::Launcher() -ne [IntPtr]::Zero } 'Dock did not open the launcher.'
        if (![ShellSnapshot]::FullScreenLauncher([ShellSnapshot]::Launcher())) {
            throw 'Launcher does not cover the active display or its glass window settings differ.'
        }
        Wait-Until { [ShellSnapshot]::GetForegroundWindow() -eq [ShellSnapshot]::Launcher() } 'Launcher did not gain keyboard focus.'
        $launcherHome=[ShellSnapshot]::Launcher()
        foreach ($all in $true,$false,$true,$false) {
            [ShellSnapshot]::NavigateLauncher($launcherHome,$all)
            Start-Sleep -Milliseconds 250
            if([ShellSnapshot]::Launcher() -ne $launcherHome) {throw 'All apps or Back dismissed the launcher.'}
        }
        if([ShellSnapshot]::MoveCursor($false)) {
            $openLauncher = [ShellSnapshot]::Launcher()
            Wait-Until {
                [ShellSnapshot]::ActiveDockOnPrimary($false) -and
                [ShellSnapshot]::FullScreenLauncher($openLauncher) -and
                [ShellSnapshot]::Launcher() -eq $openLauncher -and
                [ShellSnapshot]::GetForegroundWindow() -eq $openLauncher -and
                !(@([ShellSnapshot]::Bars()) -match ' True$')
            } 'Dock, Island and focused launcher did not transfer with both Windows taskbars hidden.'
            [ShellSnapshot]::CloseLauncher($openLauncher)
            [void][ShellSnapshot]::MoveCursor($true)
            Wait-Until { [ShellSnapshot]::ActiveDockOnPrimary($true) } 'Dock did not transfer back to the primary display.'
        } else {
            [ShellSnapshot]::CloseLauncher([ShellSnapshot]::Launcher())
        }
        Wait-Until { [ShellSnapshot]::Launcher() -eq [IntPtr]::Zero } 'Escape did not dismiss the launcher.'
        [ShellSnapshot]::PressWin(0x5b)
        Wait-Until { [ShellSnapshot]::Launcher() -ne [IntPtr]::Zero } 'Win did not open the launcher.'
        Start-Sleep -Milliseconds 250
        $startHost = Get-Process -Name StartMenuExperienceHost -ErrorAction SilentlyContinue |
            Where-Object SessionId -eq $ui.SessionId | Select-Object -First 1
        if($startHost -and [ShellSnapshot]::NativeStartVisible($startHost.Id)) {
            throw 'The Windows Start menu opened with the custom launcher.'
        }
        [ShellSnapshot]::PressWin(0x5c)
        Wait-Until { [ShellSnapshot]::Launcher() -eq [IntPtr]::Zero } 'Win did not dismiss the launcher.'
        [ShellSnapshot]::PressCtrlEscape()
        Wait-Until { [ShellSnapshot]::Launcher() -ne [IntPtr]::Zero } 'Ctrl+Escape did not open the custom launcher.'
        if($startHost -and [ShellSnapshot]::NativeStartVisible($startHost.Id)) {
            throw 'Ctrl+Escape opened the Windows Start menu.'
        }
        [ShellSnapshot]::ClickLauncherBackground([ShellSnapshot]::Launcher())
        Wait-Until { [ShellSnapshot]::Launcher() -eq [IntPtr]::Zero } 'Clicking unused launcher background did not dismiss it.'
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
        if ($mode -eq 'forced') {
            if([ShellSnapshot]::MoveCursor($false)) {
                Wait-Until {
                    [ShellSnapshot]::ActiveDockOnPrimary($false) -and
                    (@([ShellSnapshot]::Displays()) -match 'bounds=([^ ]+) work=\1 .*primary=0$')
                } 'Secondary monitor was not active before forced exit.'
            }
            $ui.Kill()
        }
        else {
            $quit = Start-Process -FilePath $binary -ArgumentList '--quit' -WindowStyle Hidden -PassThru
            if (!$quit.WaitForExit(20000)) {throw 'The --quit command timed out.'}
            if ($quit.ExitCode) {throw "The --quit command returned $($quit.ExitCode), UI exited=$($ui.HasExited), UI exit code=$($ui.ExitCode)."}
        }
        if (!$ui.WaitForExit(10000)) { throw 'UI did not exit.' }
        Wait-Until {
            !(@($session | Where-Object { !$_.HasExited }).Count) -and
            ([ShellSnapshot]::TaskbarState() -eq $beforeState) -and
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
} finally {
    [void][ShellSnapshot]::SetCursorPos($cursorBefore.X,$cursorBefore.Y)
}
