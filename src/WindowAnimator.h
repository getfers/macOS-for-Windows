#pragma once
#include "Base.h"

class WindowAnimator {
    struct Transition {
        HWND window{};
        HTHUMBNAIL thumbnail{};
        RECT from{}, to{};
        BYTE opacityFrom{}, opacityTo{};
        int milliseconds{};
        std::chrono::steady_clock::time_point start;
        ~Transition();
    };
    HWND host_;
    std::map<HWND,std::unique_ptr<Transition>> active_;
public:
    explicit WindowAnimator(HWND host):host_(host){}
    void start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms);
    void frame();
    ~WindowAnimator();
};
