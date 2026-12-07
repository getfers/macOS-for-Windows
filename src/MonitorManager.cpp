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

bool coversMonitor(HWND h, const Monitor& m) {
    if (!h || IsIconic(h) || h == GetShellWindow() || h == GetDesktopWindow()) return false;
    if (IsZoomed(h) && (GetWindowLongPtrW(h,GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    if (!wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") || wcsstr(cls,L"TrayWnd") || !wcscmp(cls,L"macOS-for-Windows.Launcher")) return false;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) &&
        !GetWindowRect(h, &r)) return false;
    return r.left <= m.bounds.left && r.top <= m.bounds.top &&
           r.right >= m.bounds.right && r.bottom >= m.bounds.bottom;
}
RECT restoreInsets(RECT current, const RECT& applied, const RECT& original) {
    // Keep an edge that Explorer or another appbar changed during the session.
    if (current.left==applied.left) current.left=original.left;
    if (current.top==applied.top) current.top=original.top;
    if (current.right==applied.right) current.right=original.right;
    if (current.bottom==applied.bottom) current.bottom=original.bottom;
    return current;
}
