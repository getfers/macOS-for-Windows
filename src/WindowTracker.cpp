#include "WindowTracker.h"
#include "Config.h"
#include <appmodel.h>
#include <propkey.h>
#include <shobjidl.h>
namespace {
bool eligible(HWND h) {
    if (!IsWindowVisible(h) || h == GetShellWindow() || h == GetDesktopWindow()) return false;
    auto ex = GetWindowLongPtrW(h,GWL_EXSTYLE);
    if ((ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) ||
        (GetWindow(h,GW_OWNER) && !(ex & WS_EX_APPWINDOW))) return false;
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return false;
    wchar_t cls[80]{};
    GetClassNameW(h,cls,80);
    return wcscmp(cls,L"Progman") && wcscmp(cls,L"WorkerW") && !wcsstr(cls,L"TrayWnd") && GetWindowTextLengthW(h)>0;
}
std::wstring appIdentity(HWND h,DWORD pid) {
    ComPtr<IPropertyStore> store;
    if(SUCCEEDED(SHGetPropertyStoreForWindow(h,IID_PPV_ARGS(&store)))) {
        PROPVARIANT value{};
        store->GetValue(PKEY_AppUserModel_ID,&value);
        std::wstring id=value.vt==VT_LPWSTR && value.pwszVal?value.pwszVal:L"";
        PropVariantClear(&value);
        if(!id.empty()) return id;
    }
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH]{};
    UINT32 length=ARRAYSIZE(id);
    if(process.value && GetApplicationUserModelId(process.value,&length,id)==ERROR_SUCCESS) return id;
    return {};
}
fs::path application(HWND h) {
    DWORD pid{};
    GetWindowThreadProcessId(h,&pid);
    if (pid == GetCurrentProcessId()) return {};
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    std::wstring path(32768,L'\0');
    DWORD n = static_cast<DWORD>(path.size());
    if (!process.value || !QueryFullProcessImageNameW(process.value,0,path.data(),&n)) return {};
    path.resize(n);
    return path;
}
}
void CALLBACK WindowTracker::event(HWINEVENTHOOK, DWORD type, HWND h,LONG obj,LONG child,DWORD,DWORD) {
    auto* self=active_;
    if (!self || !h || child != CHILDID_SELF || (type >= EVENT_OBJECT_CREATE && obj != OBJID_WINDOW)) return;
    if (type >= EVENT_OBJECT_CREATE && type != EVENT_OBJECT_DESTROY && GetAncestor(h,GA_ROOT) != h) return;
    if (type == EVENT_OBJECT_LOCATIONCHANGE && h != GetForegroundWindow()) return;
    if (type==EVENT_OBJECT_DESTROY && !self->known_.contains(h) &&
        !self->changed_.contains(h) && !self->visibleBounds_.contains(h)) return;
    if(type==EVENT_OBJECT_DESTROY && self->visibleBounds_.contains(h))
        PostMessageW(self->host_,msgAnimate,type,reinterpret_cast<LPARAM>(h));
    if ((type==EVENT_SYSTEM_MINIMIZESTART || type==EVENT_SYSTEM_MINIMIZEEND || type==EVENT_OBJECT_SHOW)
        && (eligible(h) || (type!=EVENT_OBJECT_SHOW && self->known_.contains(h)))) PostMessageW(self->host_,msgAnimate,type,reinterpret_cast<LPARAM>(h));
    try {
        self->changed_.insert(h);
        if (!self->queued_) self->queued_=PostMessageW(self->host_,msgWindows,0,0)!=FALSE;
    } catch (...) { PostMessageW(self->host_,WM_CLOSE,0,0); }
}
void WindowTracker::start(HWND host) {
    host_ = host;
    active_=this;
    for (DWORD id : {EVENT_OBJECT_CREATE,EVENT_OBJECT_DESTROY,EVENT_OBJECT_SHOW,EVENT_OBJECT_HIDE,
                     EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_MINIMIZESTART,EVENT_SYSTEM_MINIMIZEEND,
                     EVENT_OBJECT_NAMECHANGE,EVENT_OBJECT_LOCATIONCHANGE,EVENT_OBJECT_CLOAKED,EVENT_OBJECT_UNCLOAKED}) {
        auto hook = SetWinEventHook(id,id,nullptr,event,0,0,WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        require(hook != nullptr);
        hooks_.push_back(hook);
    }
}
WindowTracker::~WindowTracker() {
    for (auto hook : hooks_) UnhookWinEvent(hook);
    active_=nullptr;
}
std::optional<RECT> WindowTracker::takeBounds(HWND h) {
    auto node=visibleBounds_.extract(h);
    return node.empty()?std::nullopt:std::optional<RECT>(node.mapped());
}
std::vector<Entry> WindowTracker::collect(const std::vector<fs::path>& pins) {
    queued_ = false;
    if (!initialized_) {
        require(EnumWindows([](HWND h,LPARAM p)->BOOL {
            try { reinterpret_cast<WindowTracker*>(p)->changed_.insert(h); return TRUE; }
            catch (...) { SetLastError(ERROR_OUTOFMEMORY); return FALSE; }
        },reinterpret_cast<LPARAM>(this)));
        initialized_=true;
    }
    for (auto h:changed_) {
        if (!eligible(h)) { known_.erase(h); continue; }
        RECT bounds{};
        MONITORINFO monitor{sizeof(monitor)};
        if(!IsIconic(h) && GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONULL),&monitor) &&
           SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&bounds,sizeof(bounds))) &&
           EqualRect(&bounds,&monitor.rcMonitor)==FALSE && IntersectRect(&bounds,&bounds,&monitor.rcMonitor))
            visibleBounds_[h]=bounds;
        else visibleBounds_.erase(h);
        DWORD pid{}; GetWindowThreadProcessId(h,&pid);
        auto [it,added]=known_.try_emplace(h);
        auto& row=it->second;
        if (added || row.pid!=pid) {row.pid=pid;row.file=application(h);row.appId=appIdentity(h,pid);}
        wchar_t name[1024]{};
        GetWindowTextW(h,name,ARRAYSIZE(name));row.title=name;
    }
    changed_.clear();
    std::vector<Entry> list;
    for (const auto& p : pins) list.push_back({p,p.stem().wstring(),{},true,std::wstring(pinnedAppId(p))});
    for (const auto& [h,row]:known_) {
        const auto i=std::find_if(list.begin(),list.end(),[&](const auto& e){
            if(!e.appId.empty() && !row.appId.empty()) return samePath(e.appId,row.appId);
            return !row.file.empty() && samePath(e.file,row.file) && (e.pinned || (e.appId.empty() && row.appId.empty()));
        });
        if (i==list.end()) list.push_back({row.file,row.title,{h},false,row.appId});
        else {
            if(i->windows.empty()) {i->title=row.title;i->appId=row.appId;}
            i->windows.push_back(h);
        }
    }
    std::stable_sort(list.begin()+static_cast<ptrdiff_t>(pins.size()),list.end(),[](auto& a,auto& b) {
        return a.file == b.file ? a.title < b.title : a.file < b.file;
    });
    return list;
}
