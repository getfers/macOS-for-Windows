#include "TaskbarController.h"
#include <cwchar>

namespace {
struct Bar { HWND hwnd; DWORD pid; bool visible; };
struct WorkArea { RECT bounds, original, applied; bool changed{}; };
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
// Only release an edge whose reservation actually ends at the taskbar.
RECT withoutBar(RECT w, const RECT& b, const RECT& t) {
    if (t.right - t.left >= t.bottom - t.top) {
        if (w.bottom == t.top && t.bottom == b.bottom) w.bottom = b.bottom;
        if (w.top == t.bottom && t.top == b.top) w.top = b.top;
    } else {
        if (w.left == t.right && t.left == b.left) w.left = b.left;
        if (w.right == t.left && t.right == b.right) w.right = b.right;
    }
    return w;
}
void setWork(RECT r) {
    require(SystemParametersInfoW(SPI_SETWORKAREA, 0, &r, 0));
}
struct ShellSession {
    std::vector<Bar> windows;
    std::map<std::wstring, WorkArea> areas;
    void apply() {
        auto screens = monitors();
        auto handles = bars();
        bool workChanged=false;
        std::erase_if(windows, [](const Bar& b){ return !IsWindow(b.hwnd) || !isBar(b.hwnd); });
        for (auto& m : screens) {
            auto [it, fresh] = areas.try_emplace(m.device, WorkArea{m.bounds,m.work,m.work});
            auto& a = it->second;
            auto expected = relocateWork(a.applied, a.bounds, m.bounds);
            auto original = relocateWork(a.original, a.bounds, m.bounds);
            // Explorer may have re-established reservations after a mode change.
            if (!fresh) original=restoreInsets(m.work,expected,original);
            a = {m.bounds, original, m.work, !EqualRect(&original, &m.work)};
            RECT wanted = m.work;
            for (auto h : handles) {
                if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != m.handle) continue;
                DWORD pid{};
                GetWindowThreadProcessId(h, &pid);
                auto found = std::find_if(windows.begin(),windows.end(),[&](auto& b){
                    return b.hwnd == h && b.pid == pid;
                });
                bool visible = IsWindowVisible(h) != FALSE;
                if (found == windows.end()) windows.push_back({h,pid,visible});
                RECT r{};
                if (GetWindowRect(h,&r) && (visible || a.changed)) wanted = withoutBar(wanted,m.bounds,r);
                if (visible) ShowWindow(h, SW_HIDE);
            }
            if (!EqualRect(&wanted, &m.work)) {
                setWork(wanted);
                workChanged=true;
                a.applied = wanted;
                a.changed = !EqualRect(&wanted,&a.original);
            }
        }
        std::erase_if(areas, [&](const auto& pair){
            return std::none_of(screens.begin(),screens.end(),[&](auto& m){return pair.first == m.device;});
        });
        if (workChanged) SendNotifyMessageW(HWND_BROADCAST,WM_SETTINGCHANGE,SPI_SETWORKAREA,0);
    }
    ~ShellSession() noexcept {
        for (auto& b : windows) {
            DWORD pid{};
            GetWindowThreadProcessId(b.hwnd,&pid);
            if (pid == b.pid && isBar(b.hwnd) && b.visible) ShowWindow(b.hwnd,SW_SHOWNA);
        }
        try {
            for (const auto& m : monitors()) {
                auto it = areas.find(m.device);
                if (it == areas.end() || !it->second.changed) continue;
                auto& a = it->second;
                RECT r = relocateWork(a.original,a.bounds,m.bounds);
                RECT applied = relocateWork(a.applied,a.bounds,m.bounds);
                auto restore=restoreInsets(m.work,applied,r);
                if (!EqualRect(&restore,&m.work))
                    SystemParametersInfoW(SPI_SETWORKAREA,0,&restore,0);
            }
            SendNotifyMessageW(HWND_BROADCAST,WM_SETTINGCHANGE,SPI_SETWORKAREA,0);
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
    session.apply();
    require(SetEvent(h[3]));
    for (;;) {
        auto result = WaitForMultipleObjects(3,h,FALSE,INFINITE);
        if (result == WAIT_OBJECT_0 + 2) session.apply();
        else return result == WAIT_FAILED ? 1 : 0;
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
