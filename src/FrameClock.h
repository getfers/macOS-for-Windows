#pragma once
#include "Base.h"
#include <thread>
#include <mutex>
#include <dxgi.h>

inline double frameTime() noexcept {
    static const double frequency=[] {LARGE_INTEGER n{};QueryPerformanceFrequency(&n);return double(n.QuadPart);}();
    LARGE_INTEGER tick{};QueryPerformanceCounter(&tick);
    return double(tick.QuadPart)/frequency;
}

// Normalized response of a critically damped spring with zero initial velocity.
inline double springProgress(double time) noexcept {
    const double t=std::clamp(time,0.,1.);
    return (1-(1+8*t)*std::exp(-8*t))/(1-9*std::exp(-8.));
}

inline float frameResponse(double now,double previous) noexcept {
    const double dt=previous?std::clamp(now-previous,0.,.1):0.;
    return float(-std::expm1(-22*dt));
}

class FrameClock {
    Handle wake_;
    std::mutex gate_;
    ComPtr<IDXGIOutput> secondary_;
    std::jthread thread_;
    bool pending_{};
public:
    explicit FrameClock(HWND host) : wake_(CreateEventW(nullptr,FALSE,FALSE,nullptr)) {
        require(wake_.value!=nullptr);
        thread_=std::jthread([this,host](std::stop_token stop) {
            while(WaitForSingleObject(wake_.value,INFINITE)==WAIT_OBJECT_0 && !stop.stop_requested()) {
                // DwmFlush can keep the primary cadence on a slower second display.
                ComPtr<IDXGIOutput> local;
                {std::lock_guard lock(gate_);local=secondary_;}
                const bool synchronized=(local && SUCCEEDED(local->WaitForVBlank())) || SUCCEEDED(DwmFlush());
                if(!stop.stop_requested()) PostMessageW(host,msgFrame,synchronized,0);
            }
        });
    }
    ~FrameClock() {thread_.request_stop();SetEvent(wake_.value);}
    void setSecondary(IDXGIOutput* output) {
        std::lock_guard lock(gate_);
        secondary_=output;
    }
    void request() {
        if(!pending_) {pending_=true;SetEvent(wake_.value);}
    }
    void received() {pending_=false;}
};
