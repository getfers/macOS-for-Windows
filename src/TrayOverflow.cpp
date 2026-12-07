#include "TrayOverflow.h"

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
        fs::path path=stringValue(entry,L"ExecutablePath");
        std::error_code ec;
        if(!label.empty() && path.is_absolute() && fs::is_regular_file(path,ec))
            paths.emplace(fold(std::move(label)),std::move(path));
    }
    return paths;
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
            next.push_back({std::move(name),path==paths.end()?fs::path{}:path->second,std::move(item)});
        }
    };
    read(FindWindowW(L"TopLevelWindowForOverflowXamlIsland",nullptr),true);
    read(FindWindowW(L"NotifyIconOverflowWindow",nullptr),true);
    read(FindWindowExW(taskbar,nullptr,L"TrayNotifyWnd",nullptr),false);
    read(taskbar,false);
    if(!next.empty() || IsWindowVisible(taskbar)) rows_=std::move(next);
}

bool TrayOverflow::click(size_t index,bool context,POINT point) {
    if(index>=rows_.size() || shell_!=FindWindowW(L"Shell_TrayWnd",nullptr)) return false;
    auto& element=rows_[index].element;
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
