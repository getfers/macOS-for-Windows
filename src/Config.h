#pragma once
#include "Base.h"
#include "Weather.h"
struct Config {
    std::vector<fs::path> pins;
    std::optional<WeatherLocation> weather;
    bool dockAutoHide{true},followTaskbar{true};
    static fs::path directory();
    static Config load();
    void save() const;
};
inline constexpr std::wstring_view appsFolder=L"shell:AppsFolder\\";
std::wstring_view pinnedAppId(const fs::path& path);
std::optional<fs::path> launchPath(fs::path file);
