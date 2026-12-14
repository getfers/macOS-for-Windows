#include "ShellPins.h"
#include "Config.h"
#include <nlohmann/json.hpp>
#include <propkey.h>
#include <fstream>
#include <chrono>
#include <set>

namespace {
fs::path folder(REFKNOWNFOLDERID id) {
    PWSTR p{};
    if(FAILED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&p))) return {};
    fs::path path(p);CoTaskMemFree(p);return path;
}
fs::path pinnedDir(const wchar_t* name) {
    return folder(FOLDERID_RoamingAppData)/L"Microsoft/Internet Explorer/Quick Launch/User Pinned"/name;
}
std::vector<fs::path> links(const fs::path& dir) {
    std::vector<fs::path> list;
    if(!dir.is_absolute()) return list;
    std::error_code ec;
    for(fs::directory_iterator it(dir,fs::directory_options::skip_permission_denied,ec),end;!ec && it!=end;it.increment(ec))
        if(samePath(it->path().extension(),L".lnk")) list.push_back(it->path());
    return list;
}
std::wstring expanded(const std::wstring& text) {
    wchar_t result[32768]{};
    const auto length=ExpandEnvironmentStringsW(text.c_str(),result,ARRAYSIZE(result));
    return length && length<=ARRAYSIZE(result)?result:L"";
}
struct ItemId {
    PIDLIST_ABSOLUTE value{};
    ~ItemId(){CoTaskMemFree(value);}
};
fs::path resolve(PCIDLIST_ABSOLUTE item) {
    if(!item) return {};
    PWSTR text{};
    if(SUCCEEDED(SHGetNameFromIDList(item,SIGDN_FILESYSPATH,&text))) {
        const fs::path path(text);
        CoTaskMemFree(text);
        if(auto target=launchPath(path)) return *target;
    }
    ComPtr<IShellItem2> shell;
    if(SUCCEEDED(SHCreateItemFromIDList(item,IID_PPV_ARGS(&shell)))) {
        if(SUCCEEDED(shell->GetString(PKEY_AppUserModel_ID,&text))) {
            fs::path result(std::wstring(appsFolder)+text);
            CoTaskMemFree(text);
            if(!pinnedAppId(result).empty()) return result;
        }
    }
    return {};
}
void append(std::vector<fs::path>& list,const fs::path& path) {
    if(!path.empty() && std::none_of(list.begin(),list.end(),[&](const auto& p){return samePath(p,path);}))
        list.push_back(path);
}
// Explorer's Favorites value is private. Validate each length-prefixed PIDL
// before handing any item to Shell. Never write back a modified blob.
bool walkFavorites(const std::vector<BYTE>& data,const auto& visit) {
    size_t i=0;
    while(i<data.size()) {
        if(data[i]==0xff) return i+1==data.size();
        if(data[i++]!=0 || data.size()-i<4) return false;
        DWORD bytes{};
        memcpy(&bytes,data.data()+i,4);i+=4;
        if(bytes<4 || bytes>data.size()-i) return false;
        const size_t end=i+bytes;
        size_t pos=i;
        while(pos+2<end) {
            WORD n{};memcpy(&n,data.data()+pos,2);
            if(n<2 || n>end-pos-2) return false;
            pos+=n;
        }
        if(pos+2!=end || data[pos] || data[pos+1]) return false;
        visit(i,bytes);i=end;
    }
    return true;
}
std::wstring label(const fs::path& path) {
    ItemId id;
    if(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&id.value,0,nullptr))) {
        PWSTR name{};
        if(SUCCEEDED(SHGetNameFromIDList(id.value,SIGDN_NORMALDISPLAY,&name))) {
            std::wstring result(name);CoTaskMemFree(name);
            if(!result.empty()) return result;
        }
    }
    return path.stem().wstring();
}
}
bool validTaskband(const std::vector<BYTE>& data) {
    return walkFavorites(data,[](size_t,DWORD){});
}
std::vector<fs::path> taskbarPins() {
    std::vector<fs::path> result;
    constexpr auto key=L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband";
    DWORD bytes{};
    if(RegGetValueW(HKEY_CURRENT_USER,key,L"Favorites",RRF_RT_REG_BINARY,nullptr,nullptr,&bytes)==ERROR_SUCCESS &&
        bytes && bytes<4*1024*1024) {
        std::vector<BYTE> data(bytes);
        if(RegGetValueW(HKEY_CURRENT_USER,key,L"Favorites",RRF_RT_REG_BINARY,nullptr,data.data(),&bytes)==ERROR_SUCCESS) {
            data.resize(bytes);
            if(validTaskband(data)) walkFavorites(data,[&](size_t i,DWORD size) {
                std::vector<BYTE> aligned(data.begin()+i,data.begin()+i+size);
                append(result,resolve(reinterpret_cast<PCIDLIST_ABSOLUTE>(aligned.data())));
            });
        }
    }
    for(const auto& link:links(pinnedDir(L"TaskBar"))) if(auto path=launchPath(link)) append(result,*path);
    return result;
}

