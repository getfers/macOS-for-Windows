#pragma once
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
inline void check(HRESULT hr) {
    if (FAILED(hr)) throw std::system_error(static_cast<int>(hr), std::system_category());
}
inline void require(BOOL ok) {
    if (!ok) throw std::system_error(static_cast<int>(GetLastError()), std::system_category());
}
struct Handle {
    HANDLE value{};
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
inline int px(float dips, UINT dpi) { return static_cast<int>(std::lround(dips * dpi / 96.f)); }
inline std::wstring exeName() {
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    require(n && n < path.size());
    path.resize(n);
    return path;
}
inline bool samePath(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}
constexpr UINT msgWindows = WM_APP + 1, msgDisplays = WM_APP + 2, msgMedia = WM_APP + 3,
               msgTray = WM_APP + 4, msgAnimate = WM_APP + 5, msgFailure = WM_APP + 6,
               msgFrame = WM_APP + 7, msgRequestFrame = WM_APP + 8, msgSnapshot = WM_APP + 9, msgDockToggle = WM_APP + 10, msgLauncherReady = WM_APP + 11;
constexpr wchar_t hostClass[] = L"macOS-for-Windows.Session.1";
constexpr wchar_t singleName[] = L"Local\\macOS-for-Windows.Session.1";
