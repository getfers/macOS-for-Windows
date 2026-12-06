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
struct WorkArea { RECT bounds, original; };
bool isBar(HWND h) {
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    return !wcscmp(cls,L"Shell_TrayWnd");
}
struct ShellSession {
    std::vector<Bar> windows;
    std::map<std::wstring, WorkArea> areas;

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
        for(const auto& m:screens) {
            if(m.primary) continue;
            auto old=areas.find(m.device);
            if(old==areas.end()) continue;
            RECT restored=relocateWork(old->second.original,old->second.bounds,m.bounds);
            if(!EqualRect(&restored,&m.work))
                require(SystemParametersInfoW(SPI_SETWORKAREA,0,&restored,SPIF_SENDCHANGE));
            areas.erase(old);
        }
        auto display=std::find_if(screens.begin(),screens.end(),[](const Monitor& m){return m.primary;});
        if(display==screens.end()) return;
        auto& m=*display;
        auto [it,fresh]=areas.try_emplace(m.device,WorkArea{m.bounds,m.work});
        if(!fresh) {
            it->second.original=relocateWork(it->second.original,it->second.bounds,m.bounds);
            it->second.bounds=m.bounds;
        }
        std::erase_if(windows,[](const Bar& bar){return !isBar(bar.hwnd);});
        hide(FindWindowW(L"Shell_TrayWnd",nullptr));
        RECT full=m.bounds;
        if(!EqualRect(&m.work,&full))
            require(SystemParametersInfoW(SPI_SETWORKAREA,0,&full,SPIF_SENDCHANGE));
    }
    ~ShellSession() noexcept {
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
    if (waitForGuard(2,waits) != WAIT_OBJECT_0+1)
        throw std::runtime_error("Explorer recovery process could not start");
}
void TaskbarController::stop() noexcept {
    if (stop_.value) SetEvent(stop_.value);
    if (process_.value) waitForGuard(1,&process_.value);
}
