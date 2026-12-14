#pragma once
#include "Renderer.h"
#include <dxgi1_2.h>

bool excludeFromCapture(HWND);

struct GlassPanel {
    RECT bounds{};
    uint64_t generation{};
    Layer layer;
    float radius{-1};
    ComPtr<ID2D1RoundedRectangleGeometry> mask;
    ComPtr<ID2D1LinearGradientBrush> shine;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID2D1Bitmap1> bitmap;
};

class Glass {
    Renderer& gpu_;
    ComPtr<ID3D11DeviceContext> context_, immediate_;
    ComPtr<IDXGIOutput> output_;
    ComPtr<IDXGIOutputDuplication> capture_;
    ComPtr<ID3D11Texture2D> desktop_, blurred_;
    ComPtr<ID3D11ShaderResourceView> source_, blurSource_;
    ComPtr<ID3D11RenderTargetView> blurTarget_;
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> blur_, lens_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> constants_;
    RECT monitor_{};
    RECT dirty_{};
    HMONITOR display_{};
    ULONGLONG retryAt_{};
    DXGI_MODE_ROTATION rotation_{DXGI_MODE_ROTATION_IDENTITY};
    RECT blurredRect_{};
    bool hasDesktop_{};
    uint64_t generation_{1};
    std::vector<BYTE> metadata_;
    bool available() const {return hasDesktop_;}
    void draw(ID3D11RenderTargetView*,ID3D11PixelShader*,int,int,int x=0,int y=0);
public:
    explicit Glass(Renderer&);
    void connect(HMONITOR);
    IDXGIOutput* output() const {return output_.Get();}
    bool poll();
    bool render(GlassPanel&,HWND,IDCompositionVisual*,float radius,SIZE reserve={});
};

LRESULT glassHitTest(HWND,LPARAM,float radiusDip);
