#pragma once

#include "../src/Core.hpp"

namespace rm {

// One process per data folder. The system drops the lock when the process
// ends, so a crash never blocks the next start.
class InstanceLock {
public:
    ~InstanceLock() { Release(); }
    enum class Result { Acquired, Busy, Failed };
    Result Acquire(const fs::path& dataDir, std::wstring& error);
    void Release();

private:
    int handle_ = -1;
};

struct LaunchOptions {
    fs::path dataDir = DefaultDataDirectory();
    int port = 0;
    int discoveryPort = 0;
    int runSeconds = 0;
    bool serve = false;
    bool headless = false;
    bool selfTest = false;
    fs::path report;
    fs::path stateReport;
    std::string matchId;
    // Development builds: sheet or window to open for interface checks.
    std::string openView;
};

// Options of this process, for the desktop application.
const LaunchOptions& CurrentLaunchOptions();

}  // namespace rm
