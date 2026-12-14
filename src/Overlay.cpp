#include "Overlay.h"
#include "Config.h"
#include "Glass.h"
#include "FrameClock.h"
#include "Resource.h"
#include "Startup.h"


#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propkey.h>
namespace {
void glassControl(Renderer& gpu,D2D1_RECT_F bounds,float radius) {
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,.10f));
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,.25f),true);
}
void glassSlider(Renderer& gpu,D2D1_RECT_F bounds,float displayed,bool dragging,auto&& labels) {
    const float radius=(bounds.bottom-bounds.top)/2;
    const float fill=std::lerp(bounds.left,bounds.right,std::clamp(displayed,0.f,100.f)/100);
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,.12f));
    labels(D2D1::ColorF(.97f,.98f,1));
    if(fill>bounds.left) {
        gpu.dc->PushAxisAlignedClip({bounds.left,bounds.top,fill,bounds.bottom},D2D1_ANTIALIAS_MODE_ALIASED);
        gpu.rounded(bounds,radius,D2D1::ColorF(.91f,.96f,1,.88f));
        labels(D2D1::ColorF(.11f,.17f,.25f));
        gpu.dc->PopAxisAlignedClip();
    }
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,dragging?.55f:.30f),true);
}
constexpr float pitch=50,pad=9,dockH=54,side=38,iconTop=6,statusWidth=251;
constexpr float compactW=182,normalH=32,openW=338,openH=128,coverSide=280;
constexpr float controlsTop=77, controlsHeight=46, buttonY=21, buttonRadius=18;
constexpr std::array<float,3> buttonCenters{36,82,128};
constexpr float volumeLeft=161,volumeRight=320,volumeTop=3,volumeBottom=39;
constexpr std::array playbackCommands{MediaCommand::previous,MediaCommand::toggle,MediaCommand::next};

auto color(float r,float g,float b,float a=1){return D2D1::ColorF(r,g,b,a);}
auto rect(float l,float t,float r,float b){return D2D1::RectF(l,t,r,b);}
bool launch(const fs::path& path) {
    SHELLEXECUTEINFOW cmd{sizeof(cmd)};
    cmd.nShow=SW_SHOWNORMAL;
    if(!pinnedAppId(path).empty()) {
        PIDLIST_ABSOLUTE item{};
        if(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&item,0,nullptr))) {
            cmd.fMask=SEE_MASK_IDLIST;cmd.lpIDList=item;
            const auto opened=ShellExecuteExW(&cmd);
            CoTaskMemFree(item);
            if(opened) return true;
        }
    }
    cmd.fMask=0;cmd.lpIDList=nullptr;cmd.lpFile=path.c_str();
    return ShellExecuteExW(&cmd)!=FALSE;
}
void activate(HWND window) {
    if (!IsWindow(window)) return;
    if (IsIconic(window)) ShowWindowAsync(window,SW_RESTORE);
    SetForegroundWindow(window);
}
}
struct Overlay::AppMenu {
    Overlay& dock;
    HWND hwnd{},previous{};
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> root;
    GlassPanel pane;
    Layer rows;
    Entry app;
    fs::path pinPath;
    std::vector<std::pair<HWND,DWORD>> owners;
    std::array<std::wstring,4> labels;
    std::array<bool,4> enabled{};
    int hover{-1};
    bool open{};
    static constexpr float width=280,pad=6,rowHeight=35,height=2*pad+4*rowHeight;

    explicit AppMenu(Overlay& owner):dock(owner) {}
    ~AppMenu() {
        dismiss(false);
        if(hwnd) DestroyWindow(hwnd);
    }
    void dismiss(bool restore) {
        if(!open) return;
        open=false;
        const bool focused=GetForegroundWindow()==hwnd;
        ShowWindow(hwnd,SW_HIDE);
        SendMessageW(dock.actions_.host,WM_EXITMENULOOP,TRUE,0);
        if(restore && focused && IsWindowVisible(previous)) SetForegroundWindow(previous);
    }
    void draw() {
        const auto dpi=dock.monitor_.dpi;
        auto& gpu=dock.gpu_;
        gpu.paint(rows,px(width,dpi),px(height,dpi),dpi,[&]{
            constexpr std::array symbols{L"",L"\uE718",L"\uE7E8",L"\uE711"};
            for(unsigned i=0;i<labels.size();++i) {
                const float y=pad+i*rowHeight;
                const auto ink=enabled[i]?color(.97f,.98f,1):color(.79f,.84f,.92f,.48f);
                if(int(i)==hover && enabled[i])
                    glassControl(gpu,rect(pad,y+1,width-pad,y+rowHeight-1),8);
                if(i==0) gpu.icon(app,rect(16,y+7,37,y+28));
                else gpu.text(i==1 && app.pinned?L"\uE77A":symbols[i],rect(14,y,39,y+rowHeight),16,ink,false,true,true);
                gpu.text(labels[i],rect(48,y,width-14,y+rowHeight),14,ink,i==0);
            }
        });
        gpu.commit();
    }
    void backdrop() {
        if(open && dock.glass_.render(pane,hwnd,root.Get(),float(px(14,dock.monitor_.dpi)))) dock.gpu_.commit();
    }
    void show(POINT pt) {
        if(!hwnd) {
            static const auto type=[] {
                WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=proc;
                cls.lpszClassName=L"macOS-for-Windows.AppMenu";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
                return RegisterClassW(&cls);
            }();
            require(type!=0);
            require(CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,MAKEINTATOM(type),
                L"Действия приложения",WS_POPUP,0,0,1,1,dock.hwnd_,nullptr,GetModuleHandleW(nullptr),this)!=nullptr);
            excludeFromCapture(hwnd);
            check(dock.gpu_.comp->CreateTargetForHwnd(hwnd,TRUE,&target));
            check(dock.gpu_.comp->CreateVisual(&root));
            check(target->SetRoot(root.Get()));
        }
        SetWindowTextW(hwnd,(L"Действия приложения — "+labels.front()).c_str());
        const auto dpi=dock.monitor_.dpi;
        const int w=px(width,dpi),h=px(height,dpi);
        const auto& b=dock.monitor_.bounds;
        if(rows.width!=w || rows.height!=h) {
            if(rows.visual) check(root->RemoveVisual(rows.visual.Get()));
            rows=dock.gpu_.surface(w,h);
            check(root->AddVisual(rows.visual.Get(),TRUE,nullptr));
        }
        hover=-1;previous=GetForegroundWindow();
        const int x=std::clamp(int(pt.x)-w/2,int(b.left),std::max(int(b.left),int(b.right)-w));
        const int y=std::clamp(int(pt.y)-h-px(6,dpi),int(b.top),std::max(int(b.top),int(b.bottom)-h));
        require(SetWindowPos(hwnd,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE));
        open=true;
        dock.gpu_.batch([&]{
            dock.gpu_.reveal(root.Get());
            backdrop();draw();
        });
        SendMessageW(dock.actions_.host,WM_ENTERMENULOOP,TRUE,0);
        ShowWindow(hwnd,SW_SHOW);
        SetForegroundWindow(hwnd);
    }
    int rowAt(LPARAM lp) const {
        const auto dpi=dock.monitor_.dpi;
        const float x=GET_X_LPARAM(lp)*96.f/dpi,y=GET_Y_LPARAM(lp)*96.f/dpi;
        return x>=pad && x<width-pad && y>=pad && y<height-pad?int((y-pad)/rowHeight):-1;
    }
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<AppMenu*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE) {
            self=static_cast<AppMenu*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd=hwnd;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(self && self->open) try {
            switch(msg) {
            case WM_ACTIVATE: if(LOWORD(wp)==WA_INACTIVE) self->dismiss(false);return 0;
            case WM_MOUSEMOVE:{
                const int item=self->rowAt(lp);
                if(self->hover!=item) {self->hover=item;self->draw();}
                return 0;
            }
            case WM_KEYDOWN:
                if(wp==VK_ESCAPE) self->dismiss(true);
                if(wp==VK_RETURN && self->hover>=0) self->dock.runAppMenuAction(unsigned(self->hover));
                if(wp==VK_UP || wp==VK_DOWN) {
                    const int dir=wp==VK_UP?-1:1;
                    int item=self->hover<0?(dir==1?3:0):self->hover;
                    for(unsigned i=0;i<self->enabled.size();++i) {
                        item=(item+dir+4)%4;
                        if(self->enabled[item]) {self->hover=item;self->draw();break;}
                    }
                }
                return 0;
            case WM_LBUTTONUP:{
                const int item=self->rowAt(lp);
                if(item>=0) self->dock.runAppMenuAction(unsigned(item));
                return 0;
            }
            case WM_RBUTTONUP: self->dismiss(true);return 0;
            }
        } catch(...) {self->dismiss(true);PostMessageW(self->dock.actions_.host,msgFailure,0,0);return 0;}
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
};

