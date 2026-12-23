// Self-tests for the macOS platform layer (development builds only).

#ifdef RM_DEV_TOOLS

#include "SelfTest.hpp"

#include "BlenderInstallerMac.hpp"

#include "../src/Render.hpp"

#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rm {

namespace {

mode_t Permissions(const fs::path& path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 ? info.st_mode & 0777 : 0;
}

bool ProcessEnds(pid_t pid) {
    for (int step = 0; step < 300; ++step) {
        if (kill(pid, 0) != 0 && errno == ESRCH) return true;
        SleepMilliseconds(10);
    }
    return false;
}

pid_t ReadPid(const fs::path& path) {
    for (int step = 0; step < 300; ++step) {
        const std::string text = ReadFileText(path);
        if (!text.empty() && text.back() == '\n') return std::atoi(text.c_str());
        SleepMilliseconds(10);
    }
    return 0;
}

const char* TestText() {
    const std::wstring wide = L"A\u00e9\u4e2d\U0001f3a8";
    if (WideToUtf8(wide) != "A\xc3\xa9\xe4\xb8\xad\xf0\x9f\x8e\xa8" ||
        Utf8ToWide(WideToUtf8(wide)) != wide)
        return "UTF-8 round trip";
    for (const char* invalid : {"\xc0\xaf", "\xed\xa0\x80", "\xe4\xb8", "\xf5\x80\x80\x80", "\x80"})
        if (!Utf8ToWide(invalid).empty()) return "invalid UTF-8 was accepted";
    // The same visible name, composed and decomposed.
    const std::wstring composed = L"tex/caf\u00e9.png", decomposed = L"tex/cafe\u0301.png";
    if (PortablePathText(decomposed) != composed || PortablePathText(composed) != composed)
        return "file name normalisation";
    if (!SamePathName(composed, decomposed) || !SamePathName(L"CAF\u00c9", L"cafe\u0301") ||
        SamePathName(L"cafe", L"caf\u00e9"))
        return "path comparison";
    if (!IsShellMetadataFile("/a/.DS_Store") || !IsShellMetadataFile("/a/._b.png") ||
        IsShellMetadataFile("/a/b.png"))
        return "shell metadata detection";
    return nullptr;
}

const char* TestCrypto() {
    if (Sha256Prefix("abc", 64) !=
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        return "SHA-256 vector";
    if (HmacSha256("key", "The quick brown fox jumps over the lazy dog") !=
        "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8")
        return "HMAC-SHA256 vector";
    if (NewRandomHex(16) == NewRandomHex(16)) return "random source";
    return nullptr;
}

const char* TestFiles(const fs::path& root) {
    const fs::path data = root / "data";
    ConfigStore(data).Load();
    if (Permissions(data) != 0700 || Permissions(data / "config.json") != 0600)
        return "the credential file is readable by other users";
    std::wstring error;
    const fs::path source = root / "source.bin", copy = root / "copy.bin";
    WriteFileText(source, "content");
    if (!CopyToNewFile(source, copy, {}) || ReadFileText(copy) != "content" ||
        CopyToNewFile(source, copy, {}))
        return "exclusive copy";
    if (CopyToNewFile(source, root / "cancelled", [](uint64_t, uint64_t) { return false; }) ||
        fs::exists(root / "cancelled"))
        return "cancelled copy left a file";
    if (MovePath(source, copy, MoveMode::NewDurable) || !fs::exists(source))
        return "exclusive move replaced a file";
    if (!MovePath(source, copy, MoveMode::ReplaceDurable) || fs::exists(source))
        return "replacing move";
    if (!RemoveFile(copy) || !RemoveFile(copy)) return "remove";
    if (File::OpenRead(root)) return "a folder was opened as a file";
    fs::create_symlink(root, root / "link");
    if (!QueryPathAttributes(root / "link").link || QueryPathAttributes(root / "none").exists ||
        !QueryPathAttributes(root).directory)
        return "path attributes";
    if (FreeDiskBytes(root).value_or(0) == 0) return "free disk space";
    return nullptr;
}

const char* TestPhaseLock() {
    std::wstring error;
    auto lock = FramePhaseLock::Create({}, error);
    if (!lock || !lock->TryLock()) return "frame phase lock";
    // Another process must see the lock, exactly like the batch script does.
    const std::string script = "import fcntl,sys\nf=open(sys.argv[1],'a')\n"
        "try:\n fcntl.flock(f,fcntl.LOCK_EX|fcntl.LOCK_NB)\nexcept OSError:\n sys.exit(7)\n";
    const fs::path log = fs::temp_directory_path() / ("rm-lock-" + NewRandomHex(4) + ".log");
    auto run = [&] {
        return RunProcess("/usr/bin/python3", {L"-c", Utf8ToWide(script), lock->Name()}, log)
            .exitCode;
    };
    const uint32_t held = run();
    lock->Unlock();
    const uint32_t released = run();
    RemoveFile(log);
    return held == 7 && released == 0 ? nullptr : "frame phase lock between processes";
}

const char* TestProcess(const fs::path& root) {
    const fs::path log = root / "process.log";
    const ProcessResult plain = RunProcess(
        "/bin/sh", {L"-c", L"echo \"$1\"; exit 5", L"sh", L"a b\"c \u4e2d"}, log);
    if (!plain.started || plain.exitCode != 5 ||
        ReadFileText(log) != "a b\"c \xe4\xb8\xad\n")
        return "arguments, output or exit code";
    if (RunProcess(root / "missing", {}, log).started) return "missing executable";
    // Descendants must end together with the process.
    const std::wstring tree = L"sleep 60 & echo $! > child.pid; wait";
    std::atomic<bool> stop = false;
    pid_t child = 0;
    std::thread stopper([&] {
        child = ReadPid(root / "child.pid");
        stop = true;
    });
    const ProcessResult stopped = RunProcess("/bin/sh", {L"-c", tree}, log, &stop);
    stopper.join();
    if (stopped.exitCode != 92 || child <= 0 || !ProcessEnds(child))
        return "stop did not end the process tree";
    RemoveFile(root / "child.pid");
    const ProcessResult timed = RunProcess("/bin/sh", {L"-c", tree}, log, nullptr,
                                           std::chrono::milliseconds(300));
    if (!timed.timedOut || !ProcessEnds(ReadPid(root / "child.pid"))) return "timeout";
    return nullptr;
}

// A second copy of this program starts a long process and is killed; its
// process must not survive.
const char* TestCrashCleanup(const fs::path& root) {
    const fs::path pidFile = root / "orphan.pid";
    const pid_t helper = fork();
    if (helper == 0) {
        execl(ExecutablePath().c_str(), "RenderMesh", "--test-orphan", root.c_str(), nullptr);
        _exit(1);
    }
    const pid_t orphan = ReadPid(pidFile);
    // The guard starts right after the process; give it time to block on the pipe.
    SleepMilliseconds(200);
    kill(helper, SIGKILL);
    waitpid(helper, nullptr, 0);
    if (orphan <= 0) return "crash cleanup setup";
    if (!ProcessEnds(orphan)) {
        kill(orphan, SIGKILL);
        return "a process survived the end of RenderMesh";
    }
    return nullptr;
}

const char* TestSystem() {
    const double idle = IdleSeconds();
    if (idle < 0 || idle > 1e9) return "idle time";
    const HardwareInfo hardware = QueryHardwareInfo();
    if (!hardware.cpuModel.ends_with(kMacHardwareSuffix) || hardware.gpuModels.empty())
        return "hardware information";
    if (ComputerName().empty()) return "computer name";
    for (const auto& network : LocalNetworkAddresses())
        if (network.address == "127.0.0.1" || network.prefixLength > 32) return "network addresses";
    return nullptr;
}

}  // namespace

int RunInstallerTest(const std::string& version, const fs::path& cache,
                     const fs::path& applications) {
    std::atomic<bool> cancel = false;
    std::wstring error;
    std::vector<BlenderCatalogEntry> releases;
    if (!FetchMacBlenderCatalog(releases, cancel, error)) {
        std::printf("%s\n", WideToUtf8(error).c_str());
        return 1;
    }
    for (const auto& release : releases) {
        std::printf("%s%s\n", release.version.c_str(), release.lts ? " LTS" : "");
        if (release.version != version) continue;
        int lastPercent = -1;
        const fs::path executable = InstallMacBlender(
            release, cache, applications, cancel,
            [&](double fraction, const std::wstring& detail) {
                const int percent = static_cast<int>(fraction * 100);
                if (percent / 5 == lastPercent / 5 && percent != 100) return;
                lastPercent = percent;
                std::printf("%d%% %s\n", percent, WideToUtf8(detail).c_str());
            }, error);
        std::printf("%s\n", executable.empty() ? WideToUtf8(error).c_str() : executable.c_str());
        return executable.empty() ? 1 : 0;
    }
    return 0;
}

int RunOrphanTestProcess(const fs::path& root) {
    RunProcess("/bin/sh", {L"-c", L"echo $$ > orphan.pid; exec sleep 60"}, root / "orphan.log");
    return 0;
}

bool RunPlatformSelfTest(std::wstring& report) {
    const fs::path root = fs::temp_directory_path() / ("RenderMesh-mac-test-" + NewRandomHex(6));
    fs::create_directories(root);
    const char* failed = nullptr;
    const std::function<const char*()> tests[] = {
        TestText, TestCrypto, [&] { return TestFiles(root); }, TestPhaseLock,
        [&] { return TestProcess(root); }, [&] { return TestCrashCleanup(root); }, TestSystem};
    for (const auto& test : tests)
        if ((failed = test())) break;
    std::error_code ignored;
    fs::remove_all(root, ignored);
    report = failed ? L"macOS platform self-test failed: " + Utf8ToWide(failed)
                    : L"MAC_PLATFORM_OK";
    return !failed;
}

}  // namespace rm

#endif  // RM_DEV_TOOLS
