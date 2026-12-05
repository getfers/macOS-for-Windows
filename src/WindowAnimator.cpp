#include "WindowAnimator.h"

WindowAnimator::Transition::~Transition() {
    if(thumbnail) DwmUnregisterThumbnail(thumbnail);
    if(window) DestroyWindow(window);
}
WindowAnimator::~WindowAnimator() {KillTimer(host_,4);}
void WindowAnimator::start(HWND source,RECT from,RECT to,BYTE initialOpacity,BYTE finalOpacity,int ms) {
    auto window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|
        WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"",WS_POPUP,
        from.left,from.top,from.right-from.left,from.bottom-from.top,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window) return;
    auto transition=std::make_unique<Transition>();
    transition->window=window;
    if(FAILED(DwmRegisterThumbnail(window,source,&transition->thumbnail))) return;
    transition->from=from;transition->to=to;
    transition->opacityFrom=initialOpacity;transition->opacityTo=finalOpacity;
    transition->milliseconds=ms;
    transition->start=std::chrono::steady_clock::now();
    active_.insert_or_assign(source,std::move(transition));
    frame();
    if(!active_.empty() && !SetTimer(host_,4,10,nullptr)) active_.clear();
}
void WindowAnimator::frame() {
    const auto now=std::chrono::steady_clock::now();
    std::erase_if(active_,[&](const auto& pair){
        const auto& t=*pair.second;
        double f=std::chrono::duration<double,std::milli>(now-t.start).count()/t.milliseconds;
        if(!IsWindow(pair.first) || f>=1) return true;
        double ease=1-std::pow(1-f,3);
        auto edge=[&](LONG from,LONG to){return static_cast<LONG>(std::lround(std::lerp(double(from),double(to),ease)));};
        RECT dst{edge(t.from.left,t.to.left),edge(t.from.top,t.to.top),
                 edge(t.from.right,t.to.right),edge(t.from.bottom,t.to.bottom)};
        DWM_THUMBNAIL_PROPERTIES properties{};
        properties.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY;
        properties.rcDestination={0,0,dst.right-dst.left,dst.bottom-dst.top};
        properties.opacity=static_cast<BYTE>(std::lerp(double(t.opacityFrom),double(t.opacityTo),f));
        properties.fVisible=TRUE;
        if(FAILED(DwmUpdateThumbnailProperties(t.thumbnail,&properties))) return true;
        SetWindowPos(t.window,HWND_TOPMOST,dst.left,dst.top,properties.rcDestination.right,
                     properties.rcDestination.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        return false;
    });
    if(active_.empty()) KillTimer(host_,4);
}
