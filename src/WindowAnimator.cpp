#include "WindowAnimator.h"
#include "FrameClock.h"

WindowAnimator::Transition::~Transition() {
    if(thumbnail) DwmUnregisterThumbnail(thumbnail);
    if(window) DestroyWindow(window);
}
void WindowAnimator::start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms) {
    MONITORINFO monitor{sizeof(monitor)};
    if(!GetMonitorInfoW(MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST),&monitor) ||
       !(monitor.dwFlags&MONITORINFOF_PRIMARY)) return;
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
    t->device=gpu.comp;t->surfaceWidth=w;t->surfaceHeight=h;
    active_.insert_or_assign(source,std::move(t));
    frame(frameTime());
    PostMessageW(host_,msgRequestFrame,0,0);
}
bool WindowAnimator::frame(double now) {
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
            check(t.device->Commit());
        }
        SetWindowPos(t.window,HWND_TOPMOST,clipped.left,clipped.top,properties.rcDestination.right,
                     properties.rcDestination.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        return false;
    });
    return !active_.empty();
}
