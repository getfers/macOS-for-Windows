#pragma once
#include "Base.h"
#include <uiautomationclient.h>

class TrayOverflow {
    ComPtr<IUIAutomationInvokePattern> button_;
    HWND taskbar_{};
public:
    void connect();
    bool toggle();
    static bool visible();
};
