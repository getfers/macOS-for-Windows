#include "WindowAnimator.h"
#include "FrameClock.h"
#include "Glass.h"

WindowAnimator::Transition::~Transition() {
    if(thumbnail) DwmUnregisterThumbnail(thumbnail);
    if(window) DestroyWindow(window);
}
void WindowAnimator::start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms) {
    MONITORINFO monitor{sizeof(monitor)};
    if(!GetMonitorInfoW(MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST),&monitor)) return;
    auto window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|
        WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"",WS_POPUP,
        from.left,from.top,from.right-from.left,from.bottom-from.top,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window) return;
    auto transition=std::make_unique<Transition>();
    transition->window=window;
    if(FAILED(DwmRegisterThumbnail(window,source,&transition->thumbnail))) return;
    if(FAILED(DwmQueryThumbnailSourceSize(transition->thumbnail,&transition->sourceSize))) return;
    transition->monitorBounds=monitor.rcMonitor;
    transition->from=from;transition->to=to;
    transition->opacityFrom=initialOpacity;transition->opacityTo=finalOpacity;
    transition->milliseconds=ms;
    transition->start=frameTime();
    active_.insert_or_assign(source,std::move(transition));
    frame(frameTime());
    PostMessageW(host_,msgRequestFrame,0,0);
}
void WindowAnimator::close(HWND source,RECT bounds,Renderer& gpu) {
    // A destroyed source cannot feed a DWM thumbnail. Animate the last known
    // window outline with DirectComposition, independently of the source HWND.
    auto t=std::make_unique<Transition>();
    int width=bounds.right-bounds.left,height=bounds.bottom-bounds.top;
    if(width<8 || height<8) return;
    t->window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|
        WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"",WS_POPUP,bounds.left,bounds.top,width,height,
        nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!t->window) return;
    check(gpu.comp->CreateTargetForHwnd(t->window,TRUE,&t->target));
    // Use a small surface even for a large source. The compositor scales the outline.
    const float factor=std::min(1.f,384.f/std::max(width,height));
    const int w=std::max(1,int(width*factor)),h=std::max(1,int(height*factor));
    t->ghost=gpu.layer(w,h,96,[&]{
        const auto box=D2D1::RectF(.5f,.5f,float(w)-.5f,float(h)-.5f);
        gpu.rounded(box,3,D2D1::ColorF(.40f,.46f,.55f,.28f));
        gpu.rounded(box,3,D2D1::ColorF(1,1,1,.55f),true);
    });
    check(gpu.comp->CreateEffectGroup(&t->fade));
    check(t->ghost.visual->SetEffect(t->fade.Get()));
    check(t->target->SetRoot(t->ghost.visual.Get()));
    t->from=t->to=bounds;
    InflateRect(&t->to,-int(std::lround(width*.04)),-int(std::lround(height*.04)));
    t->opacityFrom=255;t->opacityTo=0;t->milliseconds=160;t->start=frameTime();
    t->surfaceWidth=w;t->surfaceHeight=h;
    active_.insert_or_assign(source,std::move(t));
    frame(frameTime());
    PostMessageW(host_,msgRequestFrame,0,0);
}
bool WindowAnimator::frame(double now) {
    completeCapture(now);
    if(funnel_ && now>funnel_->started) drawFunnel(now);
    std::erase_if(active_,[&](const auto& pair){
        const auto& t=*pair.second;
        double f=1000*(now-t.start)/t.milliseconds;
        if((t.thumbnail && !IsWindow(pair.first)) || f>=1) return true;
        double ease=springProgress(f);
        auto edge=[&](LONG from,LONG to){return static_cast<LONG>(std::lround(std::lerp(double(from),double(to),ease)));};
        RECT dst{edge(t.from.left,t.to.left),edge(t.from.top,t.to.top),
                 edge(t.from.right,t.to.right),edge(t.from.bottom,t.to.bottom)};
        RECT clipped=dst;
        if(t.thumbnail && !IntersectRect(&clipped,&dst,&t.monitorBounds)) return true;
        DWM_THUMBNAIL_PROPERTIES properties{};
        properties.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY;
        properties.rcDestination={0,0,clipped.right-clipped.left,clipped.bottom-clipped.top};
        properties.opacity=static_cast<BYTE>(std::lerp(double(t.opacityFrom),double(t.opacityTo),f));
        properties.fVisible=TRUE;
        if(t.thumbnail) {
            properties.dwFlags|=DWM_TNP_RECTSOURCE;
            auto x=[&](LONG at){return MulDiv(at-dst.left,t.sourceSize.cx,dst.right-dst.left);};
            auto y=[&](LONG at){return MulDiv(at-dst.top,t.sourceSize.cy,dst.bottom-dst.top);};
            properties.rcSource={x(clipped.left),y(clipped.top),x(clipped.right),y(clipped.bottom)};
            if(FAILED(DwmUpdateThumbnailProperties(t.thumbnail,&properties))) return true;
        } else {
            check(t.fade->SetOpacity(properties.opacity/255.f));
            check(t.ghost.visual->SetTransform(D2D1::Matrix3x2F::Scale(
                properties.rcDestination.right/float(t.surfaceWidth),properties.rcDestination.bottom/float(t.surfaceHeight))));
            gpu_.commit();
        }
        if(!EqualRect(&clipped,&t.lastPosition)) {
            SetWindowPos(t.window,HWND_TOPMOST,clipped.left,clipped.top,properties.rcDestination.right,
                         properties.rcDestination.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW);
            pair.second->lastPosition=clipped;
        }
        return false;
    });
    return !active_.empty() || pending_ || funnel_;
}


