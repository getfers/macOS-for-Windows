#include "TaskbarController.h"
#include <cwchar>

namespace {
struct Bar { HWND hwnd; DWORD pid; bool visible; };
struct WorkArea { RECT bounds, original; };
bool isBar(HWND h) {
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    return !wcscmp(cls,L"Shell_TrayWnd") || !wcscmp(cls,L"Shell_SecondaryTrayWnd");
}
std::vector<HWND> bars() {
    std::vector<HWND> list;
    if (auto h = FindWindowW(L"Shell_TrayWnd", nullptr)) list.push_back(h);
    HWND h{};
    while ((h = FindWindowExW(nullptr, h, L"Shell_SecondaryTrayWnd", nullptr))) list.push_back(h);
    return list;
}
struct ShellSession {
    std::vector<Bar> windows;
    std::map<std::wstring, WorkArea> areas;
    HWND primary{};
    std::optional<UINT_PTR> originalFlags;

    void hide(HWND h) {
        if (!isBar(h)) return;
        DWORD pid{};
        GetWindowThreadProcessId(h,&pid);
        auto found=std::find_if(windows.begin(),windows.end(),[&](const Bar& bar){
            return bar.hwnd==h && bar.pid==pid;
        });
        if (found==windows.end()) windows.push_back({h,pid,IsWindowVisible(h)!=FALSE});
        if (IsWindowVisible(h)) ShowWindow(h,SW_HIDE);
    }

    void apply() {
        auto screens=monitors();
        auto handles=bars();
        std::erase_if(windows,[](const Bar& b){return !isBar(b.hwnd);});
        // Capture work areas and visibility before Explorer changes its autohide state.
        for (const auto& m : screens) {
            auto [it,fresh]=areas.try_emplace(m.device,WorkArea{m.bounds,m.work});
            if (!fresh) {
                auto& a=it->second;
                a.original=relocateWork(a.original,a.bounds,m.bounds);
                a.bounds=m.bounds;
            }
        }
        for (auto h:handles) hide(h);
        auto bar=FindWindowW(L"Shell_TrayWnd",nullptr);
        if (bar && bar!=primary) {
            APPBARDATA data{sizeof(data),bar};
            auto flags=SHAppBarMessage(ABM_GETSTATE,&data);
            if (!originalFlags) originalFlags=flags;
            primary=bar;
            data.lParam=static_cast<LPARAM>(flags|ABS_AUTOHIDE);
            SHAppBarMessage(ABM_SETSTATE,&data);
            for (auto h:handles) hide(h);
        }
        for (const auto& m:monitors()) {
            auto it=areas.find(m.device);
            if (it==areas.end()) continue;
            RECT full=m.bounds;
            if (!EqualRect(&m.work,&full))
                require(SystemParametersInfoW(SPI_SETWORKAREA,0,&full,SPIF_SENDCHANGE));
        }
    }
    ~ShellSession() noexcept {
        if (originalFlags) if (auto h=FindWindowW(L"Shell_TrayWnd",nullptr)) {
            APPBARDATA data{sizeof(data),h};
            data.lParam=static_cast<LPARAM>(*originalFlags);
            SHAppBarMessage(ABM_SETSTATE,&data);
        }
        for (auto& b : windows) {
            DWORD pid{};
            GetWindowThreadProcessId(b.hwnd,&pid);
            if (pid==b.pid && isBar(b.hwnd) && (IsWindowVisible(b.hwnd)!=FALSE)!=b.visible)
                ShowWindow(b.hwnd,b.visible?SW_SHOWNA:SW_HIDE);
        }
        try {
            for (const auto& m : monitors()) {
                auto it = areas.find(m.device);
                if (it == areas.end()) continue;
                auto& a = it->second;
                RECT r = relocateWork(a.original,a.bounds,m.bounds);
                if (!EqualRect(&r,&m.work))
                    SystemParametersInfoW(SPI_SETWORKAREA,0,&r,SPIF_SENDCHANGE);
            }
        } catch (...) {}
    }
};
}

