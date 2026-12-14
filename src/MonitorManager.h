#pragma once
#include "Base.h"
struct Monitor {
    HMONITOR handle{};
    std::wstring device;
    RECT bounds{}, work{};
    UINT dpi{96};
    bool primary{};
};
std::vector<Monitor> monitors();
RECT relocateWork(const RECT& saved, const RECT& oldBounds, const RECT& newBounds);
RECT restoreInsets(RECT current, const RECT& applied, const RECT& original);
bool isBrowserWindow(HWND window);
bool maximizedAtTop(HWND window,const Monitor& monitor);
bool coversMonitor(HWND window, const Monitor& monitor);
bool coversDock(HWND window,const Monitor& monitor,const RECT& dock);
