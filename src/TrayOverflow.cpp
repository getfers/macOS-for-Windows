#include "TrayOverflow.h"
#include <commctrl.h>
#include <tlhelp32.h>

namespace {
std::wstring fold(std::wstring text) {
    if(!text.empty()) CharLowerBuffW(text.data(),static_cast<DWORD>(text.size()));
    return text;
}

std::wstring firstLine(std::wstring text) {
    text.resize(std::min(text.size(),text.find_first_of(L"\r\n")));
    return text;
}

std::wstring stringValue(HKEY key,LPCWSTR name) {
    wchar_t result[1024]{};
    DWORD bytes=sizeof(result);
    if(RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,result,&bytes)!=ERROR_SUCCESS)
        return {};
    return result;
}
fs::path registeredPath(std::wstring text) {
    if(text.starts_with(L"{")) {
        const auto end=text.find(L'}');
        if(end==std::wstring::npos) return {};
        GUID id{};
        PWSTR folder{};
        if(FAILED(CLSIDFromString(text.substr(0,end+1).c_str(),&id)) ||
           FAILED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&folder))) return {};
        text.replace(0,end+1,folder);
        CoTaskMemFree(folder);
    }
    return fs::path(text).lexically_normal();
}

// UI Automation supplies live notification entries. Match their accessible
// names to Explorer's metadata to recover the original application icons.
std::map<std::wstring,fs::path> trayExecutables() {
    HKEY key{};
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Control Panel\\NotifyIconSettings",0,KEY_READ,&key)!=ERROR_SUCCESS) return {};
    struct RegistryKey {HKEY key;~RegistryKey(){RegCloseKey(key);}} root{key};
    std::map<std::wstring,fs::path> paths;
    for(DWORD i=0;;++i) {
        wchar_t name[256]{};DWORD length=ARRAYSIZE(name);
        LONG error=RegEnumKeyExW(root.key,i,name,&length,nullptr,nullptr,nullptr,nullptr);
        if(error!=ERROR_SUCCESS) break;
        HKEY entry{};
        if(RegOpenKeyExW(root.key,name,0,KEY_READ,&entry)!=ERROR_SUCCESS) continue;
        RegistryKey close{entry};
        auto label=firstLine(stringValue(entry,L"InitialTooltip"));
        auto path=registeredPath(stringValue(entry,L"ExecutablePath"));
        std::error_code ec;
        if(path.is_absolute() && fs::is_regular_file(path,ec)) {
            if(label.empty()) label=path.stem().wstring();
            paths.emplace(fold(std::move(label)),std::move(path));
        }
    }
    return paths;
}
std::map<std::wstring,HWND> runningWindows() {
    std::map<std::wstring,HWND> running;
    EnumWindows([](HWND window,LPARAM value)->BOOL {
        DWORD pid{};GetWindowThreadProcessId(window,&pid);
        Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        if(!process.value) return TRUE;
        wchar_t path[1024]{};DWORD size=ARRAYSIZE(path);
        if(QueryFullProcessImageNameW(process.value,0,path,&size)) {
            auto& map=*reinterpret_cast<std::map<std::wstring,HWND>*>(value);
            try {
                auto [it,inserted]=map.try_emplace(fold(path),window);
                if(!inserted && !IsWindowVisible(it->second) && IsWindowVisible(window)) it->second=window;
            } catch (...) {return FALSE;}
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&running));
    return running;
}
bool runningExecutable(const fs::path& path,const std::vector<DWORD>& processes) {
    for(DWORD pid:processes) {
        Handle handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        if(!handle.value) continue;
        wchar_t image[1024]{};DWORD size=ARRAYSIZE(image);
        if(QueryFullProcessImageNameW(handle.value,0,image,&size) && samePath(image,path)) return true;
    }
    return false;
}

bool toolbarMessage(HWND toolbar,UINT message,WPARAM w,LPARAM l,DWORD_PTR& result) {
    return SendMessageTimeoutW(toolbar,message,w,l,SMTO_ABORTIFHUNG|SMTO_BLOCK,150,&result)!=0;
}

void readToolbars(HWND root,DWORD expected,std::vector<TrayItem>& out) {
    if(!root) return;
    struct Context {DWORD pid;std::vector<TrayItem>& out;};
    Context context{expected,out};
    EnumChildWindows(root,[](HWND toolbar,LPARAM l)->BOOL {
        auto& ctx=*reinterpret_cast<Context*>(l);
        wchar_t cls[64]{};DWORD pid{};
        GetClassNameW(toolbar,cls,ARRAYSIZE(cls));GetWindowThreadProcessId(toolbar,&pid);
        if(pid!=ctx.pid || wcscmp(cls,TOOLBARCLASSNAMEW)) return TRUE;
        DWORD_PTR count{};
        if(!toolbarMessage(toolbar,TB_BUTTONCOUNT,0,0,count) || count==0 || count>128) return TRUE;
        Handle explorer(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_OPERATION|PROCESS_VM_READ,FALSE,pid));
        if(!explorer.value) return TRUE;
        USHORT guest{},native{};
        if(!IsWow64Process2(explorer.value,&guest,&native) || guest!=IMAGE_FILE_MACHINE_UNKNOWN) return TRUE;
        struct Buffer {
            HANDLE process;void* pointer;bool safe{true};
            ~Buffer(){if(safe && pointer) VirtualFreeEx(process,pointer,0,MEM_RELEASE);}
        } remote{explorer.value,VirtualAllocEx(explorer.value,nullptr,sizeof(TBBUTTON),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)};
        if(!remote.pointer) return TRUE;
        for(DWORD_PTR i=0;i<count;++i) {
            DWORD_PTR result{};
            if(!toolbarMessage(toolbar,TB_GETBUTTON,i,reinterpret_cast<LPARAM>(remote.pointer),result)) {
                // A timed-out toolbar procedure may still hold the address.
                remote.safe=false;
                break;
            }
            TBBUTTON button{};
            if(!result || !ReadProcessMemory(explorer.value,remote.pointer,&button,sizeof(button),nullptr) ||
               (button.fsStyle&BTNS_SEP) || !button.dwData) continue;
            struct NotificationData {HWND window;UINT id,message;DWORD reserved[2];HICON image;};
            NotificationData data{};
            if(!ReadProcessMemory(explorer.value,reinterpret_cast<const void*>(button.dwData),&data,sizeof(data),nullptr) ||
               !IsWindow(data.window) || data.message<WM_USER || data.message>=0xc000) continue;
            DWORD owner{};GetWindowThreadProcessId(data.window,&owner);
            Handle app(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,owner));
            wchar_t path[1024]{};DWORD size=ARRAYSIZE(path);
            if(!app.value || !QueryFullProcessImageNameW(app.value,0,path,&size)) continue;
            try {
                fs::path file(path);
                auto name=file.stem().wstring();
                if(button.iString>0xffff) {
                    wchar_t tip[128]{};
                    if(ReadProcessMemory(explorer.value,reinterpret_cast<const void*>(button.iString),tip,sizeof(tip)-sizeof(wchar_t),nullptr) && tip[0])
                        name=firstLine(tip);
                }
                if(std::any_of(ctx.out.begin(),ctx.out.end(),[&](const TrayItem& row){return samePath(row.executable,file);})) continue;
                TrayItem entry{std::move(name),std::move(file)};
                entry.toolbar=toolbar;entry.toolbarPid=pid;entry.command=button.idCommand;
                entry.owner=data.window;entry.callback=data.message;entry.id=data.id;entry.ownerPid=owner;
                if(auto icon=CopyIcon(data.image)) entry.image={icon,[](void* h){DestroyIcon(static_cast<HICON>(h));}};
                ctx.out.push_back(std::move(entry));
            } catch (...) {return FALSE;}
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&context));
}
}

