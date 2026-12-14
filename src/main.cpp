#include "Config.h"
#include "Overlay.h"
#include "Launcher.h"
#include "WindowAnimator.h"
#include "FrameClock.h"
#include "TaskbarController.h"
#include "Resource.h"
#include "InstalledApps.h"
#include "ShellPins.h"
#include <dbt.h>
#include <powersetting.h>
#include <cstdlib>

namespace {
std::atomic<HANDLE> restoreEvent{};
std::atomic<HWND> mainWindow{};
constexpr ULONG_PTR replayMarker=0x4c41554e;
constexpr UINT weatherReady=WM_APP+20;
constexpr UINT winReleased=WM_APP+21, outsideClick=WM_APP+22, physicalWin=WM_APP+23;
LRESULT CALLBACK mouseClick(int code,WPARAM event,LPARAM data) {
    if(code==HC_ACTION && (event==WM_LBUTTONDOWN || event==WM_RBUTTONDOWN)) {
        const auto& click=*reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        if(auto h=mainWindow.load()) PostMessageW(h,outsideClick,event,MAKELPARAM(click.pt.x,click.pt.y));
    }
    return CallNextHookEx(nullptr,code,event,data);
}
// Consume both edges and autorepeat. Overlapping Win keys share one gesture.
LRESULT CALLBACK startKey(int code,WPARAM event,LPARAM data) {
    static unsigned held{};
    static bool startEscape{};
    if(code!=HC_ACTION) return CallNextHookEx(nullptr,code,event,data);
    const auto& key=*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
    if((key.flags & LLKHF_INJECTED) && key.dwExtraInfo==replayMarker)
        return CallNextHookEx(nullptr,code,event,data);
    const bool down=event==WM_KEYDOWN || event==WM_SYSKEYDOWN;
    if(key.vkCode==VK_ESCAPE && (startEscape || (down && GetAsyncKeyState(VK_CONTROL)<0))) {
        if(down && !startEscape) {
            if(auto h=mainWindow.load()) PostMessageW(h,WM_COMMAND,openLauncher,0);
        }
        startEscape=down;
        return 1;
    }
    const unsigned bit=key.vkCode==VK_LWIN?1u:key.vkCode==VK_RWIN?2u:0u;
    if(!bit) return CallNextHookEx(nullptr,code,event,data);
    if(down) {
        const bool first=held==0;
        held|=bit;
        if(first) {
            if(auto h=mainWindow.load()) PostMessageW(h,(key.flags&LLKHF_INJECTED)?WM_COMMAND:physicalWin,openLauncher,0);
        }
    } else {
        const unsigned previous=held;
        held&=~bit;
        if(previous && !held)
            if(auto h=mainWindow.load()) PostMessageW(h,winReleased,0,0);
    }
    return 1;
}
void restore() noexcept {if (auto h=restoreEvent.load()) SetEvent(h);}
BOOL WINAPI console(DWORD type) {
    if (type==CTRL_C_EVENT || type==CTRL_BREAK_EVENT || type==CTRL_CLOSE_EVENT ||
        type==CTRL_SHUTDOWN_EVENT || type==CTRL_LOGOFF_EVENT) {
        restore(); if (auto h=mainWindow.load()) PostMessageW(h,WM_CLOSE,0,0);
        return TRUE;
    }
    return FALSE;
}
LONG WINAPI onCrash(EXCEPTION_POINTERS*) {restore();return EXCEPTION_EXECUTE_HANDLER;}
void limitResidentMemory(SIZE_T maximum) noexcept {
    // Apply a session-long resident budget. Leave the minimum pageable so Windows
    // can reclaim cold pages under pressure. No periodic working-set trimming.
    SIZE_T minimum{},previousMaximum{};
    DWORD flags{};
    auto process=GetCurrentProcess();
    if (GetProcessWorkingSetSizeEx(process,&minimum,&previousMaximum,&flags)) {
        SetProcessWorkingSetSizeEx(process,std::min(minimum,maximum),maximum,
                                   QUOTA_LIMITS_HARDWS_MAX_ENABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE);
    }
}
class App {
    HWND h_{};
    bool added_{}, hotkey_{}, menu_{}, deferredDisplays_{}, recovering_{};
    UINT taskbarCreated_{RegisterWindowMessageW(L"TaskbarCreated")};
    HPOWERNOTIFY power_{};
    HANDLE guardWait_{};
    HHOOK startHook_{}, mouseHook_{};
    bool inFullscreen_{},animating_{};
    ULONGLONG nextCapture_{};
    unsigned idleCaptures_{};
    HWND fullscreenOverride_{};
    Config config_;
    std::vector<Monitor> layout_;
    std::unique_ptr<Renderer> gpu_;
    std::unique_ptr<Glass> glass_;
    std::vector<Entry> entries_;
    std::vector<std::unique_ptr<Overlay>> overlays_;
    std::unique_ptr<Launcher> launcher_;
    std::unique_ptr<WindowAnimator> animator_;
    std::unique_ptr<Media> media_;
    std::unique_ptr<FrameClock> frames_;
    WindowTracker tracker_;
    TaskbarController guard_;
    std::jthread weatherWorker_;
    UINT weatherRequest_{};
    bool weatherBusy_{};
    std::optional<WeatherReading> weather_;

