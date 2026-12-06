#include "TrayOverflow.h"

void TrayOverflow::connect() {
    button_.Reset();
    taskbar_=FindWindowW(L"Shell_TrayWnd",nullptr);
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationElement> bar;
    if(!taskbar_ || FAILED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&automation))) || FAILED(automation->ElementFromHandle(taskbar_,&bar))) return;
    // Explorer uses a shared automation ID for several tray buttons on Windows 11.
    // Match the explicit overflow ID where available or its accessible label.
    const std::pair<PROPERTYID,LPCWSTR> selectors[]{
        {UIA_AutomationIdPropertyId,L"ChevronButton"},
        {UIA_NamePropertyId,L"Показать скрытые значки"},
        {UIA_NamePropertyId,L"Show hidden icons"}
    };
    for(const auto& [property,label]:selectors) {
        VARIANT value{};
        value.vt=VT_BSTR;value.bstrVal=SysAllocString(label);
        if(!value.bstrVal) return;
        ComPtr<IUIAutomationCondition> condition;
        HRESULT hr=automation->CreatePropertyCondition(property,value,&condition);
        VariantClear(&value);
        ComPtr<IUIAutomationElement> item;
        if(SUCCEEDED(hr) && SUCCEEDED(bar->FindFirst(TreeScope_Descendants,condition.Get(),&item)) && item &&
           SUCCEEDED(item->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&button_))) && button_) return;
    }
}

bool TrayOverflow::visible() {
    for(auto name:{L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"})
        if(IsWindowVisible(FindWindowW(name,nullptr))) return true;
    return false;
}

bool TrayOverflow::toggle() {
    if(button_ && taskbar_==FindWindowW(L"Shell_TrayWnd",nullptr) && SUCCEEDED(button_->Invoke())) return true;
    connect();
    return button_ && SUCCEEDED(button_->Invoke());
}
