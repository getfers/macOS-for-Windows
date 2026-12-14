#include "Glass.h"
#include <d3dcompiler.h>
#include <d2d1_1helper.h>

namespace {
constexpr char shader[]=R"hlsl(
Texture2D desktop : register(t0);
Texture2D horizontal : register(t1);
SamplerState linearClamp : register(s0);
cbuffer Glass : register(b0) {
    float2 dimensions; float2 origin;
    float2 size; float radius; float turn;
};
float4 vertex(uint id : SV_VertexID) : SV_Position {
    float2 uv=float2((id<<1)&2,id&2);
    return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}
float2 uv(float2 p) {
    float2 q=p/dimensions;
    if(turn==2) return float2(q.y,1-q.x);
    if(turn==3) return 1-q;
    if(turn==4) return float2(1-q.y,q.x);
    return q;
}
float3 soft(Texture2D tex,float2 p,float2 axis,bool rotated) {
    float3 sum=0;
    float weight=0;
    [unroll] for(int i=-6;i<=6;++i) {
        float w=exp(-float(i*i)/18.);
        float2 samplePoint=p+2*i*axis;
        sum+=w*tex.SampleLevel(linearClamp,rotated?uv(samplePoint):samplePoint/dimensions,0).rgb;
        weight+=w;
    }
    return sum/weight;
}
float4 blurX(float4 pixel : SV_Position) : SV_Target {
    return float4(soft(desktop,pixel.xy,float2(1,0),true),1);
}
float4 lens(float4 pixel : SV_Position) : SV_Target {
    float2 centered=pixel.xy-size*.5;
    float2 q=abs(centered)-size*.5+radius;
    float2 outside=max(q,0);
    float d=length(outside)+min(max(q.x,q.y),0)-radius;
    float2 normal=sign(centered)*(length(outside)>.001?normalize(outside):(q.x>q.y?float2(1,0):float2(0,1)));
    float edge=saturate(1+d/16.);
    // Native mapping of the Glisse controls: unit zoom and frost, half
    // optical depth, negative bend, and a single RGB sample (zero dispersion).
    const float bend=-1.0, zoom=1.0, frostAmount=1.0, depth=.5;
    float slope=edge*.72;
    float3 refracted=refract(float3(0,0,-1),float3(normal*slope,sqrt(1-slope*slope)),1./1.48);
    float2 p=centered/zoom+size*.5+origin;
    float2 ray=p+bend*refracted.xy*(32.*depth/max(.2,-refracted.z));
    float3 frost=soft(horizontal,ray,float2(0,1),false);
    float3 sharp=desktop.SampleLevel(linearClamp,uv(ray),0).rgb;
    float3 base=lerp(sharp,frost,frostAmount);
    float light=dot(base,float3(.2126,.7152,.0722));
    float tint=lerp(.18,.62,smoothstep(.15,.83,light));
    float3 color=lerp(base,float3(18,20,26)/255.,tint);
    return float4(color,1);
}
)hlsl";
struct Parameters {float width,height,x,y,w,h,radius,rotation;};

ComPtr<ID3DBlob> compile(const char* entry,const char* profile) {
    ComPtr<ID3DBlob> blob,error;
    auto hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,entry,profile,
                       D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error);
    if(FAILED(hr) && error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
    check(hr);
    return blob;
}
}

bool excludeFromCapture(HWND window) {
    constexpr COLORREF noBorder=0xFFFFFFFE;
    DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&noBorder,sizeof(noBorder));
    return SetWindowDisplayAffinity(window,WDA_EXCLUDEFROMCAPTURE)!=FALSE;
}

