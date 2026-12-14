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
enum MenuAction : UINT { openConfig = 100, reloadConfig, exitApp, openLauncher, openVolume, openNotifications, systemNotifications, openTray, toggleDockAutoHide, toggleStartup };
enum class OverlayKind { dock, island, volume, notifications, tray };
class Overlay {
    Renderer& gpu_;
    Glass& glass_;
    GlassPanel pane_;
    Actions actions_;
    Monitor monitor_;
    OverlayKind kind_;
    bool inside_{}, islandOpen_{}, islandPinned_{};
    bool cover_{}, coverTransition_{}, islandPassThrough_{}, avoidTabs_{}, hoverPending_{};
    float shift_{}, shiftFrom_{}, shiftGoal_{};
    double shiftEpoch_{};
    bool shifting_{};
    void shiftTo(float);
    float islandFromW_{}, islandFromH_{};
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
    ComPtr<IDCompositionVisual> dockViewport_;
    bool dockAutoHide_{true},dockCovered_{},edgeReveal_{},dockHidden_{},dockMoving_{};
    float dockOffset_{},dockFrom_{};
    double dockEpoch_{};
    void revealDock(bool show);
    bool dockFrame(double now);
    Layer background_, content_;
    struct AppMenu;
    std::unique_ptr<AppMenu> appMenu_;
    struct Tile { Layer layer; ComPtr<IDCompositionScaleTransform> scale; Spring spring; D2D1_RECT_F bounds; };
    std::vector<Tile> tiles_;
    std::vector<Entry> apps_;
    float dockPitch_{},statusScale_{1};
    float widthDip_{}, heightDip_{};
    NowPlaying media_;
    ComPtr<ID2D1Bitmap1> art_,mediaIcon_,launcherIcon_;
    std::optional<int> temperature_;
    int weatherCode_{};
    std::optional<RECT> anchor_;
    std::wstring time_;
    std::wstring date_;
    std::wstring power_;
    std::wstring status_;
    HWND foreground_{};
    bool dragging_{}, suspended_{};
    struct DockGlyph {
        Layer layer;
        ComPtr<IDCompositionScaleTransform> scale;
        ComPtr<IDCompositionEffectGroup> light;
        Spring spring;
    };
    std::array<DockGlyph,3> glyphs_;
    int hoveredGlyph_{-1},pressedGlyph_{-1};
    int glyphAt(float x,float y) const;
    void glyphFeedback(int hovered,int pressed);
    void presentPopup();
    void fadePopup(bool closing);
    bool closing_{};
    float fadeFrom_{};
    double fadeStart_{};
    bool unread_{};
    TrayOverflow overflow_;
    std::map<size_t,ComPtr<ID2D1Bitmap1>> trayImages_;
    size_t trayPage_{};
    std::optional<size_t> trayIndex(float x,float y) const;
    struct MixerRow {
        std::wstring name;
        ComPtr<ISimpleAudioVolume> control;
        ComPtr<ID2D1Bitmap1> icon;
        int percent;
        float displayed;
    };
    std::vector<MixerRow> mixer_;
    std::wstring output_;
    int slider_{-2};
    float masterDisplayed_{};
    std::optional<int> masterRequested_;
    double mixerFrameAt_{},masterRequestedAt_{};
    SIZE cardSize_{};
    size_t mixerStart_{};
    void readMixer();
    void moveSlider(float x);
    bool mixerFrame(double now);
    D2D1_RECT_F mixerSlider(int row) const;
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
    bool controlsVisible() const {return islandOpen_ && !cover_ && !islandMoving_;}
    bool coverButton(float x,float y) const;
    bool compactIsland() const;
    float collapsedIslandHeight() const;
    void islandInput(bool passThrough);
    float dockControl(float x) const;
    int islandButton(float,float) const;
    void updateIslandVolume(float x);
    void animateIslandControls();
    void expandIsland(bool open,bool cover=false);

    void hover(float x,float y);
    int tileAt(float x,float y) const;
    void menu(POINT p);
    void showAppMenu(const Entry&,POINT);
    void runAppMenuAction(unsigned row);
    void click(float x,float y);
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
    bool frame(double now);
    void visibility(HWND foreground,bool launcherOpen);
    void pointer(POINT screen,bool keepDock,bool launcherOpen);
    void setDockAutoHide(bool enabled) {dockAutoHide_=enabled;}
    void raise();
    void suspend(bool);
    bool dismissible() const;
    void dismissOutside(POINT,bool);
    MenuAction dockPopupAt(POINT) const;
    std::optional<RECT> iconBounds(HWND source) const;
    HMONITOR display() const { return monitor_.handle; }
    bool volumePanel() const { return volume(); }
    bool notificationPanel() const { return notifications(); }
    bool trayPanel() const { return kind_==OverlayKind::tray; }
    bool islandPanel() const {return island();}
    bool isDock() const { return kind_==OverlayKind::dock; }
    void fadeIn();
    HWND window() const { return hwnd_; }
    void showVolume();
    void showNotifications();
    void showTray();
    void setWeather(std::optional<int>,int);
    void anchor(const RECT& bounds) { anchor_=bounds; }
};