WindowAnimator::~WindowAnimator() {
    if(funnel_ && funnel_->restore && sameWindow(funnel_->restore,funnel_->pid))
        ShowWindowAsync(funnel_->restore,SW_RESTORE);
    if(animation_) DestroyWindow(animation_);
}

LRESULT CALLBACK WindowAnimator::overlayProc(HWND h,UINT message,WPARAM w,LPARAM l) {
    if(message==WM_NCHITTEST) return HTTRANSPARENT;
    if(message==WM_ERASEBKGND) return 1;
    return DefWindowProcW(h,message,w,l);
}

bool WindowAnimator::ensureOverlay(RECT bounds) {
    if(animation_ && EqualRect(&screenBounds_,&bounds)) return true;
    if(animation_) {screenTarget_.Reset();screen_={};DestroyWindow(animation_);animation_=nullptr;}
    static const ATOM atom=[] {
        WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=overlayProc;
        cls.lpszClassName=L"macOS-for-Windows.AnimationOverlay";return RegisterClassW(&cls);
    }();
    if(!atom) return false;
    animation_=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TRANSPARENT|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|
        WS_EX_NOACTIVATE,MAKEINTATOM(atom),L"Переход окна",WS_POPUP|WS_DISABLED,
        bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
        nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!animation_) return false;
    excludeFromCapture(animation_);
    check(gpu_.comp->CreateTargetForHwnd(animation_,TRUE,&screenTarget_));
    screen_=gpu_.surface(bounds.right-bounds.left,bounds.bottom-bounds.top);
    screenOpacity_.Reset();
    check(gpu_.comp->CreateEffectGroup(&screenOpacity_));
    check(screen_.visual->SetEffect(screenOpacity_.Get()));
    check(screenTarget_->SetRoot(screen_.visual.Get()));
    screenBounds_=bounds;lastDamage_={};
    return true;
}

bool WindowAnimator::sameWindow(HWND h,DWORD pid) {
    DWORD current{};return GetWindowThreadProcessId(h,&current)!=0 && current==pid;
}

