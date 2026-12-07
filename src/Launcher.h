#pragma once
#include "MonitorManager.h"
#include "Glass.h"

class Launcher {
    struct AppItem { std::wstring name, path; };
    HWND window_{}, host_{}, previousForeground_{};
    Renderer& renderer_;
    Glass& glass_;
    GlassPanel pane_;
    Monitor monitor_;
    UINT layoutDpi_{96};
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    Layer panel_;
    std::vector<AppItem> items_;
    std::vector<size_t> visible_;
    std::wstring query_;
    size_t page_{};
    float width_{}, height_{};
    int columns_{}, rows_{};
    static constexpr float gridTop_=77, rowHeight_=82, gridInset_=26;
    bool closing_{},moving_{};
    double started_{};
    float opacity_{},from_{},to_{};
    ComPtr<IDCompositionEffectGroup> effect_;
    void enumerate();
    void draw();
    void fade(float from,float to);
    void close();
    void launch(size_t index);
    LRESULT message(UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
public:
    Launcher(Renderer&,Glass&,HWND);
    ~Launcher();
    void toggle(const Monitor&,int dockTop);
    void hide();
    void backdrop();
    bool visible() const {return IsWindowVisible(window_)!=FALSE;}
    bool frame(double now);
};
