#include "Config.h"
#include "ShellPins.h"
#include <propkey.h>
#include <nlohmann/json.hpp>
#include <fstream>
using Json = nlohmann::json;

std::wstring_view pinnedAppId(const fs::path& path) {
    std::wstring_view value=path.native();
    if(!value.starts_with(appsFolder)) return {};
    value.remove_prefix(appsFolder.size());
    if(value.empty() || value.find_first_of(L"\\/:\r\n")!=std::wstring_view::npos) return {};
    return value;
}
std::optional<fs::path> launchPath(fs::path p) {
    if(!pinnedAppId(p).empty()) return p;
    if (samePath(p.extension(), L".lnk")) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> persist;
        wchar_t target[32768]{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
            FAILED(link.As(&persist)) || FAILED(persist->Load(p.c_str(), STGM_READ))) return {};
        if(FAILED(link->GetPath(target,ARRAYSIZE(target),nullptr,SLGP_RAWPATH)) || !*target) {
            PIDLIST_ABSOLUTE id{};
            if(FAILED(link->GetIDList(&id)) || !id) return {};
            ComPtr<IShellItem2> item;
            auto hr=SHCreateItemFromIDList(id,IID_PPV_ARGS(&item));
            CoTaskMemFree(id);
            PWSTR app{};
            if(FAILED(hr) || FAILED(item->GetString(PKEY_AppUserModel_ID,&app))) return {};
            fs::path result(std::wstring(appsFolder)+app);
            CoTaskMemFree(app);
            if(!pinnedAppId(result).empty()) return result;
            return {};
        }
        wchar_t expanded[32768]{};
        auto n = ExpandEnvironmentStringsW(target, expanded, ARRAYSIZE(expanded));
        if (!n || n > ARRAYSIZE(expanded)) return {};
        p = expanded;
    }
    std::error_code ec;
    if (!p.is_absolute() || !samePath(p.extension(), L".exe") || !fs::is_regular_file(p, ec)) return {};
    return p.lexically_normal();
}

fs::path Config::directory() {
    PWSTR p{};
    check(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p));
    fs::path path(p);
    CoTaskMemFree(p);
    return path / L"macOS-for-Windows";
}

Config Config::load() {
    Config v;
    const auto path = directory() / L"config.json";
    if (!fs::exists(path)) {
        v.pins=taskbarPins();
        v.save();
        return v;
    }
    std::ifstream in(path);
    Json data = Json::parse(in);
    if (!data.is_object()) throw std::runtime_error("config.json must contain an object");
    v.dockAutoHide=data.value("dockAutoHide",true);
    if(data.contains("weather") && !data["weather"].is_null()) {
        const auto& coordinates=data["weather"];
        WeatherLocation location{coordinates.at("latitude").get<double>(),coordinates.at("longitude").get<double>()};
        if(!std::isfinite(location.latitude) || !std::isfinite(location.longitude) ||
           std::abs(location.latitude)>90 || std::abs(location.longitude)>180)
            throw std::runtime_error("Invalid weather coordinates");
        v.weather=location;
    }
    for (const auto& pin : data.value("pinned", std::vector<std::string>{})) {
        fs::path file = std::u8string(pin.begin(), pin.end());
        if ((!pinnedAppId(file).empty() || (file.is_absolute() && samePath(file.extension(), L".exe"))) &&
            std::none_of(v.pins.begin(), v.pins.end(), [&](const auto& q){ return samePath(q,file); }))
            v.pins.push_back(file);
    }
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows,MAX_PATH);
    const bool legacy=v.pins.size()==1 && samePath(v.pins.front(),fs::path(windows)/L"explorer.exe");
    v.followTaskbar=!data.contains("pinned") || data.value("followTaskbar",legacy);
    if(v.followTaskbar) v.pins=taskbarPins();
    return v;
}

void Config::save() const {
    const auto dir = directory();
    fs::create_directories(dir);
    Json j{{"pinned", Json::array()},{"dockAutoHide",dockAutoHide},{"followTaskbar",followTaskbar}};
    j["weather"]=weather?Json{{"latitude",weather->latitude},{"longitude",weather->longitude}}:Json(nullptr);
    for (const auto& p : pins) {
        auto utf = p.u8string();
        j["pinned"].push_back(std::string(utf.begin(), utf.end()));
    }
    const auto target = dir / L"config.json";
    const auto temp = dir / (L"config." + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    try {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << j.dump(2) << '\n';
        out.close();
        require(MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    } catch (...) { std::error_code ec; fs::remove(temp,ec); throw; }
}
