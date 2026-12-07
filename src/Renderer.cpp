#include "Renderer.h"
#include <commoncontrols.h>
#include <dxgi1_3.h>

Renderer::Renderer() {
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                            nullptr,0,D3D11_SDK_VERSION,&gpu_,nullptr,nullptr));
    ComPtr<IDXGIDevice> dxgi;
    check(gpu_.As(&dxgi));
    ComPtr<ID2D1Factory1> factory;
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()));
    check(factory->CreateDevice(dxgi.Get(),&device_));
    device_->SetMaximumTextureMemory(4ull*1024*1024);
    check(device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc));
    check(dc->CreateSolidColorBrush(D2D1::ColorF(1,1,1),&brush));
    check(DCompositionCreateDevice(dxgi.Get(),IID_PPV_ARGS(&comp)));
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                              reinterpret_cast<IUnknown**>(write_.GetAddressOf())));
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic_)));
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}
void Renderer::releaseScratch() {
    // Keep application-owned composition surfaces and icon bitmaps alive.
    // Allow Direct2D and the display driver to discard their temporary allocations.
    device_->ClearResources(0);
    ComPtr<IDXGIDevice3> dxgi;
    if (SUCCEEDED(gpu_.As(&dxgi))) dxgi->Trim();
}
Layer Renderer::layer(int w,int h,UINT dpi,const std::function<void()>& paint) {
    auto layer=surface(w,h);
    this->paint(layer,w,h,dpi,paint);
    return layer;
}
Layer Renderer::surface(int w,int h) {
    Layer layer;
    check(comp->CreateVisual(&layer.visual));
    check(comp->CreateSurface(w,h,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&layer.surface));
    check(layer.visual->SetContent(layer.surface.Get()));
    return layer;
}
void Renderer::paint(Layer& layer,int w,int h,UINT dpi,const std::function<void()>& paint) {
    ComPtr<IDXGISurface> surface;
    POINT offset{};
    check(layer.surface->BeginDraw(nullptr,IID_PPV_ARGS(&surface),&offset));
    try {
        ComPtr<ID2D1Bitmap1> target;
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        check(dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&target));
        dc->SetTarget(target.Get());
        dc->SetDpi(96,96);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
        dc->BeginDraw();
        dc->PushAxisAlignedClip(D2D1::RectF(0,0,float(w),float(h)),D2D1_ANTIALIAS_MODE_ALIASED);
        dc->Clear(D2D1::ColorF(0,0,0,0));
        auto scale = dpi / 96.f;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale) *
                         D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
        try { paint(); }
        catch (...) { dc->PopAxisAlignedClip(); dc->EndDraw(); throw; }
        dc->PopAxisAlignedClip();
        check(dc->EndDraw());
        dc->SetTarget(nullptr);
    } catch (...) { dc->SetTarget(nullptr); layer.surface->EndDraw(); throw; }
    check(layer.surface->EndDraw());
}
void Renderer::rounded(D2D1_RECT_F r,float radius,D2D1_COLOR_F c,bool stroke) {
    brush->SetColor(c);
    auto shape = D2D1::RoundedRect(r,radius,radius);
    if (stroke) dc->DrawRoundedRectangle(shape,brush.Get(),1);
    else dc->FillRoundedRectangle(shape,brush.Get());
}
void Renderer::text(const std::wstring& s,D2D1_RECT_F r,float size,D2D1_COLOR_F color,bool bold,bool centered,bool symbol) {
    auto& font = fonts_[{int(size),bold,centered,symbol}];
    if (!font) {
        check(write_->CreateTextFormat(symbol?L"Segoe Fluent Icons":L"Segoe UI",nullptr,bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
              DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"",&font));
        check(font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        if(centered) check(font->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        check(font->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
    }
    brush->SetColor(color);
    dc->DrawText(s.data(),static_cast<UINT32>(s.size()),font.Get(),r,brush.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
ComPtr<ID2D1Bitmap1> Renderer::bitmap(IWICBitmapSource* source,UINT limit) {
    UINT w{},h{};
    check(source->GetSize(&w,&h));
    if (!w || !h || w>16384 || h>16384) return {};
    ComPtr<IWICBitmapSource> sample(source);
    if (std::max(w,h)>limit) {
        ComPtr<IWICBitmapScaler> scaler;
        check(wic_->CreateBitmapScaler(&scaler));
        const double ratio = double(limit)/std::max(w,h);
        check(scaler->Initialize(source,std::max(1u,UINT(w*ratio)),std::max(1u,UINT(h*ratio)),WICBitmapInterpolationModeFant));
        check(scaler.As(&sample));
    }
    ComPtr<IWICFormatConverter> convert;
    check(wic_->CreateFormatConverter(&convert));
    check(convert->Initialize(sample.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    ComPtr<ID2D1Bitmap1> out;
    check(dc->CreateBitmapFromWicBitmap(convert.Get(),nullptr,&out));
    return out;
}
ComPtr<ID2D1Bitmap1> Renderer::artwork(const std::vector<BYTE>& data) {
    if (data.empty()) return {};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    check(wic_->CreateStream(&stream));
    check(stream->InitializeFromMemory(const_cast<BYTE*>(data.data()),static_cast<DWORD>(data.size())));
    check(wic_->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder));
    check(decoder->GetFrame(0,&frame));
    return bitmap(frame.Get(),128);
}
namespace {
std::wstring iconKey(const Entry& e) {
    return e.file.empty() ? L"#"+std::to_wstring(reinterpret_cast<uintptr_t>(e.windows.front())) : e.file.wstring();
}
}
void Renderer::prune(const std::vector<Entry>& entries) {
    std::erase_if(icons_,[&](const auto& pair){return std::none_of(entries.begin(),entries.end(),
                  [&](auto& e){return pair.first == iconKey(e);});});
}
namespace {
HICON originalShellIcon(LPCWSTR item,UINT flags) {
    SHFILEINFOW info{};
    if(SHGetFileInfoW(item,0,&info,sizeof(info),flags|SHGFI_SYSICONINDEX)) {
        ComPtr<IImageList> images;
        if(SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE,IID_PPV_ARGS(&images)))) {
            HICON icon{};
            if(SUCCEEDED(images->GetIcon(info.iIcon,ILD_TRANSPARENT,&icon))) return icon;
        }
    }
    if(SHGetFileInfoW(item,0,&info,sizeof(info),flags|SHGFI_ICON|SHGFI_LARGEICON))
        return info.hIcon;
    return nullptr;
}
}
ComPtr<ID2D1Bitmap1> Renderer::iconBitmap(HICON icon) {
    if(!icon) return {};
    ComPtr<IWICBitmap> bits;
    const auto hr=wic_->CreateBitmapFromHICON(icon,&bits);
    DestroyIcon(icon);
    return SUCCEEDED(hr)?bitmap(bits.Get(),128):nullptr;
}
void Renderer::icon(const Entry& e,D2D1_RECT_F dest) {
    auto [it,inserted] = icons_.try_emplace(iconKey(e));
    if (inserted) {
        HICON h=e.file.empty()?nullptr:originalShellIcon(e.file.c_str(),0);
        if (!h && !e.windows.empty()) {
            DWORD_PTR result{};
            if (SendMessageTimeoutW(e.windows.front(),WM_GETICON,ICON_BIG,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,35,&result) && result)
                h = CopyIcon(reinterpret_cast<HICON>(result));
        }
        if (!h && !e.file.empty()) PrivateExtractIconsW(e.file.c_str(),0,96,96,&h,nullptr,1,0);
        it->second=iconBitmap(h);
        if(!it->second) {icons_.erase(it);return;}
    }
    if (it->second) dc->DrawBitmap(it->second.Get(),dest,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}
std::pair<float,float> Spring::at(double t) const {
    // Exact damped oscillator evaluated when input changes, in seconds.
    constexpr double decay=18, frequency=19;
    double a=start-goal, b=(velocity+decay*a)/frequency;
    double c=std::cos(frequency*t), s=std::sin(frequency*t), e=std::exp(-decay*t);
    return {float(goal+e*(a*c+b*s)),float(e*((b*frequency-decay*a)*c-(a*frequency+decay*b)*s))};
}
HICON Renderer::loadShellIcon(const std::wstring& path) {
    PIDLIST_ABSOLUTE pidl{};
    HICON icon{};
    if(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&pidl,0,nullptr))) {
        icon=originalShellIcon(reinterpret_cast<LPCWSTR>(pidl),SHGFI_PIDL);
        CoTaskMemFree(pidl);
    }
    return icon;
}
void Renderer::shellIcon(const std::wstring& path,D2D1_RECT_F bounds) {
    if(shellIcons_.size()>=96 && !shellIcons_.contains(path)) shellIcons_.clear();
    auto [it,inserted]=shellIcons_.try_emplace(path);
    if(inserted) {
        it->second=iconBitmap(loadShellIcon(path));
        if(!it->second) {shellIcons_.erase(it);return;}
    }
    if(it->second) dc->DrawBitmap(it->second.Get(),bounds,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}
void Renderer::animate(IDCompositionScaleTransform* scale,Spring& spring,float target,Axis axis) {
    if (std::abs(spring.goal-target)<.001f) return;
    auto now=Spring::Clock::now();
    auto [value,speed]=spring.at(std::chrono::duration<double>(now-spring.epoch).count());
    spring={value,speed,target,now};
    ComPtr<IDCompositionAnimation> animation;
    check(comp->CreateAnimation(&animation));
    constexpr double dt=.04;
    for (int i=0;i<10;++i) {
        auto [p,v]=spring.at(i*dt);
        auto [q,u]=spring.at((i+1)*dt);
        if (i==9) {q=target;u=0;}
        float c2=float(3*(q-p)/(dt*dt)-(2*v+u)/dt);
        float c3=float(2*(p-q)/(dt*dt*dt)+(v+u)/(dt*dt));
        check(animation->AddCubic(i*dt,p,v,c2,c3));
    }
    check(animation->End(10*dt,target));
    if (axis != vertical) check(scale->SetScaleX(animation.Get()));
    if (axis != horizontal) check(scale->SetScaleY(animation.Get()));
}
