#include "Glass.h"

void applyAcrylic(HWND window) {
    const MARGINS margins{-1,-1,-1,-1};
    DwmExtendFrameIntoClientArea(window,&margins);
    DWM_WINDOW_CORNER_PREFERENCE corners=DWMWCP_ROUND;
    DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&corners,sizeof(corners));
    constexpr COLORREF noBorder=0xFFFFFFFE;
    DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&noBorder,sizeof(noBorder));
    BOOL hostBackdrop=TRUE;
    DwmSetWindowAttribute(window,DWMWA_USE_HOSTBACKDROPBRUSH,&hostBackdrop,sizeof(hostBackdrop));
    struct Accent {int state,flags;DWORD tint;int animation;} acrylic{4,2,0x201E1E24,0};
    struct Attribute {int kind;void* value;SIZE_T bytes;} attribute{19,&acrylic,sizeof(acrylic)};
    using Apply=BOOL(WINAPI*)(HWND,Attribute*);
    static const auto apply=reinterpret_cast<Apply>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
    if(apply && apply(window,&attribute)) return;
    DWM_SYSTEMBACKDROP_TYPE backdrop=DWMSBT_TRANSIENTWINDOW;
    DwmSetWindowAttribute(window,DWMWA_SYSTEMBACKDROP_TYPE,&backdrop,sizeof(backdrop));
}

void paintGlass(Renderer& renderer,float width,float height,float radius) {
    D2D1_MATRIX_3X2_F transform{};
    renderer.dc->GetTransform(&transform);
    const float pixel=1.f/transform._11;
    const auto outline=D2D1::RectF(pixel/2,pixel/2,width-pixel/2,height-pixel/2);
    auto gradient=[&](float top,float bottom){
        const D2D1_GRADIENT_STOP stops[]{{0,D2D1::ColorF(1,1,1,top)},{1,D2D1::ColorF(1,1,1,bottom)}};
        ComPtr<ID2D1GradientStopCollection> colors;
        ComPtr<ID2D1LinearGradientBrush> brush;
        check(renderer.dc->CreateGradientStopCollection(stops,ARRAYSIZE(stops),&colors));
        check(renderer.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
              D2D1::Point2F(0,0),D2D1::Point2F(0,height)),colors.Get(),&brush));
        return brush;
    };
    const auto shine=gradient(.14f,.03f),rim=gradient(.45f,.12f);
    renderer.dc->FillRoundedRectangle(D2D1::RoundedRect({0,0,width,height},radius,radius),shine.Get());
    renderer.dc->DrawRoundedRectangle(D2D1::RoundedRect(outline,radius-pixel/2,radius-pixel/2),rim.Get(),pixel);
}

LRESULT glassHitTest(HWND window,LPARAM pt,float radiusDip) {
    RECT r{};GetWindowRect(window,&r);
    const int x=GET_X_LPARAM(pt),y=GET_Y_LPARAM(pt);
    const float radius=std::min({float(px(radiusDip,GetDpiForWindow(window))),
                                (r.right-r.left)*.5f,(r.bottom-r.top)*.5f});
    if(x<r.left || x>=r.right || y<r.top || y>=r.bottom) return HTTRANSPARENT;
    float dx=std::max({r.left+radius-x,x-(r.right-radius),0.f});
    float dy=std::max({r.top+radius-y,y-(r.bottom-radius),0.f});
    return dx*dx+dy*dy<=radius*radius?HTCLIENT:HTTRANSPARENT;
}
