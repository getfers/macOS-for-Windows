#include "Launcher.h"
#include "Glass.h"
#include "FrameClock.h"
#include <shobjidl.h>
#include <propkey.h>
#include <set>

namespace {
auto rect(float l,float t,float r,float b) {return D2D1::RectF(l,t,r,b);}
std::wstring fold(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(),static_cast<DWORD>(text.size()));
    return text;
}
}
Launcher::Launcher(Renderer& renderer,Glass& glass,HWND host)
    : load_(std::make_shared<Load>()),host_(host),renderer_(renderer),glass_(glass) {
    worker_=std::jthread([load=load_,host](std::stop_token stop){
        if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE))) return;
        struct Apartment {~Apartment(){CoUninitialize();}} apartment;
        std::vector<AppItem> items;
        try {items=enumerate(stop);} catch (...) {}
        if(stop.stop_requested()) return;
        {
            std::lock_guard lock(load->lock);
            load->ready=items;
        }
        PostMessageW(host,msgLauncherReady,0,0);
        for(size_t start=0;start<items.size() && !stop.stop_requested();start+=12) {
            std::vector<std::pair<size_t,std::shared_ptr<void>>> batch;
            const auto end=std::min(start+12,items.size());
            for(size_t i=start;i<end && !stop.stop_requested();++i)
                if(auto icon=Renderer::loadShellIcon(items[i].path))
                    batch.emplace_back(i,std::shared_ptr<void>(icon,[](void* h){DestroyIcon(static_cast<HICON>(h));}));
            if(batch.empty()) continue;
            {
                std::lock_guard lock(load->lock);
                for(auto& entry:batch) load->icons.push_back(std::move(entry));
            }
            PostMessageW(host,msgLauncherReady,0,0);
        }
    });
}
Launcher::~Launcher() { if (window_) DestroyWindow(window_); }
std::vector<Launcher::AppItem> Launcher::enumerate(std::stop_token stop) {
    std::vector<AppItem> items;
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> apps;
    if(SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder,0,nullptr,IID_PPV_ARGS(&folder))))
        folder->BindToHandler(nullptr,BHID_EnumItems,IID_PPV_ARGS(&apps));
    std::set<std::wstring> known;
    auto add=[&](const std::wstring& name,const std::wstring& path,IShellItem* item) {
        auto key=fold(path);
        ComPtr<IShellItem2> details;
        PWSTR id{};
        if(item && SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&details))) &&
           SUCCEEDED(details->GetString(PKEY_AppUserModel_ID,&id)) && id && *id)
            key=L"appid:"+fold(id);
        CoTaskMemFree(id);
        if(known.insert(key).second) items.push_back({name,path,fold(name),{}});
    };
    for (ComPtr<IShellItem> item;!stop.stop_requested() && apps && apps->Next(1,item.ReleaseAndGetAddressOf(),nullptr)==S_OK;) {
        PWSTR name{},path{};
        auto hr=item->GetDisplayName(SIGDN_NORMALDISPLAY,&name);
        if (SUCCEEDED(hr) && SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING,&path)))
            add(name,path,item.Get());
        CoTaskMemFree(name);CoTaskMemFree(path);
    }
    // AppsFolder aggregates packaged and classic apps. Add Start shortcuts that
    // Shell hasn't indexed in AppsFolder, such as a newly installed user shortcut.
    for(const auto* folderId:{&FOLDERID_Programs,&FOLDERID_CommonPrograms}) {
        PWSTR path{};
        if(FAILED(SHGetKnownFolderPath(*folderId,KF_FLAG_DONT_VERIFY,nullptr,&path))) continue;
        std::error_code error;
        fs::recursive_directory_iterator file(path,fs::directory_options::skip_permission_denied,error),end;
        CoTaskMemFree(path);
        while(!stop.stop_requested() && file!=end && !error) {
            const auto shortcut=file->path();
            if((samePath(shortcut.extension(),L".lnk") || samePath(shortcut.extension(),L".url")) &&
                file->is_regular_file(error)) {
                SHFILEINFOW shell{};
                auto name=SHGetFileInfoW(shortcut.c_str(),0,&shell,sizeof(shell),SHGFI_DISPLAYNAME)?
                          std::wstring(shell.szDisplayName):shortcut.stem().wstring();
                ComPtr<IShellItem> link;
                SHCreateItemFromParsingName(shortcut.c_str(),nullptr,IID_PPV_ARGS(&link));
                add(name,shortcut.wstring(),link.Get());
            }
            if(!error) file.increment(error);
        }
    }
    std::stable_sort(items.begin(),items.end(),[](const auto& a,const auto& b){
        return CompareStringOrdinal(a.name.c_str(),-1,b.name.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
    return items;
}
void Launcher::prepare() {
    bool redraw=false;
    std::vector<std::pair<size_t,std::shared_ptr<void>>> icons;
    {
        std::lock_guard lock(load_->lock);
        if(load_->ready) {
            items_=std::move(*load_->ready);
            load_->ready.reset();
            loaded_=redraw=true;
        }
        icons.swap(load_->icons);
    }
    const auto start=visible_.begin()+std::min(page_*columns_*rows_,visible_.size());
    const auto end=visible_.begin()+std::min((page_+1)*columns_*rows_,visible_.size());
    for(auto& [index,icon]:icons) {
        items_[index].bitmap=renderer_.iconBitmap(CopyIcon(static_cast<HICON>(icon.get())));
        redraw=redraw || std::find(start,end,index)!=end;
    }
    if(visible() && redraw) draw();
}
void Launcher::toggle(const Monitor& monitor,int dockTop) {
    if (window_ && IsWindowVisible(window_) && !closing_) {close();return;}
    if(GetForegroundWindow()!=window_) previousForeground_=GetForegroundWindow();
    if (!window_) {
        static ATOM type=[]{
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=proc;
            cls.lpszClassName=L"macOS-for-Windows.Launcher";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            return RegisterClassW(&cls);
        }();
        require(type!=0);
        require(CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,MAKEINTATOM(type),
            L"Пуск",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),this)!=nullptr);
        excludeFromCapture(window_);
        check(renderer_.comp->CreateTargetForHwnd(window_,TRUE,&target_));
        check(renderer_.comp->CreateVisual(&root_));
        check(target_->SetRoot(root_.Get()));
    }
    closing_=false;
    query_.clear();page_=0;monitor_=monitor;
    const auto& b=monitor.bounds;
    const int bottom=dockTop-14;
    layoutDpi_=monitor.dpi;
    width_=std::min(680.f,(b.right-b.left)*96.f/layoutDpi_-24);
    height_=std::min(460.f,(bottom-b.top)*96.f/layoutDpi_-12);
    columns_=std::clamp(int((width_-2*gridInset_)/90),1,6);
    rows_=std::clamp(int((height_-gridTop_-28)/rowHeight_),1,4);
    int w=px(width_,layoutDpi_),h=px(height_,layoutDpi_);
    require(SetWindowPos(window_,HWND_TOPMOST,b.left+(b.right-b.left-w)/2,bottom-h,w,h,SWP_NOACTIVATE));
    glass_.render(pane_,window_,root_.Get(),float(px(28,monitor_.dpi)));
    draw();fade(IsWindowVisible(window_)?opacity_:0.f,1);
    ShowWindow(window_,SW_SHOW);
    if(!SetForegroundWindow(window_) || GetForegroundWindow()!=window_) {
        const DWORD ourThread=GetCurrentThreadId();
        const DWORD foregroundThread=GetWindowThreadProcessId(GetForegroundWindow(),nullptr);
        // The global Win hook consumes the key, so another process can still
        // own the foreground queue when the launcher command arrives.
        if(foregroundThread && foregroundThread!=ourThread && AttachThreadInput(ourThread,foregroundThread,TRUE)) {
            SetForegroundWindow(window_);
            SetFocus(window_);
            AttachThreadInput(ourThread,foregroundThread,FALSE);
        }
    }
    if(GetForegroundWindow()==window_) SetFocus(window_);
}
void Launcher::draw() {
    const auto term=fold(query_);
    visible_.clear();
    for(size_t i=0;i<items_.size();++i)
        if(items_[i].searchName.find(term)!=std::wstring::npos) visible_.push_back(i);
    const auto capacity=size_t(columns_*rows_);
    page_=std::min(page_,visible_.empty()?0:(visible_.size()-1)/capacity);
    if(panel_.visual) check(root_->RemoveVisual(panel_.visual.Get()));
    panel_=renderer_.layer(px(width_,layoutDpi_),px(height_,layoutDpi_),layoutDpi_,[&]{
        auto ink=D2D1::ColorF(.94f,.97f,1);
        renderer_.rounded(rect(42,29,width_-42,56),13.5f,D2D1::ColorF(1,1,1,.12f));
        renderer_.text(L"\uE721",rect(59,29,81,56),15,ink,false,false,true);
        renderer_.text(query_.empty()?L"Поиск приложений…":query_,rect(94,29,width_-56,56),14,ink);
        const float cell=(width_-2*gridInset_)/columns_;
        const float iconHalf=21.f*monitor_.dpi/layoutDpi_;
        const float captionSize=12.f*monitor_.dpi/layoutDpi_;
        for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n) {
            const auto& app=items_[visible_[page_*capacity+n]];
            float left=gridInset_+float(n%columns_)*cell,top=gridTop_+float(n/columns_)*rowHeight_;
            float middle=left+cell/2;
            const float iconTop=top+24-iconHalf;
            if(app.bitmap) renderer_.dc->DrawBitmap(app.bitmap.Get(),rect(middle-iconHalf,iconTop,middle+iconHalf,iconTop+2*iconHalf));
            auto cutoff=app.name.size()>18?app.name.rfind(L' ',17):std::wstring::npos;
            if(cutoff!=std::wstring::npos) {
                renderer_.text(app.name.substr(0,cutoff),rect(left+4,top+46,left+cell-4,top+60),captionSize,ink,false,true);
                auto line=app.name.substr(cutoff+1);
                if(line.size()>18) line=line.substr(0,17)+L"…";
                renderer_.text(line,rect(left+4,top+60,left+cell-4,top+74),captionSize,ink,false,true);
            } else {
                auto label=app.name.size()>18?app.name.substr(0,17)+L"…":app.name;
                renderer_.text(label,rect(left+4,top+46,left+cell-4,top+66),captionSize,ink,false,true);
            }
        }
        if(visible_.empty()) renderer_.text(loaded_?L"Приложения не найдены":L"Загрузка приложений…",rect(25,92,width_-25,141),16,ink);
        if(visible_.size()>capacity) {
            auto pages=std::to_wstring(page_+1)+L" / "+std::to_wstring((visible_.size()+capacity-1)/capacity);
            renderer_.text(pages,rect(width_-95,height_-29,width_-12,height_-4),13,ink);
        }
    });
    check(root_->AddVisual(panel_.visual.Get(),TRUE,nullptr));
    renderer_.commit();
}
void Launcher::fade(float from,float to) {
    if(!effect_) {check(renderer_.comp->CreateEffectGroup(&effect_));check(root_->SetEffect(effect_.Get()));}
    from_=from;to_=to;started_=frameTime();moving_=true;
    frame(started_);
    PostMessageW(host_,msgRequestFrame,0,0);
}
bool Launcher::frame(double now) {
    if(!moving_) return false;
    double t=(now-started_)/.18;
    opacity_=std::lerp(from_,to_,float(springProgress(t)));
    check(effect_->SetOpacity(opacity_));
    check(panel_.visual->SetOffsetY((1-opacity_)*px(12,monitor_.dpi)));
    renderer_.commit();
    moving_=t<1;
    if(!moving_ && closing_) hide();
    return moving_;
}
void Launcher::backdrop() {
    if(visible()) glass_.render(pane_,window_,root_.Get(),float(px(28,monitor_.dpi)));
}
void Launcher::hide() {
    if (!window_) return;
    const bool returnFocus=GetForegroundWindow()==window_ && IsWindowVisible(previousForeground_);
    closing_=true;
    ShowWindow(window_,SW_HIDE);
    if(returnFocus) SetForegroundWindow(previousForeground_);
    moving_=closing_=false;opacity_=0;
}
void Launcher::close() {
    if(closing_) return;
    closing_=true;fade(opacity_,0);
}
void Launcher::launch(size_t index) {
    if(index>=visible_.size()) return;
    PIDLIST_ABSOLUTE pidl{};
    if(SUCCEEDED(SHParseDisplayName(items_[visible_[index]].path.c_str(),nullptr,&pidl,0,nullptr))) {
        SHELLEXECUTEINFOW cmd{sizeof(cmd)};
        cmd.hwnd=window_;cmd.fMask=SEE_MASK_IDLIST;cmd.lpIDList=pidl;cmd.nShow=SW_SHOWNORMAL;
        const auto opened=ShellExecuteExW(&cmd);
        CoTaskMemFree(pidl);
        if(opened) hide();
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
    case WM_NCHITTEST:return glassHitTest(window_,l,28);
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
        float x=GET_X_LPARAM(l)*96.f/layoutDpi_,y=GET_Y_LPARAM(l)*96.f/layoutDpi_;
        if(x>=gridInset_ && x<width_-gridInset_ && y>=gridTop_ && y<gridTop_+rows_*rowHeight_) {
            size_t row=size_t((y-gridTop_)/rowHeight_),column=size_t((x-gridInset_)*columns_/(width_-2*gridInset_));
            launch(page_*columns_*rows_+row*columns_+column);
        }
        return 0;
    }
    }
    return DefWindowProcW(window_,msg,w,l);
}
