#pragma once
#include "Renderer.h"

class WindowAnimator {
    struct Transition {
        HWND window{};
        HTHUMBNAIL thumbnail{};
        ComPtr<IDCompositionTarget> target;
        ComPtr<IDCompositionEffectGroup> fade;
        Layer ghost;
        int surfaceWidth{},surfaceHeight{};
        ComPtr<IDCompositionDevice> device;
        RECT from{}, to{}, monitorBounds{};
        SIZE sourceSize{};
        BYTE opacityFrom{}, opacityTo{};
        int milliseconds{};
        double start{};
        ~Transition();
    };
    HWND host_;
    std::map<HWND,std::unique_ptr<Transition>> active_;
public:
    explicit WindowAnimator(HWND host):host_(host){}
    void start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms);
    void close(HWND,RECT,Renderer&);
    bool frame(double now);

};
