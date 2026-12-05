#include "WindowTracker.h"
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
    if (!h || child != CHILDID_SELF || (type >= EVENT_OBJECT_CREATE && obj != OBJID_WINDOW)) return;
    if (type >= EVENT_OBJECT_CREATE && type != EVENT_OBJECT_DESTROY && GetAncestor(h,GA_ROOT) != h) return;
    if (type == EVENT_OBJECT_LOCATIONCHANGE && h != GetForegroundWindow()) return;
    if (type == EVENT_OBJECT_SHOW) {
        wchar_t cls[64]{};
        GetClassNameW(h,cls,64);
        if (wcsstr(cls,L"TrayWnd")) PostMessageW(host_,msgGuard,0,0);
    }
    if (!queued_) queued_ = PostMessageW(host_,msgWindows,0,0) != FALSE;
}
void WindowTracker::start(HWND host) {
    host_ = host;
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
    host_ = nullptr;
}
std::vector<Entry> WindowTracker::collect(const std::vector<fs::path>& pins) {
    queued_ = false;
    std::vector<Entry> list;
    for (const auto& p : pins) list.push_back({p,p.stem().wstring(),{},true});
    struct Context { std::vector<Entry>& list; std::exception_ptr error; } ctx{list,{}};
    EnumWindows([](HWND h,LPARAM p)->BOOL {
        auto& ctx = *reinterpret_cast<Context*>(p);
        try {
            if (!eligible(h)) return TRUE;
            auto path = application(h);
            wchar_t name[1024]{};
            GetWindowTextW(h,name,ARRAYSIZE(name));
            auto i = std::find_if(ctx.list.begin(),ctx.list.end(),[&](auto& e){return !path.empty() && samePath(e.file,path);});
            if (i == ctx.list.end()) ctx.list.push_back({path,name,{h},false});
            else { if (i->windows.empty()) i->title = name; i->windows.push_back(h); }
            return TRUE;
        } catch (...) { ctx.error=std::current_exception(); return FALSE; }
    },reinterpret_cast<LPARAM>(&ctx));
    if (ctx.error) std::rethrow_exception(ctx.error);
    std::stable_sort(list.begin()+static_cast<ptrdiff_t>(pins.size()),list.end(),[](auto& a,auto& b) {
        return a.file == b.file ? a.title < b.title : a.file < b.file;
    });
    return list;
}