PanelShadow::~PanelShadow() {
    target_.Reset();
    if(window_) DestroyWindow(window_);
}
void PanelShadow::hide() {
    if(window_ && IsWindowVisible(window_)) ShowWindow(window_,SW_HIDE);
}
void PanelShadow::place(Renderer& gpu,HWND panel,int radius) {
    RECT bounds{};
    if(!IsWindowVisible(panel) || !GetWindowRect(panel,&bounds)) {hide();return;}
    const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
    if(w<2 || h<2) return;
    if(!window_) {
        window_=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|
            WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"",WS_POPUP,
            0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window_) return;
        excludeFromCapture(window_);
        SetLayeredWindowAttributes(window_,0,255,LWA_ALPHA);
        check(gpu.comp->CreateTargetForHwnd(window_,TRUE,&target_));
    }
    const int pad=px(10,GetDpiForWindow(panel));
    const int width=w+2*pad,height=h+2*pad;
    if(width!=width_ || height!=height_ || radius!=radius_) {
        layer_=gpu.layer(width,height,96,[&]{
            for(int i=0;i<pad;++i) {
                const float spread=float(i),a=1.f-spread/pad;
                const float start=pad-spread;
                gpu.rounded({start,start,width-start,height-start},radius+spread,
                            D2D1::ColorF(0,0,0,.68f*a/pad));
            }
        });
        check(target_->SetRoot(layer_.visual.Get()));
        width_=width;height_=height;radius_=radius;
    }
    const int x=bounds.left-pad,y=bounds.top-pad+pad/4;
    RECT old{};
    if(!IsWindowVisible(window_) || !GetWindowRect(window_,&old) || old.left!=x || old.top!=y ||
       old.right!=x+width || old.bottom!=y+height || GetWindow(panel,GW_HWNDNEXT)!=window_)
        SetWindowPos(window_,panel,x,y,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
}

Glass::Glass(Renderer& gpu):gpu_(gpu) {
    gpu_.gpu()->GetImmediateContext(&immediate_);
    check(gpu_.gpu()->CreateDeferredContext(0,&context_));
    auto code=compile("vertex","vs_4_0");
    check(gpu_.gpu()->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vertex_));
    auto pixel=[&](const char* entry,ID3D11PixelShader** out) {
        auto blob=compile(entry,"ps_4_0");
        check(gpu_.gpu()->CreatePixelShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,out));
    };
    pixel("blurX",&blur_);pixel("lens",&lens_);
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    check(gpu_.gpu()->CreateSamplerState(&sampler,&sampler_));
    D3D11_BUFFER_DESC buffer{sizeof(Parameters),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    check(gpu_.gpu()->CreateBuffer(&buffer,nullptr,&constants_));
}

void Glass::connect(HMONITOR monitor) {
    display_=monitor;
    retryAt_=GetTickCount64()+1000;
    capture_.Reset();desktop_.Reset();source_.Reset();blurred_.Reset();blurSource_.Reset();blurTarget_.Reset();
    hasDesktop_=blurredReady_=false;++generation_;
    ComPtr<IDXGIDevice> device;
    ComPtr<IDXGIAdapter> adapter;
    check(gpu_.gpu()->QueryInterface(IID_PPV_ARGS(&device)));
    check(device->GetAdapter(&adapter));
    for(UINT i=0;;++i) {
        ComPtr<IDXGIOutput> out;
        if(adapter->EnumOutputs(i,&out)!=S_OK) return;
        DXGI_OUTPUT_DESC bounds{};
        if(FAILED(out->GetDesc(&bounds)) || bounds.Monitor!=monitor) continue;
        monitor_=bounds.DesktopCoordinates;
        rotation_=bounds.Rotation;
        ComPtr<IDXGIOutput1> output;
        if(SUCCEEDED(out.As(&output))) output->DuplicateOutput(gpu_.gpu(),&capture_);
        return;
    }
}

