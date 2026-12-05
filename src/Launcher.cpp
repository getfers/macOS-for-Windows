#include "Launcher.h"
#include "Overlay.h"
#include <shobjidl.h>

namespace {
auto rect(float l,float t,float r,float b) {return D2D1::RectF(l,t,r,b);}
std::wstring fold(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(),static_cast<DWORD>(text.size()));
    return text;
}
}
Launcher::Launcher(Renderer& renderer,HWND host) : host_(host),renderer_(renderer) {}
Launcher::~Launcher() { if (window_) DestroyWindow(window_); }
void Launcher::enumerate() {
    items_.clear();
    ComPtr<IShellItem> folder;
    check(SHCreateItemInKnownFolder(FOLDERID_AppsFolder,0,nullptr,IID_PPV_ARGS(&folder)));
    ComPtr<IEnumShellItems> apps;
    check(folder->BindToHandler(nullptr,BHID_EnumItems,IID_PPV_ARGS(&apps)));
    for (ComPtr<IShellItem> item;apps->Next(1,item.ReleaseAndGetAddressOf(),nullptr)==S_OK;) {
        PWSTR name{},path{};
        auto hr=item->GetDisplayName(SIGDN_NORMALDISPLAY,&name);
        if (SUCCEEDED(hr) && SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING,&path)))
            items_.push_back({name,path});
        CoTaskMemFree(name);CoTaskMemFree(path);
    }
    std::stable_sort(items_.begin(),items_.end(),[](const auto& a,const auto& b){
        return CompareStringOrdinal(a.name.c_str(),-1,b.name.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
}
void Launcher::toggle(const Monitor& monitor) {
    if (window_ && IsWindowVisible(window_) && !closing_) {close();return;}
    if (!window_) {
        static ATOM type=[]{
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=proc;
            cls.lpszClassName=L"macOS-for-Windows.Launcher";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            return RegisterClassW(&cls);
        }();
        require(type!=0);
        require(CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,MAKEINTATOM(type),
            L"Applications",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),this)!=nullptr);
        applyAcrylic(window_);
        check(renderer_.comp->CreateTargetForHwnd(window_,TRUE,&target_));
        check(renderer_.comp->CreateVisual(&root_));
        check(target_->SetRoot(root_.Get()));
    }
    closing_=false;KillTimer(window_,1);
    enumerate();query_.clear();page_=0;monitor_=monitor;
    const auto& b=monitor.bounds;
    width_=std::min(780.f,(b.right-b.left)*96.f/monitor.dpi-28);
    height_=std::min(545.f,(b.bottom-b.top)*96.f/monitor.dpi-40);
    columns_=std::max(1,int((width_-32)/103));
    rows_=std::max(1,int((height_-108)/97));
    int w=px(width_,monitor.dpi),h=px(height_,monitor.dpi);
    SetWindowPos(window_,HWND_TOPMOST,b.left+(b.right-b.left-w)/2,b.top+(b.bottom-b.top-h)/2,w,h,SWP_NOACTIVATE);
    int radius=px(40,monitor.dpi);
    auto mask=CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (mask && !SetWindowRgn(window_,mask,TRUE)) DeleteObject(mask);
    draw();fade(0,1);
    ShowWindow(window_,SW_SHOW);
    SetForegroundWindow(window_);SetFocus(window_);
}
void Launcher::draw() {
    const auto term=fold(query_);
    visible_.clear();
    for(size_t i=0;i<items_.size();++i)
        if(fold(items_[i].name).find(term)!=std::wstring::npos) visible_.push_back(i);
    const auto capacity=size_t(columns_*rows_);
    page_=std::min(page_,visible_.empty()?0:(visible_.size()-1)/capacity);
    if(panel_.visual) check(root_->RemoveVisual(panel_.visual.Get()));
    panel_=renderer_.layer(px(width_,monitor_.dpi),px(height_,monitor_.dpi),monitor_.dpi,[&]{
        auto ink=D2D1::ColorF(.94f,.97f,1);
        renderer_.rounded(rect(.5f,.5f,width_-.5f,height_-.5f),20,D2D1::ColorF(.09f,.14f,.20f,.68f));
        renderer_.rounded(rect(.5f,.5f,width_-.5f,height_-.5f),20,D2D1::ColorF(1,1,1,.22f),true);
        renderer_.text(L"Applications",rect(24,12,width_-24,43),20,ink,true);
        renderer_.rounded(rect(22,49,width_-22,82),10,D2D1::ColorF(1,1,1,.11f));
        renderer_.text(query_.empty()?L"Search installed apps":query_,rect(34,49,width_-30,82),15,ink);
        const float cell=(width_-32)/columns_;
        for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n) {
            const auto& app=items_[visible_[page_*capacity+n]];
            float left=16+float(n%columns_)*cell,top=90+float(n/columns_)*97;
            float middle=left+cell/2;
            renderer_.shellIcon(app.path,rect(middle-25,top+6,middle+25,top+56));
            auto label=app.name.size()>16 ? app.name.substr(0,15)+L"…" : app.name;
            renderer_.text(label,rect(left+8,top+58,left+cell-3,top+84),13,ink);
        }
        if(visible_.empty()) renderer_.text(L"No matching apps",rect(25,92,width_-25,141),16,ink);
        if(visible_.size()>capacity) {
            auto pages=std::to_wstring(page_+1)+L" / "+std::to_wstring((visible_.size()+capacity-1)/capacity);
            renderer_.text(pages,rect(width_-95,height_-29,width_-12,height_-4),13,ink);
        }
    });
    check(root_->AddVisual(panel_.visual.Get(),TRUE,nullptr));
    renderer_.commit();
}
void Launcher::fade(float from,float to) {
    ComPtr<IDCompositionEffectGroup> effect;
    ComPtr<IDCompositionAnimation> animation;
    check(renderer_.comp->CreateEffectGroup(&effect));
    check(renderer_.comp->CreateAnimation(&animation));
    constexpr float duration=.16f;
    float delta=to-from;
    check(animation->AddCubic(0,from,0,3*delta/(duration*duration),-2*delta/(duration*duration*duration)));
    check(animation->End(duration,to));
    check(effect->SetOpacity(animation.Get()));
    check(root_->SetEffect(effect.Get()));
    renderer_.commit();
}
void Launcher::hide() {
    if (!window_) return;
    KillTimer(window_,1);closing_=false;
    ShowWindow(window_,SW_HIDE);
}
void Launcher::close() {
    if(closing_) return;
    closing_=true;fade(1,0);SetTimer(window_,1,175,nullptr);
}
void Launcher::launch(size_t index) {
    if(index>=visible_.size()) return;
    PIDLIST_ABSOLUTE pidl{};
    if(SUCCEEDED(SHParseDisplayName(items_[visible_[index]].path.c_str(),nullptr,&pidl,0,nullptr))) {
        SHELLEXECUTEINFOW cmd{sizeof(cmd)};
        cmd.fMask=SEE_MASK_IDLIST;cmd.lpIDList=pidl;cmd.nShow=SW_SHOWNORMAL;
        hide();
        ShellExecuteExW(&cmd);CoTaskMemFree(pidl);
    }
}
LRESULT CALLBACK Launcher::proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto self=reinterpret_cast<Launcher*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        self=static_cast<Launcher*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window_=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if(self) try {return self->message(msg,w,l);} catch (...) {
        self->hide();PostMessageW(self->host_,msgFailure,0,0);return 0;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
LRESULT Launcher::message(UINT msg,WPARAM w,LPARAM l) {
    switch(msg) {
    case WM_TIMER:hide();return 0;
    case WM_ACTIVATE:if(LOWORD(w)==WA_INACTIVE && IsWindowVisible(window_)) close();return 0;
    case WM_DPICHANGED:hide();return 0;
    case WM_KEYDOWN:
        if(w==VK_ESCAPE) close();
        if(w==VK_RETURN) launch(page_*columns_*rows_);
        if(w==VK_NEXT || w==VK_PRIOR) {if(w==VK_NEXT) ++page_;else if(page_) --page_;draw();}
        return 0;
    case WM_CHAR:
        if(w==8 && !query_.empty()) {
            auto last=query_.back();query_.pop_back();
            if(last>=0xdc00 && last<=0xdfff && !query_.empty()) query_.pop_back();
        } else if(w>=32 && w!=127 && query_.size()<100) query_.push_back(static_cast<wchar_t>(w));
        else return 0;
        page_=0;draw();return 0;
    case WM_MOUSEWHEEL:
        if(GET_WHEEL_DELTA_WPARAM(w)<0) ++page_;
        else if(page_) --page_;
        draw();return 0;
    case WM_LBUTTONUP:{
        float x=GET_X_LPARAM(l)*96.f/monitor_.dpi,y=GET_Y_LPARAM(l)*96.f/monitor_.dpi;
        if(x>=16 && x<width_-16 && y>=90 && y<90+rows_*97.f) {
            size_t row=size_t((y-90)/97),column=size_t((x-16)*columns_/(width_-32));
            launch(page_*columns_*rows_+row*columns_+column);
        }
        return 0;
    }
    }
    return DefWindowProcW(window_,msg,w,l);
}