int runRecovery(const wchar_t* handles) {
    HANDLE h[4]{};
    for (int i = 0; i < 4; ++i) {
        wchar_t* end{};
        if (*handles!=L' ') return 2;
        const wchar_t* first=handles+1;
        h[i] = reinterpret_cast<HANDLE>(_wcstoui64(first, &end, 10));
        DWORD flags{};
        if (end==first || !GetHandleInformation(h[i],&flags) || !(flags & HANDLE_FLAG_INHERIT)) return 2;
        handles=end;
    }
    if (*handles || !GetProcessId(h[0]) || GetProcessId(h[0]) == GetCurrentProcessId()) return 2;
    SetProcessShutdownParameters(0x100,0);
    ShellSession session;
    if (WaitForMultipleObjects(2,h,FALSE,0) != WAIT_TIMEOUT) return 0;
    static ShellSession* active{};
    active=&session;
    const auto hook=SetWinEventHook(EVENT_OBJECT_SHOW,EVENT_OBJECT_SHOW,nullptr,
        [](HWINEVENTHOOK,DWORD,HWND window,LONG object,LONG child,DWORD,DWORD) {
            if (object!=OBJID_WINDOW || child!=CHILDID_SELF) return;
            try { active->hide(window); } catch (...) { PostQuitMessage(1); }
        },0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    require(hook!=nullptr);
    struct Hook { HWINEVENTHOOK value; ~Hook(){ UnhookWinEvent(value); } } subscription{hook};
    session.apply();
    require(SetEvent(h[3]));
    for (;;) {
        auto result = MsgWaitForMultipleObjectsEx(3,h,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 + 2) session.apply();
        else if (result==WAIT_OBJECT_0+3) {
            MSG message{};
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) return static_cast<int>(message.wParam);
                DispatchMessageW(&message);
            }
        } else return result==WAIT_FAILED ? 1 : 0;
    }
}

void TaskbarController::start(HANDLE singleton) {
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    stop_.value = CreateEventW(&sa,TRUE,FALSE,nullptr);
    refresh_.value = CreateEventW(&sa,FALSE,FALSE,nullptr);
    ready_.value = CreateEventW(&sa,TRUE,FALSE,nullptr);
    Handle parent;
    require(stop_.value && refresh_.value && ready_.value);
    require(DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&parent.value,
                            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,TRUE,0));
    // Keep the session name alive through restoration, even if the UI is killed and relaunched.
    Handle lock;
    require(DuplicateHandle(GetCurrentProcess(),singleton,GetCurrentProcess(),&lock.value,SYNCHRONIZE,TRUE,0));
    HANDLE inherit[]{parent.value,stop_.value,refresh_.value,ready_.value,lock.value};
    SIZE_T size{};
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    std::vector<BYTE> storage(size);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    require(InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size));
    struct Cleanup { LPPROC_THREAD_ATTRIBUTE_LIST p; ~Cleanup(){ DeleteProcThreadAttributeList(p); } } cleanup{si.lpAttributeList};
    require(UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherit,sizeof(inherit),nullptr,nullptr));
    auto path = exeName();
    std::wstring cmd = L"\"" + path + L"\" --recover";
    for (size_t i=0;i<4;++i) cmd += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(inherit[i]));
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(path.c_str(),cmd.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,
                           nullptr,nullptr,&si.StartupInfo,&pi));
    CloseHandle(pi.hThread);
    process_.value = pi.hProcess;
    HANDLE waits[]{process_.value,ready_.value};
    if (WaitForMultipleObjects(2,waits,FALSE,10000) != WAIT_OBJECT_0+1)
        throw std::runtime_error("Explorer recovery process could not start");
}
void TaskbarController::stop() noexcept {
    if (stop_.value) SetEvent(stop_.value);
    if (process_.value) WaitForSingleObject(process_.value,10000);
}