bool Glass::poll() {
    if(!capture_) {
        if(display_ && GetTickCount64()>=retryAt_) connect(display_);
        if(!capture_) return false;
    }
    DXGI_OUTDUPL_FRAME_INFO frame{};
    ComPtr<IDXGIResource> desktop;
    const auto hr=capture_->AcquireNextFrame(0,&frame,&desktop);
    if(hr==DXGI_ERROR_ACCESS_LOST) {
        auto monitor=MonitorFromRect(&monitor_,MONITOR_DEFAULTTONULL);
        if(monitor) connect(monitor);
        return true;
    }
    if(FAILED(hr)) return false;
    struct Release {IDXGIOutputDuplication* capture;~Release(){capture->ReleaseFrame();}} release{capture_.Get()};
    if(hasDesktop_ && !frame.LastPresentTime.QuadPart) return false;
    dirty_=monitor_;
    if(hasDesktop_ && rotation_==DXGI_MODE_ROTATION_IDENTITY && frame.TotalMetadataBufferSize) {
        metadata_.resize(frame.TotalMetadataBufferSize);
        UINT size{};
        if(SUCCEEDED(capture_->GetFrameDirtyRects(static_cast<UINT>(metadata_.size()),
              reinterpret_cast<RECT*>(metadata_.data()),&size))) {
            RECT damage{};
            for(UINT i=0;i<size/sizeof(RECT);++i)
                UnionRect(&damage,&damage,&reinterpret_cast<const RECT*>(metadata_.data())[i]);
            if(SUCCEEDED(capture_->GetFrameMoveRects(static_cast<UINT>(metadata_.size()),
                  reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(metadata_.data()),&size))) {
                for(UINT i=0;i<size/sizeof(DXGI_OUTDUPL_MOVE_RECT);++i)
                    UnionRect(&damage,&damage,&reinterpret_cast<const DXGI_OUTDUPL_MOVE_RECT*>(metadata_.data())[i].DestinationRect);
                if(IsRectEmpty(&damage)) return false;
                OffsetRect(&damage,monitor_.left,monitor_.top);
                dirty_=damage;
            }
        }
    }
    ComPtr<ID3D11Texture2D> frameTexture;
    check(desktop.As(&frameTexture));
    D3D11_TEXTURE2D_DESC desc{};
    frameTexture->GetDesc(&desc);
    if(!desktop_) {
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=0;
        check(gpu_.gpu()->CreateTexture2D(&desc,nullptr,&desktop_));
        check(gpu_.gpu()->CreateShaderResourceView(desktop_.Get(),nullptr,&source_));
        desc.Width=monitor_.right-monitor_.left;desc.Height=monitor_.bottom-monitor_.top;
        desc.BindFlags|=D3D11_BIND_RENDER_TARGET;
        check(gpu_.gpu()->CreateTexture2D(&desc,nullptr,&blurred_));
        check(gpu_.gpu()->CreateShaderResourceView(blurred_.Get(),nullptr,&blurSource_));
        check(gpu_.gpu()->CreateRenderTargetView(blurred_.Get(),nullptr,&blurTarget_));
    }
    immediate_->CopyResource(desktop_.Get(),frameTexture.Get());
    hasDesktop_=true;blurredReady_=false;++generation_;
    return true;
}

void Glass::draw(ID3D11RenderTargetView* target,ID3D11PixelShader* pixel,int w,int h) {
    const D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};
    context_->RSSetViewports(1,&viewport);
    context_->RSSetState(nullptr);
    context_->OMSetBlendState(nullptr,nullptr,0xffffffff);
    context_->OMSetRenderTargets(1,&target,nullptr);
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertex_.Get(),nullptr,0);
    context_->PSSetShader(pixel,nullptr,0);
    context_->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
    context_->PSSetSamplers(0,1,sampler_.GetAddressOf());
    ID3D11ShaderResourceView* inputs[]{source_.Get(),target==blurTarget_.Get()?nullptr:blurSource_.Get()};
    context_->PSSetShaderResources(0,2,inputs);
    context_->Draw(3,0);
    context_->OMSetRenderTargets(0,nullptr,nullptr);
    ID3D11ShaderResourceView* empty[2]{};
    context_->PSSetShaderResources(0,2,empty);
    ComPtr<ID3D11CommandList> commands;
    check(context_->FinishCommandList(FALSE,&commands));
    immediate_->ExecuteCommandList(commands.Get(),TRUE);
}

