#pragma once
#include "Base.h"
#include <set>
struct Entry {
    fs::path file;
    std::wstring title;
    std::vector<HWND> windows;
    bool pinned{};
    std::wstring appId;
};
class WindowTracker {
    std::vector<HWINEVENTHOOK> hooks_;
    struct Known { fs::path file; std::wstring title,appId; DWORD pid; };
    std::map<HWND,Known> known_;
    std::set<HWND> changed_;
    std::map<HWND,RECT> visibleBounds_;
    bool initialized_{}, queued_{};
    HWND host_{};
    static inline WindowTracker* active_{};
    static void CALLBACK event(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD);
public:
    std::optional<RECT> takeBounds(HWND);
    void start(HWND target);
    std::vector<Entry> collect(const std::vector<fs::path>& pins);
    ~WindowTracker();
};
