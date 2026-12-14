#pragma once
#include "Base.h"

namespace startup {
inline constexpr wchar_t runKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t name[]=L"macOS-for-Windows";

inline bool registered(HKEY root) {
    DWORD bytes{};
    return RegGetValueW(root,runKey,name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,
                        nullptr,nullptr,&bytes)==ERROR_SUCCESS && bytes>sizeof(wchar_t);
}
inline bool enabled() {
    return registered(HKEY_CURRENT_USER) || registered(HKEY_LOCAL_MACHINE);
}
inline LSTATUS setForUser(bool enable) {
    if(!enable) {
        const auto status=RegDeleteKeyValueW(HKEY_CURRENT_USER,runKey,name);
        return status==ERROR_FILE_NOT_FOUND?ERROR_SUCCESS:status;
    }
    const auto command=L"\""+exeName()+L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER,runKey,name,REG_SZ,command.c_str(),
                           DWORD((command.size()+1)*sizeof(wchar_t)));
}
inline void toggle(HWND owner) {
    // Older setups wrote a shared value. Never change all users silently.
    const bool legacy=registered(HKEY_LOCAL_MACHINE);
    const bool enable=!legacy && !registered(HKEY_CURRENT_USER);
    if(legacy) {
        if(MessageBoxW(owner,L"Прежний установщик включил автозапуск для всех пользователей. "
            L"Отключить его для всех? Потребуются права администратора.",
            L"Автозапуск с Windows",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
        if(RegDeleteKeyValueW(HKEY_LOCAL_MACHINE,runKey,name)!=ERROR_SUCCESS) {
            MessageBoxW(owner,L"Не удалось отключить общий автозапуск. Запустите приложение от имени администратора и повторите.",
                        L"Автозапуск с Windows",MB_ICONWARNING);
            return;
        }
    }
    if(setForUser(enable)!=ERROR_SUCCESS || registered(HKEY_CURRENT_USER)!=enable)
        MessageBoxW(owner,L"Не удалось изменить автозапуск для текущего пользователя.",
                    L"Автозапуск с Windows",MB_ICONERROR);
}
}