void Glass::render(GlassPanel& panel,HWND window,IDCompositionVisual* root,float radius) {
    RECT r{};
    if(!GetWindowRect(window,&r)) return;
    const int w=r.right-r.left,h=r.bottom-r.top;
    if(w<2 || h<2) return;
    if(EqualRect(&panel.bounds,&r)) {
        if(panel.generation==generation_) return;
        if(hasDesktop_ && panel.bitmap && panel.generation+1==generation_) {
            RECT sample=r,overlap{};
            InflateRect(&sample,32,32);
            if(!IntersectRect(&overlap,&sample,&dirty_)) {panel.generation=generation_;return;}
        }
    }
    if(!panel.layer.visual || w!=panel.bounds.right-panel.bounds.left || h!=panel.bounds.bottom-panel.bounds.top) {
        panel={};
        panel.layer=gpu_.surface(w,h);
        // The root's surface is behind all of its children by construction.
        // A child inserted with FALSE and a null sibling instead covers the UI.
        check(root->SetContent(panel.layer.surface.Get()));
    }
    panel.bounds=r;panel.generation=generation_;
    DWORD affinity{};
    const bool live=available() && GetWindowDisplayAffinity(window,&affinity) && affinity==WDA_EXCLUDEFROMCAPTURE;
    if(live) {
        Parameters p{float(monitor_.right-monitor_.left),float(monitor_.bottom-monitor_.top),
            float(r.left-monitor_.left),float(r.top-monitor_.top),float(w),float(h),radius,float(rotation_)};
        immediate_->UpdateSubresource(constants_.Get(),0,nullptr,&p,0,0);
        if(!blurredReady_) {
            draw(blurTarget_.Get(),blur_.Get(),int(p.width),int(p.height));
            blurredReady_=true;
        }
        if(!panel.texture) {
            D3D11_TEXTURE2D_DESC desc{UINT(w),UINT(h),1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},
                                     D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
            check(gpu_.gpu()->CreateTexture2D(&desc,nullptr,&panel.texture));
            check(gpu_.gpu()->CreateRenderTargetView(panel.texture.Get(),nullptr,&panel.target));
            ComPtr<IDXGISurface> surface;
            check(panel.texture.As(&surface));
            auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(desc.Format,D2D1_ALPHA_MODE_IGNORE),96,96);
            check(gpu_.dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&panel.bitmap));
        }
        draw(panel.target.Get(),lens_.Get(),w,h);

    }
    gpu_.paint(panel.layer,w,h,96,[&] {
        const auto bounds=D2D1::RectF(0,0,float(w),float(h));
        radius=std::min({radius,w*.5f,h*.5f});
        ComPtr<ID2D1Factory> factory;
        gpu_.dc->GetFactory(&factory);
        ComPtr<ID2D1RoundedRectangleGeometry> mask;
        check(factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(bounds,radius,radius),&mask));
        if(live) {
            gpu_.dc->PushLayer(D2D1::LayerParameters1(bounds,mask.Get()),nullptr);
            gpu_.dc->DrawBitmap(panel.bitmap.Get(),bounds);
            gpu_.dc->PopLayer();
        } else {
            gpu_.brush->SetColor(D2D1::ColorF(.10f,.13f,.19f,.86f));
            gpu_.dc->FillGeometry(mask.Get(),gpu_.brush.Get());
        }
        constexpr float rim=1.f;
        if(radius==0) {
            gpu_.brush->SetColor(D2D1::ColorF(.045f,.06f,.095f,.34f));
            gpu_.dc->FillRectangle(bounds,gpu_.brush.Get());
            return;
        }
        const float span=std::min(.15f,radius*1.6f/w);
        const D2D1_GRADIENT_STOP stops[]{{0,D2D1::ColorF(1,1,1,.65f)},{span,D2D1::ColorF(1,1,1,.12f)},
            {1-span,D2D1::ColorF(1,1,1,.12f)},{1,D2D1::ColorF(1,1,1,.65f)}};
        ComPtr<ID2D1GradientStopCollection> colors;
        ComPtr<ID2D1LinearGradientBrush> shine;
        check(gpu_.dc->CreateGradientStopCollection(stops,ARRAYSIZE(stops),&colors));
        check(gpu_.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0,0},{float(w),0}),colors.Get(),&shine));
        gpu_.rounded({.5f,.5f,w-.5f,h-.5f},radius-.5f,D2D1::ColorF(.015f,.02f,.04f,.63f),true);
        gpu_.dc->DrawRoundedRectangle(D2D1::RoundedRect({1.5f,1.5f,w-1.5f,h-1.5f},radius-1.5f,radius-1.5f),shine.Get(),rim);
    });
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
