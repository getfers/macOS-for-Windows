#pragma once
#include "Base.h"
struct Config {
    std::vector<fs::path> pins;
    std::map<std::wstring,POINT> widgetPositions;
    static fs::path directory();
    static Config load();
    void save() const;
};
std::optional<fs::path> launchPath(fs::path file);