void TrayOverflow::refresh() {
    auto taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);
    if(taskbar!=shell_) {shell_=taskbar;rows_.clear();}
    if(!taskbar) return;
    if(!automation_) {
        if(FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&automation_)))) return;
        ComPtr<IUIAutomation2> timeouts;
        if(SUCCEEDED(automation_.As(&timeouts))) {
            timeouts->put_ConnectionTimeout(500);
            timeouts->put_TransactionTimeout(500);
        }
    }
    DWORD process{};GetWindowThreadProcessId(taskbar,&process);
    const auto paths=trayExecutables();
    std::vector<TrayItem> next;
    ComPtr<IUIAutomationCondition> any;
    if(FAILED(automation_->CreateTrueCondition(&any))) return;
    auto read=[&](HWND window,bool overflow) {
        DWORD pid{};if(!GetWindowThreadProcessId(window,&pid) || pid!=process) return;
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationElementArray> controls;
        if(FAILED(automation_->ElementFromHandle(window,&root)) ||
           FAILED(root->FindAll(TreeScope_Descendants,any.Get(),&controls))) return;
        int length{};
        if(FAILED(controls->get_Length(&length))) return;
        for(int i=0;i<length;++i) {
            ComPtr<IUIAutomationElement> item;
            CONTROLTYPEID type{};
            if(FAILED(controls->GetElement(i,&item)) || FAILED(item->get_CurrentControlType(&type)) ||
               type!=UIA_ButtonControlTypeId) continue;
            BSTR raw{};
            if(FAILED(item->get_CurrentName(&raw)) || !raw) continue;
            auto name=firstLine(std::wstring(raw,SysStringLen(raw)));SysFreeString(raw);
            auto path=paths.find(fold(name));
            if(name.empty() || (!overflow && path==paths.end()) ||
               std::any_of(next.begin(),next.end(),[&](const TrayItem& row){return row.name==name;})) continue;
            TrayItem row{std::move(name),path==paths.end()?fs::path{}:path->second};
            row.element=std::move(item);
            next.push_back(std::move(row));
        }
    };
    read(FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr),true);
    read(FindWindowW(L"NotifyIconOverflowWindow",nullptr),true);
    read(FindWindowExW(taskbar,nullptr,L"TrayNotifyWnd",nullptr),false);
    read(taskbar,false);
    readToolbars(FindWindowW(L"NotifyIconOverflowWindow",nullptr),process,next);
    readToolbars(FindWindowExW(taskbar,nullptr,L"TrayNotifyWnd",nullptr),process,next);
    const auto running=runningWindows();
    std::map<std::wstring,std::vector<DWORD>> processes;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W processEntry{sizeof(processEntry)};
    DWORD session{};ProcessIdToSessionId(GetCurrentProcessId(),&session);
    if(snapshot.value!=INVALID_HANDLE_VALUE && Process32FirstW(snapshot.value,&processEntry)) {
        do {
            DWORD otherSession{};
            if(ProcessIdToSessionId(processEntry.th32ProcessID,&otherSession) && otherSession==session)
                processes[fold(processEntry.szExeFile)].push_back(processEntry.th32ProcessID);
        } while(Process32NextW(snapshot.value,&processEntry));
    }
    for(const auto& [label,path]:paths) {
        if(std::any_of(next.begin(),next.end(),[&](const TrayItem& row){return samePath(row.executable,path);})) continue;
        auto live=running.find(fold(path.wstring()));
        if(live==running.end()) {
            auto owner=processes.find(fold(path.filename().wstring()));
            if(owner==processes.end() || !runningExecutable(path,owner->second)) continue;
        }
        TrayItem item{path.stem().wstring(),path};
        if(live!=running.end()) {
            item.owner=live->second;
            GetWindowThreadProcessId(item.owner,&item.ownerPid);
        }
        item.fromRegistry=true;
        next.push_back(std::move(item));
    }
    rows_=std::move(next);
}

