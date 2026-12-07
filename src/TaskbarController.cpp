#include "TaskbarController.h"
#include <cwchar>

namespace {
// SPI_SETWORKAREA broadcasts WM_SETTINGCHANGE synchronously. The UI owns
// top-level HWNDs even during shutdown, so dispatch sent messages while waiting.
DWORD waitForGuard(DWORD count,const HANDLE* handles) {
    const auto deadline=GetTickCount64()+10000;
    for(;;) {
        const auto now=GetTickCount64();
        if(now>=deadline) return WAIT_TIMEOUT;
        auto result=MsgWaitForMultipleObjectsEx(count,handles,DWORD(deadline-now),QS_SENDMESSAGE,0);
        if(result!=WAIT_OBJECT_0+count) return result;
        MSG msg{};
        PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
    }
}
struct Bar { HWND hwnd; DWORD pid; bool visible; };
bool isBar(HWND h) {
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    return !wcscmp(cls,L"Shell_TrayWnd") || !wcscmp(cls,L"Shell_SecondaryTrayWnd");
}
bool isStartWindow(HWND h) {
    if(!IsWindowVisible(h) || GetAncestor(h,GA_ROOT)!=h) return false;
    DWORD pid{};
    GetWindowThreadProcessId(h,&pid);
    if(!pid) return false;
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    wchar_t image[MAX_PATH]{};
    DWORD length=ARRAYSIZE(image);
    if(!process.value || !QueryFullProcessImageNameW(process.value,0,image,&length)) return false;
    const auto* name=wcsrchr(image,L'\\');
    if(!name || _wcsicmp(name+1,L"StartMenuExperienceHost.exe")) return false;
    static const std::wstring systemApps=[] {
        wchar_t windows[MAX_PATH]{};
        const auto count=GetWindowsDirectoryW(windows,ARRAYSIZE(windows));
        return count && count<ARRAYSIZE(windows)?std::wstring(windows,count)+L"\\SystemApps\\":std::wstring{};
    }();
    return !systemApps.empty() && length>systemApps.size() &&
           CompareStringOrdinal(image,int(systemApps.size()),systemApps.c_str(),-1,TRUE)==CSTR_EQUAL;
}
struct ShellSession {
    std::vector<Bar> windows;
    std::map<std::wstring,Monitor> savedDisplays;

    void hideBar(HWND h) {
        DWORD pid{};GetWindowThreadProcessId(h,&pid);
        auto found=std::find_if(windows.begin(),windows.end(),[&](const Bar& bar){
            return bar.hwnd==h && bar.pid==pid;
        });
        if(found==windows.end()) windows.push_back({h,pid,IsWindowVisible(h)!=FALSE});
        if(IsWindowVisible(h)) ShowWindow(h,SW_HIDE);
    }

    void onVisible(HWND h) {
        if(isBar(h)) {
            hideBar(h);
            MONITORINFO info{sizeof(info)};
            if(GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONULL),&info) &&
               !EqualRect(&info.rcWork,&info.rcMonitor))
                SystemParametersInfoW(SPI_SETWORKAREA,0,&info.rcMonitor,0);
        } else if(isStartWindow(h)) {
            ShowWindowAsync(h,SW_HIDE);
        }
    }

    void apply() {
        auto screens=monitors();
        for(const auto& screen:screens) savedDisplays.try_emplace(screen.device,screen);
        std::erase_if(windows,[](const Bar& bar){return !IsWindow(bar.hwnd);});
        require(EnumWindows([](HWND window,LPARAM data)->BOOL {
            try {
                auto& session=*reinterpret_cast<ShellSession*>(data);
                if(isBar(window)) session.hideBar(window);
                else if(isStartWindow(window)) ShowWindowAsync(window,SW_HIDE);
            } catch (...) {SetLastError(ERROR_OUTOFMEMORY);return FALSE;}
            return TRUE;
        },reinterpret_cast<LPARAM>(this)));
        for(auto& screen:screens) {
            MONITORINFO current{sizeof(current)};
            if(GetMonitorInfoW(screen.handle,&current) && !EqualRect(&current.rcWork,&screen.bounds))
                require(SystemParametersInfoW(SPI_SETWORKAREA,0,&screen.bounds,0));
        }
    }

    ~ShellSession() noexcept {
        for(const auto& b:windows) {
            DWORD pid{};
            GetWindowThreadProcessId(b.hwnd,&pid);
            if(pid==b.pid && isBar(b.hwnd) && (IsWindowVisible(b.hwnd)!=FALSE)!=b.visible)
                ShowWindow(b.hwnd,b.visible?SW_SHOWNA:SW_HIDE);
        }
        try {
            for(const auto& current:monitors()) {
                auto saved=savedDisplays.find(current.device);
                if(saved==savedDisplays.end()) continue;
                auto work=relocateWork(saved->second.work,saved->second.bounds,current.bounds);
                SystemParametersInfoW(SPI_SETWORKAREA,0,&work,0);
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
    struct Hooks {
        std::array<HWINEVENTHOOK,3> values{};
        ~Hooks(){for(auto hook:values) if(hook) UnhookWinEvent(hook);}
    } hooks;
    size_t index{};
    for(auto event:{EVENT_OBJECT_SHOW,EVENT_OBJECT_UNCLOAKED,EVENT_SYSTEM_FOREGROUND}) {
        auto hook=SetWinEventHook(event,event,nullptr,
            [](HWINEVENTHOOK,DWORD,HWND window,LONG object,LONG child,DWORD,DWORD) {
                if(object!=OBJID_WINDOW || child!=CHILDID_SELF) return;
                try {active->onVisible(window);} catch (...) {PostQuitMessage(1);}
            },0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
        require(hook!=nullptr);
        hooks.values[index++]=hook;
    }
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
    if (waitForGuard(2,waits) != WAIT_OBJECT_0+1)
        throw std::runtime_error("Explorer recovery process could not start");
}
void TaskbarController::stop() noexcept {
    if (stop_.value) SetEvent(stop_.value);
    if (process_.value) waitForGuard(1,&process_.value);
}
