#pragma once
#include "Base.h"
#include <stop_token>

struct ShellTile {
    std::wstring name,path,detail;
    std::shared_ptr<void> icon;
};
std::vector<fs::path> taskbarPins();
bool mirrorTaskbarPin(const fs::path& target,bool add);
fs::file_time_type startLayoutStamp();
std::vector<ShellTile> startPins(std::stop_token);
std::vector<ShellTile> recommendations(std::stop_token);
bool validTaskband(const std::vector<BYTE>& data);