bool TrayOverflow::click(size_t index,bool context,POINT point) {
    if(index>=rows_.size() || shell_!=FindWindowW(L"Shell_TrayWnd",nullptr)) return false;
    auto& row=rows_[index];
    auto& element=row.element;
    if(!element) {
        if(row.fromRegistry && (!row.owner || !IsWindowVisible(row.owner))) {
            // Metadata-only rows have no notification callback. They offer
            // ordinary activation via Shell and leave context menus alone.
            if(context) return false;
            SHELLEXECUTEINFOW open{sizeof(open)};
            open.lpFile=row.executable.c_str();open.nShow=SW_SHOWNORMAL;
            return ShellExecuteExW(&open)!=FALSE;
        }
        DWORD pid{};
        if(!GetWindowThreadProcessId(row.owner,&pid) || pid!=row.ownerPid) return false;
        if(row.callback) {
            DWORD source{};
            GetWindowThreadProcessId(row.toolbar,&source);
            if(source!=row.toolbarPid) return false;
            return PostMessageW(row.owner,row.callback,row.id,context?WM_RBUTTONUP:WM_LBUTTONUP)!=FALSE;
        }
        if(context) return false;
        if(IsIconic(row.owner)) ShowWindowAsync(row.owner,SW_RESTORE);
        return IsWindowVisible(row.owner) && SetForegroundWindow(row.owner);
    }
    if(!context) {
        ComPtr<IUIAutomationInvokePattern> invoke;
        if(SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&invoke))) &&
           SUCCEEDED(invoke->Invoke())) return true;
        ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
        return SUCCEEDED(element->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(&legacy))) &&
               SUCCEEDED(legacy->DoDefaultAction());
    }
    ComPtr<IUIAutomationElement3> contextual;
    if(SUCCEEDED(element.As(&contextual)) && SUCCEEDED(contextual->ShowContextMenu())) return true;
    UIA_HWND window{};
    if(FAILED(element->get_CurrentNativeWindowHandle(&window)) || !window) return false;
    auto native=reinterpret_cast<HWND>(window);
    if(native==shell_ || native==GetAncestor(native,GA_ROOT)) return false;
    return PostMessageW(native,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(native),MAKELPARAM(point.x,point.y))!=FALSE;
}

