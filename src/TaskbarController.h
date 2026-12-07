#pragma once
#include "MonitorManager.h"

// Only the recovery process changes Explorer. The UI owns its lifetime signals.
class TaskbarController {
    Handle stop_, refresh_, process_, ready_;
public:
    void start(HANDLE singleton);
    void refresh() const { if (refresh_.value) SetEvent(refresh_.value); }
    HANDLE stopSignal() const { return stop_.value; }
    HANDLE process() const { return process_.value; }
    void stop() noexcept;
    ~TaskbarController() { stop(); }
};
int runRecovery(const wchar_t* handles);
