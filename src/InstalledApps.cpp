#include "InstalledApps.h"
#include <fstream>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>

namespace {
struct RegistryKey {
    HKEY value{};
    ~RegistryKey() {if(value) RegCloseKey(value);}
};

std::wstring readValue(HKEY key,const wchar_t* name) {
    std::wstring out(32768,L'\0');
    DWORD bytes=DWORD(out.size()*sizeof(wchar_t));
    if(RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,out.data(),&bytes)!=ERROR_SUCCESS)
        return {};
    out.resize(wcslen(out.c_str()));
    return out;
}

void registryEntries(const wchar_t* path,std::stop_token stop,const auto& read) {
    for(HKEY hive:{HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE}) for(REGSAM view:{KEY_WOW64_32KEY,KEY_WOW64_64KEY}) {
        RegistryKey branch;
        if(RegOpenKeyExW(hive,path,0,KEY_READ|view,&branch.value)!=ERROR_SUCCESS) continue;
        for(DWORD i=0;!stop.stop_requested();++i) {
            wchar_t name[256]{};
            DWORD length=ARRAYSIZE(name);
            const auto result=RegEnumKeyExW(branch.value,i,name,&length,nullptr,nullptr,nullptr,nullptr);
            if(result==ERROR_MORE_DATA) continue;
            if(result!=ERROR_SUCCESS) break;
            RegistryKey row;
            if(RegOpenKeyExW(branch.value,name,0,KEY_READ|view,&row.value)==ERROR_SUCCESS) read(row.value);
        }
    }
}

fs::path knownFolder(const KNOWNFOLDERID& id) {
    PWSTR path{};
    if(FAILED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&path))) return {};
    const fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

bool fileExists(const fs::path& path) {
    std::error_code error;
    return path.is_absolute() && fs::is_regular_file(path,error);
}

bool directoryExists(const fs::path& path) {
    std::error_code error;
    return path.is_absolute() && fs::is_directory(path,error);
}

void directoryEntries(const fs::path& path,std::stop_token stop,const auto& read) {
    if(!path.is_absolute()) return;
    std::error_code error;
    fs::directory_iterator item(path,fs::directory_options::skip_permission_denied,error),end;
    while(!stop.stop_requested() && item!=end && !error) {
        read(item->path());
        item.increment(error);
    }
}

std::string readText(const fs::path& path) {
    std::error_code error;
    const auto size=fs::file_size(path,error);
    if(error || size>8*1024*1024) return {};
    std::ifstream input(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(input),{}};
}

std::wstring widen(std::string_view text) {
    if(text.empty()) return {};
    const auto size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0);
    if(!size) return {};
    std::wstring out(size,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),out.data(),size);
    return out;
}

std::wstring urlComponent(std::string_view value) {
    constexpr wchar_t hex[]=L"0123456789ABCDEF";
    std::wstring out;
    for(unsigned char c:value) {
        if((c>='0' && c<='9') || (c>='A' && c<='Z') || (c>='a' && c<='z') ||
           c=='-' || c=='_' || c=='.' || c=='~') out.push_back(wchar_t(c));
        else {out.push_back(L'%');out.push_back(hex[c>>4]);out.push_back(hex[c&15]);}
    }
    return out;
}

std::string vdfString(std::string_view value) {
    std::string out;
    for(size_t i=0;i<value.size();++i) {
        if(value[i]=='\\' && i+1<value.size() && (value[i+1]=='\\' || value[i+1]=='"')) ++i;
        out.push_back(value[i]);
    }
    return out;
}

