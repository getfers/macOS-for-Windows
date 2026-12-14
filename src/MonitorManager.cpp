#include "MonitorManager.h"
#include <shellscalingapi.h>

std::vector<Monitor> monitors() {
    struct Result { std::vector<Monitor> list; std::exception_ptr error; } result;
    BOOL ok = EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& r = *reinterpret_cast<Result*>(data);
        try {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            require(GetMonitorInfoW(h, &info));
            UINT x = 96, y = 96;
            GetDpiForMonitor(h, MDT_EFFECTIVE_DPI, &x, &y);
            r.list.push_back({h, info.szDevice, info.rcMonitor, info.rcWork, x,
                              (info.dwFlags & MONITORINFOF_PRIMARY) != 0});
            return TRUE;
        } catch (...) { r.error = std::current_exception(); return FALSE; }
    }, reinterpret_cast<LPARAM>(&result));
    if (result.error) std::rethrow_exception(result.error);
    require(ok);
    return result.list;
}

RECT relocateWork(const RECT& r, const RECT& old, const RECT& b) {
    RECT out{b.left + (r.left - old.left), b.top + (r.top - old.top),
             b.right - (old.right - r.right), b.bottom - (old.bottom - r.bottom)};
    return out.left < out.right && out.top < out.bottom ? out : b;
}

namespace {
bool appBounds(HWND h,RECT& r) {
    if(!h || !IsWindowVisible(h) || IsIconic(h) || h==GetShellWindow() || h==GetDesktopWindow()) return false;
    wchar_t cls[64]{};
    GetClassNameW(h,cls,ARRAYSIZE(cls));
    if(!wcscmp(cls,L"WorkerW") || !wcscmp(cls,L"Progman") || wcsstr(cls,L"TrayWnd") ||
       std::wstring_view(cls).starts_with(L"macOS-for-Windows.")) return false;
    DWORD cloaked{};
    if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return false;
    return SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof(r))) || GetWindowRect(h,&r);
}
}
bool isBrowserWindow(HWND window) {
    DWORD pid{};
    GetWindowThreadProcessId(window,&pid);
    if(!pid) return false;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    wchar_t image[32768];
    DWORD size=ARRAYSIZE(image);
    if(!process.value || !QueryFullProcessImageNameW(process.value,0,image,&size)) return false;
    const auto name=std::wstring_view(image,size).substr(std::wstring_view(image,size).find_last_of(L'\\')+1);
    constexpr std::wstring_view browsers[]{L"brave.exe",L"chrome.exe",L"msedge.exe",L"firefox.exe",
        L"opera.exe",L"opera_gx.exe",L"browser.exe",L"yandex.exe",L"vivaldi.exe",L"librewolf.exe",
        L"waterfox.exe",L"thorium.exe",L"chromium.exe",L"arc.exe",L"zen.exe"};
    return std::any_of(std::begin(browsers),std::end(browsers),[&](auto browser){
        return CompareStringOrdinal(name.data(),int(name.size()),browser.data(),int(browser.size()),TRUE)==CSTR_EQUAL;
    });
}
bool maximizedAtTop(HWND h,const Monitor& m) {
    RECT bounds{};
    if(!appBounds(h,bounds) || MonitorFromWindow(h,MONITOR_DEFAULTTONULL)!=m.handle) return false;
    if(IsZoomed(h)) return true;
    const auto& screen=m.bounds;
    const int tolerance=px(2,m.dpi);
    return bounds.top<=screen.top+tolerance && bounds.left<=screen.left+tolerance &&
           bounds.right>=screen.right-tolerance && bounds.bottom>=m.work.bottom-tolerance;
}
bool coversMonitor(HWND h, const Monitor& m) {
    if (IsZoomed(h) && (GetWindowLongPtrW(h,GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    RECT r{};
    if(!appBounds(h,r)) return false;
    return r.left <= m.bounds.left && r.top <= m.bounds.top &&
           r.right >= m.bounds.right && r.bottom >= m.bounds.bottom;
}
bool coversDock(HWND h,const Monitor& m,const RECT& dock) {
    RECT bounds{},intersection{};
    if(!appBounds(h,bounds) || !IntersectRect(&intersection,&m.bounds,&bounds)) return false;
    if(IsZoomed(h) && MonitorFromWindow(h,MONITOR_DEFAULTTONULL)==m.handle) return true;
    const RECT lowerZone{m.bounds.left,dock.top,m.bounds.right,m.bounds.bottom};
    return IntersectRect(&intersection,&bounds,&lowerZone)!=FALSE;
}
RECT restoreInsets(RECT current, const RECT& applied, const RECT& original) {
    // Keep an edge that Explorer or another appbar changed during the session.
    if (current.left==applied.left) current.left=original.left;
    if (current.top==applied.top) current.top=original.top;
    if (current.right==applied.right) current.right=original.right;
    if (current.bottom==applied.bottom) current.bottom=original.bottom;
    return current;
}
