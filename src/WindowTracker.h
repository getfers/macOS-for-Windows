#pragma once
#include "Base.h"
struct Entry {
    fs::path file;
    std::wstring title;
    std::vector<HWND> windows;
    bool pinned{};
};
class WindowTracker {
    std::vector<HWINEVENTHOOK> hooks_;
    static inline HWND host_{};
    static inline bool queued_{};
    static void CALLBACK event(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD);
public:
    void start(HWND target);
    std::vector<Entry> collect(const std::vector<fs::path>& pins);
    ~WindowTracker();
};
