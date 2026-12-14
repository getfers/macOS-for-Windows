#include "Startup.h"

// Redirect only this process. No test writes to either real login key.
static int checkStartup() {
    if(startup::enabled()) return 1;
    if(startup::setForUser(true)!=ERROR_SUCCESS || !startup::enabled()) return 2;
    wchar_t command[32770]{};
    DWORD bytes=sizeof(command);
    if(RegGetValueW(HKEY_CURRENT_USER,startup::runKey,startup::name,RRF_RT_REG_SZ,
                    nullptr,command,&bytes)!=ERROR_SUCCESS || command!=L"\""+exeName()+L"\"") return 3;
    if(startup::setForUser(false)!=ERROR_SUCCESS || startup::enabled()) return 4;
    constexpr wchar_t installed[]=LR"("C:\Program Files\macOS-for-Windows\macOS-for-Windows.exe")";
    for(auto root:{HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE}) {
        if(RegSetKeyValueW(root,startup::runKey,startup::name,REG_SZ,installed,sizeof(installed))!=ERROR_SUCCESS ||
           !startup::enabled()) return 5;
        if(RegDeleteKeyValueW(root,startup::runKey,startup::name)!=ERROR_SUCCESS || startup::enabled()) return 6;
    }
    return 0;
}

int main() {
    GUID id{};
    wchar_t suffix[40]{};
    if(FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,suffix,ARRAYSIZE(suffix))) return 10;
    const auto path=std::wstring(L"Software\\macOS-for-Windows.Tests-")+suffix;
    HKEY temp{},user{},machine{};
    DWORD disposition{};
    if(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,0,KEY_ALL_ACCESS,nullptr,
                       &temp,&disposition)!=ERROR_SUCCESS || disposition!=REG_CREATED_NEW_KEY) return 11;
    int result=12;
    if(RegCreateKeyW(temp,L"User",&user)==ERROR_SUCCESS &&
       RegCreateKeyW(temp,L"Machine",&machine)==ERROR_SUCCESS &&
       RegOverridePredefKey(HKEY_LOCAL_MACHINE,machine)==ERROR_SUCCESS &&
       RegOverridePredefKey(HKEY_CURRENT_USER,user)==ERROR_SUCCESS)
        result=checkStartup();
    RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
    RegOverridePredefKey(HKEY_LOCAL_MACHINE,nullptr);
    if(machine) RegCloseKey(machine);
    if(user) RegCloseKey(user);
    RegCloseKey(temp);
    if(RegDeleteTreeW(HKEY_CURRENT_USER,path.c_str())!=ERROR_SUCCESS) return 13;
    return result;
}
