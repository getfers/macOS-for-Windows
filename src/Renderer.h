#pragma once
#include "WindowTracker.h"
#include <d3d11.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>

struct Layer {
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDCompositionSurface> surface;
    int width{},height{};
    bool initialized{};
};
struct Spring {
    using Clock = std::chrono::steady_clock;
    float start{1}, velocity{}, goal{1};
    Clock::time_point epoch{Clock::now()};
    std::pair<float,float> at(double t) const;
};
class Renderer {
    ComPtr<ID3D11Device> gpu_;
    ComPtr<ID2D1Device> device_;
    ComPtr<IDWriteFactory> write_;
    ComPtr<IDWriteTextFormat> searchFont_;
    ComPtr<IDWriteTextLayout> searchLine_;
    std::wstring searchQuery_;
    DWRITE_TEXT_METRICS searchMetrics_{};
    bool deferring_{},changed_{};
    ComPtr<IWICImagingFactory> wic_;
    std::map<std::wstring,ComPtr<ID2D1Bitmap1>> icons_;
    std::map<std::wstring,ComPtr<ID2D1Bitmap1>> shellIcons_;
    std::map<std::tuple<int,bool,bool,bool>,ComPtr<IDWriteTextFormat>> fonts_;
    ComPtr<ID2D1Bitmap1> bitmap(IWICBitmapSource*, UINT limit);
public:
    ComPtr<IDCompositionDevice> comp;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1SolidColorBrush> brush;
    Renderer();
    ID3D11Device* gpu() const {return gpu_.Get();}
    Layer surface(int width,int height);
    void paint(Layer&,int width,int height,UINT dpi,const std::function<void()>& paint,const RECT* dirty=nullptr);
    Layer layer(int width,int height,UINT dpi,const std::function<void()>& paint);
    void text(const std::wstring&,D2D1_RECT_F,float size,D2D1_COLOR_F,bool bold=false,bool centered=false,bool symbol=false);
    void searchText(const std::wstring&,D2D1_RECT_F,D2D1_COLOR_F,bool caret);
    void rounded(D2D1_RECT_F,float radius,D2D1_COLOR_F,bool stroke=false);
    void icon(const Entry&,D2D1_RECT_F);
    static HICON loadShellIcon(const std::wstring&);
    ComPtr<ID2D1Bitmap1> iconBitmap(HICON);
    void shellIcon(const std::wstring&,D2D1_RECT_F);
    void prune(const std::vector<Entry>&);
    ComPtr<ID2D1Bitmap1> artwork(const std::vector<BYTE>&);
    enum Axis { both, horizontal, vertical };
    void animate(IDCompositionScaleTransform*,Spring&,float target,Axis axis=both);
    void releaseScratch();
    ComPtr<ID2D1Bitmap1> cachedShellIcon(const std::wstring&);
    static constexpr double fadeSeconds=.14;
    void reveal(IDCompositionVisual* visual,float from=0,float to=1);
    void commit() {
        if(deferring_) changed_=true;
        else check(comp->Commit());
    }
    void batch(auto&& render) {
        if(deferring_) {render();return;}
        deferring_=true;changed_=false;
        try {render();}
        catch (...) {deferring_=false;throw;}
        deferring_=false;
        if(changed_) commit();
    }
};
