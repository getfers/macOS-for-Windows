#include "Renderer.h"
#include <commoncontrols.h>
#include <dxgi1_3.h>
#include <shobjidl.h>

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
    layer.width=w;layer.height=h;
    check(comp->CreateVisual(&layer.visual));
    check(comp->CreateSurface(w,h,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&layer.surface));
    check(layer.visual->SetContent(layer.surface.Get()));
    return layer;
}
void Renderer::paint(Layer& layer,int w,int h,UINT dpi,const std::function<void()>& paint,const RECT* dirty) {
    // The first BeginDraw must initialize the entire composition surface.
    RECT update=dirty?*dirty:RECT{0,0,w,h};
    if(!layer.initialized) update={0,0,layer.width,layer.height};
    ComPtr<IDXGISurface> surface;
    POINT offset{};
    check(layer.surface->BeginDraw(&update,IID_PPV_ARGS(&surface),&offset));
    offset.x-=update.left;offset.y-=update.top;
    try {
        ComPtr<ID2D1Bitmap1> target;
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        check(dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&target));
        dc->SetTarget(target.Get());
        dc->SetDpi(96,96);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
        dc->BeginDraw();
        dc->PushAxisAlignedClip(D2D1::RectF(float(update.left),float(update.top),
            float(update.right),float(update.bottom)),D2D1_ANTIALIAS_MODE_ALIASED);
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
    check(layer.surface->EndDraw());layer.initialized=true;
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
void Renderer::searchText(const std::wstring& value,D2D1_RECT_F bounds,D2D1_COLOR_F ink,bool caret) {
    constexpr float size=14;
    if(!searchFont_) {
        check(write_->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,size,L"",&searchFont_));
        check(searchFont_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
    }
    if(!searchLine_ || searchQuery_!=value) {
        searchLine_.Reset();
        check(write_->CreateTextLayout(value.data(),UINT32(value.size()),searchFont_.Get(),8192,40,&searchLine_));
        check(searchLine_->GetMetrics(&searchMetrics_));
        searchQuery_=value;
    }
    const auto& metrics=searchMetrics_;
    const float y=(bounds.top+bounds.bottom-metrics.height)/2;
    const float x=bounds.left-std::max(0.f,metrics.widthIncludingTrailingWhitespace-(bounds.right-bounds.left-3));
    dc->PushAxisAlignedClip(bounds,D2D1_ANTIALIAS_MODE_ALIASED);
    brush->SetColor(ink);
    dc->DrawTextLayout({x,y},searchLine_.Get(),brush.Get());
    if(caret) {
        const float cx=x+metrics.widthIncludingTrailingWhitespace+1;
        dc->DrawLine({cx,y+1},{cx,y+metrics.height-1},brush.Get(),1);
    }
    dc->PopAxisAlignedClip();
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
        check(scaler->Initialize(source,std::max(1u,UINT(w*ratio)),std::max(1u,UINT(h*ratio)),WICBitmapInterpolationModeHighQualityCubic));
        check(scaler.As(&sample));
    }
    ComPtr<IWICFormatConverter> convert;
    check(wic_->CreateFormatConverter(&convert));
    check(convert->Initialize(sample.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    ComPtr<ID2D1Bitmap1> out;
    const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    check(dc->CreateBitmapFromWicBitmap(convert.Get(),&properties,&out));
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
    return bitmap(frame.Get(),dc->GetMaximumBitmapSize());
}
namespace {
std::wstring iconKey(const Entry& e) {
    if(!e.appId.empty()) return L"appid:"+e.appId;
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
    if(SUCCEEDED(hr)) try {return bitmap(bits.Get(),128);} catch(const std::system_error&) {}
    return {};
}
void Renderer::icon(const Entry& e,D2D1_RECT_F dest) {
    auto [it,inserted] = icons_.try_emplace(iconKey(e));
    if (inserted) {
        HICON h{};
        if (!h && !e.windows.empty()) {
            DWORD_PTR result{};
            if (SendMessageTimeoutW(e.windows.front(),WM_GETICON,ICON_BIG,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,35,&result) && result)
                h = CopyIcon(reinterpret_cast<HICON>(result));
        }
        if (!h && !e.appId.empty()) h=loadShellIcon(L"shell:AppsFolder\\"+e.appId);
        if (!h && !e.file.empty()) h=loadShellIcon(e.file.wstring());
        it->second=iconBitmap(h);
        if(!it->second) it->second=iconBitmap(CopyIcon(LoadIconW(nullptr,IDI_APPLICATION)));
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
namespace {
HICON extractIcon(const wchar_t* path,int index=0) {
    wchar_t file[32768]{};
    const auto length=ExpandEnvironmentStringsW(path,file,ARRAYSIZE(file));
    if(!length || length>ARRAYSIZE(file)) return nullptr;
    HICON icon{};
    return PrivateExtractIconsW(file,index,96,96,&icon,nullptr,1,0)==1?icon:nullptr;
}
HICON itemIcon(PCIDLIST_ABSOLUTE pidl) {
    ComPtr<IShellItemImageFactory> images;
    HBITMAP image{};
    if(FAILED(SHCreateItemFromIDList(pidl,IID_PPV_ARGS(&images))) ||
       FAILED(images->GetImage({96,96},SIIGBF_ICONONLY|SIIGBF_BIGGERSIZEOK,&image))) return nullptr;
    BITMAP bits{};
    HICON icon{};
    if(GetObjectW(image,sizeof(bits),&bits)==sizeof(bits) && bits.bmWidth>0 && bits.bmHeight>0) {
        const std::vector<BYTE> emptyMask(size_t((bits.bmWidth+15)/16)*2*bits.bmHeight);
        if(auto mask=CreateBitmap(bits.bmWidth,bits.bmHeight,1,1,emptyMask.data())) {
            ICONINFO info{TRUE,0,0,mask,image};
            icon=CreateIconIndirect(&info);
            DeleteObject(mask);
        }
    }
    DeleteObject(image);
    return icon;
}
}
HICON Renderer::loadShellIcon(const std::wstring& path) {
    if(path.empty()) return nullptr;
    wchar_t expanded[32768]{};
    const auto required=ExpandEnvironmentStringsW(path.c_str(),expanded,ARRAYSIZE(expanded));
    if(!required || required>ARRAYSIZE(expanded)) return nullptr;
    const auto extension=fs::path(expanded).extension();
    if(samePath(extension,L".ico")) return static_cast<HICON>(LoadImageW(nullptr,expanded,IMAGE_ICON,48,48,LR_LOADFROMFILE));
    if(samePath(extension,L".lnk")) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link))) &&
           SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Load(expanded,STGM_READ))) {
            wchar_t iconPath[32768]{};
            int index{};
            if(SUCCEEDED(link->GetIconLocation(iconPath,ARRAYSIZE(iconPath),&index)) && *iconPath)
                if(auto icon=extractIcon(iconPath,index)) return icon;
            if(SUCCEEDED(link->GetPath(iconPath,ARRAYSIZE(iconPath),nullptr,SLGP_RAWPATH)) && *iconPath)
                if(auto icon=extractIcon(iconPath)) return icon;
        }
    }
    PIDLIST_ABSOLUTE pidl{};
    HICON icon{};
    if(SUCCEEDED(SHParseDisplayName(expanded,nullptr,&pidl,0,nullptr))) {
        const bool shellItem=std::wstring_view(expanded).starts_with(L"shell:") ||
                             std::wstring_view(expanded).starts_with(L"::");
        if(shellItem) icon=itemIcon(pidl);
        if(!icon) icon=originalShellIcon(reinterpret_cast<LPCWSTR>(pidl),SHGFI_PIDL);
        CoTaskMemFree(pidl);
    }
    if(!icon && (samePath(extension,L".exe") || samePath(extension,L".dll"))) icon=extractIcon(expanded);
    return icon;
}
ComPtr<ID2D1Bitmap1> Renderer::cachedShellIcon(const std::wstring& path) {
    if(shellIcons_.size()>=96 && !shellIcons_.contains(path)) shellIcons_.clear();
    auto [it,inserted]=shellIcons_.try_emplace(path);
    if(inserted) {
        it->second=iconBitmap(loadShellIcon(path));
        if(!it->second) {shellIcons_.erase(it);return {};}
    }
    return it->second;
}
void Renderer::shellIcon(const std::wstring& path,D2D1_RECT_F bounds) {
    if(auto icon=cachedShellIcon(path)) dc->DrawBitmap(icon.Get(),bounds,1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
}
void Renderer::reveal(IDCompositionVisual* visual,float from,float to) {
    // One compositor animation, independent of the UI thread after Commit.
    ComPtr<IDCompositionEffectGroup> effect;
    ComPtr<IDCompositionAnimation> alpha;
    check(comp->CreateEffectGroup(&effect));
    check(comp->CreateAnimation(&alpha));
    constexpr float speed=float(1./fadeSeconds);
    const float rate=(to-from)*speed;
    check(alpha->AddCubic(0,from,3*rate,-3*rate*speed,rate*speed*speed));
    check(alpha->End(fadeSeconds,to));
    check(effect->SetOpacity(alpha.Get()));
    check(visual->SetEffect(effect.Get()));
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
