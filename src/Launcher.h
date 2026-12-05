#pragma once
#include "MonitorManager.h"
#include "Renderer.h"

class Launcher {
    struct AppItem { std::wstring name, path; };
    HWND window_{}, host_{};
    Renderer& renderer_;
    Monitor monitor_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    Layer panel_;
    std::vector<AppItem> items_;
    std::vector<size_t> visible_;
    std::wstring query_;
    size_t page_{};
    float width_{}, height_{};
    int columns_{}, rows_{};
    static constexpr float gridTop_=70, rowHeight_=86;
    bool closing_{};
    void enumerate();
    void draw();
    void fade(float from,float to);
    void close();
    void launch(size_t index);
    LRESULT message(UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
public:
    Launcher(Renderer&,HWND);
    ~Launcher();
    void toggle(const Monitor&,int dockTop);
    void hide();
};
