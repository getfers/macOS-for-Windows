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
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    if (!wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") || wcsstr(cls,L"TrayWnd")) return false;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) &&
        !GetWindowRect(h, &r)) return false;
    return r.left <= m.bounds.left && r.top <= m.bounds.top &&
           r.right >= m.bounds.right && r.bottom >= m.bounds.bottom;
}
