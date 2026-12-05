#include "Overlay.h"
#include "Config.h"
#include <wininet.h>
#include <pdh.h>
namespace {
constexpr float pitch=58, pad=9, compactW=218, compactH=38, openW=338, openH=128;
auto color(float r,float g,float b,float a=1){return D2D1::ColorF(r,g,b,a);}
auto rect(float l,float t,float r,float b){return D2D1::RectF(l,t,r,b);}
void activate(HWND window) {
    if (!IsWindow(window)) return;
    if (IsIconic(window)) ShowWindowAsync(window,SW_RESTORE);
    SetForegroundWindow(window);
}
}
void applyAcrylic(HWND h) {
    // Accent acrylic supplies the desktop backdrop on systems that enable transparency.
    struct Accent {int state,flags; DWORD tint; int animation;} accent{4,0,0x90413731,0};
    struct Data {int attribute;void* value;SIZE_T size;} data{19,&accent,sizeof(accent)};
    using SetAccent=BOOL(WINAPI*)(HWND,Data*);
    auto fn=reinterpret_cast<SetAccent>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
    if (fn) fn(h,&data);
    DWM_WINDOW_CORNER_PREFERENCE corner=DWMWCP_ROUND;
    DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
}
Overlay::Overlay(Renderer& gpu,Monitor m,OverlayKind kind,Actions actions,std::optional<POINT> saved)
    : gpu_(gpu),actions_(std::move(actions)),monitor_(std::move(m)),kind_(kind) {
    static const ATOM atom=[]{
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr);
        c.lpszClassName=L"macOS-for-Windows.Overlay"; c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        return RegisterClassW(&c);
    }();
    require(atom!=0);
    auto title=bar()?L"Menu Bar":island()?L"Dynamic Island":widget()?L"Desktop Widget":volume()?L"Volume":L"Dock";
    hwnd_=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|(widget()?0:WS_EX_TOPMOST),
                MAKEINTATOM(atom),title,WS_POPUP,0,0,1,1,nullptr,nullptr,
                GetModuleHandleW(nullptr),this);
    require(hwnd_!=nullptr);
    try {
        check(gpu_.comp->CreateTargetForHwnd(hwnd_,TRUE,&target_));
        check(gpu_.comp->CreateVisual(&root_));
        check(target_->SetRoot(root_.Get()));
        applyAcrylic(hwnd_);
        if(widget() || volume()) {
            widthDip_=volume()?252.f:204.f;
            heightDip_=volume()?68.f:104.f;
            widgetKey_=positionKey(monitor_,kind_);
            widgetPos_=saved.value_or(POINT{24,60+(static_cast<int>(kind_)-static_cast<int>(OverlayKind::calendar))*116});
            position();region(true);if(widget()) clock();else card();
        } else if (bar()) {
            widthDip_=(monitor_.bounds.right-monitor_.bounds.left)*96.f/monitor_.dpi-16;
            heightDip_=38;
            position(); region(true); clock();
        } else if (island()) {
            widthDip_=openW; heightDip_=openH; position();
            region(false);
            background_=gpu_.layer(px(openW,monitor_.dpi),px(openH,monitor_.dpi),monitor_.dpi,[&]{
                gpu_.rounded(rect(.5f,.5f,openW-.5f,openH-.5f),24,color(.025f,.025f,.03f,.77f));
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
            dock();
        }
    } catch (...) {DestroyWindow(hwnd_); hwnd_=nullptr; throw;}
}
Overlay::~Overlay() {
    if(diskQuery_) PdhCloseQuery(diskQuery_);
    target_.Reset();
    if (hwnd_) DestroyWindow(hwnd_);
}
void Overlay::attach(Layer& l) { check(root_->AddVisual(l.visual.Get(),TRUE,nullptr)); }
void Overlay::position() {
    int w=px(widthDip_,monitor_.dpi),h=px(heightDip_,monitor_.dpi);
    auto b=monitor_.bounds;
    int x=b.left+(b.right-b.left-w)/2;
    int y=kind_!=OverlayKind::dock ? b.top+px(8,monitor_.dpi) : b.bottom-px(8,monitor_.dpi)-h;
    if(widget()) {
        x=b.left+std::clamp(px(float(widgetPos_.x),monitor_.dpi),0,std::max(0,int(b.right-b.left-w)));
        y=b.top+std::clamp(px(float(widgetPos_.y),monitor_.dpi),px(48,monitor_.dpi),std::max(px(48,monitor_.dpi),int(b.bottom-b.top-h)));
    }
    if(volume()) {x=b.right-w-px(24,monitor_.dpi);y=b.top+px(53,monitor_.dpi);}
    require(SetWindowPos(hwnd_,widget()?nullptr:HWND_TOPMOST,x,y,w,h,
                         SWP_NOACTIVATE|SWP_NOOWNERZORDER|(widget()?SWP_NOZORDER:0)));
}
void Overlay::region(bool full) {
    UINT d=monitor_.dpi;
    int w=px(widthDip_,d),h=px(heightDip_,d),left=0;
    if (island() && !full) { w=px(compactW,d); h=px(compactH,d); left=(px(openW,d)-w)/2; }
    const auto rounding=px(island() ? (full?46.f:22.f) : 34.f,d);
    HRGN r=CreateRoundRectRgn(left,0,left+w+1,h+1,rounding,rounding);
    if (r && !SetWindowRgn(hwnd_,r,TRUE)) DeleteObject(r);
}
void Overlay::dock() {
    auto dpi=monitor_.dpi;
    int available=monitor_.bounds.right-monitor_.bounds.left-px(12,dpi);
    size_t cap=std::max(1,int((available*96.f/dpi-2*pad)/pitch));
    size_t count=std::min(cap>1?cap-1:0,apps_.size());
    first_=std::min(first_,apps_.size()-count);
    widthDip_=2*pad+pitch*float(1+count); heightDip_=72;
    position(); region(true);
    check(root_->RemoveAllVisuals()); tiles_.clear();
    background_=gpu_.layer(px(widthDip_,dpi),px(heightDip_,dpi),dpi,[&]{
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),17,color(.12f,.14f,.17f,.54f));
        gpu_.rounded(rect(1,1,widthDip_-1,heightDip_-1),17,color(1,1,1,.22f),true);
        for (size_t n=0;n<count;++n) if (!apps_[first_+n].windows.empty()) {
            float x=pad+pitch*(float(n)+1.5f);
            gpu_.rounded(rect(x-2,63,x+2,67),2,color(.98f,.98f,1,.94f));
        }
    });
    attach(background_);
    for (size_t i=0;i<=count;++i) {
        Tile t;
        constexpr float side=38;
        t.layer=gpu_.layer(px(side,dpi),px(side,dpi),dpi,[&]{
            if (i) gpu_.icon(apps_[first_+i-1],rect(0,0,side,side));
            else {
                gpu_.rounded(rect(0,0,side,side),11,color(.21f,.31f,.42f));
                for(int y=0;y<2;++y) for(int x=0;x<2;++x)
                    gpu_.rounded(rect(10+11.f*x,10+11.f*y,17+11.f*x,17+11.f*y),2,color(.81f,.94f,1));
            }
        });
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
    if (kind_!=OverlayKind::dock) return;
    bool same=apps.size()==apps_.size() && std::equal(apps.begin(),apps.end(),apps_.begin(),[](auto& a,auto& b){
        return a.file==b.file && a.windows==b.windows && a.pinned==b.pinned;
    });
    apps_=apps;
    if (!same) dock();
}
void Overlay::visibility(HWND fg) {
    if(volume()) return;
    if(widget()) {
        if(!IsWindowVisible(hwnd_)) ShowWindow(hwnd_,SW_SHOWNOACTIVATE);
        desktopOrder();
        if(kind_==OverlayKind::system) {
            wchar_t name[32]{};GetClassNameW(fg,name,ARRAYSIZE(name));
            bool desktop=!fg || fg==GetShellWindow() || !wcscmp(name,L"WorkerW") || !wcscmp(name,L"Progman");
            if(desktop) SetTimer(hwnd_,4,2000,nullptr);
            else {
                KillTimer(hwnd_,4);
                diskPrimed_=false;
            }
        }
        return;
    }
    if (bar() && fg!=foreground_ && fg && GetAncestor(fg,GA_ROOT)!=hwnd_) {
        foreground_=fg;
        barContent();
    }
    bool hide=coversMonitor(fg,monitor_);
    if (hide && (inside_ || held_)) {
        inside_=held_=false;
        if (island()) expand(false); else hover(-10000);
    }
    if ((IsWindowVisible(hwnd_)!=FALSE)==hide) ShowWindow(hwnd_,hide?SW_HIDE:SW_SHOWNOACTIVATE);
}
std::wstring Overlay::positionKey(const Monitor& monitor,OverlayKind kind) {
    const wchar_t* name=kind==OverlayKind::calendar?L"calendar":kind==OverlayKind::system?L"system":L"media";
    return monitor.device+L":"+name;
}
void Overlay::desktopOrder() {
    HWND previous{};
    for(auto window=GetTopWindow(nullptr);window;window=GetWindow(window,GW_HWNDNEXT)) {
        if(window==hwnd_ || (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST)) continue;
        if(window==GetShellWindow() || FindWindowExW(window,nullptr,L"SHELLDLL_DefView",nullptr)) {
            SetWindowPos(hwnd_,previous?previous:HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            return;
        }
        if(IsWindowVisible(window)) previous=window;
    }
}
void Overlay::showVolume() {
    if(IsWindowVisible(hwnd_)) {ShowWindow(hwnd_,SW_HIDE);return;}
    actions_.media(MediaCommand::volume);
    SetWindowPos(hwnd_,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    SetTimer(hwnd_,5,8000,nullptr);
}
float Overlay::diskUsage() {
    if(!diskQuery_) {
        if(PdhOpenQueryW(nullptr,0,&diskQuery_)!=ERROR_SUCCESS) return -1;
        if(PdhAddEnglishCounterW(diskQuery_,L"\\PhysicalDisk(_Total)\\% Idle Time",0,&diskCounter_)!=ERROR_SUCCESS) {
            PdhCloseQuery(diskQuery_);diskQuery_=nullptr;return -1;
        }
    }
    if(PdhCollectQueryData(diskQuery_)!=ERROR_SUCCESS) return -1;
    if(!diskPrimed_) {diskPrimed_=true;return -1;}
    PDH_FMT_COUNTERVALUE value{};
    if(PdhGetFormattedCounterValue(diskCounter_,PDH_FMT_DOUBLE,nullptr,&value)!=ERROR_SUCCESS) return -1;
    return static_cast<float>(std::clamp(1-value.doubleValue/100,0.,1.));
}
void Overlay::card() {
    if(content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
    content_=gpu_.layer(px(widthDip_,monitor_.dpi),px(heightDip_,monitor_.dpi),monitor_.dpi,[&]{
        auto ink=color(.94f,.97f,1),accent=color(.46f,.83f,.95f);
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),17,color(.08f,.13f,.19f,.60f));
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),17,color(1,1,1,.22f),true);
        if(volume()) {
            gpu_.text(media_.volume<0?L"Volume":L"Volume   "+std::to_wstring(media_.volume)+L"%",rect(18,9,230,30),15,ink);
            gpu_.rounded(rect(18,44,234,50),3,color(.7f,.8f,.9f,.28f));
            float thumb=18+216*std::clamp(media_.volume,0,100)/100.f;
            gpu_.rounded(rect(thumb-5,42,thumb+5,52),5,accent);
        } else if(kind_==OverlayKind::calendar) {
            SYSTEMTIME t{};GetLocalTime(&t);
            wchar_t date[80]{};GetDateFormatEx(L"ru-RU",0,&t,L"dddd, d MMMM",date,ARRAYSIZE(date),nullptr);
            gpu_.text(time_,rect(17,9,186,63),42,ink,true);
            gpu_.text(date,rect(19,63,193,91),14,accent);
        } else if(kind_==OverlayKind::music) {
            gpu_.text(media_.title.empty()?L"No media playing":media_.title,rect(77,13,194,41),14,ink,true);
            gpu_.text(media_.artist,rect(77,43,194,62),12,ink);
            if(art_) gpu_.dc->DrawBitmap(art_.Get(),rect(14,17,66,69));
            else gpu_.text(L"♫",rect(26,15,68,69),29,accent);
            gpu_.text(media_.playing?L"◀    Ⅱ    ▶":L"◀    ▷    ▶",rect(80,67,195,94),16,accent);
        } else {
            FILETIME idle{},kernel{},user{};
            auto ticks=[](FILETIME t){return (ULONGLONG(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
            if(GetSystemTimes(&idle,&kernel,&user)) {
                auto total=ticks(kernel)+ticks(user),idleNow=ticks(idle);
                if(cpuTotal_ && total>cpuTotal_) cpuUsage_=float(1.-double(idleNow-cpuIdle_)/double(total-cpuTotal_));
                cpuTotal_=total;cpuIdle_=idleNow;
            }
            MEMORYSTATUSEX memory{sizeof(memory)};GlobalMemoryStatusEx(&memory);
            const float values[]{cpuUsage_,memory.dwMemoryLoad/100.f,diskUsage()};
            const wchar_t* labels[]{L"CPU",L"RAM",L"Disk"};
            for(int i=0;i<3;++i) {
                float x=36+66.f*i;
                gpu_.brush->SetColor(color(.8f,.91f,1,.18f));
                gpu_.dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x,42),22,22),gpu_.brush.Get(),4);
                float percent=std::clamp(values[i],0.f,1.f);
                constexpr float tau=6.283185307f;
                gpu_.brush->SetColor(accent);
                for(int n=0;n<int(percent*40);++n) {
                    float a=n*tau/40;
                    gpu_.dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x+22*std::sin(a),42-22*std::cos(a)),1.9f,1.9f),gpu_.brush.Get());
                }
                gpu_.text(values[i]<0?L"—":std::to_wstring(int(percent*100))+L"%",rect(x-14,29,x+20,55),11,ink,true);
                gpu_.text(labels[i],rect(x-21,72,x+30,91),11,ink);
            }
        }
    });
    attach(content_);gpu_.commit();
}
std::optional<RECT> Overlay::iconBounds(HWND source) const {
    if(kind_!=OverlayKind::dock || !IsWindowVisible(hwnd_)) return {};
    for(size_t i=1;i<tiles_.size();++i) {
        const auto& windows=apps_[first_+i-1].windows;
        if(std::find(windows.begin(),windows.end(),source)==windows.end()) continue;
        POINT corner{px(pad+pitch*(float(i)+.5f)-19,monitor_.dpi),px(20,monitor_.dpi)};
        ClientToScreen(hwnd_,&corner);
        const int size=px(38,monitor_.dpi);
        return RECT{corner.x,corner.y,corner.x+size,corner.y+size};
    }
    return {};
}
void Overlay::clock() {
    if (kind_==OverlayKind::dock || volume()) return;
    SYSTEMTIME t{}; GetLocalTime(&t);
    wchar_t time[10]{};
    swprintf_s(time,L"%02d:%02d",t.wHour,t.wMinute); time_=time;
    SYSTEM_POWER_STATUS p{};
    battery_=(GetSystemPowerStatus(&p) && p.BatteryFlag!=128 && p.BatteryLifePercent<=100) ? p.BatteryLifePercent : -1;
    if(widget()) card();
    else if (bar()) {
        wchar_t date[80]{};
        GetDateFormatEx(L"ru-RU",0,&t,L"ddd d MMM",date,ARRAYSIZE(date),nullptr);
        status_=std::wstring(date)+L"  "+time_;
        connected_=InternetGetConnectedState(nullptr,0)!=FALSE;
        barContent();
    } else islandContent();
}
void Overlay::barContent() {
    if (content_.visual) check(root_->RemoveVisual(content_.visual.Get()));
    auto layout=GetKeyboardLayout(GetWindowThreadProcessId(foreground_,nullptr));
    LANGID lang=LOWORD(reinterpret_cast<ULONG_PTR>(layout));
    auto label=PRIMARYLANGID(lang)==LANG_RUSSIAN ? L"РУС" :
               PRIMARYLANGID(lang)==LANG_ENGLISH ? L"ENG" : L"IME";
    content_=gpu_.layer(px(widthDip_,monitor_.dpi),px(heightDip_,monitor_.dpi),monitor_.dpi,[&]{
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),13,color(.13f,.19f,.26f,.56f));
        gpu_.rounded(rect(.5f,.5f,widthDip_-.5f,heightDip_-.5f),13,color(1,1,1,.22f),true);
        auto ink=color(.94f,.97f,1);
        gpu_.text(L"▦   Apps",rect(15,0,107,38),14,ink,true);
        if (widthDip_<770) return;
        float right=widthDip_;
        gpu_.text(L"•••",rect(right-315,0,right-279,38),15,ink);
        gpu_.text(label,rect(right-278,0,right-234,38),13,ink,true);
        gpu_.text(L"♪",rect(right-233,0,right-203,38),15,ink);
        gpu_.text(connected_?L"●":L"○",rect(right-202,0,right-174,38),11,ink);
        gpu_.text(battery_>=0?std::to_wstring(battery_)+L"%":L"AC",rect(right-173,0,right-129,38),12,ink);
        gpu_.text(status_,rect(right-128,0,right-5,38),13,ink);
    });
    attach(content_);gpu_.commit();
}
void Overlay::switchLanguage() {
    GUITHREADINFO info{sizeof(info)};
    if (foreground_ && GetGUIThreadInfo(GetWindowThreadProcessId(foreground_,nullptr),&info) && info.hwndFocus)
        PostMessageW(info.hwndFocus,WM_INPUTLANGCHANGEREQUEST,INPUTLANGCHANGE_FORWARD,0);
    SetTimer(hwnd_,3,160,nullptr);
}
void Overlay::updateMedia(const NowPlaying& m) {
    if (!island() && kind_!=OverlayKind::music && !volume()) return;
    if (media_.art != m.art) {
        art_.Reset();
        if (m.art) try {art_=gpu_.artwork(*m.art);} catch (const std::system_error&) {}
    }
    media_=m;
    if(island()) islandContent();else if(!volume() || IsWindowVisible(hwnd_)) card();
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
        float dx=(x-pad-pitch*(float(i)+.5f))/85.f;
        gpu_.animate(tiles_[i].scale.Get(),tiles_[i].spring,1.f+.40f*std::max(0.f,1.f-dx*dx));
    }
    gpu_.commit();
}
int Overlay::index(float x) const {
    int n=int(std::floor((x-pad)/pitch));
    return n>0 && n<int(tiles_.size()) ? int(first_)+n-1 : -1;
}
void Overlay::scroll(int delta) {
    size_t visible=tiles_.size()-1;
    if (apps_.size()<=visible || !visible) return;
    size_t next=static_cast<size_t>(std::clamp(static_cast<int>(first_)+delta,0,int(apps_.size()-visible)));
    if (first_!=next) {first_=next;dock();}
}
void Overlay::click(float x,float y) {
    if (bar()) {
        if (x<110) PostMessageW(actions_.host,WM_COMMAND,openLauncher,reinterpret_cast<LPARAM>(hwnd_));
        else if (widthDip_>=770 && x>=widthDip_-315 && x<widthDip_-278) {
            POINT cursor{};GetCursorPos(&cursor);menu(cursor);
        } else if (widthDip_>=770 && x>=widthDip_-278 && x<widthDip_-234) switchLanguage();
        else if (widthDip_>=770 && x>=widthDip_-234 && x<widthDip_-202)
            PostMessageW(actions_.host,WM_COMMAND,openVolume,reinterpret_cast<LPARAM>(hwnd_));
    } else if (island()) {
        if (expanded_ && y>=79 && y<=112) {
            const float left[]={17,62,107,194,279};
            constexpr MediaCommand cmds[]={MediaCommand::previous,MediaCommand::toggle,MediaCommand::next,MediaCommand::quieter,MediaCommand::louder};
            for (int i=0;i<5;++i) if (x>=left[i] && x<=left[i]+40) actions_.media(cmds[i]);
        } else {held_=!held_;expand(held_ || !expanded_);}
    } else if (x<pad+pitch) {
        PostMessageW(actions_.host,WM_COMMAND,openLauncher,reinterpret_cast<LPARAM>(hwnd_));
    } else if (int i=index(x);i>=0) {
        auto& e=apps_[i];
        if (!e.windows.empty()) activate(e.windows.front());
        else if (auto p=launchPath(e.file)) {
            if(reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",p->c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32) return;
            size_t tile=size_t(i)-first_+1;
            ComPtr<IDCompositionAnimation> bounce;
            check(gpu_.comp->CreateAnimation(&bounce));
            const float baseline=float(px(20,monitor_.dpi));
            for(int hop=0;hop<3;++hop) {
                constexpr float duration=.22f;
                float height=float(px(16.f-4.f*hop,monitor_.dpi));
                check(bounce->AddCubic(hop*duration,baseline,-4*height/duration,4*height/(duration*duration),0));
            }
            check(bounce->End(.66,baseline));
            check(tiles_[tile].layer.visual->SetOffsetY(bounce.Get()));
            gpu_.commit();
        }
    }
}
void Overlay::menu(POINT pt) {
    POINT local=pt; ScreenToClient(hwnd_,&local);
    int idx=kind_!=OverlayKind::dock?-1:index(local.x*96.f/monitor_.dpi);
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
    if (kind_==OverlayKind::dock && apps_.size()+1>tiles_.size()) {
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
        if(dragging_) {
            if(volume()) actions_.setVolume(int(std::lround((x-18)*100/216)));
            else {
                POINT current{};GetCursorPos(&current);
                int dx=current.x-dragOrigin_.x,dy=current.y-dragOrigin_.y;
                moved_=moved_ || std::abs(dx)+std::abs(dy)>4;
                if(moved_) {
                    widgetPos_={dragStart_.x+std::lround(dx*96.f/monitor_.dpi),
                                dragStart_.y+std::lround(dy*96.f/monitor_.dpi)};
                    position();
                }
            }
            return 0;
        }
        if (!inside_) {TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};TrackMouseEvent(&track);inside_=true;
                       if (island()) expand(true);}
        if (kind_==OverlayKind::dock) hover(x);return 0;
    case WM_MOUSELEAVE:inside_=false;if (island()) {if (!held_) expand(false);} else if(!bar()) hover(-10000);return 0;
    case WM_TIMER:
        if(w==2) {KillTimer(hwnd_,2);region(expanded_);}
        if(w==3) {KillTimer(hwnd_,3);barContent();}
        if(w==4 && widget()) card();
        if(w==5 && volume()) {KillTimer(hwnd_,5);ShowWindow(hwnd_,SW_HIDE);}
        return 0;
    case WM_LBUTTONDOWN:
        if(widget() || volume()) {
            dragging_=true;moved_=false;GetCursorPos(&dragOrigin_);dragStart_=widgetPos_;
            SetCapture(hwnd_);
            if(volume()) {KillTimer(hwnd_,5);actions_.setVolume(int(std::lround((x-18)*100/216)));}
        }
        return 0;
    case WM_CAPTURECHANGED:dragging_=false;return 0;
    case WM_LBUTTONUP:
        if(widget() || volume()) {
            if(!dragging_) return 0;
            dragging_=false;ReleaseCapture();
            if(volume()) SetTimer(hwnd_,5,8000,nullptr);
            else if(moved_) {
                RECT bounds{};GetWindowRect(hwnd_,&bounds);
                widgetPos_={std::lround((bounds.left-monitor_.bounds.left)*96.f/monitor_.dpi),
                            std::lround((bounds.top-monitor_.bounds.top)*96.f/monitor_.dpi)};
                actions_.saveWidget(widgetKey_,widgetPos_);
            } else if(kind_==OverlayKind::music && y>65 && x>=75) {
                actions_.media(x<111?MediaCommand::previous:x<145?MediaCommand::toggle:MediaCommand::next);
            }
        } else click(x,y);
        return 0;
    case WM_RBUTTONUP:{POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd_,&pt);menu(pt);return 0;}
    case WM_MOUSEWHEEL:if(kind_==OverlayKind::dock) scroll(GET_WHEEL_DELTA_WPARAM(w)>0?-1:1);return 0;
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
