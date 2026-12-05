#pragma once
#include "Renderer.h"
#include "Media.h"
#include "MonitorManager.h"

struct Actions {
    HWND host;
    std::function<void(const fs::path&,bool)> pin;
    std::function<void(MediaCommand)> media;
    std::function<void(int)> setVolume;
    std::function<void(const std::wstring&,POINT)> saveWidget;
};
enum MenuAction : UINT { openConfig = 100, reloadConfig, exitApp, openLauncher, openVolume };
enum class OverlayKind { dock, island, menuBar, calendar, system, music, volume };
void applyAcrylic(HWND);
class Overlay {
    Renderer& gpu_;
    Actions actions_;
    Monitor monitor_;
    OverlayKind kind_;
    bool inside_{}, expanded_{}, held_{};
    HWND hwnd_{};
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    ComPtr<IDCompositionScaleTransform> capsule_;
    Layer background_, content_;
    Spring width_, height_;
    struct Tile { Layer layer; ComPtr<IDCompositionScaleTransform> scale; Spring spring; };
    std::vector<Tile> tiles_;
    std::vector<Entry> apps_;
    size_t first_{};
    float widthDip_{}, heightDip_{};
    NowPlaying media_;
    ComPtr<ID2D1Bitmap1> art_;
    int battery_{-1};
    std::wstring time_;
    std::wstring status_;
    bool connected_{};
    HWND foreground_{};
    POINT widgetPos_{}, dragOrigin_{}, dragStart_{};
    std::wstring widgetKey_;
    bool dragging_{}, moved_{};
    ULONGLONG cpuTotal_{},cpuIdle_{};
    float cpuUsage_{-1};
    HANDLE diskQuery_{},diskCounter_{};
    bool diskPrimed_{};
    bool island() const { return kind_==OverlayKind::island; }
    bool bar() const { return kind_==OverlayKind::menuBar; }
    bool widget() const { return kind_>=OverlayKind::calendar && kind_<=OverlayKind::music; }
    bool volume() const { return kind_==OverlayKind::volume; }
    void card();
    void desktopOrder();
    float diskUsage();
    void barContent();
    void switchLanguage();
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    void position();
    void region(bool full);
    void dock();
    void islandContent();
    void expand(bool open);
    void hover(float x);
    int index(float x) const;
    void menu(POINT p);
    void click(float x,float y);
    void scroll(int delta);
    void attach(Layer&);
public:
    Overlay(Renderer&,Monitor,OverlayKind,Actions,std::optional<POINT> = {});
    ~Overlay();
    void updateApps(const std::vector<Entry>&);
    void updateMedia(const NowPlaying&);
    void clock();
    void visibility(HWND foreground);
    std::optional<RECT> iconBounds(HWND source) const;
    HMONITOR display() const { return monitor_.handle; }
    bool volumePanel() const { return volume(); }
    HWND window() const { return hwnd_; }
    void showVolume();
    static std::wstring positionKey(const Monitor&,OverlayKind);
};