    void refreshWeather() {
        if(weatherBusy_) return;
        const auto request=weatherRequest_;
        weatherBusy_=true;
        weatherWorker_=std::jthread([host=h_,request,location=config_.weather](std::stop_token stop){
            std::optional<WeatherReading> result;
            try {result=currentWeather(location,stop);} catch (...) {}
            if(!stop.stop_requested())
                PostMessageW(host,weatherReady,request,result?MAKELPARAM(result->degrees+120,result->code):-1);
        });
    }
    void updateWeather() {
        for(auto& o:overlays_) if(o->isDock())
            o->setWeather(weather_?std::optional<int>(weather_->degrees):std::nullopt,weather_?weather_->code:0);
    }
    void anchorPopup(Overlay& popup) {
        for(const auto& dock:overlays_) if(dock->isDock()) {
            RECT bounds{};
            if(GetWindowRect(dock->window(),&bounds)) popup.anchor(bounds);
            return;
        }
    }
    void tray() {
        NOTIFYICONDATAW ni{sizeof(ni)}; ni.hWnd=h_; ni.uID=1;
        ni.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE; ni.uCallbackMessage=msgTray;
        ni.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_MACOS_FOR_WINDOWS));
        wcscpy_s(ni.szTip,L"macOS-for-Windows");
        added_=Shell_NotifyIconW(NIM_ADD,&ni)!=FALSE;
    }
    void trayMenu() {
        POINT p{};GetCursorPos(&p);
        HMENU menu=CreatePopupMenu();if (!menu) return;
        AppendMenuW(menu,MF_STRING,openConfig,L"Открыть папку настроек");
        AppendMenuW(menu,MF_STRING,reloadConfig,L"Перечитать настройки");
        AppendMenuW(menu,MF_STRING,exitApp,L"Выход");
        SetForegroundWindow(h_);
        auto id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,h_,nullptr);
        DestroyMenu(menu);
        if (id) PostMessageW(h_,WM_COMMAND,id,0);
    }
    void pin(const fs::path& p,bool add) {
        Config next=config_;
        auto pos=std::find_if(next.pins.begin(),next.pins.end(),[&](auto& f){return samePath(p,f);});
        if (add && pos==next.pins.end()) next.pins.push_back(p);
        else if (!add && pos!=next.pins.end()) next.pins.erase(pos);
        else return;
        next.followTaskbar=false;
        try {next.save();config_=std::move(next);PostMessageW(h_,msgWindows,0,0);}
        catch (...) {MessageBoxW(h_,L"Не удалось сохранить config.json.",L"macOS-for-Windows",MB_ICONERROR);return;}
        try {
            if(mirrorTaskbarPin(p,add)) return;
        } catch(const std::exception&) {}
        MessageBoxW(h_,L"Изменение сохранено в Dock. Windows не разрешила изменить системное закрепление.",
                    L"Закрепление приложения",MB_OK|MB_ICONINFORMATION);
    }
    bool launcherOpen() const {return launcher_ && launcher_->visible();}
    bool fullScreenOnActiveMonitor(HWND fg) const {
        return !layout_.empty() && coversMonitor(fg,layout_.front()) && !isBrowserWindow(fg);
    }
    void updateVisibility(HWND foreground) {
        const bool launcherVisible=launcherOpen();
        if(!launcherVisible) fullscreenOverride_=nullptr;
        const bool fullscreen=fullScreenOnActiveMonitor(foreground) &&
                              !(launcherVisible && fullscreenOverride_==foreground);
        if(fullscreen && !inFullscreen_ && gpu_) animator_=std::make_unique<WindowAnimator>(h_,*gpu_);
        inFullscreen_=fullscreen;
        if(inFullscreen_ && launcherVisible) launcher_->hide();
        for(auto& o:overlays_) {
            o->suspend(inFullscreen_);
            o->visibility(foreground,launcherOpen());
        }
    }
    void watchOutsideClicks() {
        const bool needed=(launcher_ && launcher_->categoryOpen()) ||
            std::any_of(overlays_.begin(),overlays_.end(),[](const auto& o){return o->dismissible();});
        if(needed && !mouseHook_) mouseHook_=SetWindowsHookExW(WH_MOUSE_LL,mouseClick,GetModuleHandleW(nullptr),0);
        if(!needed && mouseHook_) {UnhookWindowsHookEx(mouseHook_);mouseHook_=nullptr;}
    }
    void openStart(bool physical) {
        screens();
        if(!launcher_ || layout_.empty()) return;
        const auto fg=GetForegroundWindow();
        const bool fullscreen=fullScreenOnActiveMonitor(fg);
        if(fullscreen && !physical) return;
        if(fullscreen) fullscreenOverride_=fg;
        launcher_->toggle(layout_.front());
        updateVisibility(GetForegroundWindow());raiseOverLauncher();updatePointer();
    }
    void updatePointer() {
        watchOutsideClicks();
        if(inFullscreen_) return;
        POINT cursor{};
        if(!GetCursorPos(&cursor)) return;
        const bool launcherVisible=launcherOpen();
        const bool keepDock=menu_ || launcherVisible || std::any_of(overlays_.begin(),overlays_.end(),[](const auto& o){
            return (o->volumePanel() || o->notificationPanel() || o->trayPanel()) && IsWindowVisible(o->window());
        });
        for(auto& o:overlays_) o->pointer(cursor,keepDock,launcherVisible);
    }
    void raiseOverLauncher() {
        if(launcherOpen()) for(auto& o:overlays_) if(o->isDock() || o->islandPanel()) o->raise();
    }
    void screens(bool force=false) {
        auto screens=monitors();
        POINT cursor{};
        GetCursorPos(&cursor);
        auto selected=MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY);
        std::erase_if(screens,[&](const Monitor& m){return m.handle!=selected;});
        bool same=screens.size()==layout_.size() && std::equal(screens.begin(),screens.end(),layout_.begin(),[](auto& a,auto& b){
            return a.handle==b.handle && a.device==b.device && EqualRect(&a.bounds,&b.bounds) &&
                   a.dpi==b.dpi && a.primary==b.primary;
        });
        if (same && !force) return;
        const bool changedMonitor=!layout_.empty() && layout_.front().handle!=selected;
        animator_=std::make_unique<WindowAnimator>(h_,*gpu_);
        layout_=std::move(screens);
        if(layout_.empty()) {
            if(launcher_) launcher_->hide();
            overlays_.clear();
            frames_->setSecondary(nullptr);
            glass_->connect(nullptr);
            return;
        }
        auto& m=layout_.front();
        glass_->connect(m.handle);
        frames_->setSecondary(m.primary?nullptr:glass_->output());
        auto fg=GetForegroundWindow();
        if(!overlays_.empty()) {
            std::optional<RECT> dockBounds;
            for(auto& o:overlays_) {
                o->moveTo(m,dockBounds);
                o->setDockAutoHide(config_.dockAutoHide);
                if(o->isDock()) {
                    RECT bounds{};
                    if(GetWindowRect(o->window(),&bounds)) dockBounds=bounds;
                }
                if(changedMonitor) o->fadeIn();
            }
            if(launcherOpen()) launcher_->moveTo(m);
            updateVisibility(fg);raiseOverLauncher();updatePointer();
            gpu_->commit();
            return;
        }
        Actions actions{h_,[this](auto& p,bool a){pin(p,a);},
            [this](MediaCommand c){media_->command(c);},
            [this](int value){media_->setVolume(value);}};
        auto dock=std::make_unique<Overlay>(*gpu_,*glass_,m,OverlayKind::dock,actions);
        dock->updateApps(entries_);overlays_.push_back(std::move(dock));
        auto island=std::make_unique<Overlay>(*gpu_,*glass_,m,OverlayKind::island,actions);
        island->updateMedia(media_->snapshot());overlays_.push_back(std::move(island));
        overlays_.push_back(std::make_unique<Overlay>(*gpu_,*glass_,m,OverlayKind::volume,actions));
        overlays_.push_back(std::make_unique<Overlay>(*gpu_,*glass_,m,OverlayKind::notifications,actions));
        overlays_.push_back(std::make_unique<Overlay>(*gpu_,*glass_,m,OverlayKind::tray,actions));
        for(auto& o:overlays_) o->setDockAutoHide(config_.dockAutoHide);
        updateVisibility(fg);
        updatePointer();
        updateWeather();
        gpu_->releaseScratch();
    }
    void windows() {
        entries_=tracker_.collect(config_.pins);
        gpu_->prune(entries_);
        auto fg=GetForegroundWindow();
        for(auto& o:overlays_) o->updateApps(entries_);
        updateVisibility(fg);
        updatePointer();
    }
    void clock() {
        KillTimer(h_,1);
        for (auto& o : overlays_) {o->clock();o->refreshNotifications();}
        SYSTEMTIME t{};GetLocalTime(&t);
        SetTimer(h_,1,60000-(t.wSecond*1000+t.wMilliseconds),nullptr);
    }
    void animateWindow(DWORD event,HWND source) {
        if(!animator_ || inFullscreen_ || fullScreenOnActiveMonitor(GetForegroundWindow())) return;
        if(event==EVENT_OBJECT_DESTROY) {
            auto bounds=tracker_.takeBounds(source);
            if(bounds && !layout_.empty() &&
               IntersectRect(&*bounds,&*bounds,&layout_.front().bounds)) animator_->close(source,*bounds,*gpu_);
            return;
        }
        if(!IsWindow(source)) return;
        RECT normal{};
        if(FAILED(DwmGetWindowAttribute(source,DWMWA_EXTENDED_FRAME_BOUNDS,&normal,sizeof(normal)))) return;
        WINDOWPLACEMENT placement{sizeof(placement)};
        if(IsIconic(source) && GetWindowPlacement(source,&placement)) normal=placement.rcNormalPosition;
        if(normal.right<=normal.left || normal.bottom<=normal.top) return;
        auto display=MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST);
        if(event==EVENT_OBJECT_SHOW) {
            auto monitor=std::find_if(layout_.begin(),layout_.end(),[&](const Monitor& m){return m.handle==display;});
            if(IsIconic(source) || monitor==layout_.end() || coversMonitor(source,*monitor)) return;
            // SHOW often arrives before the queued Dock refresh for a new window.
            windows();
            for(const auto& overlay:overlays_) if(auto icon=overlay->iconBounds(source)) {
                if(!animator_->genie(source,normal,*icon,monitor->bounds,true))
                    animator_->start(source,*icon,normal,0,255,260);
                return;
            }
            RECT smaller=normal;
            InflateRect(&smaller,-(normal.right-normal.left)/20,-(normal.bottom-normal.top)/20);
            animator_->start(source,smaller,normal,0,255,220);
            return;
        }
        for(const auto& o:overlays_) if(o->display()==display) {
            auto icon=o->iconBounds(source);
            if(!icon) continue;
            const bool reverse=event!=EVENT_SYSTEM_MINIMIZESTART;
            if(!animator_->genie(source,normal,*icon,layout_.front().bounds,reverse)) {
                if(reverse) animator_->start(source,*icon,normal,40,255,260);
                else animator_->start(source,normal,*icon,255,60,280);
            }
            break;
        }
    }
    void toggleWindow(HWND source) {
        if(!IsWindow(source)) return;
        const bool reverse=IsIconic(source)!=FALSE;
        const bool minimize=GetForegroundWindow()==source && !reverse;
        if(!minimize && !reverse) {SetForegroundWindow(source);return;}
        if(!layout_.empty() && MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST)==layout_.front().handle) {
            RECT normal{};
            WINDOWPLACEMENT placement{sizeof(placement)};
            if(reverse && GetWindowPlacement(source,&placement)) normal=placement.rcNormalPosition;
            else GetWindowRect(source,&normal);
            if(normal.right>normal.left && normal.bottom>normal.top)
                for(auto& o:overlays_) if(auto icon=o->iconBounds(source))
                    if(animator_->genie(source,normal,*icon,layout_.front().bounds,reverse,true)) return;
        }
        ShowWindowAsync(source,reverse?SW_RESTORE:SW_MINIMIZE);
    }
    LRESULT message(UINT msg,WPARAM w,LPARAM l) {
        if (msg==taskbarCreated_) {tray();guard_.refresh();return 0;}
        switch(msg) {
        case winReleased:keybd_event(0xff,0,KEYEVENTF_KEYUP,replayMarker);return 0;
        case weatherReady:
            weatherBusy_=false;
            if(w!=weatherRequest_) {refreshWeather();return 0;}
            if(l!=-1) {
                weather_=WeatherReading{int(LOWORD(l))-120,HIWORD(l)};
                updateWeather();
            }
            return 0;
        case physicalWin:openStart(true);return 0;
        case outsideClick:{
            POINT at{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            MenuAction toggle{};
            if(w==WM_LBUTTONDOWN) for(const auto& o:overlays_) if(o->isDock()) toggle=o->dockPopupAt(at);
            for(auto& o:overlays_) o->dismissOutside(at,(o->trayPanel() && toggle==openTray) ||
                (o->volumePanel() && toggle==openVolume) || (o->notificationPanel() && toggle==openNotifications));
            if(launcher_) launcher_->dismissOutside(at);
            watchOutsideClicks();return 0;
        }
        case WM_COMMAND:
            if(inFullscreen_ && (LOWORD(w)==openTray || LOWORD(w)==openVolume || LOWORD(w)==openNotifications ||
                                LOWORD(w)==systemNotifications)) return 0;
            if(LOWORD(w)==openTray) {
                for(auto& o:overlays_) if(o->trayPanel()) {anchorPopup(*o);o->showTray();}
            }
            if(LOWORD(w)==systemNotifications) {
                INPUT keys[4]{};
                const WORD codes[]{VK_LWIN,'N','N',VK_LWIN};
                for(int i=0;i<4;++i) {
                    keys[i].type=INPUT_KEYBOARD;
                    keys[i].ki.wVk=codes[i];
                    keys[i].ki.dwExtraInfo=replayMarker;
                    keys[i].ki.dwFlags=(i>=2?KEYEVENTF_KEYUP:0)|(codes[i]==VK_LWIN?KEYEVENTF_EXTENDEDKEY:0);
                }
                SendInput(ARRAYSIZE(keys),keys,sizeof(INPUT));
            }
            if(LOWORD(w)==openNotifications) {
                auto display=MonitorFromWindow(reinterpret_cast<HWND>(l),MONITOR_DEFAULTTONEAREST);
                for(auto& o:overlays_) if(o->display()==display && o->notificationPanel()) {anchorPopup(*o);o->showNotifications();}
            }
            if(LOWORD(w)==openVolume) {
                auto display=MonitorFromWindow(reinterpret_cast<HWND>(l),MONITOR_DEFAULTTONEAREST);
                for(auto& o:overlays_) if(o->display()==display && o->volumePanel()) {anchorPopup(*o);o->showVolume();}
            }
            if (LOWORD(w)==openLauncher) openStart(false);
            if(LOWORD(w)==toggleDockAutoHide) {
                try {
                    Config next=config_;
                    next.dockAutoHide=!next.dockAutoHide;
                    next.save();config_=std::move(next);
                    for(auto& o:overlays_) o->setDockAutoHide(config_.dockAutoHide);
                    updatePointer();
                } catch (...) {
                    MessageBoxW(h_,L"Не удалось сохранить config.json.",L"macOS-for-Windows",MB_ICONERROR);
                }
            }
            if (LOWORD(w)==exitApp) PostMessageW(h_,WM_CLOSE,0,0);
            if (LOWORD(w)==openConfig) ShellExecuteW(nullptr,L"open",Config::directory().c_str(),nullptr,nullptr,SW_SHOW);
            if (LOWORD(w)==reloadConfig) {
                try {config_=Config::load();}
                catch (...) {MessageBoxW(h_,L"Проверьте синтаксис и типы полей в config.json.",L"Ошибка загрузки настроек",MB_ICONERROR);return 0;}
                ++weatherRequest_;weather_.reset();
                windows();screens(true);refreshWeather();
                if(launcher_) launcher_->refreshHome();
            }
            watchOutsideClicks();return 0;
        case msgLauncherReady:if(launcher_) launcher_->prepare();return 0;
        case msgDockToggle:toggleWindow(reinterpret_cast<HWND>(l));return 0;
        case msgSnapshot:
        case msgRequestFrame:if(frames_) frames_->request();return 0;
        case msgFrame:{
            if(!frames_) return 0;
            frames_->received();
            const double now=frameTime()+(w?0.:1.);
            // Wait for the next presentation concurrently with the work on this frame.
            if(animating_ && w) frames_->request();
            bool moving=false;
            gpu_->batch([&]{
                moving=animator_ && animator_->frame(now);
                if(launcher_ && launcher_->frame(now)) moving=true;
                for(auto& overlay:overlays_) if(overlay->frame(now)) moving=true;
            });
            animating_=moving;
            if(moving) frames_->request();
            return 0;
        }
        case msgWindows:if (gpu_) windows();return 0;
        case msgAnimate:animateWindow(static_cast<DWORD>(w),reinterpret_cast<HWND>(l));return 0;
        case WM_DISPLAYCHANGE:guard_.refresh();[[fallthrough]];
        case WM_DPICHANGED:case msgDisplays:
            if (menu_) deferredDisplays_=true;
            else if (media_ && gpu_) screens();
            return 0;
        case WM_ENTERMENULOOP:menu_=true;return 0;
        case WM_EXITMENULOOP:
            menu_=false;
            if(deferredDisplays_) {deferredDisplays_=false;PostMessageW(h_,msgDisplays,0,0);}
            return 0;
        case msgMedia:if (media_) for(auto& o:overlays_) o->updateMedia(media_->snapshot());return 0;
        case WM_TIMER:
            if(w==1) clock();
            if(w==7) refreshWeather();
            if(w==9 && !menu_) {
                POINT cursor{};GetCursorPos(&cursor);
                if(layout_.empty() || MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY)!=layout_.front().handle)
                    screens();
            }
            if(w==8) updatePointer();
            if(w==8 && glass_ && !inFullscreen_ && GetTickCount64()>=nextCapture_ &&
               (launcherOpen() || std::any_of(overlays_.begin(),overlays_.end(),
                [](const auto& o){return IsWindowVisible(o->window());}))) {
                if(glass_->poll()) {
                    idleCaptures_=0;
                    gpu_->batch([&]{
                        if(launcher_) launcher_->backdrop();
                        for(auto& o:overlays_) o->backdrop();
                    });
                } else idleCaptures_=std::min(5u,idleCaptures_+1);
                nextCapture_=GetTickCount64()+(idleCaptures_>=5?96:24);
            }
            return 0;
        case WM_TIMECHANGE:case WM_POWERBROADCAST:if (media_) clock();return TRUE;
        case WM_QUERYENDSESSION:return TRUE;
        case WM_ENDSESSION:if (w) {restore();PostQuitMessage(0);}return 0;
        case WM_CLOSE:restore();PostQuitMessage(0);return 0;
        case WM_HOTKEY:if(w==1) PostMessageW(h_,WM_CLOSE,0,0);return 0;
        case msgTray:
            if(l==WM_RBUTTONUP || l==WM_CONTEXTMENU || l==WM_LBUTTONUP) trayMenu();
            return 0;
        case msgFailure:{
            if (recovering_ || menu_) {restore();PostQuitMessage(2);return 0;}
            recovering_=true;
            animator_.reset();launcher_.reset();overlays_.clear();glass_.reset();gpu_.reset();gpu_=std::make_unique<Renderer>();
            glass_=std::make_unique<Glass>(*gpu_);
            launcher_=std::make_unique<Launcher>(*gpu_,*glass_,h_);screens(true);
            recovering_=false; return 0;
        }
        }
        return DefWindowProcW(h_,msg,w,l);
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l) {
        auto app=reinterpret_cast<App*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if (m==WM_NCCREATE) {
            app=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            app->h_=h;SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
        }
        if (app) try {return app->message(m,w,l);} catch (...) {
            if (m==msgFailure) {restore();PostQuitMessage(2);}
            else PostMessageW(h,msgFailure,0,0);
            return 0;
        }
        return DefWindowProcW(h,m,w,l);
    }
