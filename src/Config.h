#pragma once
#include "Base.h"
#include "Weather.h"
struct Config {
    std::vector<fs::path> pins;
    std::optional<WeatherLocation> weather;
    static fs::path directory();
    static Config load();
    void save() const;
};
std::optional<fs::path> launchPath(fs::path file);