bool TrayOverflow::unread() {
    auto shell=FindWindowW(L"Shell_TrayWnd",nullptr);
    if(!shell) return false;
    if(!automation_ && FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,
                                               IID_PPV_ARGS(&automation_)))) return false;
    ComPtr<IUIAutomation2> timeouts;
    if(SUCCEEDED(automation_.As(&timeouts))) {
        timeouts->put_ConnectionTimeout(250);
        timeouts->put_TransactionTimeout(250);
    }
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationCondition> filter;
    ComPtr<IUIAutomationElementArray> controls;
    VARIANT type{};
    type.vt=VT_I4;type.lVal=UIA_ButtonControlTypeId;
    if(FAILED(automation_->ElementFromHandle(shell,&root)) ||
       FAILED(automation_->CreatePropertyCondition(UIA_ControlTypePropertyId,type,&filter)) ||
       FAILED(root->FindAll(TreeScope_Descendants,filter.Get(),&controls))) return false;
    int total{};
    if(FAILED(controls->get_Length(&total))) return false;
    for(int i=0;i<total;++i) {
        ComPtr<IUIAutomationElement> item;
        if(FAILED(controls->GetElement(i,&item))) continue;
        BSTR raw{};
        if(FAILED(item->get_CurrentAutomationId(&raw)) || !raw) continue;
        std::wstring id(raw,SysStringLen(raw));SysFreeString(raw);
        if(id!=L"SystemTrayIcon" && id!=L"NotificationCenterButton") continue;
        for(auto property:{UIA_NamePropertyId,UIA_HelpTextPropertyId}) {
            VARIANT value{};
            if(SUCCEEDED(item->GetCurrentPropertyValue(property,&value)) && value.vt==VT_BSTR && value.bstrVal) {
                auto label=fold(std::wstring(value.bstrVal,SysStringLen(value.bstrVal)));
                if(label.find(L"no new notification")==std::wstring::npos &&
                   label.find(L"нет новых уведомлений")==std::wstring::npos &&
                   (label.find(L"new notification")!=std::wstring::npos ||
                    label.find(L"новое уведомлени")!=std::wstring::npos ||
                    label.find(L"новых уведомлени")!=std::wstring::npos)) {
                    VariantClear(&value);
                    return true;
                }
            }
            VariantClear(&value);
        }
    }
    return false;
}
