#pragma once
#include "Base.h"
struct Config {
    bool islandOnAll{};
    std::vector<fs::path> pins;
    static fs::path directory();
    static Config load();
    void save() const;
};
std::optional<fs::path> launchPath(fs::path file);