WindowAnimator::Snapshot WindowAnimator::snapshot(HWND source) {
    DWORD affinity{};
    if(GetWindowDisplayAffinity(source,&affinity) && affinity!=WDA_NONE) return {};
    RECT r{};
    if(!GetWindowRect(source,&r)) return {};
    const int w=r.right-r.left,h=r.bottom-r.top;
    if(w<2 || h<2 || uint64_t(w)*h>16'000'000) return {};
    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc) return {};
    struct FreeDC {HDC dc;~FreeDC(){DeleteDC(dc);}} free{dc};
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB,0,0,0,0,0};
    void* bits{};
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bitmap || !bits) {if(bitmap) DeleteObject(bitmap);return {};}
    auto old=SelectObject(dc,bitmap);
    struct FreeBitmap {HDC dc;HGDIOBJ old;HBITMAP bitmap;~FreeBitmap(){SelectObject(dc,old);DeleteObject(bitmap);}} cleanup{dc,old,bitmap};
    if(!PrintWindow(source,dc,PW_RENDERFULLCONTENT)) return {};
    GdiFlush();
    auto* data=static_cast<uint32_t*>(bits);
    if(std::none_of(data,data+size_t(w)*h,[](uint32_t color){return (color&0xffffff)!=0;})) return {};
    return {w,h,{data,data+size_t(w)*h}};
}

bool WindowAnimator::genie(HWND source,RECT normal,RECT icon,RECT monitor,bool reverse,bool dockClick) {
    if(ignore_==source && frameTime()<ignoreUntil_ && !dockClick) return true;
    if(!dockClick && pending_ && pending_->source==source && pending_->reverse==reverse) return true;
    DWORD pid{};if(!GetWindowThreadProcessId(source,&pid)) return false;
    if(reverse && dockClick && savedSource_==source && savedPid_==pid && saved_) {
        if(showFunnel({saved_,savedBounds_,icon,monitor,frameTime(),true,source,pid})) return true;
    }
    if(worker_ && !worker_->ready.load(std::memory_order_acquire)) return false;
    auto task=std::make_shared<Capture>();
    task->source=source;task->pid=pid;task->normal=normal;task->icon=icon;task->monitor=monitor;
    task->reverse=reverse;task->dockClick=dockClick;task->requested=frameTime();
    auto host=host_;
    worker_=pending_=task;
    std::thread([task,host] {
        try {
            if(sameWindow(task->source,task->pid)) task->image=snapshot(task->source);
        } catch (...) {}
        task->ready.store(true,std::memory_order_release);
        PostMessageW(host,msgSnapshot,0,0);
    }).detach(); // PrintWindow can block in the source app. The worker owns its state.
    PostMessageW(host_,msgRequestFrame,0,0);
    return true;
}

bool WindowAnimator::showFunnel(Funnel step) {
    if(!ensureOverlay(step.monitor)) return false;
    if(funnel_ && funnel_->restore && sameWindow(funnel_->restore,funnel_->pid)) ShowWindowAsync(funnel_->restore,SW_RESTORE);
    funnel_=std::move(step);
    drawFunnel(funnel_->started);
    PostMessageW(host_,msgRequestFrame,0,0);
    return true;
}

void WindowAnimator::completeCapture(double now) {
    if(!pending_) return;
    if(!pending_->ready.load(std::memory_order_acquire) && now-pending_->requested<.08) return;
    auto task=std::move(pending_);
    if(!sameWindow(task->source,task->pid)) return;
    auto image=task->ready.load(std::memory_order_acquire)?std::move(task->image):Snapshot{};
    bool reverse=task->reverse;
    HWND source=task->source;
    if(!image.pixels.empty()) {
        auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
        ComPtr<ID2D1Bitmap1> bitmap;
        check(gpu_.dc->CreateBitmap(D2D1::SizeU(image.width,image.height),image.pixels.data(),
                                   UINT(image.width)*4,&props,&bitmap));
        if(!reverse) {saved_=bitmap;savedBounds_=task->normal;savedSource_=source;savedPid_=task->pid;}
        if(showFunnel({bitmap,task->normal,task->icon,task->monitor,now,reverse,
                       reverse && task->dockClick?source:nullptr,task->pid})) {
            if(task->dockClick && !reverse) {
                ignore_=source;ignoreUntil_=now+.5;ShowWindowAsync(source,SW_MINIMIZE);
            }
            return;
        }
    }
    if(task->dockClick) {ShowWindowAsync(source,reverse?SW_RESTORE:SW_MINIMIZE);return;}
    if(reverse) start(source,task->icon,task->normal,40,255,260);
    else start(source,task->normal,task->icon,255,60,280);
}

