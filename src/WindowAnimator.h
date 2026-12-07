#pragma once
#include "Renderer.h"

class WindowAnimator {
    struct Snapshot { int width{},height{};std::vector<uint32_t> pixels; };
    struct Capture {
        HWND source{};
        DWORD pid{};
        RECT normal{},icon{},monitor{};
        bool reverse{},dockClick{};
        double requested{};
        Snapshot image;
        std::atomic<bool> ready{};
    };
    struct Funnel {
        ComPtr<ID2D1Bitmap1> bitmap;
        RECT normal{},icon{},monitor{};
        double started{};
        bool reverse{};
        HWND restore{};
        DWORD pid{};
    };
    Renderer& gpu_;
    HWND animation_{};
    ComPtr<IDCompositionTarget> screenTarget_;
    ComPtr<IDCompositionEffectGroup> screenOpacity_;
    Layer screen_;
    RECT screenBounds_{};
    std::shared_ptr<Capture> pending_, worker_;
    std::optional<Funnel> funnel_;
    HWND savedSource_{};
    DWORD savedPid_{};
    ComPtr<ID2D1Bitmap1> saved_;
    RECT savedBounds_{};
    HWND ignore_{};
    double ignoreUntil_{};
    static Snapshot snapshot(HWND);
    static bool sameWindow(HWND,DWORD);
    bool showFunnel(Funnel);
    void drawFunnel(double);
    void completeCapture(double);
    bool ensureOverlay(RECT);
    static LRESULT CALLBACK overlayProc(HWND,UINT,WPARAM,LPARAM);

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
    WindowAnimator(HWND host,Renderer& gpu):gpu_(gpu),host_(host){}
    ~WindowAnimator();
    bool genie(HWND,RECT normal,RECT icon,RECT monitor,bool reverse,bool dockClick=false);
    void start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms);
    void close(HWND,RECT,Renderer&);
    bool frame(double now);

};
