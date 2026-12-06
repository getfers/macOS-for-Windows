#include "Launcher.h"
#include "Glass.h"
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
Launcher::Launcher(Renderer& renderer,HWND host) : host_(host),renderer_(renderer) {}
Launcher::~Launcher() { if (window_) DestroyWindow(window_); }
void Launcher::enumerate() {
    items_.clear();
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
        if(known.insert(key).second) items_.push_back({name,path});
    };
    for (ComPtr<IShellItem> item;apps && apps->Next(1,item.ReleaseAndGetAddressOf(),nullptr)==S_OK;) {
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
        while(file!=end && !error) {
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
    std::stable_sort(items_.begin(),items_.end(),[](const auto& a,const auto& b){
        return CompareStringOrdinal(a.name.c_str(),-1,b.name.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
}
void Launcher::toggle(const Monitor& monitor,int dockTop) {
    if (window_ && IsWindowVisible(window_) && !closing_) {close();return;}
    if (!window_) {
        static ATOM type=[]{
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=proc;
            cls.lpszClassName=L"macOS-for-Windows.Launcher";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            return RegisterClassW(&cls);
        }();
        require(type!=0);
        require(CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,MAKEINTATOM(type),
            L"Пуск",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),this)!=nullptr);
        applyAcrylic(window_);
        check(renderer_.comp->CreateTargetForHwnd(window_,TRUE,&target_));
        check(renderer_.comp->CreateVisual(&root_));
        check(target_->SetRoot(root_.Get()));
    }
    closing_=false;KillTimer(window_,1);
    enumerate();query_.clear();page_=0;monitor_=monitor;
    const auto& b=monitor.bounds;
    const int bottom=dockTop-14;
    width_=std::min(760.f,(b.right-b.left)*96.f/monitor.dpi-24);
    height_=std::min(455.f,(bottom-b.top)*96.f/monitor.dpi-12);
    columns_=std::clamp(int((width_-32)/90),1,6);
    rows_=std::clamp(int((height_-gridTop_-28)/rowHeight_),1,4);
    int w=px(width_,monitor.dpi),h=px(height_,monitor.dpi);
    require(SetWindowPos(window_,HWND_TOPMOST,b.left+(b.right-b.left-w)/2,bottom-h,w,h,SWP_NOACTIVATE));
    clipGlass(window_,0,0,w,h,px(23,monitor.dpi));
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
        paintGlass(renderer_,width_,height_,23);
        renderer_.rounded(rect(28,19,width_-28,49),14,D2D1::ColorF(1,1,1,.10f));
        renderer_.text(L"⌕",rect(40,19,62,49),18,ink);
        renderer_.text(query_.empty()?L"Поиск приложений…":query_,rect(68,19,width_-42,49),14,ink);
        const float cell=(width_-32)/columns_;
        for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n) {
            const auto& app=items_[visible_[page_*capacity+n]];
            float left=16+float(n%columns_)*cell,top=gridTop_+float(n/columns_)*rowHeight_;
            float middle=left+cell/2;
            renderer_.shellIcon(app.path,rect(middle-24,top+3,middle+24,top+51));
            auto cutoff=app.name.size()>18?app.name.rfind(L' ',17):std::wstring::npos;
            if(cutoff!=std::wstring::npos) {
                renderer_.text(app.name.substr(0,cutoff),rect(left+4,top+51,left+cell-4,top+65),12,ink,false,true);
                auto line=app.name.substr(cutoff+1);
                if(line.size()>18) line=line.substr(0,17)+L"…";
                renderer_.text(line,rect(left+4,top+65,left+cell-4,top+79),12,ink,false,true);
            } else {
                auto label=app.name.size()>18?app.name.substr(0,17)+L"…":app.name;
                renderer_.text(label,rect(left+4,top+51,left+cell-4,top+70),12,ink,false,true);
            }
        }
        if(visible_.empty()) renderer_.text(L"Приложения не найдены",rect(25,92,width_-25,141),16,ink);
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
    ComPtr<IDCompositionAnimation> slide;
    check(renderer_.comp->CreateAnimation(&slide));
    const float lift=float(px(12,monitor_.dpi));
    const float shift=-delta*lift;
    check(slide->AddCubic(0,(1-from)*lift,0,3*shift/(duration*duration),-2*shift/(duration*duration*duration)));
    check(slide->End(duration,(1-to)*lift));
    check(root_->SetOffsetY(slide.Get()));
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
    case WM_SIZE:
        if(width_>0) clipGlass(window_,0,0,LOWORD(l),HIWORD(l),px(23,monitor_.dpi));
        return 0;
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
        if(x>=16 && x<width_-16 && y>=gridTop_ && y<gridTop_+rows_*rowHeight_) {
            size_t row=size_t((y-gridTop_)/rowHeight_),column=size_t((x-16)*columns_/(width_-32));
            launch(page_*columns_*rows_+row*columns_+column);
        }
        return 0;
    }
    }
    return DefWindowProcW(window_,msg,w,l);
}
