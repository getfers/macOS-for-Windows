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
bool coversMonitor(HWND window, const Monitor& monitor);