Overlay::Overlay(Renderer& gpu,Glass& glass,Monitor m,OverlayKind kind,Actions actions)
    : gpu_(gpu),glass_(glass),actions_(std::move(actions)),monitor_(std::move(m)),kind_(kind) {
    static const ATOM atom=[]{
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr);
        c.lpszClassName=L"macOS-for-Windows.Overlay"; c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        return RegisterClassW(&c);
    }();
    require(atom!=0);
    auto title=island()?L"Динамический остров":volume()?L"Микшер звука":
        notifications()?L"Уведомления":trayPanel()?L"Фоновые приложения":L"Панель приложений";
    hwnd_=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
                MAKEINTATOM(atom),title,WS_POPUP,0,0,1,1,nullptr,nullptr,
                GetModuleHandleW(nullptr),this);
    require(hwnd_!=nullptr);
    try {
        check(gpu_.comp->CreateTargetForHwnd(hwnd_,TRUE,&target_));
        check(gpu_.comp->CreateVisual(&root_));
        if(!isDock()) check(target_->SetRoot(root_.Get()));
        excludeFromCapture(hwnd_);
        if(popup()) {
            widthDip_=318;
            heightDip_=volume()?194.f:166.f;
            position();region();card();
        } else if(island()) {
            check(gpu_.comp->CreateRectangleClip(&islandClip_));
            widthDip_=compactW;heightDip_=normalH;
            sizeIslandClip();
            check(root_->SetClip(islandClip_.Get()));
            position();region();clock();
        } else {
            check(gpu_.comp->CreateVisual(&dockViewport_));
            check(dockViewport_->AddVisual(root_.Get(),TRUE,nullptr));
            check(target_->SetRoot(dockViewport_.Get()));
            DragAcceptFiles(hwnd_,TRUE);
            dock();
        }
    } catch (...) {DestroyWindow(hwnd_); hwnd_=nullptr; throw;}
}
Overlay::~Overlay() {
    appMenu_.reset();
    target_.Reset();
    if (hwnd_) DestroyWindow(hwnd_);
}
void Overlay::attach(Layer& l) { check(root_->AddVisual(l.visual.Get(),TRUE,nullptr)); }
void Overlay::sizeIslandClip() {
    const float radius=float(px(glassRadius(),monitor_.dpi));
    check(islandClip_->SetTopLeftRadiusX(radius));
    check(islandClip_->SetTopLeftRadiusY(radius));
    check(islandClip_->SetTopRightRadiusX(radius));
    check(islandClip_->SetTopRightRadiusY(radius));
    check(islandClip_->SetBottomLeftRadiusX(radius));
    check(islandClip_->SetBottomLeftRadiusY(radius));
    check(islandClip_->SetBottomRightRadiusX(radius));
    check(islandClip_->SetBottomRightRadiusY(radius));
}
void Overlay::moveTo(const Monitor& monitor,std::optional<RECT> dockBounds) {
    const bool newDpi=monitor_.dpi!=monitor.dpi;
    const bool newSize=(monitor_.bounds.right-monitor_.bounds.left!=monitor.bounds.right-monitor.bounds.left) ||
                       (monitor_.bounds.bottom-monitor_.bounds.top!=monitor.bounds.bottom-monitor.bounds.top);
    if(monitor_.handle!=monitor.handle) edgeReveal_=false;
    monitor_=monitor;
    anchor_=dockBounds;
    if(isDock() && (newDpi || newSize)) {
        dock();
        return;
    }
    position();
    if(newDpi && island()) {
        sizeIslandClip();
        region();
        if(islandControls_.layer.visual) {
            check(root_->RemoveVisual(islandControls_.layer.visual.Get()));
            islandControls_.layer={};
        }
        islandContent();
    } else if(newDpi && popup()) card();
    backdrop();
}
void Overlay::position() {
    int w=px(widthDip_,monitor_.dpi),h=px(heightDip_,monitor_.dpi);
    auto b=monitor_.bounds;
    int x=b.left+(b.right-b.left-w)/2;
    int y=b.bottom-px(8,monitor_.dpi)-h;
    if(island()) {
        x=std::clamp(x+px(shift_,monitor_.dpi),int(b.left),std::max(int(b.left),int(b.right-w)));
        y=b.top+px(6,monitor_.dpi);
    }
    if(popup()) {
        x=std::clamp(int(anchor_?anchor_->right-w:b.right-w-16),int(b.left),std::max(int(b.left),int(b.right-w)));
        y=std::max(int(b.top),int(anchor_?anchor_->top-px(14,monitor_.dpi)-h:y-px(86,monitor_.dpi)));
    }
    require(SetWindowPos(hwnd_,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_NOZORDER));
}
void Overlay::region() {
    auto dpi=monitor_.dpi;
    int w=px(widthDip_,dpi),h=px(heightDip_,dpi);
    if(w<=0 || h<=0) return;
    if(dockViewport_) check(dockViewport_->SetClip(rect(0,0,float(w),float(h))));
    if(islandClip_) {
        check(islandClip_->SetRight(float(w)));
        check(islandClip_->SetBottom(float(h)));
    }
}
float Overlay::glassRadius() const {
    if(!island()) return isDock()?dockH/2:20.f;
    const float h=collapsedIslandHeight();
    return std::lerp(h/2,24.f,std::clamp((heightDip_-openH)/(coverSide-openH),0.f,1.f));
}
void Overlay::fadeIn() {
    if(popup() || !IsWindowVisible(hwnd_)) return;
    gpu_.reveal(root_.Get());
    gpu_.commit();
}
void Overlay::backdrop() {
    if(appMenu_) appMenu_->backdrop();
    const auto dpi=monitor_.dpi;
    const SIZE reserve=island()?SIZE{px(openW,dpi),px(coverSide,dpi)}:SIZE{};
    if(IsWindowVisible(hwnd_) && glass_.render(pane_,hwnd_,root_.Get(),float(px(glassRadius(),dpi)),reserve))
        gpu_.commit();
}
void Overlay::dock() {
    auto dpi=monitor_.dpi;
    const auto& bounds=monitor_.bounds;
    const float available=(bounds.right-bounds.left)*96.f/dpi-2*pad-12;
    const float availableHeight=(bounds.bottom-bounds.top)*96.f/dpi-24;
    const size_t count=apps_.size()+1;
    const float status=std::clamp(available-36,24.f,statusWidth);
    statusScale_=status/statusWidth;
    dockPitch_=std::clamp((available-status)/count,36.f,pitch);
    size_t bottomCount{}, columns{}, extraRows{};
    for(;;) {
        bottomCount=std::min(count,size_t(std::max(1,int((available-status)/dockPitch_))));
        columns=size_t(std::max(1,int(available/dockPitch_)));
        extraRows=(count-bottomCount+columns-1)/columns;
        if(dockH+extraRows*dockPitch_<=availableHeight || dockPitch_<=12) break;
        dockPitch_-=2;
    }
    const float iconSide=side*dockPitch_/pitch;
    const float rowWidth=float(std::min(count-bottomCount,columns))*dockPitch_;
    widthDip_=2*pad+std::max(rowWidth,bottomCount*dockPitch_+status);
    heightDip_=dockH+extraRows*dockPitch_;
    position();region();
    if(content_.visual) check(content_.visual->RemoveAllVisuals());
    check(root_->RemoveAllVisuals());pane_={};tiles_.clear();content_={};
    tiles_.resize(count);
    for(size_t i=0;i<count;++i) {
        float center{},top{};
        if(i<bottomCount) {
            center=pad+(i+.5f)*dockPitch_;
            top=heightDip_-dockH+iconTop+(side-iconSide)*.5f;
        } else {
            const size_t row=(i-bottomCount)/columns,col=(i-bottomCount)%columns;
            const size_t items=std::min(columns,count-bottomCount-row*columns);
            center=(widthDip_-items*dockPitch_)*.5f+(col+.5f)*dockPitch_;
            top=(extraRows-1-row)*dockPitch_+(dockPitch_-iconSide)*.5f;
        }
        tiles_[i].bounds=rect(center-iconSide*.5f,top,center+iconSide*.5f,top+iconSide);
    }
    background_=gpu_.layer(px(widthDip_,dpi),px(heightDip_,dpi),dpi,[&]{
        for(size_t i=1;i<count;++i) if(!apps_[i-1].windows.empty()) {
            const auto& b=tiles_[i].bounds;
            const float x=(b.left+b.right)/2;
            gpu_.rounded(rect(x-1.6f,b.bottom+1,x+1.6f,b.bottom+4),2,color(.98f,.98f,1,.94f));
        }
    });
    attach(background_);
    for(size_t i=0;i<count;++i) {
        auto& t=tiles_[i];
        t.layer=gpu_.layer(px(iconSide,dpi),px(iconSide,dpi),dpi,[&]{
            if(i) gpu_.icon(apps_[i-1],rect(0,0,iconSide,iconSide));
            else {
                if(!launcherIcon_) launcherIcon_=gpu_.iconBitmap(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                    MAKEINTRESOURCEW(IDI_MACOS_FOR_WINDOWS),IMAGE_ICON,48,48,0)));
                if(launcherIcon_) gpu_.dc->DrawBitmap(launcherIcon_.Get(),rect(0,0,iconSide,iconSide));
            }
        });
        check(t.layer.visual->SetOffsetX(float(px(t.bounds.left,dpi))));
        check(t.layer.visual->SetOffsetY(float(px(t.bounds.top,dpi))));
        check(gpu_.comp->CreateScaleTransform(&t.scale));
        check(t.scale->SetCenterX(px(iconSide,dpi)/2.f));check(t.scale->SetCenterY(px(iconSide,dpi)/2.f));
        check(t.layer.visual->SetTransform(t.scale.Get()));attach(t.layer);
    }
    clock();backdrop();
}
void Overlay::updateApps(const std::vector<Entry>& apps) {
    if (kind_!=OverlayKind::dock) return;
    bool same=apps.size()==apps_.size() && std::equal(apps.begin(),apps.end(),apps_.begin(),[](auto& a,auto& b){
        return a.file==b.file && a.appId==b.appId && a.windows==b.windows && a.pinned==b.pinned;
    });
    apps_=apps;
    if (!same) dock();
}
void Overlay::visibility(HWND fg,bool launcherOpen) {
    if(suspended_) return;
    if(isDock()) {
        RECT bounds{};
        dockCovered_=GetWindowRect(hwnd_,&bounds) && coversDock(fg,monitor_,bounds);
        if(fg!=foreground_ && fg) {foreground_=fg;dockStatus();}
        return;
    }
    if(popup()) return;
    if(island()) {
        const bool avoid=!launcherOpen && maximizedAtTop(fg,monitor_);
        if(avoidTabs_!=avoid) {
            avoidTabs_=avoid;
            KillTimer(hwnd_,7);hoverPending_=false;
            if(!avoid && !islandOpen_) shiftTo(0);
            if(!islandOpen_) {inside_=false;islandInput(avoid);islandContent();}
        }
        if(!IsWindowVisible(hwnd_)) {ShowWindow(hwnd_,SW_SHOWNOACTIVATE);backdrop();}
    }
}
void Overlay::suspend(bool value) {
    if(suspended_==value) return;
    suspended_=value;
    if(!value) return;
    if(appMenu_) appMenu_->dismiss(false);
    if(GetCapture()==hwnd_) ReleaseCapture();
    ShowWindow(hwnd_,SW_HIDE);
    inside_=false;
    if(isDock()) {
        glyphFeedback(-1,-1);
        dockMoving_=false;dockHidden_=true;edgeReveal_=false;dockOffset_=1;
        check(root_->SetOffsetY(float(px(heightDip_,monitor_.dpi))));
        hover(-10000,-10000);
    }
    if(volume()) {KillTimer(hwnd_,5);mixer_.clear();}
    if(island()) {
        KillTimer(hwnd_,6);KillTimer(hwnd_,7);hoverPending_=false;
        islandOpen_=islandMoving_=islandPinned_=cover_=coverTransition_=false;
        shifting_=false;shift_=shiftGoal_=0;
        islandInput(false);
        widthDip_=compactW;heightDip_=collapsedIslandHeight();
        sizeIslandClip();position();region();islandContent();
    }
}
bool Overlay::dismissible() const {
    return ((popup() || (island() && islandOpen_)) && IsWindowVisible(hwnd_)) || (appMenu_ && appMenu_->open);
}
MenuAction Overlay::dockPopupAt(POINT screen) const {
    if(!isDock() || !IsWindowVisible(hwnd_) || WindowFromPoint(screen)!=hwnd_) return {};
    ScreenToClient(hwnd_,&screen);
    const float y=screen.y*96.f/monitor_.dpi-heightDip_*dockOffset_;
    const float control=dockControl(screen.x*96.f/monitor_.dpi);
    if(y<heightDip_-dockH || control<6) return {};
    if(control<41) return openTray;
    if(control>=84 && control<111) return openVolume;
    if(control>=155) return openNotifications;
    return {};
}
void Overlay::dismissOutside(POINT screen,bool keepToggle) {
    RECT bounds{};
    if(island() && islandOpen_ && GetWindowRect(hwnd_,&bounds) && !PtInRect(&bounds,screen)) {
        islandPinned_=false;
        expandIsland(false);
    }
    if(appMenu_ && appMenu_->open && GetWindowRect(appMenu_->hwnd,&bounds) && !PtInRect(&bounds,screen))
        appMenu_->dismiss(false);
    if(!keepToggle && popup() && IsWindowVisible(hwnd_) && GetWindowRect(hwnd_,&bounds) && !PtInRect(&bounds,screen)) {
        if(GetCapture()==hwnd_) ReleaseCapture();
        ShowWindow(hwnd_,SW_HIDE);
        if(volume()) {KillTimer(hwnd_,5);mixer_.clear();}
    }
}
void Overlay::raise() {
    SetWindowPos(hwnd_,HWND_TOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
}
void Overlay::pointer(POINT screen,bool keepDock,bool launcherOpen) {
    if(suspended_) return;
    if(isDock()) {
        const auto& bounds=monitor_.bounds;
        RECT dock{};
        GetWindowRect(hwnd_,&dock);
        if(PtInRect(&bounds,screen) && screen.y>=bounds.bottom-4) edgeReveal_=true;
        else if(!PtInRect(&bounds,screen) || screen.y<dock.top-8) edgeReveal_=false;
        revealDock(!dockAutoHide_ || !dockCovered_ || keepDock || edgeReveal_);
        return;
    }
    if(!island() || !compactIsland() || !IsWindowVisible(hwnd_)) return;
    const auto& b=monitor_.bounds;
    const float dx=(screen.x-(b.left+b.right)/2)*96.f/monitor_.dpi;
    const float dy=(screen.y-b.top)*96.f/monitor_.dpi;
    if(!avoidTabs_ || launcherOpen || !PtInRect(&b,screen) || dy>78) shiftTo(0);
    else if(!shiftGoal_ && dy<62 && std::abs(dx)<compactW/2+28)
        shiftTo(dx>0?-224.f:224.f);
    // Let clicks reach the tabs during travel, then allow explicit player clicks.
    islandInput(avoidTabs_ && (shifting_ || shiftGoal_==0));
}
void Overlay::shiftTo(float goal) {
    if(shiftGoal_==goal) return;
    shiftFrom_=shift_;shiftGoal_=goal;shiftEpoch_=frameTime();shifting_=true;
    PostMessageW(actions_.host,msgRequestFrame,0,0);
}
void Overlay::revealDock(bool show) {
    if(dockHidden_==!show && (dockMoving_ || (IsWindowVisible(hwnd_)!=FALSE)==show)) return;
    dockHidden_=!show;
    dockFrom_=dockOffset_;
    dockEpoch_=frameTime();
    dockMoving_=true;
    if(show && !IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_,SW_SHOWNOACTIVATE);
        backdrop();
    }
    PostMessageW(actions_.host,msgRequestFrame,0,0);
}
bool Overlay::dockFrame(double now) {
    if(!dockMoving_) return false;
    const double t=(now-dockEpoch_)/.22;
    dockOffset_=std::lerp(dockFrom_,dockHidden_?1.f:0.f,float(springProgress(t)));
    check(root_->SetOffsetY(dockOffset_*px(heightDip_,monitor_.dpi)));
    gpu_.commit();
    dockMoving_=t<1;
    if(!dockMoving_ && dockHidden_) {
        inside_=false;glyphFeedback(-1,-1);hover(-10000,-10000);
        ShowWindow(hwnd_,SW_HIDE);
    }
    return dockMoving_;
}
float Overlay::collapsedIslandHeight() const {return normalH;}
bool Overlay::compactIsland() const {
    return !islandOpen_ && !islandMoving_;
}
void Overlay::islandInput(bool passThrough) {
    const auto style=GetWindowLongPtrW(hwnd_,GWL_EXSTYLE);
    // Layering makes the transparent hit area pass through to windows in other processes.
    const auto layered=passThrough?WS_EX_LAYERED|WS_EX_TRANSPARENT:0L;
    const auto next=(style&~(WS_EX_LAYERED|WS_EX_TRANSPARENT))|layered;
    if(next!=style) {
        SetWindowLongPtrW(hwnd_,GWL_EXSTYLE,next);
        if(passThrough) require(SetLayeredWindowAttributes(hwnd_,0,255,LWA_ALPHA));
        SetWindowPos(hwnd_,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    islandPassThrough_=passThrough;
}
bool Overlay::coverButton(float x,float y) const {
    return (cover_ || inside_) && x>=widthDip_-30 && x<widthDip_-6 && y>=2 && y<28.f;
}
void Overlay::expandIsland(bool open,bool cover) {
    if(islandOpen_==open && cover_==cover) return;
    if(open) {shifting_=false;shiftGoal_=shift_;}
    KillTimer(hwnd_,7);hoverPending_=false;
    islandInput(false);
    if(open && inside_) {
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};
        TrackMouseEvent(&track);
    }
    coverTransition_=cover || cover_ || (coverTransition_ && islandMoving_);
    islandOpen_=open;cover_=cover;islandFromW_=widthDip_;islandFromH_=heightDip_;
    islandEpoch_=frameTime();islandMoving_=true;
    if(open) {
        actions_.media(MediaCommand::refresh);
        actions_.media(MediaCommand::volume);
    }
    islandContent();
    PostMessageW(actions_.host,msgRequestFrame,0,0);
}
bool Overlay::frame(double now) {
    if(suspended_) return false;
    if(isDock()) return dockFrame(now);
    if(volume()) return mixerFrame(now);
    if(shifting_ && compactIsland()) {
        const double t=(now-shiftEpoch_)/.26;
        shift_=std::lerp(shiftFrom_,shiftGoal_,float(springProgress(t)));
        shifting_=t<1;
        position();backdrop();
        islandInput(avoidTabs_ && (shifting_ || shiftGoal_==0));
        return shifting_;
    }
    if(!islandMoving_) return islandControlsFrame(now);
    double t=(now-islandEpoch_)/.22;
    const auto progress=float(springProgress(t));
    widthDip_=std::lerp(islandFromW_,cover_?coverSide:islandOpen_?openW:compactW,progress);
    heightDip_=std::lerp(islandFromH_,cover_?coverSide:islandOpen_?openH:collapsedIslandHeight(),progress);
    islandMoving_=t<1;
    sizeIslandClip();position();backdrop();islandContent();
    if(compactIsland()) islandInput(avoidTabs_ && !shiftGoal_);
    return islandControlsFrame(now) || islandMoving_;
}
void Overlay::showVolume() {
    if(IsWindowVisible(hwnd_) && !closing_) {fadePopup(true);return;}
    readMixer();
    masterDisplayed_=float(std::max(0,media_.volume));
    masterRequested_.reset();mixerFrameAt_=0;slider_=-2;
    heightDip_=194+44.f*std::min<size_t>(4,mixer_.size());
    presentPopup();
    actions_.media(MediaCommand::volume);
    SetTimer(hwnd_,5,8000,nullptr);
}
void Overlay::showNotifications() {
    if(IsWindowVisible(hwnd_) && !closing_) {fadePopup(true);return;}
    presentPopup();
}
void Overlay::fadePopup(bool closing) {
    // Match the compositor's cubic at reversal, even for rapid double clicks.
    const double now=frameTime();
    const float left=float(std::clamp(1.-(now-fadeStart_)/Renderer::fadeSeconds,0.,1.));
    fadeFrom_=IsWindowVisible(hwnd_)?std::lerp(closing_?0.f:1.f,fadeFrom_,left*left*left):0.f;
    fadeStart_=now;
    closing_=closing;
    KillTimer(hwnd_,10);
    gpu_.reveal(root_.Get(),fadeFrom_,closing?0.f:1.f);
    gpu_.commit();
    if(closing) {
        KillTimer(hwnd_,5);
        if(!SetTimer(hwnd_,10,UINT(Renderer::fadeSeconds*1000),nullptr)) ShowWindow(hwnd_,SW_HIDE);
    }
}
void Overlay::presentPopup() {
    position();region();
    gpu_.batch([&]{
        glass_.render(pane_,hwnd_,root_.Get(),float(px(glassRadius(),monitor_.dpi)));
        fadePopup(false);
        if(notifications()) clock();else card();
    });
    SetWindowPos(hwnd_,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
void Overlay::readMixer() {
    mixer_.clear();output_.clear();mixerStart_=0;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&devices))) ||
       FAILED(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&device))) return;
    ComPtr<IPropertyStore> properties;
    if(SUCCEEDED(device->OpenPropertyStore(STGM_READ,&properties))) {
        PROPVARIANT value{};
        if(SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName,&value)) && value.vt==VT_LPWSTR)
            output_=value.pwszVal;
        PropVariantClear(&value);
    }
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    if(FAILED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_INPROC_SERVER,nullptr,
                              reinterpret_cast<void**>(manager.GetAddressOf()))) ||
       FAILED(manager->GetSessionEnumerator(&sessions))) return;
    int count{};
    if(FAILED(sessions->GetCount(&count))) return;
    for(int i=0;i<count;++i) {
        ComPtr<IAudioSessionControl> entry;
        ComPtr<IAudioSessionControl2> identity;
        ComPtr<ISimpleAudioVolume> control;
        AudioSessionState state{};
        float level{};
        if(FAILED(sessions->GetSession(i,&entry)) || FAILED(entry->GetState(&state)) ||
           state==AudioSessionStateExpired || FAILED(entry.As(&identity)) || FAILED(entry.As(&control)) ||
           FAILED(control->GetMasterVolume(&level))) continue;
        std::wstring name=L"Приложение";
        PWSTR title{};
        ComPtr<ID2D1Bitmap1> icon;
        if(identity->IsSystemSoundsSession()==S_OK) name=L"Системные звуки";
        else {
            const bool named=SUCCEEDED(entry->GetDisplayName(&title)) && title && *title && *title!=L'@';
            if(named) name=title;
            DWORD pid{};identity->GetProcessId(&pid);
            Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
            wchar_t path[32768]{};DWORD length=ARRAYSIZE(path);
            if(process.value && QueryFullProcessImageNameW(process.value,0,path,&length)) {
                if(!named) name=fs::path(path).stem().wstring();
                icon=gpu_.cachedShellIcon(path);
            }
        }
        CoTaskMemFree(title);
        mixer_.push_back({std::move(name),std::move(control),std::move(icon),int(std::lround(level*100)),level*100});
    }
}
D2D1_RECT_F Overlay::mixerSlider(int row) const {
    const float top=row<0?61.f:165.f+44.f*(row-int(mixerStart_));
    return rect(18,top,widthDip_-18,top+32);
}
void Overlay::moveSlider(float x) {
    if(!mixerFrameAt_) mixerFrameAt_=frameTime();
    const auto bounds=mixerSlider(slider_);
    const int value=std::clamp(int(std::lround((x-bounds.left)*100/(bounds.right-bounds.left))),0,100);
    if(slider_==-1 && masterRequested_!=value) {
        masterRequested_=value;masterRequestedAt_=frameTime();
        actions_.setVolume(value);
    } else if(slider_>=0 && size_t(slider_)<mixer_.size()) {
        auto& row=mixer_[slider_];
        if(row.percent!=value && SUCCEEDED(row.control->SetMasterVolume(value/100.f,nullptr))) row.percent=value;
    }
    PostMessageW(actions_.host,msgRequestFrame,0,0);
}
bool Overlay::mixerFrame(double now) {
    if(!IsWindowVisible(hwnd_)) return false;
    bool repaint=false,moving=false;
    const bool awaiting=masterRequested_ && !(dragging_ && slider_==-1);
    if(awaiting && (*masterRequested_==media_.volume || now-masterRequestedAt_>.35)) {
        masterRequested_.reset();
        repaint=true;
    }
    const float step=frameResponse(now,mixerFrameAt_);
    auto approach=[&](float& displayed,int percent) {
        const float target=float(std::max(0,percent));
        if(displayed==target) return;
        repaint=true;
        if(std::abs(displayed-target)<.25f) displayed=target;
        else {displayed=std::lerp(displayed,target,step);moving=true;}
    };
    approach(masterDisplayed_,masterRequested_.value_or(media_.volume));
    for(auto& row:mixer_) approach(row.displayed,row.percent);
    if(repaint) card();
    mixerFrameAt_=moving?now:0;
    return moving || (awaiting && masterRequested_.has_value());
}
void Overlay::showTray() {
    if(IsWindowVisible(hwnd_) && !closing_) {fadePopup(true);return;}
    overflow_.refresh();trayPage_=0;
    trayImages_.clear();
    heightDip_=overflow_.rows().empty()?134.f:104.f+56.f*std::min<size_t>(2,(overflow_.rows().size()+4)/5);
    presentPopup();
}
std::optional<size_t> Overlay::trayIndex(float x,float y) const {
    if(x<14 || x>=304 || y<46 || y>=heightDip_-44) return {};
    auto cell=size_t((x-14)/58)+5*size_t((y-46)/56);
    auto index=trayPage_*10+cell;
    return cell<10 && index<overflow_.rows().size()?std::optional<size_t>(index):std::nullopt;
}
void Overlay::card() {
    const SIZE size{px(widthDip_,monitor_.dpi),px(heightDip_,monitor_.dpi)};
    if(!content_.visual || cardSize_.cx!=size.cx || cardSize_.cy!=size.cy) {
        if(content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
        content_=gpu_.surface(size.cx,size.cy);
        cardSize_=size;
        attach(content_);
    }
    gpu_.paint(content_,size.cx,size.cy,monitor_.dpi,[&]{
        const auto ink=color(.94f,.97f,1);
        if(volume()) {
            auto slider=[&](int row,const std::wstring& label,int percent,float displayed,ID2D1Bitmap1* icon) {
                const auto bounds=mixerSlider(row);
                const auto glyph=rect(bounds.left+9,bounds.top,bounds.left+32,bounds.bottom);
                const auto value=percent<0?std::wstring(L"—"):std::to_wstring(percent)+L"%";
                glassSlider(gpu_,bounds,displayed,dragging_ && slider_==row,[&](D2D1_COLOR_F text) {
                    if(icon) gpu_.dc->DrawBitmap(icon,rect(glyph.left+2,glyph.top+7,glyph.right-3,glyph.bottom-7));
                    else gpu_.text(percent==0?L"\uE74F":L"\uE767",glyph,15,text,false,true,true);
                    gpu_.text(label,rect(bounds.left+38,bounds.top,bounds.right-62,bounds.bottom),12,text);
                    gpu_.text(value,rect(bounds.right-52,bounds.top,bounds.right-9,bounds.bottom),12,text,true,true);
                });
            };
            gpu_.text(L"Микшер звука",rect(18,11,widthDip_-18,37),19,ink,true);
            slider(-1,L"Общая громкость",masterRequested_.value_or(media_.volume),masterDisplayed_,nullptr);
            glassControl(gpu_,rect(14,95,widthDip_-14,132),9);
            gpu_.text(output_.empty()?L"Настройки вывода":output_,rect(22,95,widthDip_-30,132),13,ink);
            gpu_.text(L"Приложения",rect(19,137,widthDip_-18,163),14,ink,true);
            if(mixer_.empty()) gpu_.text(L"Нет аудиосеансов",rect(19,162,widthDip_-18,187),13,ink);
            for(size_t n=0;n<4 && mixerStart_+n<mixer_.size();++n) {
                const auto& row=mixer_[mixerStart_+n];
                slider(int(mixerStart_+n),row.name,row.percent,row.displayed,row.icon.Get());
            }
        } else if(notifications()) {
            gpu_.text(L"Уведомления",rect(18,10,widthDip_-18,40),19,ink,true);
            gpu_.text(status_,rect(18,50,widthDip_-18,88),17,ink);
            gpu_.rounded(rect(15,107,widthDip_-15,149),11,color(1,1,1,.10f));
            gpu_.text(L"Открыть центр Windows  ↗",rect(26,107,widthDip_-19,149),14,ink,true);
        } else if(trayPanel()) {
            gpu_.text(L"Фоновые приложения",rect(18,10,300,42),18,ink,true);
            const auto& items=overflow_.rows();
            if(items.empty()) gpu_.text(L"Нет доступных значков",rect(18,45,300,77),14,ink);
            for(size_t i=0;i<10 && trayPage_*10+i<items.size();++i) {
                const auto& item=items[trayPage_*10+i];
                float x=14.f+58.f*(i%5),y=46.f+56.f*(i/5);
                const auto icon=rect(x+15,y+1,x+43,y+29);
                if(item.image) {
                    auto [it,added]=trayImages_.try_emplace(trayPage_*10+i);
                    if(added) it->second=gpu_.iconBitmap(CopyIcon(static_cast<HICON>(item.image.get())));
                    if(it->second) gpu_.dc->DrawBitmap(it->second.Get(),icon);
                    else if(!item.executable.empty()) gpu_.shellIcon(item.executable.wstring(),icon);
                } else if(!item.executable.empty()) gpu_.shellIcon(item.executable.wstring(),icon);
                auto name=item.name.size()>9?item.name.substr(0,8)+L"…":item.name;
                gpu_.text(name,rect(x+1,y+29,x+57,y+51),10,ink,false,true);
            }
            if(items.size()>10)
                gpu_.text(std::to_wstring(trayPage_+1)+L"/"+std::to_wstring((items.size()+9)/10),
                          rect(251,10,304,42),11,ink,false,true);
            gpu_.rounded(rect(14,heightDip_-44,304,heightDip_-10),10,color(1,1,1,.09f));
            gpu_.text(L"Выход",rect(25,heightDip_-44,300,heightDip_-10),14,ink,true);
        }
    });
    gpu_.commit();
}
std::optional<RECT> Overlay::iconBounds(HWND source) const {
    if(kind_!=OverlayKind::dock || !IsWindowVisible(hwnd_)) return {};
    for(size_t i=1;i<tiles_.size();++i) {
        const auto& windows=apps_[i-1].windows;
        if(std::find(windows.begin(),windows.end(),source)==windows.end()) continue;
        const auto& b=tiles_[i].bounds;
        POINT corner{px(b.left,monitor_.dpi),px(b.top,monitor_.dpi)};
        ClientToScreen(hwnd_,&corner);
        const int size=px(b.right-b.left,monitor_.dpi);
        return RECT{corner.x,corner.y,corner.x+size,corner.y+size};
    }
    return {};
}
void Overlay::clock() {
    if(volume() || trayPanel()) return;
    SYSTEMTIME t{}; GetLocalTime(&t);
    wchar_t time[10]{};
    swprintf_s(time,L"%02d:%02d",t.wHour,t.wMinute); time_=time;
    wchar_t date[80]{};
    GetDateFormatEx(L"ru-RU",0,&t,L"ddd, d MMM",date,ARRAYSIZE(date),nullptr);
    CharUpperBuffW(date,1);
    date_=date;
    status_=date_+L"  "+time_;
    SYSTEM_POWER_STATUS power{};
    power_=GetSystemPowerStatus(&power) && power.BatteryFlag!=128 && power.BatteryLifePercent<=100
        ?std::to_wstring(power.BatteryLifePercent)+L"%":L"AC";
    if(isDock()) dockStatus();
    else if(notifications()) card();
    else if(island()) islandContent();
}
void Overlay::dockStatus() {
    const auto dpi=monitor_.dpi;
    const int w=px(statusWidth,dpi),h=px(dockH,dpi);
    if(content_.visual) check(content_.visual->RemoveAllVisuals());
    if(content_.width!=w || content_.height!=h) {
        if(content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
        content_=gpu_.surface(w,h);
        attach(content_);
    }
    auto layout=GetKeyboardLayout(GetWindowThreadProcessId(foreground_,nullptr));
    LANGID lang=LOWORD(reinterpret_cast<ULONG_PTR>(layout));
    auto label=PRIMARYLANGID(lang)==LANG_RUSSIAN ? L"РУС" :
               PRIMARYLANGID(lang)==LANG_ENGLISH ? L"ENG" : L"ВВОД";
    gpu_.paint(content_,w,h,dpi,[&]{
        auto ink=color(.94f,.97f,1);
        gpu_.rounded(rect(3,12,4,42),.5f,color(1,1,1,.24f));
        gpu_.text(label,rect(43,0,82,dockH),13,ink,true);
        gpu_.text(temperature_?std::to_wstring(*temperature_)+L"°":L"—°",rect(130,0,157,dockH),12,ink);
        gpu_.text(time_,rect(187,8,237,26),13,ink,true);
        gpu_.text(date_,rect(187,26,247,44),11,ink);
    });
    check(content_.visual->SetOffsetX(float(px(widthDip_-statusWidth*statusScale_,monitor_.dpi))));
    check(content_.visual->SetTransform(D2D1::Matrix3x2F::Scale(statusScale_,1)));
    check(content_.visual->SetOffsetY(float(px(heightDip_-dockH,monitor_.dpi))));
    constexpr float centers[]{24.f,97.f,169.f};
    constexpr const wchar_t* symbols[]{L"\uE70E",L"\uE767",L"\uE7ED"};
    const int extent=px(26,dpi);
    for(int i=0;i<3;++i) {
        auto& glyph=glyphs_[i];
        if(glyph.layer.width!=extent) {
            glyph={};
            glyph.layer=gpu_.surface(extent,extent);
            check(gpu_.comp->CreateScaleTransform(&glyph.scale));
            check(glyph.scale->SetCenterX(extent*.5f));
            check(glyph.scale->SetCenterY(extent*.5f));
            check(glyph.layer.visual->SetTransform(glyph.scale.Get()));
            check(gpu_.comp->CreateEffectGroup(&glyph.light));
            check(glyph.light->SetOpacity(.91f));
            check(glyph.layer.visual->SetEffect(glyph.light.Get()));
        }
        gpu_.paint(glyph.layer,extent,extent,dpi,[&]{
            gpu_.text(symbols[i],rect(0,0,26,26),i==0?13.f:16.f,color(1,1,1),false,true,true);
            if(i==2 && unread_) gpu_.rounded(rect(18,2,23,7),2.5f,color(.51f,.88f,1));
        });
        check(glyph.layer.visual->SetOffsetX(float(px(centers[i]-13,dpi))));
        check(glyph.layer.visual->SetOffsetY(float(px((dockH-26)/2,dpi))));
        check(content_.visual->AddVisual(glyph.layer.visual.Get(),TRUE,nullptr));
    }
    if(temperature_) {
        bool snow=(weatherCode_>=71 && weatherCode_<=77) || weatherCode_==85 || weatherCode_==86;
        bool rain=weatherCode_>=51 && !snow;
        auto symbol=gpu_.layer(px(18,monitor_.dpi),px(23,monitor_.dpi),monitor_.dpi,[&]{
            auto& dc=gpu_.dc;auto& brush=gpu_.brush;
            const auto point=D2D1::Point2F;
            if(weatherCode_<=1) {
                brush->SetColor(color(1,.84f,.48f));
                dc->FillEllipse(D2D1::Ellipse(point(9,10),3.6f,3.6f),brush.Get());
                for(int i=0;i<8;++i) {
                    float angle=i*.785398f,dx=std::cos(angle),dy=std::sin(angle);
                    dc->DrawLine(point(9+5*dx,10+5*dy),point(9+7*dx,10+7*dy),brush.Get(),1.3f);
                }
            } else {
                brush->SetColor(color(.83f,.91f,.98f));
                dc->FillEllipse(D2D1::Ellipse(point(9,8),4.6f,4.6f),brush.Get());
                gpu_.rounded(rect(1,8,17,14),3,color(.83f,.91f,.98f));
            }
        });
        check(symbol.visual->SetOffsetX(float(px(112,monitor_.dpi))));
        ComPtr<IDCompositionAnimation> drift;
        check(gpu_.comp->CreateAnimation(&drift));
        float base=float(px(17,monitor_.dpi));
        check(content_.visual->AddVisual(symbol.visual.Get(),TRUE,nullptr));
        if(rain || snow) {
            auto drops=gpu_.layer(px(18,monitor_.dpi),px(7,monitor_.dpi),monitor_.dpi,[&]{
                gpu_.brush->SetColor(color(.70f,.90f,1));
                for(int i=0;i<3;++i) {
                    float x=4+5.f*i,y=2+float(i%2);
                    if(snow) gpu_.dc->FillEllipse(D2D1::Ellipse({x,y},1.2f,1.2f),gpu_.brush.Get());
                    else gpu_.dc->DrawLine({x+1,y},{x,y+2.4f},gpu_.brush.Get(),1.2f);
                }
            });
            float start=float(px(13,monitor_.dpi)),fall=float(px(5,monitor_.dpi));
            const double cycle=snow?.8:.45;
            for(int i=0;i<3;++i) check(drift->AddCubic(i*cycle,start,float(fall/cycle),0,0));
            check(drift->End(3*cycle,start+fall));
            check(symbol.visual->AddVisual(drops.visual.Get(),TRUE,nullptr));
            check(drops.visual->SetOffsetY(drift.Get()));
            check(symbol.visual->SetOffsetY(base));
        } else {
            check(drift->AddSinusoidal(0,base,float(px(2,monitor_.dpi)),.8f,0));
            check(drift->End(2.4,base));
            check(symbol.visual->SetOffsetY(drift.Get()));
        }
    }
    gpu_.commit();
}
void Overlay::setWeather(std::optional<int> temperature,int code) {
    if(!isDock()) return;
    temperature_=temperature;weatherCode_=code;
    dockStatus();
}
void Overlay::switchLanguage() {
    GUITHREADINFO info{sizeof(info)};
    if (foreground_ && GetGUIThreadInfo(GetWindowThreadProcessId(foreground_,nullptr),&info) && info.hwndFocus)
        PostMessageW(info.hwndFocus,WM_INPUTLANGCHANGEREQUEST,INPUTLANGCHANGE_FORWARD,0);
    SetTimer(hwnd_,3,160,nullptr);
}
void Overlay::updateMedia(const NowPlaying& m) {
    if (!island() && !volume()) return;
    const bool newTrack=media_.art!=m.art || media_.title!=m.title || media_.artist!=m.artist ||
                        media_.playing!=m.playing || media_.session!=m.session || media_.source!=m.source;
    const bool newVolume=media_.volume!=m.volume;
    if (island() && media_.art != m.art) {
        art_.Reset();
        if (m.art) try {art_=gpu_.artwork(*m.art);} catch (const std::system_error&) {}
    }
    if(island() && media_.source!=m.source) {
        mediaIcon_.Reset();
        if(!m.source.empty()) {
            auto icon=Renderer::loadShellIcon(L"shell:AppsFolder\\"+m.source);
            if(!icon && fs::path(m.source).is_absolute()) icon=Renderer::loadShellIcon(m.source);
            mediaIcon_=gpu_.iconBitmap(icon);
        }
    }
    media_=m;
    if(island()) {
        if(islandControls_.requested==m.volume && !islandControls_.dragging)
            islandControls_.requested.reset();
        if(newTrack) islandContent();
        if(newVolume) animateIslandControls();
    } else if(newVolume && IsWindowVisible(hwnd_)) {card();PostMessageW(actions_.host,msgRequestFrame,0,0);}
}
void Overlay::islandContent() {
    const auto reservedW=px(openW,monitor_.dpi),reservedH=px(coverSide,monitor_.dpi);
    if(content_.width!=reservedW || content_.height!=reservedH) {
        if(content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
        content_=gpu_.surface(reservedW,reservedH);
        attach(content_);
    } else check(content_.visual->RemoveAllVisuals());
    auto white=color(.97f,.97f,.99f),muted=color(.65f,.67f,.71f);
    gpu_.paint(content_,px(widthDip_,monitor_.dpi),px(heightDip_,monitor_.dpi),monitor_.dpi,[&]{
        auto drawCover=[&](D2D1_RECT_F box,float radius) {
            const auto size=art_->GetSize();
            const float scale=std::max((box.right-box.left)/size.width,(box.bottom-box.top)/size.height);
            const float w=(box.right-box.left)/scale,h=(box.bottom-box.top)/scale;
            const auto crop=rect((size.width-w)/2,(size.height-h)/2,(size.width+w)/2,(size.height+h)/2);
            ComPtr<ID2D1Factory> factory;
            gpu_.dc->GetFactory(&factory);
            ComPtr<ID2D1RoundedRectangleGeometry> mask;
            check(factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(box,radius,radius),&mask));
            gpu_.dc->PushLayer(D2D1::LayerParameters1(box,mask.Get()),nullptr);
            gpu_.dc->DrawBitmap(art_.Get(),box,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,crop);
            gpu_.dc->PopLayer();
            const float inset=48.f/monitor_.dpi;
            gpu_.rounded({box.left+inset,box.top+inset,box.right-inset,box.bottom-inset},
                         radius-inset,color(1,1,1,.30f),true);
        };
        const bool showCover=(cover_ || (coverTransition_ && islandMoving_)) && heightDip_>=56;
        if(showCover) {
            if(art_) {
                drawCover(rect(1,1,widthDip_-1,heightDip_-1),glassRadius()-1);
            } else {
                gpu_.rounded(rect(0,0,widthDip_,heightDip_),glassRadius(),color(.08f,.095f,.14f,.58f));
                gpu_.text(L"♫",rect(14,32,widthDip_-14,heightDip_*.7f),46,white,false,true);
                gpu_.text(media_.title.empty()?L"Нет воспроизведения":media_.title,
                          rect(15,heightDip_*.72f,widthDip_-15,heightDip_*.85f),15,white,true,true);
            }
            if(cover_ && !islandMoving_) {
                const auto badge=rect(9,heightDip_-37,37,heightDip_-9);
                glassControl(gpu_,badge,10);
                if(mediaIcon_) gpu_.dc->DrawBitmap(mediaIcon_.Get(),rect(13,heightDip_-33,33,heightDip_-13));
                else gpu_.text(L"♫",badge,15,white,true,true);
            }
        } else if(controlsVisible()) {
            if(art_) drawCover(rect(18,16,66,64),10);
            else {gpu_.rounded(rect(18,16,66,64),10,color(.16f,.16f,.19f));gpu_.text(L"♫",rect(33,16,64,64),21,white);}
            gpu_.text(media_.title.empty()?(media_.session?L"Медиаплеер":L"Нет воспроизведения"):media_.title,
                      rect(79,13,widthDip_-54,42),17,white,true);
            gpu_.text(media_.artist.empty()?time_:media_.artist,rect(79,40,widthDip_-20,66),13,muted);
        } else {
            gpu_.text(L"♫",rect(17,0,38,collapsedIslandHeight()),14,white);
            gpu_.text(time_,rect(45,0,92,collapsedIslandHeight()),13,white,true);
            gpu_.text(power_,rect(106,0,150,collapsedIslandHeight()),11,muted);
            if(!inside_ && !cover_) gpu_.text(L"•••",rect(154,0,174,collapsedIslandHeight()),11,white);
        }
        if(inside_ || cover_) {
            const auto button=rect(widthDip_-30,4.f,widthDip_-6,28.f);
            gpu_.rounded(button,8,color(.13f,.16f,.23f,.58f));
            glassControl(gpu_,button,8);
            const float cx=widthDip_-18,cy=(button.top+button.bottom)/2;
            const float corner=cover_?2.5f:5.f,tip=cover_?6.f:1.f;
            gpu_.brush->SetColor(white);
            for(float sign:{-1.f,1.f}) {
                const auto point=D2D1::Point2F(cx+sign*corner,cy-sign*corner);
                gpu_.dc->DrawLine(point,{cx+sign*tip,point.y},gpu_.brush.Get(),1.2f);
                gpu_.dc->DrawLine(point,{point.x,cy-sign*tip},gpu_.brush.Get(),1.2f);
            }
        }
    });
    if((controlsVisible() || (cover_ && !islandMoving_)) && media_.playing) {
        auto dpi=monitor_.dpi;
        for(int i=0;i<3;++i) {
            auto bar=gpu_.layer(px(3,dpi),px(13,dpi),dpi,[&]{
                gpu_.rounded(rect(0,0,3,13),1.5f,color(.56f,.90f,1));
            });
            ComPtr<IDCompositionScaleTransform> height;
            ComPtr<IDCompositionAnimation> pulse;
            check(gpu_.comp->CreateScaleTransform(&height));
            check(gpu_.comp->CreateAnimation(&pulse));
            check(pulse->AddSinusoidal(0,.61f,.32f,1.3f+i*.4f,i*1.6f));
            check(pulse->End(3600,.61f));
            check(height->SetCenterY(float(px(13,dpi))));
            check(height->SetScaleY(pulse.Get()));
            check(bar.visual->SetTransform(height.Get()));
            check(bar.visual->SetOffsetX(float(px(widthDip_-(cover_?31.f:55.f)+6.f*i,dpi))));
            check(bar.visual->SetOffsetY(float(px(cover_?heightDip_-28:37,dpi))));
            check(content_.visual->AddVisual(bar.visual.Get(),TRUE,nullptr));
        }
    }
    if(controlsVisible()) {
        if(!islandControls_.layer.visual) islandControls_.volume=float(std::max(0,media_.volume));
        drawIslandControls();
    } else if(islandControls_.layer.visual) {
        check(root_->RemoveVisual(islandControls_.layer.visual.Get()));
        islandControls_={};
        if(GetCapture()==hwnd_) ReleaseCapture();
    }
    gpu_.commit();
}
void Overlay::drawIslandControls() {
    auto& controls=islandControls_;
    const auto dpi=monitor_.dpi;
    const int width=px(openW,dpi),height=px(controlsHeight,dpi);
    if(!controls.layer.visual) {
        controls.layer=gpu_.surface(width,height);
        check(controls.layer.visual->SetOffsetY(float(px(controlsTop,dpi))));
        attach(controls.layer);
    }
    gpu_.paint(controls.layer,width,height,dpi,[&]{
        const auto white=color(.97f,.98f,1);
        const auto labelInk=media_.session?white:color(.71f,.73f,.78f);
        const wchar_t* symbols[]{L"\uE892",media_.playing?L"\uE769":L"\uE768",L"\uE893"};
        for(size_t i=0;i<buttonCenters.size();++i) {
            const float e=controls.emphasis[i],cx=buttonCenters[i];
            const float radius=buttonRadius+1.5f*std::max(e,0.f)+2.f*std::min(e,0.f);
            const auto button=rect(cx-radius,buttonY-radius,cx+radius,buttonY+radius);
            gpu_.rounded(button,radius,color(1,1,1,.12f+.16f*std::abs(e)));
            gpu_.rounded(button,radius,color(1,1,1,.28f+.24f*std::abs(e)),true);
            gpu_.text(symbols[i],button,i==1?16.f:14.f,labelInk,true,true,true);
        }
        const auto capsule=rect(volumeLeft,volumeTop,volumeRight,volumeBottom);
        const int percent=controls.requested.value_or(media_.volume);
        const auto value=percent<0?std::wstring(L"—"):std::to_wstring(percent)+L"%";
        const auto icon=percent==0?L"\uE74F":L"\uE767";
        glassSlider(gpu_,capsule,controls.volume,controls.dragging,[&](D2D1_COLOR_F text) {
            gpu_.text(icon,rect(volumeLeft+9,volumeTop,volumeLeft+32,volumeBottom),15,text,false,true,true);
            gpu_.text(value,rect(volumeRight-53,volumeTop,volumeRight-10,volumeBottom),12,text,true,true);
        });
    });
}
void Overlay::animateIslandControls() {
    if(controlsVisible()) {
        if(!islandControls_.lastFrame) islandControls_.lastFrame=frameTime();
        PostMessageW(actions_.host,msgRequestFrame,0,0);
    }
}
bool Overlay::islandControlsFrame(double now) {
    if(!island() || !controlsVisible() || !islandControls_.layer.visual) return false;
    auto& c=islandControls_;
    const bool pending=c.requested && !c.dragging;
    const bool expire=pending && now-c.requestedAt>=.35;
    if(expire) c.requested.reset();
    const float step=frameResponse(now,c.lastFrame);
    bool moving=false,dirty=expire;
    auto approach=[&](float& value,float target,float tolerance) {
        if(value==target) return;
        dirty=true;
        if(std::abs(value-target)<=tolerance) value=target;
        else {value=std::lerp(value,target,step);moving=true;}
    };
    for(size_t i=0;i<c.emphasis.size();++i)
        approach(c.emphasis[i],c.pressed==int(i)?-1.f:c.hover==int(i)?1.f:0.f,.015f);
    approach(c.volume,float(std::max(0,c.requested.value_or(media_.volume))),.25f);
    if(dirty) {drawIslandControls();gpu_.commit();}
    c.lastFrame=moving?now:0;
    return moving || (pending && !expire);
}
int Overlay::islandButton(float x,float y) const {
    if(!controlsVisible()) return -1;
    const float dy=y-(controlsTop+buttonY);
    for(size_t i=0;i<buttonCenters.size();++i) {
        const float dx=x-buttonCenters[i];
        if(dx*dx+dy*dy<=buttonRadius*buttonRadius) return int(i);
    }
    return -1;
}
void Overlay::updateIslandVolume(float x) {
    const int percent=int(std::lround(100*std::clamp((x-volumeLeft)/(volumeRight-volumeLeft),0.f,1.f)));
    if(islandControls_.requested==percent) return;
    islandControls_.requested=percent;
    islandControls_.requestedAt=frameTime();
    actions_.setVolume(percent);
    animateIslandControls();
}
int Overlay::glyphAt(float x,float y) const {
    if(y<heightDip_-dockH || y>=heightDip_) return -1;
    const float hit=dockControl(x);
    if(hit>=6 && hit<41) return 0;
    if(hit>=84 && hit<111) return 1;
    if(hit>=155 && hit<184) return 2;
    return -1;
}
void Overlay::glyphFeedback(int hovered,int pressed) {
    if(hovered==hoveredGlyph_ && pressed==pressedGlyph_) return;
    hoveredGlyph_=hovered;pressedGlyph_=pressed;
    for(int i=0;i<3;++i) {
        auto& glyph=glyphs_[i];
        if(!glyph.scale) continue;
        const float target=i==pressed?.86f:i==hovered?1.16f:1.f;
        if(glyph.spring.goal==target) continue;
        gpu_.animate(glyph.scale.Get(),glyph.spring,target);
        check(glyph.light->SetOpacity(i==pressed?.76f:i==hovered?1.f:.91f));
    }
    gpu_.commit();
}
void Overlay::hover(float x,float y) {
    bool changed=false;
    for(auto& tile:tiles_) {
        const auto& b=tile.bounds;
        const float dx=(x-(b.left+b.right)*.5f)/(dockPitch_*1.7f);
        const float dy=(y-(b.top+b.bottom)*.5f)/dockPitch_;
        const float goal=1.f+.28f*std::max(0.f,1.f-dx*dx-dy*dy);
        if(std::abs(tile.spring.goal-goal)<.001f) continue;
        gpu_.animate(tile.scale.Get(),tile.spring,goal);
        changed=true;
    }
    if(changed) gpu_.commit();
}
int Overlay::tileAt(float x,float y) const {
    const float half=dockPitch_*.5f;
    for(size_t i=0;i<tiles_.size();++i) {
        const auto& b=tiles_[i].bounds;
        if(std::abs(x-(b.left+b.right)*.5f)<half && std::abs(y-(b.top+b.bottom)*.5f)<half) return int(i);
    }
    return -1;
}
float Overlay::dockControl(float x) const {
    return (x-widthDip_)/statusScale_+statusWidth;
}
void Overlay::click(float x,float y) {
    if(notifications()) {
        if(y>=107 && y<=149) {
            ShowWindow(hwnd_,SW_HIDE);
            PostMessageW(actions_.host,WM_COMMAND,systemNotifications,0);
        }
    } else if(trayPanel()) {
        if(y>=heightDip_-44) PostMessageW(actions_.host,WM_COMMAND,exitApp,0);
        else if(auto item=trayIndex(x,y)) {
            POINT point{px(x,monitor_.dpi),px(y,monitor_.dpi)};
            ClientToScreen(hwnd_,&point);
            if(overflow_.click(*item,false,point)) ShowWindow(hwnd_,SW_HIDE);
        }
    } else if(island()) {
        if(coverButton(x,y)) {
            KillTimer(hwnd_,6);
            islandPinned_=!cover_;
            expandIsland(!cover_,!cover_);
        } else if(cover_) return;
        else if(controlsVisible() && y>=controlsTop) {
            if(int button=islandButton(x,y);button>=0 && media_.session) actions_.media(playbackCommands[button]);
        } else {
            islandPinned_=!islandPinned_;
            KillTimer(hwnd_,6);
            expandIsland(islandPinned_);
        }
    } else if(y>=heightDip_-dockH && dockControl(x)>=6) {
        float control=dockControl(x);
        auto source=reinterpret_cast<LPARAM>(hwnd_);
        if(control<41) PostMessageW(actions_.host,WM_COMMAND,openTray,source);
        else if(control<84) switchLanguage();
        else if(control<111) PostMessageW(actions_.host,WM_COMMAND,openVolume,source);
        else if(control>=155) PostMessageW(actions_.host,WM_COMMAND,openNotifications,source);
        else if(!temperature_) PostMessageW(actions_.host,WM_COMMAND,openConfig,source);
    } else if(int n=tileAt(x,y);n>=0) {
        if(n==0) {PostMessageW(actions_.host,WM_COMMAND,openLauncher,reinterpret_cast<LPARAM>(hwnd_));return;}
        auto& e=apps_[n-1];
        if (!e.windows.empty()) PostMessageW(actions_.host,msgDockToggle,0,reinterpret_cast<LPARAM>(e.windows.front()));
        else if (auto p=launchPath(e.file)) {
            if(!launch(*p)) return;
            ComPtr<IDCompositionAnimation> bounce;
            check(gpu_.comp->CreateAnimation(&bounce));
            const float baseline=float(px(tiles_[n].bounds.top,monitor_.dpi));
            for(int hop=0;hop<3;++hop) {
                constexpr float duration=.22f;
                float height=float(px(16.f-4.f*hop,monitor_.dpi));
                check(bounce->AddCubic(hop*duration,baseline,-4*height/duration,4*height/(duration*duration),0));
            }
            check(bounce->End(.66,baseline));
            check(tiles_[n].layer.visual->SetOffsetY(bounce.Get()));
            gpu_.commit();
        }
    }
}
void Overlay::showAppMenu(const Entry& app,POINT pt) {
    if(!appMenu_) appMenu_=std::make_unique<AppMenu>(*this);
    auto& menu=*appMenu_;
    menu.dismiss(false);
    menu.app=app;
    menu.owners.clear();
    for(auto window:app.windows) {
        DWORD pid{};
        GetWindowThreadProcessId(window,&pid);
        if(pid) menu.owners.emplace_back(window,pid);
    }

    std::wstring name;
    fs::path registered;
    if(!app.appId.empty()) {
        auto path=std::wstring(appsFolder)+app.appId;
        SHFILEINFOW info{};
        if(pinnedAppId(fs::path(path)).size() &&
           SHGetFileInfoW(path.c_str(),0,&info,sizeof(info),SHGFI_DISPLAYNAME)) {
            registered=path;
            name=info.szDisplayName;
        } else {
            PIDLIST_ABSOLUTE id{};
            if(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&id,0,nullptr))) {
                if(SHGetFileInfoW(reinterpret_cast<LPCWSTR>(id),0,&info,sizeof(info),SHGFI_PIDL|SHGFI_DISPLAYNAME))
                    name=info.szDisplayName;
                CoTaskMemFree(id);
                registered=path;
            }
        }
    }
    if(name.empty() && app.file.is_absolute()) {
        ComPtr<IPropertyStore> details;
        if(SUCCEEDED(SHGetPropertyStoreFromParsingName(app.file.c_str(),nullptr,GPS_DEFAULT,IID_PPV_ARGS(&details)))) {
            PROPVARIANT value{};
            if(SUCCEEDED(details->GetValue(PKEY_FileDescription,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
                name=value.pwszVal;
            PropVariantClear(&value);
        }
        if(name.empty()) name=app.file.stem().wstring();
    }

    menu.pinPath=app.pinned?app.file:registered;
    if(menu.pinPath.empty()) if(auto path=launchPath(app.file)) menu.pinPath=*path;
    menu.labels={name.empty()?app.title:name,
        app.pinned?L"Открепить от панели задач":L"Закрепить на панели задач",
        L"Завершить задачу",L"Закрыть окно"};
    menu.enabled={true,!menu.pinPath.empty(),!menu.owners.empty(),!menu.owners.empty()};
    menu.show(pt);
}
void Overlay::runAppMenuAction(unsigned row) {
    auto& menu=*appMenu_;
    if(!menu.open || !menu.enabled[row]) return;
    menu.dismiss(true);
    if(row==1) {
        actions_.pin(menu.pinPath,!menu.app.pinned);
        return;
    }
    auto sameOwner=[](HWND window,DWORD expected) {
        DWORD current{};
        GetWindowThreadProcessId(window,&current);
        return current==expected;
    };
    if(row==0) {
        for(auto [window,pid]:menu.owners) {
            if(sameOwner(window,pid)) {activate(window);return;}
        }
        if(auto path=launchPath(menu.pinPath.empty()?menu.app.file:menu.pinPath)) {
            launch(*path);
        }
        return;
    }
    if(row==3) {
        for(auto [window,pid]:menu.owners) if(sameOwner(window,pid)) PostMessageW(window,WM_CLOSE,0,0);
        return;
    }

    DWORD shellPid{};
    GetWindowThreadProcessId(GetShellWindow(),&shellPid);
    std::set<DWORD> handled;
    bool failed=false;
    for(auto [window,pid]:menu.owners) {
        if(!sameOwner(window,pid) || !handled.insert(pid).second) continue;
        // A shared host can own windows belonging to different app groups.
        const bool shared=std::any_of(apps_.begin(),apps_.end(),[&](const Entry& entry){
            return std::any_of(entry.windows.begin(),entry.windows.end(),[&](HWND peer){
                return sameOwner(peer,pid) && std::none_of(menu.owners.begin(),menu.owners.end(),
                    [&](const auto& owner){return owner.first==peer && owner.second==pid;});
            });
        });
        if(pid==shellPid || pid==GetCurrentProcessId() || shared) {failed=true;continue;}
        Handle process(OpenProcess(PROCESS_TERMINATE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        if(!process.value || GetProcessId(process.value)!=pid || !sameOwner(window,pid) ||
           !TerminateProcess(process.value,1)) failed=true;
    }
    if(failed) MessageBoxW(hwnd_,L"Не удалось завершить один или несколько процессов приложения.",
                            L"Завершить задачу",MB_OK|MB_ICONINFORMATION);
}
void Overlay::menu(POINT pt) {
    POINT local=pt; ScreenToClient(hwnd_,&local);
    int idx=isDock()?tileAt(local.x*96.f/monitor_.dpi,local.y*96.f/monitor_.dpi-heightDip_*dockOffset_)-1:-1;
    if(idx>=0) {
        showAppMenu(apps_[idx],pt);
        return;
    }
    HMENU menu=CreatePopupMenu(); if (!menu) return;
    struct MenuCleanup {HMENU h; ~MenuCleanup(){DestroyMenu(h);}} cleanup{menu};
    if(isDock()) {
        AppendMenuW(menu,MF_STRING|(dockAutoHide_?MF_CHECKED:MF_UNCHECKED),toggleDockAutoHide,L"Автоскрытие Dock");
        AppendMenuW(menu,MF_STRING|(startup::enabled()?MF_CHECKED:MF_UNCHECKED),toggleStartup,L"Автозапуск с Windows");
    }
    AppendMenuW(menu,MF_STRING,openConfig,L"Открыть папку настроек");
    AppendMenuW(menu,MF_STRING,reloadConfig,L"Перечитать настройки");
    AppendMenuW(menu,MF_STRING,exitApp,L"Выход");
    const auto previous=GetForegroundWindow();
    SetForegroundWindow(actions_.host);
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,actions_.host,nullptr);
    if(GetForegroundWindow()==actions_.host && IsWindowVisible(previous)) SetForegroundWindow(previous);
    if(cmd==toggleStartup) startup::toggle(hwnd_);
    else if(cmd) PostMessageW(actions_.host,WM_COMMAND,cmd,0);
}
LRESULT CALLBACK Overlay::proc(HWND h,UINT m,WPARAM w,LPARAM l) {
    auto self=reinterpret_cast<Overlay*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (m==WM_NCCREATE) {
        self=static_cast<Overlay*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->hwnd_=h; SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (self) try {return self->message(m,w,l);}
    catch (...) {PostMessageW(self->actions_.host,msgFailure,0,0);return 0;}
    return DefWindowProcW(h,m,w,l);
}
LRESULT Overlay::message(UINT msg,WPARAM w,LPARAM l) {
    float x=GET_X_LPARAM(l)*96.f/monitor_.dpi,y=GET_Y_LPARAM(l)*96.f/monitor_.dpi;
    if(isDock()) y-=heightDip_*dockOffset_;
    switch(msg) {
    case WM_NCHITTEST:
        if(closing_ || (island() && islandPassThrough_)) return HTTRANSPARENT;
        if(dockViewport_ && dockOffset_>0) {
            POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            ScreenToClient(hwnd_,&point);
            if(point.y<px(heightDip_*dockOffset_,monitor_.dpi)) return HTTRANSPARENT;
            return glassHitTest(hwnd_,MAKELPARAM(GET_X_LPARAM(l),GET_Y_LPARAM(l)-px(heightDip_*dockOffset_,monitor_.dpi)),glassRadius());
        }
        return glassHitTest(hwnd_,l,glassRadius());
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_ERASEBKGND:return 1;
    case WM_DPICHANGED:PostMessageW(actions_.host,msgDisplays,0,0);return 0;
    case WM_SIZE:if(widthDip_>0) region();return 0;
    case WM_MOUSEMOVE: {
        if(island() && islandPassThrough_) return 0;
        if(islandControls_.dragging) {updateIslandVolume(x);return 0;}
        if(dragging_) {moveSlider(x);return 0;}
        if(!inside_) {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};
            TrackMouseEvent(&track);inside_=true;
            if(island()) {KillTimer(hwnd_,6);islandContent();}
        }
        if(isDock()) {
            const int glyph=glyphAt(x,y);
            gpu_.batch([&]{
                glyphFeedback(glyph,(w&MK_LBUTTON)?pressedGlyph_:-1);
                hover(x,y);
            });
        } else if(island()) {
            const bool delay=!avoidTabs_ && !islandOpen_ && !coverButton(x,y);
            if(delay && !hoverPending_) hoverPending_=SetTimer(hwnd_,7,180,nullptr)!=0;
            else if(!delay && hoverPending_) {KillTimer(hwnd_,7);hoverPending_=false;}
            if(controlsVisible()) {
                const auto button=islandButton(x,y);
                if(islandControls_.hover!=button) {islandControls_.hover=button;animateIslandControls();}
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if(island() && islandPassThrough_) return 0;
        inside_=false;
        if(isDock()) {
            glyphFeedback(-1,-1);
            hover(-10000,-10000);
        }
        if(island()) {
            KillTimer(hwnd_,7);hoverPending_=false;
            if(!cover_) islandContent();
            islandControls_.hover=-1;
            animateIslandControls();
            if(!islandPinned_ && !islandControls_.dragging && islandControls_.pressed<0) SetTimer(hwnd_,6,350,nullptr);
        }
        return 0;
    case WM_TIMER:
        if(w==3 && isDock()) {KillTimer(hwnd_,3);dockStatus();}
        if(w==5 && volume() && IsWindowVisible(hwnd_) && !closing_) fadePopup(true);
        if(w==10 && popup()) {
            KillTimer(hwnd_,10);
            if(closing_) {
                ShowWindow(hwnd_,SW_HIDE);
                if(volume()) mixer_.clear();
                closing_=false;
            }
        }
        if(w==7 && island()) {
            KillTimer(hwnd_,7);hoverPending_=false;
            if(!avoidTabs_ && inside_ && !islandOpen_) expandIsland(true);
        }
        if(w==6 && island()) {
            KillTimer(hwnd_,6);
            if(!islandPinned_ && !islandControls_.dragging && islandControls_.pressed<0) expandIsland(false);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if(isDock()) {
            const int glyph=glyphAt(x,y);
            glyphFeedback(glyph,glyph);
        }
        if(appMenu_ && appMenu_->open) appMenu_->dismiss(true);
        if(island() && controlsVisible()) {
            auto& c=islandControls_;
            const float sliderY=y-controlsTop;
            if(x>=volumeLeft && x<=volumeRight && sliderY>=volumeTop && sliderY<=volumeBottom) {
                KillTimer(hwnd_,6);
                c.dragging=true;
                SetCapture(hwnd_);
                updateIslandVolume(x);
            } else if(const int button=islandButton(x,y);button>=0 && media_.session) {
                KillTimer(hwnd_,6);
                c.pressed=button;
                SetCapture(hwnd_);
                animateIslandControls();
            }
            return 0;
        }
        if(volume()) {
            if(x<18 || x>widthDip_-18) return 0;
            slider_=-2;
            if(y>=95 && y<=132) ShellExecuteW(nullptr,L"open",L"ms-settings:sound",nullptr,nullptr,SW_SHOW);
            for(int row=-1;row<int(mixerStart_+std::min<size_t>(4,mixer_.size()-mixerStart_));++row) {
                if(row>=0 && size_t(row)<mixerStart_) continue;
                const auto bounds=mixerSlider(row);
                if(y>=bounds.top && y<=bounds.bottom) {slider_=row;break;}
            }
            if(slider_==-2) return 0;
            dragging_=true;SetCapture(hwnd_);KillTimer(hwnd_,5);moveSlider(x);card();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if(volume() && dragging_) {
            dragging_=false;
            if(IsWindowVisible(hwnd_)) {card();SetTimer(hwnd_,5,8000,nullptr);}
            PostMessageW(actions_.host,msgRequestFrame,0,0);
        }
        if(island() && (islandControls_.dragging || islandControls_.pressed>=0)) {
            islandControls_.dragging=false;islandControls_.pressed=-1;
            if(!inside_ && !islandPinned_) SetTimer(hwnd_,6,350,nullptr);
            drawIslandControls();gpu_.commit();
            animateIslandControls();
        }
        return 0;
    case WM_LBUTTONUP:
        if(isDock()) glyphFeedback(glyphAt(x,y),-1);
        if(islandControls_.dragging || islandControls_.pressed>=0) {
            if(islandControls_.dragging) updateIslandVolume(x);
            else if(islandButton(x,y)==islandControls_.pressed && media_.session)
                actions_.media(playbackCommands[islandControls_.pressed]);
            ReleaseCapture();
        } else if(volume() && dragging_) {
            moveSlider(x);ReleaseCapture();
        } else if(!volume()) click(x,y);
        return 0;
    case WM_RBUTTONUP:{
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd_,&pt);
        if(trayPanel()) {
            if(auto item=trayIndex(x,y);item && overflow_.click(*item,true,pt)) ShowWindow(hwnd_,SW_HIDE);
        } else menu(pt);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if(trayPanel() && overflow_.rows().size()>10) {
            if(GET_WHEEL_DELTA_WPARAM(w)>0) {if(trayPage_) --trayPage_;}
            else trayPage_=std::min(trayPage_+1,(overflow_.rows().size()-1)/10);
            card();
        } else if(volume() && !dragging_ && mixer_.size()>4) {
            if(GET_WHEEL_DELTA_WPARAM(w)>0) {if(mixerStart_) --mixerStart_;}
            else mixerStart_=std::min(mixerStart_+1,mixer_.size()-4);
            card();
        }
        return 0;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(w);
        struct Finish {HDROP h; ~Finish(){DragFinish(h);}} finish{drop};
        auto n=DragQueryFileW(drop,0xffffffff,nullptr,0);
        for (UINT i=0;i<n;++i) {
            wchar_t path[32768]{}; DragQueryFileW(drop,i,path,ARRAYSIZE(path));
            if (auto file=launchPath(path)) actions_.pin(*file,true);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd_,msg,w,l);
}