namespace {
bool mirrorShortcut(const fs::path& target,bool add,const fs::path& dir,
                    const fs::path& backup,PCIDLIST_ABSOLUTE pidl);
}

bool mirrorTaskbarPin(const fs::path& target,bool add) {
    auto dir=pinnedDir(L"TaskBar");
    if(!dir.is_absolute()) return false;
    ItemId id;
    if(SUCCEEDED(SHParseDisplayName(target.c_str(),nullptr,&id.value,0,nullptr))) {
        SHELLEXECUTEINFOW cmd{sizeof(cmd)};
        cmd.fMask=SEE_MASK_INVOKEIDLIST|SEE_MASK_FLAG_NO_UI;
        cmd.lpIDList=id.value;cmd.lpVerb=add?L"taskbarpin":L"taskbarunpin";
        cmd.nShow=SW_SHOWNORMAL;
        if(ShellExecuteExW(&cmd)) return true;
    }
    return mirrorShortcut(target,add,dir,Config::directory()/L"Unpinned",id.value);
}
namespace {
bool mirrorShortcut(const fs::path& target,bool add,const fs::path& dir,
                    const fs::path& backup,PCIDLIST_ABSOLUTE pidl) {
    // Recent shells may omit the verb. Mirror the shortcut independently.
    // Preserve user-created links when unpinning, and never overwrite a namesake.
    for(const auto& path:links(dir)) {
        auto pin=launchPath(path);
        if(!pin || !samePath(*pin,target)) continue;
        if(add) return true;
        fs::create_directories(backup);
        const auto destination=backup/(std::to_wstring(GetTickCount64())+L"-"+path.filename().wstring());
        if(!MoveFileExW(path.c_str(),destination.c_str(),MOVEFILE_COPY_ALLOWED)) return false;
        SHChangeNotify(SHCNE_DELETE,SHCNF_PATHW,path.c_str(),nullptr);
        return true;
    }
    if(!add) return false;
    fs::create_directories(dir);
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link))) ||
       FAILED(link.As(&file))) return false;
    if(!pinnedAppId(target).empty()) {
        if(!pidl || FAILED(link->SetIDList(pidl))) return false;
    } else if(FAILED(link->SetPath(target.c_str()))) return false;
    auto name=label(target);
    for(auto& c:name) if(wcschr(L"\\/:*?\"<>|",c)) c=L'_';
    if(name.empty()) name=L"Приложение";
    name.resize(std::min<size_t>(name.size(),96));
    auto path=dir/(name+L".lnk");
    for(unsigned n=2;fs::exists(path);++n) path=dir/(name+L" ("+std::to_wstring(n)+L").lnk");
    if(FAILED(file->Save(path.c_str(),TRUE))) return false;
    SHChangeNotify(SHCNE_CREATE,SHCNF_PATHW,path.c_str(),nullptr);
    return true;
}

