#pragma once
#include "Base.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

struct NowPlaying {
    std::wstring title, artist, source;
    bool session{}, playing{};
    std::shared_ptr<const std::vector<BYTE>> art;
    int volume{-1};
};
enum class MediaCommand { refresh, playback, previous, toggle, next, quieter, louder, volume, setVolume };
class Media {
    struct State;
    std::shared_ptr<State> state_;
    std::thread thread_;
    static void run(std::shared_ptr<State>);
public:
    explicit Media(HWND host);
    ~Media();
    void command(MediaCommand);
    void setVolume(int);
    NowPlaying snapshot() const;
};
