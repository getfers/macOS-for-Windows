#include "Launcher.h"
#include "Glass.h"
#include "FrameClock.h"
#include <shobjidl.h>
#include <propkey.h>


namespace {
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
                auto icon=Renderer::loadShellIcon(item.path);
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
    auto add=[&](const std::wstring& name,const std::wstring& path,IShellItem* item) {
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
        items.push_back({name,path,fold(name),std::move(appId),shortcut?path:L"",classify(std::move(metadata)),{}});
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
            for(auto& group:groups_) group.clear();
            for(size_t i=0;i<items_.size();++i) groups_[size_t(items_[i].category)].push_back(i);
            loaded_=redraw=true;
        }
        icons.swap(load_->icons);
    }
    const auto capacity=appCapacity();
    const auto start=visible_.begin()+std::min(page_*capacity,visible_.size());
    const auto end=visible_.begin()+std::min((page_+1)*capacity,visible_.size());
    for(auto& [index,icon]:icons) {
        items_[index].bitmap=renderer_.iconBitmap(CopyIcon(static_cast<HICON>(icon.get())));
        redraw=redraw || showingCategories() || std::find(start,end,index)!=end;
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
    query_.clear();launchError_.clear();category_.reset();page_=0;searchActive_=false;
    place(monitor);
    draw();fade(IsWindowVisible(window_)?opacity_:0.f,1);
    ShowWindow(window_,SW_SHOW);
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
    gridTop_=std::max(64.f,height_*.09f);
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
size_t Launcher::pageCount() const {
    const auto capacity=showingCategories()?categoryCapacity():appCapacity();
    const size_t total=showingCategories()?groups_.size():visible_.size();
    return capacity?std::max(size_t(1),(total+capacity-1)/capacity):1;
}
D2D1_RECT_F Launcher::viewButton() const {
    return rect(width_-129,26,width_,56);
}
D2D1_RECT_F Launcher::searchField() const {
    const float half=std::clamp(width_/2-140,36.f,174.f);
    return rect(width_/2-half,26,width_/2+half,56);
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
    return rect(0,gridTop_,90,gridTop_+27);
}
void Launcher::drawIcon(const AppItem& app,D2D1_RECT_F bounds) {
    if(!app.bitmap && !fallbackIcon_)
        fallbackIcon_=renderer_.iconBitmap(CopyIcon(LoadIconW(nullptr,IDI_APPLICATION)));
    if(auto* bitmap=app.bitmap?app.bitmap.Get():fallbackIcon_.Get()) renderer_.dc->DrawBitmap(bitmap,bounds);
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
        const auto search=searchField();
        glassTile(renderer_,search,13.5f,searchActive_?.20f:.11f);
        renderer_.text(L"\uE721",rect(search.left+12,search.top,search.left+34,search.bottom),15,ink,false,false,true);
        renderer_.text(query_.empty()?L"Поиск приложений…":query_,rect(search.left+38,search.top,search.right-10,search.bottom),14,ink);
        glassTile(renderer_,view,13.5f);
        renderer_.text(categoryView_?L"Вид: Категория":L"Вид: Список",view,12,ink,true,true);
        if(category_) {
            const auto back=backButton();
            glassTile(renderer_,back,13);
            renderer_.text(L"‹  Все",back,12,ink,true,true);
            renderer_.text(query_.empty()?categoryNames[size_t(*category_)]:L"Результаты поиска",
                           rect(width_*.25f,back.top,width_*.75f,back.bottom),17,ink,true,true);
        }
        if(showingCategories() && loaded_) drawCategories();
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
            renderer_.text(pages,rect(width_/2-45,gridBottom_,width_/2+45,height_-3),13,ink,false,true);
        }
    });
    check(panel_.visual->SetOffsetX(float(offsetX_)));
    check(panel_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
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
    check(panel_.visual->SetOffsetY((1-opacity_)*px(12,layoutDpi_)));
    renderer_.commit();
    moving_=t<1;
    if(!moving_ && closing_) hide();
    return moving_;
}
void Launcher::backdrop() {
    if(visible()) glass_.render(pane_,window_,root_.Get(),0);
}
void Launcher::hide() {
    if (!window_) return;
    const bool returnFocus=GetForegroundWindow()==window_ && IsWindowVisible(previousForeground_);
    closing_=true;
    ShowWindow(window_,SW_HIDE);
    if(returnFocus) SetForegroundWindow(previousForeground_);
    moving_=closing_=false;opacity_=0;
    PostMessageW(host_,msgWindows,0,0);
    if(panel_.visual) {
        root_->RemoveVisual(panel_.visual.Get());
        panel_={};
    }
    if(pane_.layer.visual) {
        root_->SetContent(nullptr);
        pane_={};
        renderer_.comp->Commit();
    }
}
void Launcher::close() {
    if(closing_) return;
    closing_=true;fade(opacity_,0);
}
void Launcher::launch(size_t index) {
    if(index>=visible_.size()) return;
    const auto& item=items_[visible_[index]];
    auto execute=[&](const std::wstring& path) {
        if(path.empty()) return false;
        SHELLEXECUTEINFOW cmd{sizeof(cmd)};
        cmd.hwnd=window_;cmd.fMask=SEE_MASK_FLAG_NO_UI;cmd.nShow=SW_SHOWNORMAL;
        PIDLIST_ABSOLUTE pidl{};
        if(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&pidl,0,nullptr))) {
            cmd.fMask|=SEE_MASK_IDLIST;cmd.lpIDList=pidl;
            const auto opened=ShellExecuteExW(&cmd);
            CoTaskMemFree(pidl);
            if(opened) return true;
        }
        cmd.fMask=SEE_MASK_FLAG_NO_UI;cmd.lpIDList=nullptr;cmd.lpFile=path.c_str();
        return ShellExecuteExW(&cmd)!=FALSE;
    };
    bool opened=execute(item.shortcut);
    if(!opened && item.path!=item.shortcut) opened=execute(item.path);
    if(!opened && !item.appId.empty()) {
        const auto appPath=L"shell:AppsFolder\\"+item.appId;
        if(appPath!=item.path) opened=execute(appPath);
    }
    if(opened) hide();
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
    case WM_ACTIVATE:if(LOWORD(w)==WA_INACTIVE && IsWindowVisible(window_)) close();return 0;
    case WM_DPICHANGED:PostMessageW(host_,msgDisplays,0,0);return 0;
    case WM_KEYDOWN:
        if(w==VK_ESCAPE) {if(category_) goBack();else close();}
        if(w==VK_RETURN && searchActive_ && !query_.empty()) launch(page_*appCapacity());
        if(w==VK_NEXT || w==VK_PRIOR) {if(w==VK_NEXT) ++page_;else if(page_) --page_;draw();}
        return 0;
    case WM_CHAR:
        if(!searchActive_) return 0;
        if(w==8 && !query_.empty()) {
            auto last=query_.back();query_.pop_back();
            if(last>=0xdc00 && last<=0xdfff && !query_.empty()) query_.pop_back();
        } else if(w>=32 && w!=127 && query_.size()<100) query_.push_back(static_cast<wchar_t>(w));
        else return 0;
        page_=0;launchError_.clear();draw();return 0;
    case WM_MOUSEWHEEL:
        if(GET_WHEEL_DELTA_WPARAM(w)<0) ++page_;
        else if(page_) --page_;
        draw();return 0;
    case WM_LBUTTONDOWN: {
        const bool clicked=contains(searchField(),(GET_X_LPARAM(l)-offsetX_)*96.f/layoutDpi_,
                                    GET_Y_LPARAM(l)*96.f/layoutDpi_);
        if(clicked) focusWindow();
        if(searchActive_!=clicked) {searchActive_=clicked;draw();}
        return 0;
    }
    case WM_LBUTTONUP:{
        float x=(GET_X_LPARAM(l)-offsetX_)*96.f/layoutDpi_,y=GET_Y_LPARAM(l)*96.f/layoutDpi_;
        if(contains(searchField(),x,y)) return 0;
        launchError_.clear();
        if(contains(viewButton(),x,y)) {
            categoryView_=!categoryView_;
            category_.reset();page_=0;draw();return 0;
        }
        if(category_ && contains(backButton(),x,y)) {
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
        close();return 0;
    }
    }
    return DefWindowProcW(window_,msg,w,l);
}
