#pragma once
#include "Base.h"
#include <stop_token>

struct InstalledApp {
    std::wstring name,path,icon;
    bool game;
};
bool storeGameUrl(std::wstring_view);
std::vector<InstalledApp> installedApps(std::stop_token);
