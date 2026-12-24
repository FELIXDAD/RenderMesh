// Entry point of the macOS program: command line, headless node and desktop
// application share one binary, like RenderMesh.exe on Windows.

#include "Instance.hpp"
#include "LocalFiles.hpp"
#include "SelfTest.hpp"

#include "../src/Cli.hpp"

#import <Foundation/Foundation.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <unistd.h>

#ifndef RM_CORE_ONLY
extern "C" void RenderMeshRunApplication(void);
#endif

namespace rm {

namespace {

LaunchOptions gOptions;
std::atomic<bool> gStopRequested = false;

void Print(const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void PrintError(const std::string& text) { std::fprintf(stderr, "%s\n", text.c_str()); }

// Desktop programs start with a soft limit of 256 descriptors. A node with
// many peers, transfers and logs can need more.
void RaiseDescriptorLimit() {
    rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0) return;
    const rlim_t wanted = std::min<rlim_t>(limit.rlim_max, 8192);
    if (limit.rlim_cur >= wanted) return;
    limit.rlim_cur = wanted;
    setrlimit(RLIMIT_NOFILE, &limit);
}

bool ParseNumber(const std::string& text, int low, int high, int& value) {
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
        return false;
    value = std::stoi(text);
    return value >= low && value <= high;
}

bool ParseOptions(const std::vector<std::string>& arguments, std::string& error) {
    gOptions.serve = !arguments.empty() && arguments.front() == "serve";
    for (size_t index = gOptions.serve ? 1 : 0; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        // Arguments that Launch Services and AppKit pass to every application.
        if (argument.starts_with("-psn_")) continue;
        if (argument.starts_with("-NS") || argument.starts_with("-Apple")) {
            ++index;
            continue;
        }
        if (argument == "--headless") {
            gOptions.headless = true;
            continue;
        }
#ifdef RM_DEV_TOOLS
        if (argument == "--self-test") {
            gOptions.selfTest = true;
            continue;
        }
        if (argument == "--no-dialog") continue;
        if (argument == "--test-install-blender" && index + 3 < arguments.size())
            std::exit(RunInstallerTest(arguments[index + 1], arguments[index + 2],
                                       arguments[index + 3]));
        if (argument == "--test-orphan" && index + 1 < arguments.size())
            std::exit(RunOrphanTestProcess(arguments[index + 1]));
#endif
        if (index + 1 >= arguments.size()) {
            error = "Option " + argument + " is not known or needs a value.";
            return false;
        }
        const std::string& value = arguments[++index];
        bool ok = true;
        if (argument == "--data-dir") gOptions.dataDir = fs::absolute(value);
        else if (argument == "--port") ok = ParseNumber(value, 1024, 65535, gOptions.port);
        else if (argument == "--discovery-port")
            ok = ParseNumber(value, 1024, 65535, gOptions.discoveryPort);
        else if (argument == "--run-seconds") ok = ParseNumber(value, 0, 999999, gOptions.runSeconds);
        else if (argument == "--set-match-id") gOptions.matchId = value;
        else if (argument == "--state-report") gOptions.stateReport = value;
#ifdef RM_DEV_TOOLS
        else if (argument == "--report") gOptions.report = value;
        else if (argument == "--open-view") gOptions.openView = value;
#endif
        else {
            error = "Unknown option: " + argument;
            return false;
        }
        if (!ok) {
            error = "Option " + argument + " has a value that is not correct: " + value;
            return false;
        }
    }
    return true;
}

json StateReport(const NodeApp& app) {
    const Config config = app.GetConfig();
    json peers = json::array();
    for (const auto& peer : app.Peers())
        peers.push_back({
            {"node_id", peer.nodeId}, {"name", peer.name}, {"app_version", peer.appVersion},
            {"share", peer.shareEnabled}, {"assigned", peer.assigned},
            {"idle_ready_known", peer.idleReadyKnown}, {"idle_ready", peer.idleReady},
            {"current_task_known", peer.currentTaskKnown},
            {"current_task_id", peer.currentTaskId}, {"idle_seconds", peer.idleSeconds},
        });
    const size_t count = peers.size();
    return {
        {"invite_code", config.inviteCode}, {"pairing_pending", config.pairingPending},
        {"manual_peer_endpoint", config.manualPeerEndpoint},
        {"manual_peer_status", WideToUtf8(app.ManualPeerStatus())},
        {"cluster_token", config.clusterToken}, {"peer_count", count},
        {"peers", std::move(peers)},
    };
}

int RunHeadless() {
    InstanceLock lock;
    std::wstring error;
    InitializeLogging(gOptions.dataDir);
    switch (lock.Acquire(gOptions.dataDir, error)) {
        case InstanceLock::Result::Acquired: break;
        case InstanceLock::Result::Busy:
            PrintError("RenderMesh already runs with the data folder " +
                       gOptions.dataDir.string() + ". Stop that process first.");
            return 1;
        case InstanceLock::Result::Failed: PrintError(WideToUtf8(error)); return 9;
    }
    signal(SIGINT, [](int) { gStopRequested = true; });
    signal(SIGTERM, [](int) { gStopRequested = true; });
    signal(SIGHUP, [](int) { gStopRequested = true; });
    ConfigStore store(gOptions.dataDir);
    Config config = store.Load();
    if (gOptions.port) config.httpPort = gOptions.port;
    if (gOptions.discoveryPort) config.discoveryPort = gOptions.discoveryPort;
    NodeApp app(std::move(store), config);
    // "storage move" ends its request before the node stops, so the files move
    // on this thread.
    std::mutex moveMutex;
    std::optional<fs::path> moveTo;
    NodeApp::HostHooks hooks;
    hooks.moveStorage = [&](const fs::path& folder, std::wstring& problem) {
        std::scoped_lock moveLock(moveMutex);
        fs::path destination = folder;
        if (moveTo) problem = L"本机文件正在移动";
        else if (app.CheckStorageDestination(destination, problem)) problem.clear();
        if (!problem.empty()) return false;
        WriteStorageMoveState(app, "running", 0, {});
        moveTo = destination;
        return true;
    };
    app.SetHostHooks(std::move(hooks));
    if (!app.Start(error)) {
        PrintError(WideToUtf8(error));
        return 2;
    }
    if (!gOptions.matchId.empty()) {
        Config updated = app.GetConfig();
        updated.inviteCode = gOptions.matchId;
        if (!app.UpdateConfig(std::move(updated), error)) {
            PrintError(WideToUtf8(error));
            return 8;
        }
    }
    if (gOptions.serve)
        Print(std::string("RenderMesh ") + kRenderMeshAppVersion + " serves on port " +
              std::to_string(app.GetConfig().httpPort) + ". Press Ctrl+C to stop.");
    const auto started = std::chrono::steady_clock::now();
    while (!gStopRequested.load() &&
           (gOptions.runSeconds == 0 || std::chrono::steady_clock::now() - started <
                                            std::chrono::seconds(gOptions.runSeconds))) {
        SleepMilliseconds(100);
        std::optional<fs::path> destination;
        {
            std::scoped_lock moveLock(moveMutex);
            destination = moveTo;
        }
        if (!destination) continue;
        std::wstring message;
        MoveLocalFiles(app, *destination, &gStopRequested, {}, message);
        std::scoped_lock moveLock(moveMutex);
        moveTo.reset();
    }
    if (!gOptions.stateReport.empty())
        WriteFileAtomic(gOptions.stateReport, StateReport(app).dump(2), error, false, true);
    app.Stop();
    return 0;
}

#ifdef RM_DEV_TOOLS
int RunSelfTests() {
    const fs::path logs =
        fs::temp_directory_path() / ("RenderMesh-self-test-log-" + NewRandomHex(6));
    InitializeLogging(logs);
    // The platform tests start processes and do not share state with the farm
    // tests, so both run at the same time.
    std::wstring result, platformResult;
    bool platformOk = false;
    std::thread platformTests([&] { platformOk = RunPlatformSelfTest(platformResult); });
    bool ok = RunSelfTest(result);
    platformTests.join();
    ok = ok && platformOk;
    result += L"\n" + platformResult;
    if (!gOptions.report.empty()) {
        std::wstring ignored;
        WriteFileAtomic(gOptions.report, WideToUtf8(result), ignored);
    }
    Print(WideToUtf8(result));
    std::error_code cleanupError;
    if (ok) fs::remove_all(logs, cleanupError);
    return ok ? 0 : 1;
}
#endif

}  // namespace

const LaunchOptions& CurrentLaunchOptions() { return gOptions; }

InstanceLock::Result InstanceLock::Acquire(const fs::path& dataDir, std::wstring& error) {
    EnsureDataDirectory(dataDir);
    const fs::path path = dataDir / "instance.lock";
    handle_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (handle_ < 0) {
        error = L"无法使用数据目录 " + dataDir.wstring() + L"：" + LastErrorMessage();
        return Result::Failed;
    }
    if (flock(handle_, LOCK_EX | LOCK_NB) == 0) return Result::Acquired;
    Release();
    return Result::Busy;
}

void InstanceLock::Release() {
    if (handle_ >= 0) ::close(handle_);
    handle_ = -1;
}

}  // namespace rm

int main(int count, char** values) {
    using namespace rm;
    @autoreleasepool {
        signal(SIGPIPE, SIG_IGN);
        setlocale(LC_CTYPE, "UTF-8");
        RaiseDescriptorLimit();
        std::vector<std::string> arguments(values + 1, values + count);
        if (!arguments.empty() && IsCommandLineCommand(Utf8ToWide(arguments.front()))) {
            std::vector<std::wstring> wide;
            for (int index = 0; index < count; ++index) wide.push_back(Utf8ToWide(values[index]));
            std::vector<wchar_t*> pointers;
            for (auto& value : wide) pointers.push_back(value.data());
            return RunCommandLine(count, pointers.data());
        }
        std::string error;
        if (!ParseOptions(arguments, error)) {
            PrintError("Error: " + error);
            return 2;
        }
#ifdef RM_DEV_TOOLS
        if (gOptions.selfTest) return RunSelfTests();
#endif
        if (gOptions.serve || gOptions.headless) return RunHeadless();
#ifdef RM_CORE_ONLY
        PrintError("This build has no desktop application. Use \"serve\" or a command.");
        return 2;
#else
        RenderMeshRunApplication();
        return 0;
#endif
    }
}
