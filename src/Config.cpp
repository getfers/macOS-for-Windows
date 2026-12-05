#include "Config.h"
#include <nlohmann/json.hpp>
#include <fstream>
using Json = nlohmann::json;

std::optional<fs::path> launchPath(fs::path p) {
    if (samePath(p.extension(), L".lnk")) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> persist;
        wchar_t target[32768]{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
            FAILED(link.As(&persist)) || FAILED(persist->Load(p.c_str(), STGM_READ)) ||
            FAILED(link->GetPath(target, ARRAYSIZE(target), nullptr, SLGP_RAWPATH))) return {};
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
        wchar_t dir[MAX_PATH]{};
        GetWindowsDirectoryW(dir, MAX_PATH);
        v.pins.push_back(fs::path(dir) / L"explorer.exe");
        v.save();
        return v;
    }
    std::ifstream in(path);
    Json data = Json::parse(in);
    if (!data.is_object()) throw std::runtime_error("config.json must contain an object");
    const auto positions=data.value("widgetPositions",Json::object());
    if (!positions.is_object()) throw std::runtime_error("widgetPositions must contain an object");
    for (const auto& [key,point]:positions.items()) {
        if (point.is_array() && point.size()==2 && point[0].is_number_integer() && point[1].is_number_integer()) {
            std::u8string name(key.begin(),key.end());
            v.widgetPositions.emplace(fs::path(name).wstring(),POINT{point[0].get<LONG>(),point[1].get<LONG>()});
        }
    }
    for (const auto& pin : data.value("pinned", std::vector<std::string>{})) {
        fs::path file = std::u8string(pin.begin(), pin.end());
        if (file.is_absolute() && samePath(file.extension(), L".exe") &&
            std::none_of(v.pins.begin(), v.pins.end(), [&](const auto& q){ return samePath(q,file); }))
            v.pins.push_back(file);
    }
    return v;
}

void Config::save() const {
    const auto dir = directory();
    fs::create_directories(dir);
    Json j{{"pinned", Json::array()}};
    j["widgetPositions"]=Json::object();
    for (const auto& [name,point]:widgetPositions) {
        auto utf=fs::path(name).u8string();
        j["widgetPositions"][std::string(utf.begin(),utf.end())]={point.x,point.y};
    }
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
