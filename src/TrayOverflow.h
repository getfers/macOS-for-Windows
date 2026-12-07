#pragma once
#include "Base.h"
#include <uiautomationclient.h>

struct TrayItem {
    std::wstring name;
    fs::path executable;
    ComPtr<IUIAutomationElement> element;
    HWND toolbar{};
    DWORD toolbarPid{};
    int command{};
    HWND owner{};
    DWORD ownerPid{};
    UINT callback{},id{};
    bool fromRegistry{};
    std::shared_ptr<void> image;
};

class TrayOverflow {
    ComPtr<IUIAutomation> automation_;
    std::vector<TrayItem> rows_;
    HWND shell_{};
public:
    void refresh();
    const auto& rows() const {return rows_;}
    bool click(size_t index,bool context,POINT);
    bool unread();
};