public:
    int run(HANDLE singleton) {
        config_=Config::load();
        WNDCLASSW c{}; c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=hostClass;
        require(RegisterClassW(&c)!=0);
        require(CreateWindowExW(WS_EX_TOOLWINDOW,hostClass,L"macOS-for-Windows session",WS_POPUP,
                0,0,0,0,nullptr,nullptr,c.hInstance,this)!=nullptr);
        hotkey_=RegisterHotKey(h_,1,MOD_CONTROL|MOD_SHIFT|MOD_NOREPEAT,'Q')!=FALSE;
        if (!hotkey_) throw std::runtime_error("Ctrl+Shift+Q is already registered. Close the other hotkey owner and retry.");
        mainWindow=h_;
        gpu_=std::make_unique<Renderer>();
        glass_=std::make_unique<Glass>(*gpu_);
        launcher_=std::make_unique<Launcher>(*gpu_,*glass_,h_);
        media_=std::make_unique<Media>(h_);
        frames_=std::make_unique<FrameClock>(h_);
        tracker_.start(h_);
        windows();screens(true);tray();clock();
        SetTimer(h_,8,32,nullptr);
        SetTimer(h_,9,150,nullptr);
        SetTimer(h_,7,15*60*1000,nullptr);
        refreshWeather();
        power_=RegisterPowerSettingNotification(h_,&GUID_BATTERY_PERCENTAGE_REMAINING,DEVICE_NOTIFY_WINDOW_HANDLE);
        guard_.start(singleton); restoreEvent=guard_.stopSignal();
        startHook_=SetWindowsHookExW(WH_KEYBOARD_LL,startKey,GetModuleHandleW(nullptr),0);
        require(startHook_!=nullptr);
        require(RegisterWaitForSingleObject(&guardWait_,guard_.process(),[](PVOID p,BOOLEAN){
            PostMessageW(static_cast<HWND>(p),WM_CLOSE,0,0);
        },h_,INFINITE,WT_EXECUTEONLYONCE));
        MSG msg{};
        int r;
        while ((r=GetMessageW(&msg,nullptr,0,0))>0) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        return r<0?1:static_cast<int>(msg.wParam);
    }
    ~App() {
        frames_.reset();
        if(startHook_) UnhookWindowsHookEx(startHook_);
        if(mouseHook_) UnhookWindowsHookEx(mouseHook_);
        animator_.reset();
        launcher_.reset();
        overlays_.clear();
        guard_.stop();
        if (guardWait_) UnregisterWaitEx(guardWait_,INVALID_HANDLE_VALUE);
        restoreEvent=nullptr;mainWindow=nullptr;
        if (power_) UnregisterPowerSettingNotification(power_);
        if (hotkey_) UnregisterHotKey(h_,1);
        if (added_) {NOTIFYICONDATAW ni{sizeof(ni)};ni.hWnd=h_;ni.uID=1;Shell_NotifyIconW(NIM_DELETE,&ni);}
        media_.reset();
        weatherWorker_=std::jthread{};
        if (h_) DestroyWindow(h_);
    }
};
int requestExit() {
    HWND h=FindWindowW(hostClass,nullptr);
    if (!h) {
        Handle mutex(OpenMutexW(SYNCHRONIZE,FALSE,singleName));
        return mutex.value?2:0;
    }
    DWORD pid{}; GetWindowThreadProcessId(h,&pid);
    Handle process(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if (!process.value) return 2;
    wchar_t cmd[32768]{}; DWORD len=ARRAYSIZE(cmd);
    if (!QueryFullProcessImageNameW(process.value,0,cmd,&len) ||
        !samePath(fs::path(cmd).filename(),fs::path(exeName()).filename())) return 2;
    if (!PostMessageW(h,WM_CLOSE,0,0)) return 2;
    return WaitForSingleObject(process.value,15000)==WAIT_OBJECT_0?0:2;
}
int selfTest() {
    if(!validTaskband({0,6,0,0,0,4,0,1,2,0,0,255}) || validTaskband({0,5,0,0,0,5,0,1,0,0}) ||
       validTaskband({0,9,0,0,0,0,0})) return 5;
    const auto module=GetModuleHandleW(nullptr);
    for(int size:{16,32,48,256}) {
        const auto icon=static_cast<HICON>(LoadImageW(module,MAKEINTRESOURCEW(IDI_MACOS_FOR_WINDOWS),
                                                      IMAGE_ICON,size,size,0));
        if(!icon) return 3;
        DestroyIcon(icon);
    }
    if(!storeGameUrl(L"steam://rungameid/100") || !storeGameUrl(L"origin2://game/launch/?offerIds=TEST") ||
       !storeGameUrl(L"com.epicgames.launcher://apps/Test?action=launch") ||
       storeGameUrl(L"https://example.org/") || storeGameUrl(L"steam://settings")) return 4;
    if(springProgress(0)!=0 || springProgress(1)!=1 ||
       !(springProgress(.1)<springProgress(.5) && springProgress(.5)<1)) return 1;
    // The same elapsed time must give the same response at different refresh rates.
    for(int hz:{60,144,165}) {
        double remaining=1;
        for(int i=1;i<=hz/3;++i)
            remaining*=1-frameResponse(1.+double(i)/hz,1.+double(i-1)/hz);
        if(std::abs(remaining-std::exp(-22./3))>1.e-7) return 6;
    }
    if(frameResponse(1.,0.)!=0 || frameResponse(1.,2.)!=0) return 6;
    RECT before{-1920,0,0,1080},work{-1920,0,0,1032},after{400,-1200,2400,0};
    RECT actual=relocateWork(work,before,after),expected{400,-1200,2400,-48};
    RECT newToolbar{-1920,25,0,1080},merged=restoreInsets(newToolbar,before,work);
    if (merged.top!=25 || merged.bottom!=1032) return 1;
    Spring s; s.start=1;s.goal=1.42f;
    if (!EqualRect(&actual,&expected) || px(38,144)!=57 || std::abs(s.at(0).first-1)>.0001 ||
        std::abs(s.at(1).first-s.goal)>.0001 || launchPath(L"relative.exe") ||
        !launchPath(L"shell:AppsFolder\\Package!App") || launchPath(L"shell:AppsFolder\\..\\App")) return 1;
    auto list=monitors();
    return list.empty() || std::count_if(list.begin(),list.end(),[](auto& m){return m.primary;})!=1 ? 2:0;
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR commandLine,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring_view arg(commandLine);
    const auto end=arg.find_last_not_of(L" \t\r\n");
    arg=arg.substr(0,end==std::wstring_view::npos?0:end+1);
    bool interactive=arg.empty();
    try {
        check(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE));
        struct Com {~Com(){CoUninitialize();}} com;
        if (!interactive) {
            if (arg.starts_with(L"--recover ")) {
                limitResidentMemory(8ull*1024*1024);
                return runRecovery(commandLine+9);
            }
            if (arg==L"--quit") return requestExit();
            if (arg==L"--self-test") return selfTest();
            return 2;
        }
        limitResidentMemory(38ull*1024*1024);
        Handle mutex(CreateMutexW(nullptr,FALSE,singleName));
        if (!mutex.value) return 1;
        if (GetLastError()==ERROR_ALREADY_EXISTS) return 0;
        std::atexit(restore);
        SetConsoleCtrlHandler(console,TRUE);
        SetUnhandledExceptionFilter(onCrash);
        App app;
        return app.run(mutex.value);
    } catch (const std::exception&) {
        if(interactive) MessageBoxW(nullptr,L"Не удалось запустить приложение. Проверьте конфигурацию и доступность сочетания Ctrl + Shift + Q.",L"macOS-for-Windows",MB_OK|MB_ICONERROR);
        return 1;
    } catch (...) {return 1;}
}
