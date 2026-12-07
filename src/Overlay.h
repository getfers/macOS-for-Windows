#pragma once
#include "Glass.h"
#include "Media.h"
#include "MonitorManager.h"
#include "TrayOverflow.h"
#include <audiopolicy.h>

struct Actions {
    HWND host;
    std::function<void(const fs::path&,bool)> pin;
    std::function<void(MediaCommand)> media;
    std::function<void(int)> setVolume;
};
enum MenuAction : UINT { openConfig = 100, reloadConfig, exitApp, openLauncher, openVolume, openNotifications, systemNotifications, openTray };
enum class OverlayKind { dock, island, volume, notifications, tray };
class Overlay {
    Renderer& gpu_;
    Glass& glass_;
    GlassPanel pane_;
    Actions actions_;
    Monitor monitor_;
    OverlayKind kind_;
    bool inside_{}, islandOpen_{}, islandPinned_{};
    float islandExpansion_{}, islandFrom_{};
    double islandEpoch_{};
    bool islandMoving_{};
    struct IslandControls {
        int hover{-1}, pressed{-1};
        bool dragging{};
        std::optional<int> requested;
        double requestedAt{}, lastFrame{};
        std::array<float,3> emphasis{};
        float volume{};
        Layer layer;
    } islandControls_;
    HWND hwnd_{};
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    ComPtr<IDCompositionRectangleClip> islandClip_;
    Layer background_, content_;
    struct Tile { Layer layer; ComPtr<IDCompositionScaleTransform> scale; Spring spring; };
    std::vector<Tile> tiles_;
    std::vector<Entry> apps_;
    size_t first_{};
    float widthDip_{}, heightDip_{};
    NowPlaying media_;
    ComPtr<ID2D1Bitmap1> art_;
    std::optional<int> temperature_;
    int weatherCode_{};
    std::optional<RECT> anchor_;
    std::wstring time_;
    std::wstring date_;
    std::wstring power_;
    std::wstring status_;
    HWND foreground_{};
    bool dragging_{};
    bool bellHover_{}, unread_{};
    TrayOverflow overflow_;
    std::map<size_t,ComPtr<ID2D1Bitmap1>> trayImages_;
    size_t trayPage_{};
    std::optional<size_t> trayIndex(float x,float y) const;
    struct MixerRow { std::wstring name; ComPtr<ISimpleAudioVolume> control; int percent; };
    std::vector<MixerRow> mixer_;
    std::wstring output_;
    int slider_{-2};
    size_t mixerStart_{};
    void readMixer();
    void moveSlider(float x);
    bool island() const { return kind_==OverlayKind::island; }
    bool volume() const { return kind_==OverlayKind::volume; }
    bool notifications() const { return kind_==OverlayKind::notifications; }
    bool popup() const { return volume() || notifications() || trayPanel(); }
    void card();
    void dockStatus();
    void switchLanguage();
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    void position();
    void sizeIslandClip();
    void region();
    void dock();
    void islandContent();
    void drawIslandControls();
    bool islandControlsFrame(double now);
    bool controlsVisible() const {return islandOpen_ && islandExpansion_==1;}
    int islandButton(float,float) const;
    void updateIslandVolume(float x);
    void animateIslandControls();
    void expandIsland(bool open);

    void hover(float x);
    int index(float x) const;
    void menu(POINT p);
    void click(float x,float y);
    void scroll(int delta);
    void attach(Layer&);
public:
    Overlay(Renderer&,Glass&,Monitor,OverlayKind,Actions);
    ~Overlay();
    float glassRadius() const;
    void backdrop();
    void moveTo(const Monitor&,std::optional<RECT> dockBounds={});
    void updateApps(const std::vector<Entry>&);
    void updateMedia(const NowPlaying&);
    void clock();
    void refreshNotifications() {if(isDock()) {unread_=overflow_.unread();dockStatus();}}
    bool islandFrame(double now);
    void visibility(HWND foreground);
    std::optional<RECT> iconBounds(HWND source) const;
    HMONITOR display() const { return monitor_.handle; }
    bool volumePanel() const { return volume(); }
    bool notificationPanel() const { return notifications(); }
    bool trayPanel() const { return kind_==OverlayKind::tray; }
    bool isDock() const { return kind_==OverlayKind::dock; }
    void fadeIn();
    HWND window() const { return hwnd_; }
    void showVolume();
    void showNotifications();
    void showTray();
    void setWeather(std::optional<int>,int);
    void anchor(const RECT& bounds) { anchor_=bounds; }
};