void WindowAnimator::drawFunnel(double now) {
    auto& a=*funnel_;
    const double progress=(now-a.started)/(a.reverse?.260:.280);
    if(progress>=1) {
        if(a.restore && sameWindow(a.restore,a.pid)) {
            ignore_=a.restore;ignoreUntil_=frameTime()+.45;
            ShowWindowAsync(a.restore,SW_RESTORE);SetForegroundWindow(a.restore);
        }
        ShowWindow(animation_,SW_HIDE);funnel_.reset();return;
    }
    const float t=float(std::clamp(a.reverse?1-progress:progress,0.,1.));
    const auto smooth=[](float x){x=std::clamp(x,0.f,1.f);return x*x*(3-2*x);};
    constexpr int bands=50;
    struct Edge {float left,right,y;};
    const float slide=smooth((t-.13f)/.87f);
    const float topY=std::lerp(float(a.normal.top),float(a.icon.top),slide);
    const float bottomY=std::lerp(float(a.normal.bottom),float(a.icon.bottom),smooth(t/.79f));
    auto row=[&](float v) -> Edge {
        const float widthPhase=smooth((t-.35f*(1-v))/.65f);
        return {std::lerp(float(a.normal.left),float(a.icon.left),widthPhase)-a.monitor.left,
                std::lerp(float(a.normal.right),float(a.icon.right),widthPhase)-a.monitor.left,
                std::lerp(topY,bottomY,v)-a.monitor.top};
    };
    // Each side interpolates monotonically. Clear both the previous silhouette
    // and this one so the shrinking tail cannot leave pixels on the surface.
    const auto first=row(0),last=row(1);
    RECT dirty{},clipped{},screen{0,0,screen_.width,screen_.height};
    RECT extent{LONG(std::floor(std::min(first.left,last.left)))-2,LONG(std::floor(first.y))-2,
                LONG(std::ceil(std::max(first.right,last.right)))+2,LONG(std::ceil(last.y))+2};
    IntersectRect(&clipped,&extent,&screen);
    UnionRect(&dirty,&clipped,&lastDamage_);
    lastDamage_=clipped;
    if(IsRectEmpty(&dirty)) return;
    auto size=a.bitmap->GetSize();
    check(screenOpacity_->SetOpacity(1.f-.35f*t));
    gpu_.paint(screen_,a.monitor.right-a.monitor.left,a.monitor.bottom-a.monitor.top,96,[&]{
        // Extend interior strips into their neighbours without sampling past
        // the snapshot. Group opacity is applied after compositing the strips.
        const float totalHeight=last.y-first.y;
        const float overlap=std::min(.24f/bands,.25f/std::max(totalHeight,1.f));
        for(int i=0;i<bands;++i) {
            const float top=std::max(0.f,i/float(bands)-overlap);
            const float bottom=std::min(1.f,(i+1)/float(bands)+overlap);
            const auto upper=row(top),lower=row(bottom);
            const float topW=upper.right-upper.left,bottomW=lower.right-lower.left;
            const float ratio=topW/std::max(1.f,bottomW);
            const D2D1_MATRIX_4X4_F map{
                topW,0,0,0,
                lower.left*ratio-upper.left,lower.y*ratio-upper.y,0,ratio-1,
                0,0,1,0,
                upper.left,upper.y,0,1};
            const auto dest=D2D1::RectF(0,0,1,1);
            const auto src=D2D1::RectF(0,size.height*top,size.width,size.height*bottom);
            gpu_.dc->DrawBitmap(a.bitmap.Get(),&dest,1.f,D2D1_INTERPOLATION_MODE_LINEAR,&src,&map);
        }
    },&dirty);
    gpu_.commit();
    if(!IsWindowVisible(animation_)) SetWindowPos(animation_,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
