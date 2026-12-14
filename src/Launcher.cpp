#include "Launcher.h"
#include "Glass.h"
#include "FrameClock.h"
#include "InstalledApps.h"
#include <shobjidl.h>
#include <propkey.h>


namespace {
constexpr UINT checkActivation=WM_APP+1;
auto rect(float l,float t,float r,float b) {return D2D1::RectF(l,t,r,b);}
std::wstring fold(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(),static_cast<DWORD>(text.size()));
    return text;
}
constexpr const wchar_t* categoryNames[]{
    L"Другое",L"Производительность",L"Служебные программы",
    L"Средства разработчика",L"Игры",L"Развлечения",
    L"Креативность",L"Специальные возможности",L"Информация и чтение"
};
constexpr auto ink=D2D1_COLOR_F{.94f,.97f,1,1};
bool contains(D2D1_RECT_F bounds,float x,float y) {
    return x>=bounds.left && x<bounds.right && y>=bounds.top && y<bounds.bottom;
}
void glassTile(Renderer& gpu,D2D1_RECT_F bounds,float radius,float opacity=.11f) {
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,opacity));
    gpu.rounded(bounds,radius,D2D1::ColorF(1,1,1,.20f),true);
}
}
Launcher::Category Launcher::classify(std::wstring metadata) {
    metadata=fold(std::move(metadata));
    auto any=[&](std::initializer_list<std::wstring_view> words) {
        return std::any_of(words.begin(),words.end(),[&](auto word){return metadata.find(word)!=std::wstring::npos;});
    };
    if(any({L"accessibility",L"ease of access",L"narrator",L"magnifier",L"onscreen keyboard",
            L"on-screen keyboard",L"nvda",L"специальные возможности",L"экранная лупа",L"экранный диктор",L"экранная клавиатура"}))
        return Category::accessibility;
    if(any({L"developer",L"visual studio",L"vscode",L"windows terminal",L"powershell",L"python",L"github",
            L"docker",L"jetbrains",L"arduino",L"mingw",L"android studio",L"командная строка",L"терминал",L"разработчик"}))
        return Category::developer;
    if(any({L"steam",L"xbox",L"epic games",L"gog galaxy",L"minecraft",L"roblox",L"solitaire",L"gamebar",
            L"games",L"gaming",L"игры",L"пасьянс"})) return Category::games;
    if(any({L"creative",L"photoshop",L"illustrator",L"gimp",L"blender",L"inkscape",L"krita",L"paint",
            L"photos",L"photo",L"camera",L"obs studio",L"audacity",L"davinci",L"фотограф",L"камера",L"рисован"}))
        return Category::creativity;
    if(any({L"entertainment",L"spotify",L"netflix",L"youtube",L"vlc",L"media player",L"music",
            L"video",L"cinema",L"музык",L"видео",L"кино",L"проигрыватель"})) return Category::entertainment;
    if(any({L"news",L"reader",L"kindle",L"calibre",L"wikipedia",L"firefox",L"chrome",L"brave",
            L"msedge",L"browser",L"librewolf",L"новости",L"чтение",L"справка",L"браузер"})) return Category::reading;
    if(any({L"productivity",L"office",L"microsoft word",L"excel",L"powerpoint",L"onenote",L"outlook",
            L"notepad",L"notion",L"calendar",L"mail",L"teams",L"slack",L"telegram",L"discord",
            L"календар",L"почта",L"блокнот",L"заметки"})) return Category::productivity;
    if(any({L"utilities",L"system tools",L"calculator",L"explorer",L"settings",L"task manager",L"security",
            L"winrar",L"7-zip",L"nvidia",L"snipping",L"powertoys",L"калькулятор",L"проводник",L"параметры",
            L"диспетчер задач",L"безопасность",L"служебные",L"ножницы"})) return Category::utilities;
    return Category::other;
}
Launcher::Launcher(Renderer& renderer,Glass& glass,HWND host)
    : load_(std::make_shared<Load>()),host_(host),renderer_(renderer),glass_(glass) {
    homeWorker_=std::jthread([load=load_,host](std::stop_token stop){
        if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE))) return;
        struct Apartment {~Apartment(){CoUninitialize();}} apartment;
        Home cache;
        fs::file_time_type stamp{};
        const auto readIcons=[&](auto& tiles) {
            for(auto& tile:tiles) {
                if(stop.stop_requested()) return;
                if(auto icon=Renderer::loadShellIcon(tile.path))
                    tile.icon={icon,[](void* h){DestroyIcon(static_cast<HICON>(h));}};
            }
        };
        while(!stop.stop_requested()) {
            try {
                const auto next=startLayoutStamp();
                if(cache.pins.empty() || next!=stamp) {
                    auto pins=startPins(stop);
                    readIcons(pins);
                    cache.pins=std::move(pins);stamp=next;
                }
                cache.recent=recommendations(stop);
                readIcons(cache.recent);
            } catch(const std::exception&) {}
            if(stop.stop_requested()) return;
            std::unique_lock lock(load->lock);
            load->home=cache;
            PostMessageW(host,msgLauncherReady,0,0);
            load->wake.wait(lock,stop,[&]{return load->refresh;});
            load->refresh=false;
        }
    });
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
        std::array<size_t,size_t(Category::count)> previewCount{};
        std::vector<size_t> preview,remaining;
        // Make the nine cards useful as soon as possible. Each card can show
        // up to seven icons before the rest of the catalog becomes available.
        for(size_t i=0;i<items.size();++i) {
            if(previewCount[size_t(items[i].category)]++<7) preview.push_back(i);
            else remaining.push_back(i);
        }
        preview.insert(preview.end(),remaining.begin(),remaining.end());
        for(size_t start=0;start<preview.size() && !stop.stop_requested();start+=12) {
            std::vector<std::pair<size_t,std::shared_ptr<void>>> batch;
            const auto end=std::min(start+12,preview.size());
            for(size_t i=start;i<end && !stop.stop_requested();++i) {
                const auto index=preview[i];
                const auto& item=items[index];
                // A store's launch URI isn't a file or an icon source.
                auto icon=storeGameUrl(item.path)?nullptr:Renderer::loadShellIcon(item.path);
                if(!icon && !item.iconPath.empty() && item.iconPath!=item.path) icon=Renderer::loadShellIcon(item.iconPath);
                if(!icon && !item.shortcut.empty()) icon=Renderer::loadShellIcon(item.shortcut);
                if(!icon && !item.appId.empty()) icon=Renderer::loadShellIcon(L"shell:AppsFolder\\"+item.appId);
                if(icon)
                    batch.emplace_back(index,std::shared_ptr<void>(icon,[](void* h){DestroyIcon(static_cast<HICON>(h));}));
            }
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
    std::map<std::wstring,size_t> known;
    std::map<std::wstring,size_t> knownNames;
    auto add=[&](const std::wstring& name,const std::wstring& path,IShellItem* item,bool game=false,
                 const std::wstring& iconPath=std::wstring{}) {
        if(name.empty() || path.empty()) return;
        auto key=fold(path);
        std::wstring metadata=name+L" "+path;
        ComPtr<IShellItem2> details;
        PWSTR id{};
        if(item && SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&details))) &&
           SUCCEEDED(details->GetString(PKEY_AppUserModel_ID,&id)) && id && *id)
        {
            key=L"appid:"+fold(id);
            metadata+=L" "+std::wstring(id);
        }
        std::wstring appId=id?id:L"";
        CoTaskMemFree(id);
        const bool shortcut=samePath(fs::path(path).extension(),L".lnk") || samePath(fs::path(path).extension(),L".url");
        auto [seen,added]=known.try_emplace(key,items.size());
        if(!added) {
            auto& previous=items[seen->second];
            if(shortcut && previous.shortcut.empty()) previous.shortcut=path;
            return;
        }
        PROPVARIANT categories{};
        if(details && SUCCEEDED(details->GetProperty(PKEY_Category,&categories))) {
            if(categories.vt==(VT_VECTOR|VT_LPWSTR)) {
                for(ULONG i=0;i<categories.calpwstr.cElems;++i)
                    if(auto tag=categories.calpwstr.pElems[i]) metadata+=L" "+std::wstring(tag);
            } else if(categories.vt==VT_LPWSTR && categories.pwszVal) metadata+=L" "+std::wstring(categories.pwszVal);
        }
        PropVariantClear(&categories);
        knownNames.try_emplace(fold(name),items.size());
        items.push_back({name,path,fold(name),std::move(appId),shortcut?path:L"",iconPath,
                         game?Category::games:classify(std::move(metadata)),{}});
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
    for(const auto* folderId:{&FOLDERID_Programs,&FOLDERID_CommonPrograms,&FOLDERID_Desktop,&FOLDERID_PublicDesktop}) {
        PWSTR path{};
        if(FAILED(SHGetKnownFolderPath(*folderId,KF_FLAG_DONT_VERIFY,nullptr,&path))) continue;
        std::error_code error;
        const bool desktop=folderId==&FOLDERID_Desktop || folderId==&FOLDERID_PublicDesktop;
        fs::recursive_directory_iterator file(path,fs::directory_options::skip_permission_denied,error),end;
        CoTaskMemFree(path);
        while(!stop.stop_requested() && file!=end && !error) {
            const auto shortcut=file->path();
            if(desktop) file.disable_recursion_pending();
            const bool url=samePath(shortcut.extension(),L".url");
            bool game=false;
            if(url && file->is_regular_file(error)) {
                wchar_t target[2048]{};
                GetPrivateProfileStringW(L"InternetShortcut",L"URL",L"",target,ARRAYSIZE(target),shortcut.c_str());
                game=storeGameUrl(fold(target));
            }
            if(((!desktop && url) || samePath(shortcut.extension(),L".lnk") ||
                samePath(shortcut.extension(),L".exe") || game) &&
                file->is_regular_file(error)) {
                SHFILEINFOW shell{};
                auto name=SHGetFileInfoW(shortcut.c_str(),0,&shell,sizeof(shell),SHGFI_DISPLAYNAME)?
                          std::wstring(shell.szDisplayName):shortcut.stem().wstring();
                ComPtr<IShellItem> link;
                SHCreateItemFromParsingName(shortcut.c_str(),nullptr,IID_PPV_ARGS(&link));
                add(name,shortcut.wstring(),link.Get(),game);
            }
            if(!error) file.increment(error);
        }
    }
    for(const auto& app:installedApps(stop)) {
        const auto existing=knownNames.find(fold(app.name));
        if(existing!=knownNames.end()) {
            auto& item=items[existing->second];
            // Merge store metadata into a matching shortcut, retaining its native icon.
            if(app.game && !item.shortcut.empty() && !storeGameUrl(item.path)) {
                item.category=Category::games;
                item.iconPath=app.icon;
                if(item.path==item.shortcut) item.path=app.path;
                continue;
            }
            if(!app.game && !item.shortcut.empty()) continue;
        }
        add(app.name,app.path,nullptr,app.game,app.icon);
    }
    std::stable_sort(items.begin(),items.end(),[](const auto& a,const auto& b){
        return CompareStringOrdinal(a.name.c_str(),-1,b.name.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
    return items;
}
void Launcher::refreshHome() {
    std::lock_guard lock(load_->lock);
    load_->refresh=true;load_->wake.notify_one();
}
void Launcher::prepare() {
    bool redraw=false;
    std::optional<Home> home;
    std::vector<std::pair<size_t,std::shared_ptr<void>>> icons;
    {
        std::lock_guard lock(load_->lock);
        if(load_->ready) {
            items_=std::move(*load_->ready);
            load_->ready.reset();
            for(auto& group:groups_) group.clear();
            for(size_t i=0;i<items_.size();++i) groups_[size_t(items_[i].category)].push_back(i);
            loaded_=redraw=true;
        }
        icons.swap(load_->icons);home.swap(load_->home);
    }
    if(home) {
        auto convert=[&](const ShellTile& tile) {
            AppItem app{tile.name,tile.path,fold(tile.name),{}, {},{},Category::other,{}};
            if(tile.icon) app.bitmap=renderer_.iconBitmap(CopyIcon(static_cast<HICON>(tile.icon.get())));
            return app;
        };
        auto previous=std::move(pinned_);
        pinned_.clear();recent_.clear();details_.clear();
        for(const auto& item:home->pins) {
            const auto cached=std::find_if(previous.begin(),previous.end(),[&](const auto& app){
                return app.path==item.path && app.name==item.name && app.bitmap;
            });
            pinned_.push_back(cached==previous.end()?convert(item):std::move(*cached));
        }
        for(const auto& [app,tick]:opened_) {
            if(GetTickCount64()-tick>3600000) continue;
            recent_.push_back(app);
            details_.push_back(L"Недавно открыто · Пуск");
        }
        for(const auto& item:home->recent) {
            if(recent_.size()>=6) break;
            if(std::any_of(recent_.begin(),recent_.end(),[&](const auto& app){return samePath(app.path,item.path);}))
                continue;
            recent_.push_back(convert(item));
            details_.push_back(item.detail);
        }
        homeLoaded_=true;redraw=redraw || showingHome();
    }
    const auto capacity=appCapacity();
    const auto start=visible_.begin()+std::min(page_*capacity,visible_.size());
    const auto end=visible_.begin()+std::min((page_+1)*capacity,visible_.size());
    for(auto& [index,icon]:icons) {
        items_[index].bitmap=renderer_.iconBitmap(CopyIcon(static_cast<HICON>(icon.get())));
        redraw=redraw || (!showingHome() && (showingCategories() || std::find(start,end,index)!=end));
    }
    if(visible() && redraw) draw();
}
void Launcher::toggle(const Monitor& monitor) {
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
    home_=true;categoryView_=true;
    if(homeLoaded_) refreshHome();
    query_.clear();launchError_.clear();category_.reset();page_=0;
    KillTimer(window_,1);searchActive_=searchMoving_=caret_=false;searchLevel_=0;
    place(monitor);
    renderer_.batch([&]{draw();fade(IsWindowVisible(window_)?opacity_:0.f,1);});
    ShowWindow(window_,SW_SHOWNOACTIVATE);
    focusWindow();
    PostMessageW(host_,msgWindows,0,0);
}
void Launcher::place(const Monitor& monitor) {
    const auto& b=monitor.bounds;
    const int w=b.right-b.left,h=b.bottom-b.top;
    layoutDpi_=monitor.dpi;
    width_=w*96.f/layoutDpi_*.88f;
    height_=h*96.f/layoutDpi_;
    columns_=std::clamp(int(width_/110),1,7);
    gridTop_=std::max(86.f,height_*.09f);
    gridBottom_=std::max(gridTop_+1,height_*.95f);
    offsetX_=(w-px(width_,layoutDpi_))/2;
    require(SetWindowPos(window_,HWND_TOPMOST,b.left,b.top,w,h,SWP_NOACTIVATE));
    glass_.render(pane_,window_,root_.Get(),0);
}
void Launcher::moveTo(const Monitor& monitor) {
    if(!visible()) return;
    const bool focused=GetForegroundWindow()==window_;
    place(monitor);
    draw();
    if(focused && !closing_) focusWindow();
}
void Launcher::focusWindow() {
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
int Launcher::categoryRows() const {
    if(!columns_) return 0;
    const int needed=(int(groups_.size())+columns_-1)/columns_;
    return std::clamp(int((gridBottom_-gridTop_)/118),1,needed);
}
size_t Launcher::categoryCapacity() const {
    return size_t(columns_*categoryRows());
}
int Launcher::appRows() const {
    return std::clamp(int((gridBottom_-appGridTop())/104),1,5);
}
float Launcher::appRowHeight() const {
    return std::max(1.f,(gridBottom_-appGridTop())/appRows());
}
size_t Launcher::appCapacity() const {
    return size_t(columns_*appRows());
}
D2D1_RECT_F Launcher::appSlot(size_t slot) const {
    const float step=width_/columns_;
    const float cx=(float(slot%columns_)+.5f)*step;
    const float height=appRowHeight();
    const float cy=appGridTop()+(float(slot/columns_)+.5f)*height;
    const float half=std::min(step*.45f,64.f),halfHeight=std::min(height*.47f,52.f);
    return rect(cx-half,cy-halfHeight,cx+half,cy+halfHeight);
}
float Launcher::recentTop() const {
    // Leave room for the visible Dock, including its hover animation.
    const float h=std::max(248.f,height_-gridTop_-100.f);
    return gridTop_+h*.61f;
}
size_t Launcher::homeCapacity() const {
    const auto columns=std::clamp(int(width_/110),1,6);
    const int rows=std::clamp(int((recentTop()-gridTop_-42)/85),1,3);
    return size_t(rows*columns);
}
D2D1_RECT_F Launcher::homeSlot(size_t slot,bool recent) const {
    const float width=std::min(width_,1160.f);
    const int columns=recent?std::clamp(int(width/260),1,3):std::clamp(int(width_/110),1,6);
    const float pitch=width/columns;
    const float cx=width_/2-width/2+(float(slot%columns)+.5f)*pitch;
    const float top=recent?recentTop()+38:gridTop_+38;
    const int rows=recent?(6+columns-1)/columns:int(homeCapacity()/columns);
    const float bottom=recent?height_-92:recentTop()-10;
    const float step=std::max(1.f,(bottom-top)/rows);
    const float cy=top+(float(slot/columns)+.5f)*step;
    const float half=recent?std::max(1.f,pitch/2-6):std::min(76.f,pitch*.45f);
    const float dy=std::min(recent?36.f:60.f,step*.45f);
    return rect(cx-half,cy-dy,cx+half,cy+dy);
}
void Launcher::drawHome() {
    const float left=(width_-std::min(width_,1160.f))/2;
    const auto heading=[&](const wchar_t* text,float top) {
        renderer_.text(text,rect(left+6,top,width_-left,top+30),21,ink,true);
    };
    heading(L"Закреплённые",gridTop_);
    heading(L"Рекомендуемые",recentTop());
    const size_t count=homeCapacity();
    if(pinned_.empty()) renderer_.text(homeLoaded_?L"Нет закреплённых приложений":L"Загрузка закреплений…",
        rect(left,gridTop_+45,width_-left,recentTop()-10),15,ink,false,true);
    for(size_t n=0;n<count && page_*count+n<pinned_.size();++n) {
        const auto& item=pinned_[page_*count+n];
        const auto b=homeSlot(n,false);
        const float cx=(b.left+b.right)/2;
        const float side=std::clamp(std::min(b.right-b.left-8,b.bottom-b.top-26),12.f,64.f);
        const float y=(b.top+b.bottom-side-24)/2;
        drawIcon(item,rect(cx-side/2,y,cx+side/2,y+side));
        auto name=item.name;
        if(name.size()>19) name=name.substr(0,18)+L"…";
        renderer_.text(name,rect(b.left,y+side+4,b.right,y+side+24),14,ink,false,true);
    }
    if(recent_.empty()) renderer_.text(homeLoaded_?L"Пока нет недавних элементов":L"Загрузка…",
        rect(left,recentTop()+42,width_-left,recentTop()+84),15,ink,false,true);
    for(size_t i=0;i<recent_.size();++i) {
        const auto b=homeSlot(i,true);
        const float cy=(b.top+b.bottom)/2;
        const float side=std::clamp(b.bottom-b.top-12,12.f,42.f);
        glassTile(renderer_,b,std::min(17.f,(b.bottom-b.top)*.4f),.10f);
        drawIcon(recent_[i],rect(b.left+12,cy-side/2,b.left+12+side,cy+side/2));
        const float x=b.left+side+24;
        const bool detail=b.bottom-b.top>=40;
        renderer_.text(recent_[i].name,rect(x,detail?cy-20:b.top,b.right-10,detail?cy+2:b.bottom),14,ink,true);
        if(detail) renderer_.text(details_[i],rect(x,cy+2,b.right-10,cy+20),12,
                                  D2D1::ColorF(.82f,.86f,.94f));
    }
}
size_t Launcher::pageCount() const {
    if(showingHome()) {
        const auto count=homeCapacity();
        return std::max<size_t>(1,(pinned_.size()+count-1)/count);
    }
    const auto capacity=showingCategories()?categoryCapacity():appCapacity();
    const size_t total=showingCategories()?groups_.size():visible_.size();
    return capacity?std::max(size_t(1),(total+capacity-1)/capacity):1;
}
D2D1_RECT_F Launcher::viewButton() const {
    if(showingHome()) {
        const float right=(width_+std::min(width_,1160.f))/2-6;
        return rect(right-96,gridTop_,right,gridTop_+30);
    }
    return rect(width_-129,46,width_,76);
}
D2D1_RECT_F Launcher::searchField() const {
    const float half=std::clamp(width_/2-140,36.f,174.f);
    // The centered Island occupies the first 38 DIPs, including its top margin.
    return rect(width_/2-half-7*searchLevel_,46-searchLevel_,width_/2+half+7*searchLevel_,76+searchLevel_);
}
D2D1_RECT_F Launcher::categoryCell(size_t slot) const {
    const size_t row=slot/columns_;
    const size_t first=page_*categoryCapacity()+row*columns_;
    const size_t count=std::min(size_t(columns_),groups_.size()-first);
    const float step=width_/columns_,rowHeight=(gridBottom_-gridTop_)/categoryRows();
    const float cx=(width_-count*step)/2+(float(slot%columns_)+.5f)*step;
    const float half=std::min(82.f,step*.43f),height=std::clamp(rowHeight-26,32.f,138.f);
    const float y=gridTop_+(row+.5f)*rowHeight-(height+25)/2;
    return rect(cx-half,y,cx+half,y+height);
}
D2D1_RECT_F Launcher::backButton() const {
    if(!category_) return rect(0,46,90,76);
    return rect(0,gridTop_,90,gridTop_+27);
}
void Launcher::drawIcon(const AppItem& app,D2D1_RECT_F bounds) {
    if(app.bitmap) {renderer_.dc->DrawBitmap(app.bitmap.Get(),bounds);return;}
    const float side=std::min(bounds.right-bounds.left,bounds.bottom-bounds.top);
    glassTile(renderer_,bounds,side*.23f,.23f);
    renderer_.text(app.category==Category::games?L"\uE7FC":L"\uECAA",bounds,std::max(5.f,side*.49f),ink,false,true,true);
}
void Launcher::drawCategories() {
    const size_t capacity=categoryCapacity();
    for(size_t n=0;n<capacity && page_*capacity+n<groups_.size();++n) {
        const auto i=page_*capacity+n;
        const auto bounds=categoryCell(n);
        const auto& group=groups_[i];
        glassTile(renderer_,bounds,19,group.empty()?.06f:.12f);
        const float middle=(bounds.left+bounds.right)/2;
        const float cell=std::clamp(std::min((bounds.bottom-bounds.top-14)/2-4,(bounds.right-bounds.left-18)/2),12.f,52.f);
        const float pitch=cell+7;
        for(size_t slot=0;slot<std::min(group.size(),size_t(4));++slot) {
            const float x=middle-(cell+pitch)/2+float(slot%2)*pitch;
            const float y=(bounds.top+bounds.bottom-cell-pitch)/2+float(slot/2)*pitch;
            if(slot==3 && group.size()>4) {
                glassTile(renderer_,rect(x,y,x+cell,y+cell),8,.12f);
                for(size_t mini=0;mini<4 && mini+3<group.size();++mini) {
                    const float half=cell/2;
                    const float mx=x+float(mini%2)*half,my=y+float(mini/2)*half;
                    drawIcon(items_[group[mini+3]],rect(mx+3,my+3,mx+half-2,my+half-2));
                }
            } else drawIcon(items_[group[slot]],rect(x+2,y+2,x+cell-2,y+cell-2));
        }
        renderer_.text(categoryNames[i],rect(bounds.left-4,bounds.bottom+1,bounds.right+4,bounds.bottom+23),
                       14,group.empty()?D2D1::ColorF(.82f,.86f,.93f):ink,true,true);
    }
}
void Launcher::openCategory(Category category) {
    category_=category;
    page_=0;
    draw();
}
void Launcher::goBack() {
    if(!category_) home_=true;
    category_.reset();
    query_.clear();
    page_=0;
    draw();
}
void Launcher::draw() {
    const auto term=fold(query_);
    visible_.clear();
    for(size_t i=0;i<items_.size();++i)
        if((!term.empty() || !category_ || items_[i].category==*category_) &&
           items_[i].searchName.find(term)!=std::wstring::npos) visible_.push_back(i);
    const auto capacity=appCapacity();
    page_=std::min(page_,pageCount()-1);
    const SIZE size{px(width_,layoutDpi_),px(height_,layoutDpi_)};
    if(!panel_.visual || panelSize_.cx!=size.cx || panelSize_.cy!=size.cy) {
        if(panel_.visual) check(root_->RemoveVisual(panel_.visual.Get()));
        panel_=renderer_.surface(size.cx,size.cy);
        panelSize_=size;
        check(root_->AddVisual(panel_.visual.Get(),TRUE,nullptr));
    }
    renderer_.paint(panel_,size.cx,size.cy,layoutDpi_,[&]{
        const auto view=viewButton();
        glassTile(renderer_,view,13.5f);
        renderer_.text(showingHome()?L"Все  ›":categoryView_?L"Вид: Категория":L"Вид: Список",view,13,ink,true,true);
        if(!home_ && !category_) {
            glassTile(renderer_,backButton(),13);
            renderer_.text(L"‹  Назад",backButton(),13,ink,true,true);
        }
        if(category_) {
            const auto back=backButton();
            glassTile(renderer_,back,13);
            renderer_.text(L"‹  Все",back,12,ink,true,true);
            renderer_.text(query_.empty()?categoryNames[size_t(*category_)]:L"Результаты поиска",
                           rect(width_*.25f,back.top,width_*.75f,back.bottom),17,ink,true,true);
        }
        if(showingHome()) drawHome();
        else if(showingCategories() && loaded_) drawCategories();
        else {
            const float captionSize=14.f;
            for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n) {
                const auto& app=items_[visible_[page_*capacity+n]];
                const auto bounds=appSlot(n);
                const float left=bounds.left,right=bounds.right,top=bounds.top;
                const float middle=(left+right)/2;
                const float iconHalf=std::clamp((bounds.bottom-top-32)/2,12.f,34.f);
                drawIcon(app,rect(middle-iconHalf,top,middle+iconHalf,top+2*iconHalf));
                const float labelTop=top+2*iconHalf+3;
                auto cutoff=app.name.size()>18?app.name.rfind(L' ',17):std::wstring::npos;
                if(cutoff!=std::wstring::npos) {
                    renderer_.text(app.name.substr(0,cutoff),rect(left,labelTop,right,labelTop+15),captionSize,ink,false,true);
                    auto line=app.name.substr(cutoff+1);
                    if(line.size()>18) line=line.substr(0,17)+L"…";
                    renderer_.text(line,rect(left,labelTop+15,right,labelTop+30),captionSize,ink,false,true);
                } else {
                    auto label=app.name.size()>18?app.name.substr(0,17)+L"…":app.name;
                    renderer_.text(label,rect(left,labelTop,right,labelTop+18),captionSize,ink,false,true);
                }
            }
            if(visible_.empty()) renderer_.text(loaded_?L"Приложения не найдены":L"Загрузка приложений…",rect(25,appGridTop(),width_-25,appGridTop()+55),16,ink,false,true);
        }
        if(!launchError_.empty()) renderer_.text(launchError_,rect(26,height_-28,width_-100,height_-4),13,ink);
        if(pageCount()>1) {
            auto pages=std::to_wstring(page_+1)+L" / "+std::to_wstring(pageCount());
            const float top=showingHome()?height_-90:gridBottom_;
            renderer_.text(pages,rect(width_/2-45,top,width_/2+45,top+20),13,ink,false,true);
        }
    });
    check(panel_.visual->SetOffsetX(float(offsetX_)));
    check(panel_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
    drawSearch();renderer_.commit();
}
void Launcher::drawSearch() {
    auto field=searchField();
    const float layerWidth=std::min(width_,390.f),origin=(width_-layerWidth)/2;
    const SIZE size{px(layerWidth,layoutDpi_),px(86,layoutDpi_)};
    if(!searchLayer_.visual || searchSize_.cx!=size.cx || searchSize_.cy!=size.cy) {
        if(searchLayer_.visual) check(root_->RemoveVisual(searchLayer_.visual.Get()));
        searchLayer_=renderer_.surface(size.cx,size.cy);searchSize_=size;
        check(root_->AddVisual(searchLayer_.visual.Get(),TRUE,nullptr));
    }
    check(searchLayer_.visual->SetOffsetX(float(offsetX_+px(origin,layoutDpi_))));
    check(searchLayer_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
    field.left-=origin;field.right-=origin;
    renderer_.paint(searchLayer_,size.cx,size.cy,layoutDpi_,[&]{
        if(searchLevel_>0) for(float spread:{5.f,3.f,1.f}) {
            renderer_.rounded(rect(field.left-spread,field.top-spread,field.right+spread,field.bottom+spread),
                16+spread,D2D1::ColorF(.64f,.83f,1,.04f*searchLevel_));
        }
        glassTile(renderer_,field,15,.11f+.11f*searchLevel_);
        if(searchLevel_>0) renderer_.rounded(field,15,D2D1::ColorF(.78f,.9f,1,.64f*searchLevel_),true);
        renderer_.text(L"\uE721",rect(field.left+12,field.top,field.left+34,field.bottom),15,ink,false,false,true);
        const auto label=rect(field.left+38,field.top,field.right-10,field.bottom);
        if(query_.empty() && !searchActive_) renderer_.text(L"Поиск приложений…",label,14,ink);
        else renderer_.searchText(query_,label,ink,searchActive_ && caret_);
    });
}
void Launcher::setSearchActive(bool active) {
    if(searchActive_==active) return;
    searchActive_=active;caret_=active;
    searchFrom_=searchLevel_;searchStarted_=frameTime();searchMoving_=true;
    KillTimer(window_,1);
    if(active && GetCaretBlinkTime()!=INFINITE) SetTimer(window_,1,std::max(100u,GetCaretBlinkTime()),nullptr);
    drawSearch();renderer_.commit();PostMessageW(host_,msgRequestFrame,0,0);
}
void Launcher::fade(float from,float to) {
    if(!effect_) {check(renderer_.comp->CreateEffectGroup(&effect_));check(root_->SetEffect(effect_.Get()));}
    from_=from;to_=to;started_=frameTime();moving_=true;
    frame(started_);
    PostMessageW(host_,msgRequestFrame,0,0);
}
bool Launcher::frame(double now) {
    if(searchMoving_) {
        const double time=(now-searchStarted_)/.17;
        searchLevel_=std::lerp(searchFrom_,searchActive_?1.f:0.f,float(springProgress(time)));
        searchMoving_=time<1;
        drawSearch();renderer_.commit();
    }
    if(!moving_) return searchMoving_;
    double t=(now-started_)/.18;
    opacity_=std::lerp(from_,to_,float(springProgress(t)));
    check(effect_->SetOpacity(opacity_));
    check(panel_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
    check(searchLayer_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
    renderer_.commit();
    moving_=t<1;
    if(!moving_ && closing_) hide();
    return moving_ || searchMoving_;
}
void Launcher::backdrop() {
    if(visible() && glass_.render(pane_,window_,root_.Get(),0)) renderer_.commit();
}
void Launcher::hide() {
    if (!window_) return;
    const bool returnFocus=GetForegroundWindow()==window_ && IsWindowVisible(previousForeground_);
    closing_=true;
    ShowWindow(window_,SW_HIDE);
    if(returnFocus) SetForegroundWindow(previousForeground_);
    KillTimer(window_,1);
    moving_=closing_=searchMoving_=searchActive_=false;opacity_=0;
    if(searchLayer_.visual) {root_->RemoveVisual(searchLayer_.visual.Get());searchLayer_={};}
    PostMessageW(host_,msgWindows,0,0);
    if(panel_.visual) {
        root_->RemoveVisual(panel_.visual.Get());
        panel_={};
    }
    if(pane_.layer.visual) {
        root_->SetContent(nullptr);
        pane_={};
        renderer_.commit();
    }
}
void Launcher::dismissOutside(POINT pt) {
    RECT bounds{};
    if(categoryOpen() && GetWindowRect(window_,&bounds) && !PtInRect(&bounds,pt)) hide();
}
void Launcher::close() {
    if(closing_) return;
    closing_=true;fade(opacity_,0);
}
void Launcher::launch(size_t index) {
    if(index>=visible_.size()) return;
    launchItem(items_[visible_[index]]);
}
void Launcher::launchItem(AppItem item) {
    auto execute=[&](const std::wstring& path) {
        if(path.empty()) return false;
        SHELLEXECUTEINFOW cmd{sizeof(cmd)};
        cmd.hwnd=window_;cmd.fMask=SEE_MASK_FLAG_NO_UI;cmd.nShow=SW_SHOWNORMAL;
        PIDLIST_ABSOLUTE pidl{};
        if(!storeGameUrl(path) && SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&pidl,0,nullptr))) {
            cmd.fMask|=SEE_MASK_IDLIST;cmd.lpIDList=pidl;
            const auto opened=ShellExecuteExW(&cmd);
            CoTaskMemFree(pidl);
            if(opened) return true;
        }
        cmd.fMask=SEE_MASK_FLAG_NO_UI;cmd.lpIDList=nullptr;cmd.lpFile=path.c_str();
        const auto file=fs::path(path);
        const auto directory=file.is_absolute() && !path.starts_with(L"::")?file.parent_path().wstring():std::wstring{};
        if(!directory.empty()) cmd.lpDirectory=directory.c_str();
        return ShellExecuteExW(&cmd)!=FALSE;
    };
    bool opened=execute(item.shortcut);
    if(!opened && item.path!=item.shortcut) opened=execute(item.path);
    if(!opened && !item.appId.empty()) {
        const auto appPath=L"shell:AppsFolder\\"+item.appId;
        if(appPath!=item.path) opened=execute(appPath);
    }
    if(opened) {
        const auto extension=fs::path(item.path).extension();
        if(samePath(extension,L".lnk") || samePath(extension,L".exe") || storeGameUrl(item.path) ||
           item.path.starts_with(L"shell:AppsFolder") || !item.appId.empty()) {
            std::erase_if(opened_,[&](const auto& record){return samePath(record.first.path,item.path);});
            opened_.insert(opened_.begin(),{item,GetTickCount64()});
            if(opened_.size()>2) opened_.pop_back();
        }
        hide();
    }
    else {launchError_=L"Не удалось открыть «"+item.name+L"»";draw();}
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
    case WM_ACTIVATE:
        // Attaching and detaching the foreground queue during a Win-key open
        // can transiently deactivate us. Check ownership after focus settles.
        if(LOWORD(w)==WA_INACTIVE && visible() && !closing_) PostMessageW(window_,checkActivation,0,0);
        return 0;
    case checkActivation:
        if(visible() && GetForegroundWindow()!=window_) close();
        return 0;
    case WM_DPICHANGED:PostMessageW(host_,msgDisplays,0,0);return 0;
    case WM_KEYDOWN:
        if(w==VK_ESCAPE) {if(!home_) goBack();else close();}
        if(w==VK_RETURN && searchActive_ && !query_.empty()) launch(page_*appCapacity());
        if(w==VK_NEXT || w==VK_PRIOR) {if(w==VK_NEXT) ++page_;else if(page_) --page_;draw();}
        return 0;
    case WM_TIMER:
        if(w==1 && searchActive_ && !closing_) {caret_=!caret_;drawSearch();renderer_.commit();}
        return 0;
    case WM_CHAR:
        if(!searchActive_) return 0;
        if(w==8 && !query_.empty()) {
            auto last=query_.back();query_.pop_back();
            if(last>=0xdc00 && last<=0xdfff && !query_.empty()) query_.pop_back();
        } else if(w>=32 && w!=127 && query_.size()<100) query_.push_back(static_cast<wchar_t>(w));
        else return 0;
        caret_=true;page_=0;launchError_.clear();draw();return 0;
    case WM_RBUTTONUP: {
        if(!category_) break;
        const float x=(GET_X_LPARAM(l)-offsetX_)*96.f/layoutDpi_,y=GET_Y_LPARAM(l)*96.f/layoutDpi_;
        if(contains(searchField(),x,y) || contains(backButton(),x,y) || contains(viewButton(),x,y)) return 0;
        const auto capacity=appCapacity();
        for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n)
            if(contains(appSlot(n),x,y)) return 0;
        hide();return 0;
    }
    case WM_MOUSEWHEEL:
        if(GET_WHEEL_DELTA_WPARAM(w)<0) ++page_;
        else if(page_) --page_;
        draw();return 0;
    case WM_LBUTTONDOWN: {
        if(!visible() || closing_) return 0;
        const bool clicked=contains(searchField(),(GET_X_LPARAM(l)-offsetX_)*96.f/layoutDpi_,
                                    GET_Y_LPARAM(l)*96.f/layoutDpi_);
        if(clicked) focusWindow();
        setSearchActive(clicked);
        return 0;
    }
    case WM_LBUTTONUP:{
        float x=(GET_X_LPARAM(l)-offsetX_)*96.f/layoutDpi_,y=GET_Y_LPARAM(l)*96.f/layoutDpi_;
        if(contains(searchField(),x,y)) return 0;
        launchError_.clear();
        if(contains(viewButton(),x,y)) {
            if(showingHome()) {home_=false;categoryView_=true;}
            else {home_=false;categoryView_=!categoryView_;}
            category_.reset();page_=0;draw();return 0;
        }
        if(showingHome()) {
            const size_t count=homeCapacity();
            for(size_t n=0;n<count && page_*count+n<pinned_.size();++n)
                if(contains(homeSlot(n,false),x,y)) {launchItem(pinned_[page_*count+n]);return 0;}
            for(size_t n=0;n<recent_.size();++n)
                if(contains(homeSlot(n,true),x,y)) {launchItem(recent_[n]);return 0;}
            close();return 0;
        }
        if(!home_ && contains(backButton(),x,y)) {
            goBack();return 0;
        } else if(showingCategories()) {
            const auto capacity=categoryCapacity();
            for(size_t n=0;n<capacity && page_*capacity+n<groups_.size();++n) {
                auto bounds=categoryCell(n);bounds.bottom+=23;
                if(contains(bounds,x,y)) {openCategory(Category(page_*capacity+n));return 0;}
            }
        } else {
            const auto capacity=appCapacity();
            for(size_t n=0;n<capacity && page_*capacity+n<visible_.size();++n) {
                if(contains(appSlot(n),x,y)) {launch(page_*capacity+n);return 0;}
            }
        }
        if(category_) hide();else close();
        return 0;
    }
    }
    return DefWindowProcW(window_,msg,w,l);
}
