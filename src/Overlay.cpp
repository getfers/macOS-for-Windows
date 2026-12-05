#include "Overlay.h"
#include "Config.h"
namespace {
constexpr float pitch=58, pad=9, compactW=218, compactH=38, openW=338, openH=128;
auto color(float r,float g,float b,float a=1){return D2D1::ColorF(r,g,b,a);}
auto rect(float l,float t,float r,float b){return D2D1::RectF(l,t,r,b);}
void activate(HWND window) {
    if (!IsWindow(window)) return;
    if (IsIconic(window)) ShowWindowAsync(window,SW_RESTORE);
    SetForegroundWindow(window);
}
void acrylic(HWND h) {
    // Accent acrylic supplies the desktop backdrop on systems that enable transparency.
    struct Accent {int state,flags; DWORD tint; int animation;} accent{4,0,0x90413731,0};
    struct Data {int attribute;void* value;SIZE_T size;} data{19,&accent,sizeof(accent)};
    using SetAccent=BOOL(WINAPI*)(HWND,Data*);
    auto fn=reinterpret_cast<SetAccent>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
    if (fn) fn(h,&data);
    DWM_WINDOW_CORNER_PREFERENCE corner=DWMWCP_ROUND;
    DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
}
}
Overlay::Overlay(Renderer& gpu,Monitor m,bool island,Actions actions)
    : gpu_(gpu),actions_(std::move(actions)),monitor_(std::move(m)),island_(island) {
    static const ATOM atom=[]{
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr);
        c.lpszClassName=L"macOS-for-Windows.Overlay"; c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        return RegisterClassW(&c);
    }();
    require(atom!=0);
    hwnd_=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
                MAKEINTATOM(atom),island ? L"Dynamic Island" : L"Dock",WS_POPUP,0,0,1,1,nullptr,nullptr,
                GetModuleHandleW(nullptr),this);
    require(hwnd_!=nullptr);
    try {
        check(gpu_.comp->CreateTargetForHwnd(hwnd_,TRUE,&target_));
        check(gpu_.comp->CreateVisual(&root_));
        check(target_->SetRoot(root_.Get()));
        if (island_) {
            widthDip_=openW; heightDip_=openH; position();
            region(false);
            background_=gpu_.layer(px(openW,monitor_.dpi),px(openH,monitor_.dpi),monitor_.dpi,[&]{
                gpu_.rounded(rect(.5f,.5f,openW-.5f,openH-.5f),24,color(.025f,.025f,.03f));
                gpu_.rounded(rect(1,1,openW-1,openH-1),24,color(.14f,.14f,.16f),true);
            });
            check(gpu_.comp->CreateScaleTransform(&capsule_));
            check(capsule_->SetCenterX(px(openW,monitor_.dpi)/2.f));
            width_.start=width_.goal=compactW/openW;
            height_.start=height_.goal=compactH/openH;
            check(capsule_->SetScaleX(width_.goal)); check(capsule_->SetScaleY(height_.goal));
            check(background_.visual->SetTransform(capsule_.Get()));
            attach(background_); clock();
        } else {
            DragAcceptFiles(hwnd_,TRUE);
            acrylic(hwnd_);
            dock();
        }
    } catch (...) {DestroyWindow(hwnd_); hwnd_=nullptr; throw;}
}
Overlay::~Overlay() {
    target_.Reset();
    if (hwnd_) DestroyWindow(hwnd_);
}
void Overlay::attach(Layer& l) { check(root_->AddVisual(l.visual.Get(),TRUE,nullptr)); }
void Overlay::position() {
    int w=px(widthDip_,monitor_.dpi),h=px(heightDip_,monitor_.dpi);
    auto b=monitor_.bounds;
    int x=b.left+(b.right-b.left-w)/2;
    int y=island_ ? b.top+px(8,monitor_.dpi) : b.bottom-px(8,monitor_.dpi)-h;
    require(SetWindowPos(hwnd_,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_NOOWNERZORDER));
}
void Overlay::region(bool full) {
    UINT d=monitor_.dpi;
    int w=px(widthDip_,d),h=px(heightDip_,d),left=0;
    if (island_ && !full) { w=px(compactW,d); h=px(compactH,d); left=(px(openW,d)-w)/2; }
    // The animation may overshoot. The expanded island supplies its own rounded alpha.
    HRGN r=island_ && full ? CreateRectRgn(0,0,w,h) :
        CreateRoundRectRgn(left,0,left+w+1,h+1,px(island_?22.f:34.f,d),px(island_?22.f:34.f,d));
    if (r && !SetWindowRgn(hwnd_,r,TRUE)) DeleteObject(r);
}
void Overlay::dock() {
    auto dpi=monitor_.dpi;
    int available=monitor_.bounds.right-monitor_.bounds.left-px(12,dpi);
    size_t cap=std::max(1,int((available*96.f/dpi-2*pad)/pitch));
    size_t count=std::min(cap,apps_.size());
    first_=std::min(first_,apps_.size()-count);
    widthDip_=2*pad+pitch*float(std::max<size_t>(1,count)); heightDip_=72;
    position(); region(true);
    check(root_->RemoveAllVisuals()); tiles_.clear();
    background_=gpu_.layer(px(widthDip_,dpi),px(heightDip_,dpi),dpi,[&]{
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),17,color(.12f,.14f,.17f,.54f));
        gpu_.rounded(rect(1,1,widthDip_-1,heightDip_-1),17,color(1,1,1,.36f),true);
        if (!count) gpu_.text(L"+",rect(widthDip_/2-6,10,widthDip_,62),24,color(1,1,1,.8f));
        for (size_t n=0;n<count;++n) if (!apps_[first_+n].windows.empty()) {
            float x=pad+pitch*(float(n)+.5f);
            gpu_.rounded(rect(x-2,63,x+2,67),2,color(.98f,.98f,1,.94f));
        }
    });
    attach(background_);
    for (size_t i=0;i<count;++i) {
        Tile t;
        constexpr float side=38;
        t.layer=gpu_.layer(px(side,dpi),px(side,dpi),dpi,[&]{gpu_.icon(apps_[first_+i],rect(0,0,side,side));});
        check(t.layer.visual->SetOffsetX(float(px(pad+pitch*(float(i)+.5f)-side/2,dpi))));
        check(t.layer.visual->SetOffsetY(float(px(20,dpi))));
        check(gpu_.comp->CreateScaleTransform(&t.scale));
        check(t.scale->SetCenterX(px(side,dpi)/2.f)); check(t.scale->SetCenterY(float(px(side,dpi))));
        check(t.layer.visual->SetTransform(t.scale.Get())); attach(t.layer);
        tiles_.push_back(std::move(t));
    }
    gpu_.commit();
}
void Overlay::updateApps(const std::vector<Entry>& apps) {
    if (island_) return;
    bool same=apps.size()==apps_.size() && std::equal(apps.begin(),apps.end(),apps_.begin(),[](auto& a,auto& b){
        return a.file==b.file && a.windows==b.windows && a.pinned==b.pinned;
    });
    apps_=apps;
    if (!same) dock();
}
void Overlay::visibility(HWND fg) {
    bool hide=coversMonitor(fg,monitor_);
    if (hide && inside_) {
        inside_=held_=false;
        if (island_) expand(false); else hover(-10000);
    }
    if ((IsWindowVisible(hwnd_)!=FALSE)==hide) ShowWindow(hwnd_,hide?SW_HIDE:SW_SHOWNOACTIVATE);
}
void Overlay::clock() {
    if (!island_) return;
    SYSTEMTIME t{}; GetLocalTime(&t);
    wchar_t time[10]{};
    swprintf_s(time,L"%02d:%02d",t.wHour,t.wMinute); time_=time;
    SYSTEM_POWER_STATUS p{};
    battery_=(GetSystemPowerStatus(&p) && p.BatteryFlag!=128 && p.BatteryLifePercent<=100) ? p.BatteryLifePercent : -1;
    islandContent();
}
void Overlay::updateMedia(const NowPlaying& m) {
    if (!island_) return;
    if (media_.art != m.art) {
        art_.Reset();
        if (m.art) try {art_=gpu_.artwork(*m.art);} catch (const std::system_error&) {}
    }
    media_=m; islandContent();
}
void Overlay::islandContent() {
    if (content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
    auto white=color(.97f,.97f,.99f),muted=color(.65f,.67f,.71f);
    content_=gpu_.layer(px(openW,monitor_.dpi),px(openH,monitor_.dpi),monitor_.dpi,[&]{
        if (!expanded_) {
            float l=(openW-compactW)/2;
            if (art_) gpu_.dc->DrawBitmap(art_.Get(),rect(l+12,8,l+34,30));
            else gpu_.text(media_.session?L"♫":L"•",rect(l+13,3,l+34,34),16,muted);
            gpu_.text(time_,rect(l+43,2,l+105,36),17,white,true);
            gpu_.text(battery_>=0 ? std::to_wstring(battery_)+L"%" : L"AC",rect(l+113,2,l+169,36),13,muted);
            for (int i=0;i<3;++i) {
                float x=l+178+5.f*i, y=media_.playing?float(4+(i==1?4:0)):2.f;
                gpu_.rounded(rect(x,19-y,x+3,19+y),1.5f,media_.playing?color(.38f,.94f,.65f):muted);
            }
        } else {
            if (art_) gpu_.dc->DrawBitmap(art_.Get(),rect(18,16,66,64));
            else {gpu_.rounded(rect(18,16,66,64),10,color(.16f,.16f,.19f));gpu_.text(L"♫",rect(33,16,64,64),21,white);}
            gpu_.text(media_.title.empty()?L"No media playing":media_.title,rect(79,13,321,42),17,white,true);
            gpu_.text(media_.artist.empty()?time_:media_.artist,rect(79,40,321,66),13,muted);
            const wchar_t* labels[]={L"◀◀",media_.playing?L"Ⅱ":L"▶",L"▶▶",L"−",L"+"};
            const float xs[]={17,62,107,194,279};
            for (int i=0;i<5;++i) {
                gpu_.rounded(rect(xs[i],79,xs[i]+40,112),10,color(.13f,.13f,.15f));
                gpu_.text(labels[i],rect(xs[i]+(i==0||i==2?7:13),79,xs[i]+40,112),i==0||i==2?12.f:17.f,
                          i<3&&!media_.session?muted:white);
            }
            gpu_.text(media_.volume<0?L"—":std::to_wstring(media_.volume)+L"%",rect(239,79,279,112),12,muted);
        }
    });
    attach(content_); gpu_.commit();
}
void Overlay::expand(bool open) {
    if (expanded_==open) return;
    expanded_=open; KillTimer(hwnd_,2); region(true);
    gpu_.animate(capsule_.Get(),width_,open?1.f:compactW/openW,Renderer::horizontal);
    gpu_.animate(capsule_.Get(),height_,open?1.f:compactH/openH,Renderer::vertical);
    if (open) actions_.media(MediaCommand::volume);
    else SetTimer(hwnd_,2,410,nullptr);
    islandContent();
}
void Overlay::hover(float x) {
    for (size_t i=0;i<tiles_.size();++i) {
        float dx=(x-pad-pitch*(float(i)+.5f))/41.f;
        gpu_.animate(tiles_[i].scale.Get(),tiles_[i].spring,1.f+.42f*std::exp(-.5f*dx*dx));
    }
    gpu_.commit();
}
int Overlay::index(float x) const {
    int n=int(std::floor((x-pad)/pitch));
    return n>=0 && n<int(tiles_.size()) ? int(first_)+n : -1;
}
void Overlay::scroll(int delta) {
    if (apps_.size()<=tiles_.size()) return;
    size_t next=static_cast<size_t>(std::clamp(static_cast<int>(first_)+delta,0,int(apps_.size()-tiles_.size())));
    if (first_!=next) {first_=next;dock();}
}
void Overlay::click(float x,float y) {
    if (island_) {
        if (expanded_ && y>=79 && y<=112) {
            const float left[]={17,62,107,194,279};
            constexpr MediaCommand cmds[]={MediaCommand::previous,MediaCommand::toggle,MediaCommand::next,MediaCommand::quieter,MediaCommand::louder};
            for (int i=0;i<5;++i) if (x>=left[i] && x<=left[i]+40) actions_.media(cmds[i]);
        } else {held_=!held_;expand(held_ || !expanded_);}
    } else if (int i=index(x);i>=0) {
        auto& e=apps_[i];
        if (!e.windows.empty()) activate(e.windows.front());
        else if (auto p=launchPath(e.file)) ShellExecuteW(nullptr,L"open",p->c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
}
void Overlay::menu(POINT pt) {
    POINT local=pt; ScreenToClient(hwnd_,&local);
    int idx=island_?-1:index(local.x*96.f/monitor_.dpi);
    HMENU menu=CreatePopupMenu(); if (!menu) return;
    struct MenuCleanup {HMENU h; ~MenuCleanup(){DestroyMenu(h);}} cleanup{menu};
    std::optional<Entry> selected;
    if (idx>=0) {
        selected=apps_[idx];
        auto& e=*selected; AppendMenuW(menu,MF_STRING|MF_DISABLED,0,e.title.c_str());
        if (!e.file.empty()) AppendMenuW(menu,MF_STRING,1,e.pinned?L"Unpin":L"Pin to Dock");
        for (size_t i=0;i<e.windows.size();++i) {
            wchar_t name[256]{}; GetWindowTextW(e.windows[i],name,256);
            AppendMenuW(menu,MF_STRING,1000+i,name);
        }
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    }
    if (!island_ && apps_.size()>tiles_.size()) {
        AppendMenuW(menu,MF_STRING,2,L"Previous apps"); AppendMenuW(menu,MF_STRING,3,L"Next apps");
    }
    AppendMenuW(menu,MF_STRING,openConfig,L"Open configuration folder");
    AppendMenuW(menu,MF_STRING,reloadConfig,L"Reload configuration");
    AppendMenuW(menu,MF_STRING,exitApp,L"Exit");
    SetForegroundWindow(actions_.host);
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,actions_.host,nullptr);
    if (cmd==1 && selected) actions_.pin(selected->file,!selected->pinned);
    else if (cmd==2 || cmd==3) scroll(cmd==2?-1:1);
    else if (cmd>=1000 && selected && size_t(cmd-1000)<selected->windows.size()) activate(selected->windows[cmd-1000]);
    else if (cmd) PostMessageW(actions_.host,WM_COMMAND,cmd,0);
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
    switch(msg) {
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_ERASEBKGND:return 1;
    case WM_DPICHANGED:PostMessageW(actions_.host,msgDisplays,0,0);return 0;
    case WM_MOUSEMOVE:
        if (!inside_) {TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};TrackMouseEvent(&track);inside_=true;
                       if (island_) expand(true);}
        if (!island_) hover(x);return 0;
    case WM_MOUSELEAVE:inside_=false;if (island_) {if (!held_) expand(false);} else hover(-10000);return 0;
    case WM_TIMER:if(w==2) {KillTimer(hwnd_,2);region(expanded_);}return 0;
    case WM_LBUTTONUP:click(x,y);return 0;
    case WM_RBUTTONUP:{POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd_,&pt);menu(pt);return 0;}
    case WM_MOUSEWHEEL:if(!island_) scroll(GET_WHEEL_DELTA_WPARAM(w)>0?-1:1);return 0;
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
