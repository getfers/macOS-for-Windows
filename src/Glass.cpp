#include "Glass.h"

void applyAcrylic(HWND window) {
    DWMNCRENDERINGPOLICY frame=DWMNCRP_DISABLED;
    DwmSetWindowAttribute(window,DWMWA_NCRENDERING_POLICY,&frame,sizeof(frame));
    DWM_WINDOW_CORNER_PREFERENCE corners=DWMWCP_ROUND;
    DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&corners,sizeof(corners));
    BOOL dark=TRUE;
    DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    struct Accent {int state,flags;DWORD tint;int animation;} acrylic{4,2,0x55101010,0};
    struct Attribute {int kind;void* value;SIZE_T bytes;} attribute{19,&acrylic,sizeof(acrylic)};
    using Apply=BOOL(WINAPI*)(HWND,Attribute*);
    static const auto apply=reinterpret_cast<Apply>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetWindowCompositionAttribute"));
    if(apply && apply(window,&attribute)) return;
    DWM_SYSTEMBACKDROP_TYPE backdrop=DWMSBT_TRANSIENTWINDOW;
    DwmSetWindowAttribute(window,DWMWA_SYSTEMBACKDROP_TYPE,&backdrop,sizeof(backdrop));
}

void clipGlass(HWND window,int left,int top,int width,int height,int radius,int cropTop) {
    int diameter=std::min({width,height,2*radius});
    HRGN mask=CreateRoundRectRgn(left,top,left+width,top+height,diameter,diameter);
    require(mask!=nullptr);
    if(cropTop>0) {
        HRGN visible=CreateRectRgn(left,top+cropTop,left+width,top+height);
        if(!visible) {DeleteObject(mask);require(FALSE);}
        CombineRgn(mask,mask,visible,RGN_AND);
        DeleteObject(visible);
    }
    if(!SetWindowRgn(window,mask,TRUE)) {
        DeleteObject(mask);
        throw std::runtime_error("SetWindowRgn");
    }
}

void paintGlass(Renderer& renderer,float width,float height,float radius,float opacity) {
    D2D1_MATRIX_3X2_F transform{};
    renderer.dc->GetTransform(&transform);
    const float pixel=1.f/transform._11;
    const auto outline=D2D1::RectF(pixel/2,pixel/2,width-pixel/2,height-pixel/2);
    renderer.rounded(outline,radius,D2D1::ColorF(.05f,.07f,.09f,opacity));
    const D2D1_GRADIENT_STOP stops[]{{0,D2D1::ColorF(1,1,1,.45f)},
                                    {.45f,D2D1::ColorF(1,1,1,.20f)},
                                    {1,D2D1::ColorF(1,1,1,.12f)}};
    ComPtr<ID2D1GradientStopCollection> gradient;
    ComPtr<ID2D1LinearGradientBrush> rim;
    check(renderer.dc->CreateGradientStopCollection(stops,ARRAYSIZE(stops),&gradient));
    check(renderer.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
        D2D1::Point2F(0,0),D2D1::Point2F(width,height)),gradient.Get(),&rim));
    for(int inset=3;inset>=1;--inset) {
        float edge=(inset+.5f)*pixel;
        auto inner=D2D1::RectF(edge,edge,width-edge,height-edge);
        rim->SetOpacity(inset==1?.36f:inset==2?.20f:.09f);
        renderer.dc->DrawRoundedRectangle(D2D1::RoundedRect(inner,radius-edge,radius-edge),rim.Get(),pixel);
    }
    rim->SetOpacity(1);
    renderer.dc->DrawRoundedRectangle(D2D1::RoundedRect(outline,radius,radius),rim.Get(),pixel);
}