// Use Microsoft's decoder for versioned (including compressed) start2.bin
// layouts. Only the current user's ordered pinnedList leaves the helper.
nlohmann::json exportStart(std::stop_token stop) {
    wchar_t system[MAX_PATH]{},guid[40]{};
    GUID id{};
    if(stop.stop_requested()) return {};
    if(!GetSystemDirectoryW(system,MAX_PATH) || FAILED(CoCreateGuid(&id)) ||
       !StringFromGUID2(id,guid,ARRAYSIZE(guid))) return {};
    const auto exe=fs::path(system)/L"WindowsPowerShell/v1.0/powershell.exe";
    const auto path=fs::temp_directory_path()/(std::wstring(guid)+L".json");
    struct Cleanup {
        fs::path file;
        ~Cleanup(){std::error_code ec;fs::remove(file,ec);}
    } cleanup{path};
    // Pass only a generated GUID to PowerShell, never an app name or a user path.
    std::wstring command=L"powershell.exe -NoProfile -NonInteractive -NoLogo -Command \""
        L"$p=[IO.Path]::Combine([IO.Path]::GetTempPath(),'"+path.filename().wstring()+
        L"'); Export-StartLayout -Path $p -ErrorAction Stop\"";
    STARTUPINFOW options{sizeof(options)};
    PROCESS_INFORMATION process{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                       system,&options,&process)) return {};
    Handle child(process.hProcess),thread(process.hThread);
    const auto until=GetTickCount64()+10000;
    while(WaitForSingleObject(child.value,100)==WAIT_TIMEOUT) {
        if(stop.stop_requested() || GetTickCount64()>=until) {
            TerminateProcess(child.value,ERROR_CANCELLED);
            WaitForSingleObject(child.value,1000);
            return {};
        }
    }
    std::ifstream input(path,std::ios::binary);
    if(!input) return {};
    return nlohmann::json::parse(input,nullptr,false);
}
}
fs::file_time_type startLayoutStamp() {
    const auto dir=folder(FOLDERID_LocalAppData)/L"Packages/Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy/LocalState";
    fs::file_time_type stamp=fs::file_time_type::min();
    for(const auto& path:{dir/L"start2.bin",dir/L"start.bin",pinnedDir(L"StartMenu")}) {
        std::error_code ec;
        auto time=fs::last_write_time(path,ec);
        if(!ec) stamp=std::max(stamp,time);
    }
    return stamp;
}
std::vector<ShellTile> startPins(std::stop_token stop) {
    std::vector<ShellTile> tiles;
    auto add=[&](const fs::path& path) {
        if(stop.stop_requested() || path.empty() ||
           std::any_of(tiles.begin(),tiles.end(),[&](const auto& t){return samePath(t.path,path);})) return;
        auto name=label(path);
        if(!name.empty()) tiles.push_back({std::move(name),path.wstring(),L"",{}});
    };
    auto data=exportStart(stop);
    if(data.contains("pinnedList") && data["pinnedList"].is_array()) {
        for(const auto& item:data["pinnedList"]) {
            for(const auto key:{"packagedAppId","desktopAppId","desktopAppLink"}) {
                auto p=item.find(key);
                if(p==item.end() || !p->is_string()) continue;
                const auto& text=p->get_ref<const std::string&>();
                const auto value=fs::path(std::u8string(text.begin(),text.end())).wstring();
                if(!strcmp(key,"desktopAppLink")) {
                    fs::path path=expanded(value);
                    if(path.is_absolute() && (samePath(path.extension(),L".lnk") ||
                       samePath(path.extension(),L".url") || samePath(path.extension(),L".exe"))) add(path);
                } else {
                    const fs::path path(std::wstring(appsFolder)+value);
                    if(!pinnedAppId(path).empty()) add(path);
                }
                break;
            }
        }
    } else for(const auto& link:links(pinnedDir(L"StartMenu"))) add(link);
    return tiles;
}

std::vector<ShellTile> recommendations(std::stop_token stop) {
    using namespace std::chrono;
    struct Candidate {fs::file_time_type time;fs::path path;bool installed;};
    std::vector<Candidate> files;
    const auto now=fs::file_time_type::clock::now();
    for(const auto* id:{&FOLDERID_Recent,&FOLDERID_Programs,&FOLDERID_CommonPrograms}) {
        const auto dir=folder(*id);
        if(!dir.is_absolute()) continue;
        const bool installed=id!=&FOLDERID_Recent;
        std::error_code ec;
        for(fs::recursive_directory_iterator it(dir,fs::directory_options::skip_permission_denied,ec),end;
            !ec && it!=end && !stop.stop_requested();it.increment(ec)) {
            if(!installed) it.disable_recursion_pending();
            if(!samePath(it->path().extension(),L".lnk")) continue;
            std::error_code error;
            const auto time=it->last_write_time(error);
            if(!error && (!installed || time>now-days(7))) files.push_back({time,it->path(),installed});
        }
    }
    std::stable_sort(files.begin(),files.end(),[](auto& a,auto& b){return a.time>b.time;});
    std::vector<ShellTile> result;
    std::set<fs::path> targets;
    for(const auto& item:files) {
        if(stop.stop_requested() || result.size()>=6) break;
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> persist;
        wchar_t target[32768]{};
        if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link))) ||
           FAILED(link.As(&persist)) || FAILED(persist->Load(item.path.c_str(),STGM_READ)) ||
           FAILED(link->GetPath(target,ARRAYSIZE(target),nullptr,SLGP_RAWPATH))) continue;
        fs::path path=expanded(target);
        std::error_code error;
        if(!path.is_absolute() || path.native().starts_with(L"\\\\") || !fs::is_regular_file(path,error) ||
           !targets.insert(path).second) continue;
        auto minutesAgo=duration_cast<minutes>(now-item.time).count();
        std::wstring age=minutesAgo<1?L"только что":minutesAgo<60?std::to_wstring(minutesAgo)+L" мин назад":
            minutesAgo<1440?std::to_wstring(minutesAgo/60)+L" ч назад":std::to_wstring(minutesAgo/1440)+L" дн назад";
        result.push_back({item.installed?item.path.stem().wstring():path.filename().wstring(),
            item.installed?item.path.wstring():path.wstring(),
            (item.installed?L"Добавлено · ":L"Недавние · ")+age,{}});
    }
    return result;
}