std::vector<std::string> vdfValues(const std::string& data,std::string_view key) {
    // Match quoted scalar pairs and consume whole tokens, including escaped quotes.
    static const std::regex tokens(R"vdf(//[^\r\n]*|"((?:\\.|[^"\\])*)"|[{}])vdf");
    std::vector<std::string> values;
    bool scalar=false,wanted=false;
    for(std::sregex_iterator match(data.begin(),data.end(),tokens),end;match!=end;++match) {
        if(!(*match)[1].matched) {
            if(match->str()=="{" || match->str()=="}") scalar=wanted=false;
            continue;
        }
        auto word=vdfString((*match)[1].str());
        if(scalar) {
            if(wanted) values.push_back(std::move(word));
            scalar=wanted=false;
        } else {
            scalar=true;
            wanted=_stricmp(word.c_str(),key.data())==0;
        }
    }
    return values;
}

std::string vdfValue(const std::string& data,std::string_view key) {
    auto values=vdfValues(data,key);
    return values.empty()?std::string{}:std::move(values.front());
}

std::string jsonString(const nlohmann::json& object,const char* key) {
    const auto value=object.find(key);
    return value!=object.end() && value->is_string()?value->get<std::string>():std::string{};
}

void steam(std::vector<InstalledApp>& out,std::stop_token stop) {
    RegistryKey key;
    fs::path root;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Valve\\Steam",0,KEY_READ,&key.value)==ERROR_SUCCESS)
        root=readValue(key.value,L"SteamPath");
    if(!directoryExists(root)) root=knownFolder(FOLDERID_ProgramFilesX86)/L"Steam";
    if(!directoryExists(root)) return;
    std::set<fs::path> libraries{root};
    for(const auto& path:vdfValues(readText(root/L"steamapps/libraryfolders.vdf"),"path"))
        libraries.emplace(widen(path));
    for(const auto& library:libraries) directoryEntries(library/L"steamapps",stop,[&](const fs::path& file){
        if(!file.filename().wstring().starts_with(L"appmanifest_") || file.extension()!=L".acf") return;
        const auto data=readText(file);
        const auto id=vdfValue(data,"appid"),install=vdfValue(data,"installdir");
        auto name=widen(vdfValue(data,"name"));
        if(name.empty() || id.empty() || id.find_first_not_of("0123456789")!=std::string::npos ||
           install.empty() || !directoryExists(library/L"steamapps/common"/widen(install))) return;
        fs::path icon;
        const auto direct=root/L"steam/games"/(widen(id)+L".ico");
        if(fileExists(direct)) icon=direct;
        directoryEntries(root/L"appcache/librarycache"/widen(id),stop,[&](const fs::path& candidate){
            if(icon.empty() && (samePath(candidate.extension(),L".ico"))) icon=candidate;
        });
        if(icon.empty()) {
            directoryEntries(library/L"steamapps/common"/widen(install),stop,[&](const fs::path& candidate){
                if(icon.empty() && samePath(candidate.stem(),widen(install)) && samePath(candidate.extension(),L".exe"))
                    icon=candidate;
            });
        }
        out.push_back({std::move(name),L"steam://rungameid/"+widen(id),icon.wstring(),true});
    });
}

void epic(std::vector<InstalledApp>& out,std::stop_token stop) {
    directoryEntries(knownFolder(FOLDERID_ProgramData)/L"Epic/EpicGamesLauncher/Data/Manifests",stop,[&](const fs::path& file){
        if(!samePath(file.extension(),L".item")) return;
        const auto data=nlohmann::json::parse(readText(file),nullptr,false);
        if(!data.is_object() || data.value("bIsIncompleteInstall",nlohmann::json(false))==true) return;
        auto name=widen(jsonString(data,"DisplayName"));
        const auto install=fs::path(widen(jsonString(data,"InstallLocation")));
        const auto artifact=jsonString(data,"AppName"),item=jsonString(data,"CatalogItemId"),space=jsonString(data,"CatalogNamespace");
        const auto exe=install/widen(jsonString(data,"LaunchExecutable"));
        if(name.empty() || artifact.empty() || !directoryExists(install) || !fileExists(exe)) return;
        auto path=L"com.epicgames.launcher://apps/";
        const auto endpoint=space.empty() || item.empty()?urlComponent(artifact):
            urlComponent(space)+L"%3A"+urlComponent(item)+L"%3A"+urlComponent(artifact);
        out.push_back({std::move(name),path+endpoint+L"?action=launch&silent=true",exe.wstring(),true});
    });
}

void ea(std::vector<InstalledApp>& out,std::stop_token stop) {
    std::map<fs::path,std::wstring> installs;
    registryEntries(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",stop,[&](HKEY key){
        fs::path path(readValue(key,L"InstallLocation"));
        if(!path.empty()) installs.try_emplace(std::move(path),readValue(key,L"DisplayName"));
    });
    directoryEntries(knownFolder(FOLDERID_ProgramFiles)/L"EA Games",stop,[&](const fs::path& path){
        if(directoryExists(path)) installs.try_emplace(path,path.filename().wstring());
    });
    const std::regex ids(R"(<contentID>\s*([A-Za-z0-9._:-]+)\s*</contentID>)",std::regex::icase);
    for(const auto& [path,name]:installs) {
        if(stop.stop_requested()) return;
        if(!path.is_absolute()) continue;
        auto data=readText(path/L"__Installer/installerdata.xml");
        if(data.empty()) continue;
        std::wstring offers;
        for(std::sregex_iterator match(data.begin(),data.end(),ids),end;match!=end;++match) {
            if(!offers.empty()) offers+=L',';
            offers+=urlComponent((*match)[1].str());
        }
        if(!offers.empty()) out.push_back({name.empty()?path.filename().wstring():name,
            L"origin2://game/launch/?offerIds="+offers,L"",true});
    }
}
}

bool storeGameUrl(std::wstring_view path) {
    return path.starts_with(L"steam://rungameid/") || path.starts_with(L"steam://run/") ||
           path.starts_with(L"com.epicgames.launcher://apps/") || path.starts_with(L"origin2://game/launch");
}

std::vector<InstalledApp> installedApps(std::stop_token stop) {
    std::vector<InstalledApp> out;
    steam(out,stop);
    epic(out,stop);
    ea(out,stop);
    registryEntries(L"SOFTWARE\\GOG.com\\Games",stop,[&](HKEY key){
        auto name=readValue(key,L"gameName");
        const auto exe=fs::path(readValue(key,L"path"))/readValue(key,L"exe");
        if(!name.empty() && fileExists(exe)) out.push_back({std::move(name),exe.wstring(),exe.wstring(),true});
    });
    registryEntries(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths",stop,[&](HKEY key){
        auto value=readValue(key,nullptr);
        if(value.size()>=2 && value.front()==L'"' && value.back()==L'"') value=value.substr(1,value.size()-2);
        const auto exe=fs::path(value);
        if(samePath(exe.extension(),L".exe") && fileExists(exe))
            out.push_back({exe.stem().wstring(),exe.wstring(),exe.wstring(),false});
    });
    return out;
}
