// Windows implementation of Platform.hpp and of the process, file and hash
// classes declared in Core.hpp.

#ifdef _WIN32

#include "Sockets.hpp"

#include <iphlpapi.h>

#include "Core.hpp"

#include <bcrypt.h>
#include <dxgi1_2.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cwctype>

namespace rm {

namespace {

std::string TrimAscii(std::string value) {
    auto whitespace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    value.erase(value.begin(), std::find_if_not(value.begin(), value.end(), whitespace));
    value.erase(std::find_if_not(value.rbegin(), value.rend(), whitespace).base(), value.end());
    return value;
}

std::string HexDigest(const unsigned char* digest, size_t size) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string text(size * 2, '0');
    for (size_t index = 0; index < size; ++index) {
        text[index * 2] = kHex[digest[index] >> 4];
        text[index * 2 + 1] = kHex[digest[index] & 15];
    }
    return text;
}

}  // namespace

std::wstring QuoteCommandLineArgument(const std::wstring& value) {
    // An empty argument must stay visible as "" or the arguments shift.
    if (!value.empty() && value.find_first_of(L" \t\"") == std::wstring::npos) return value;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++slashes;
        } else if (ch == L'\"') {
            out.append(slashes * 2 + 1, L'\\');
            out.push_back(ch);
            slashes = 0;
        } else {
            out.append(slashes, L'\\');
            slashes = 0;
            out.push_back(ch);
        }
    }
    out.append(slashes * 2, L'\\');
    out.push_back(L'\"');
    return out;
}

namespace {

class WindowsProcessTree {
public:
    WindowsProcessTree() {
        handle_ = CreateJobObjectW(nullptr, nullptr);
        if (!handle_) return;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(handle_, JobObjectExtendedLimitInformation,
                                     &limits, sizeof(limits))) {
            CloseHandle(handle_);
            handle_ = nullptr;
        }
    }

    ~WindowsProcessTree() {
        if (handle_) CloseHandle(handle_);
    }

    WindowsProcessTree(const WindowsProcessTree&) = delete;
    WindowsProcessTree& operator=(const WindowsProcessTree&) = delete;

    bool TryAssign(HANDLE process, std::wstring& error) {
        if (!handle_) {
            error = L"无法创建 Windows 进程树容器";
            return false;
        }
        if (!AssignProcessToJobObject(handle_, process)) {
            error = LastErrorMessage();
            return false;
        }
        assigned_ = true;
        return true;
    }

    bool Terminate(DWORD exitCode) const {
        return assigned_ && TerminateJobObject(handle_, exitCode);
    }

private:
    HANDLE handle_ = nullptr;
    bool assigned_ = false;
};

// The environment of this process with another folder for temporary files.
// Windows wants the names in alphabetical order.
std::vector<wchar_t> EnvironmentWithTemporaryFolder(const fs::path& folder) {
    std::vector<std::wstring> entries;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* entry = block; *entry; entry += wcslen(entry) + 1)
            entries.emplace_back(entry);
        FreeEnvironmentStringsW(block);
    }
    // The hidden entries of the current folders start with '='.
    auto name = [](const std::wstring& entry) { return entry.substr(0, entry.find(L'=', 1)); };
    for (const std::wstring variable : {L"TEMP", L"TMP"}) {
        auto place = std::find_if(entries.begin(), entries.end(), [&](const std::wstring& entry) {
            const std::wstring other = name(entry);
            return CompareStringOrdinal(other.c_str(), -1, variable.c_str(), -1, TRUE) >=
                CSTR_EQUAL;
        });
        const std::wstring value = variable + L"=" + fs::absolute(folder).wstring();
        if (place != entries.end() && _wcsicmp(name(*place).c_str(), variable.c_str()) == 0)
            *place = value;
        else
            entries.insert(place, value);
    }
    std::vector<wchar_t> result;
    for (const auto& entry : entries)
        result.insert(result.end(), entry.c_str(), entry.c_str() + entry.size() + 1);
    result.push_back(L'\0');
    return result;
}

}  // namespace

ProcessResult RunProcess(
    const fs::path& executable,
    const std::vector<std::wstring>& arguments,
    const fs::path& logPath,
    std::atomic<bool>* stopRequested,
    std::chrono::milliseconds timeout,
    const std::function<void()>& progress,
    const fs::path& temporaryFolder) {
    ProcessResult result;
    fs::create_directories(logPath.parent_path());
    SECURITY_ATTRIBUTES logSecurity{};
    logSecurity.nLength = sizeof(logSecurity);
    logSecurity.bInheritHandle = TRUE;
    HANDLE log = CreateFileW(
        logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &logSecurity, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) {
        result.error = L"无法创建日志：" + LastErrorMessage();
        return result;
    }

    std::wstring command = QuoteCommandLineArgument(executable.wstring());
    for (const auto& arg : arguments) {
        command.push_back(L' ');
        command += QuoteCommandLineArgument(arg);
    }
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = log;
    startup.hStdError = log;
    PROCESS_INFORMATION process{};
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT;
    std::error_code temporaryError;
    std::vector<wchar_t> environment;
    if (!temporaryFolder.empty()) {
        fs::create_directories(temporaryFolder, temporaryError);
        if (temporaryError)
            LogWarning("temporary folder is not available; Windows TEMP is used; folder=" +
                       WideToUtf8(temporaryFolder.wstring()));
        else
            environment = EnvironmentWithTemporaryFolder(temporaryFolder);
    }
    BOOL created = CreateProcessW(
        executable.c_str(), buffer.data(), nullptr, nullptr, TRUE, flags,
        environment.empty() ? nullptr : environment.data(),
        logPath.parent_path().c_str(), &startup, &process);
    const DWORD createError = GetLastError();
    CloseHandle(log);
    if (!created) {
        if (!environment.empty()) fs::remove_all(temporaryFolder, temporaryError);
        result.error = L"无法启动进程：" + LastErrorMessage(createError);
        return result;
    }
    result.started = true;

    WindowsProcessTree processTree;
    std::wstring containmentError;
    if (!processTree.TryAssign(process.hProcess, containmentError)) {
        LogWarning("Blender process-tree containment unavailable; continuing without it: " +
                   WideToUtf8(containmentError));
    }
    auto terminateAndWait = [&](DWORD exitCode) {
        bool terminated = processTree.Terminate(exitCode) ||
            TerminateProcess(process.hProcess, exitCode);
        if (!terminated) {
            std::wstring terminateError = LastErrorMessage();
            if (!result.error.empty()) result.error += L"；";
            result.error += L"无法终止 Blender：" + terminateError;
        }
        DWORD wait = WaitForSingleObject(process.hProcess, 5000);
        if (wait != WAIT_OBJECT_0 && result.error.empty())
            result.error = L"等待 Blender 退出超时";
    };
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        result.error = L"无法恢复 Blender 进程：" + LastErrorMessage();
        terminateAndWait(90);
    }

    if (result.error.empty()) {
        auto deadline = timeout > std::chrono::milliseconds::zero()
            ? std::chrono::steady_clock::now() + timeout
            : std::chrono::steady_clock::time_point::max();
        for (;;) {
            if (stopRequested && stopRequested->load()) {
                result.error = L"任务因应用退出而中止";
                terminateAndWait(92);
                break;
            }
            DWORD wait = WaitForSingleObject(
                process.hProcess,
                progress ? 100 : timeout > std::chrono::milliseconds::zero() ? 250 :
                    stopRequested ? 500 : INFINITE);
            if (wait == WAIT_OBJECT_0) break;
            if (wait == WAIT_FAILED) {
                result.error = LastErrorMessage();
                terminateAndWait(93);
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                result.timedOut = true;
                result.error = L"Blender 首次无界面初始化超时";
                terminateAndWait(94);
                break;
            }
            if (progress) progress();
        }
    }
    if (progress) progress();
    DWORD exitCode = static_cast<DWORD>(-1);
    GetExitCodeProcess(process.hProcess, &exitCode);
    result.exitCode = exitCode;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    // A stopped Blender leaves its tile buffers behind, hundreds of megabytes.
    if (!environment.empty()) fs::remove_all(temporaryFolder, temporaryError);
    return result;
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                   nullptr, 0, nullptr, nullptr);
    std::string output(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        output.data(), size, nullptr, nullptr);
    return output;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                   static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return L"";
    std::wstring output(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), output.data(), size);
    return output;
}

std::wstring LastErrorMessage(DWORD code) {
    wchar_t* message = nullptr;
    DWORD size = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    std::wstring output = size ? std::wstring(message, size) : L"Windows 错误 " + std::to_wstring(code);
    if (message) LocalFree(message);
    while (!output.empty() && (output.back() == L'\r' || output.back() == L'\n')) output.pop_back();
    return output;
}

void FillRandomBytes(void* data, size_t size) {
    if (BCryptGenRandom(nullptr, static_cast<PUCHAR>(data), static_cast<ULONG>(size),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("BCryptGenRandom failed");
}

File File::OpenRead(const fs::path& path) {
    return File(CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
}

File File::Create(const fs::path& path) {
    return File(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
}

File File::CreatePrivate(const fs::path& path) {
    // Files below %LOCALAPPDATA% inherit an access list for the current user.
    return Create(path);
}

File File::OpenWrite(const fs::path& path) {
    return File(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
}

bool File::Read(void* data, size_t size, size_t& read) {
    DWORD count = 0;
    const BOOL ok = ReadFile(handle_, data,
                             static_cast<DWORD>(std::min<size_t>(size, 64u << 20)), &count,
                             nullptr);
    read = count;
    return ok != FALSE;
}

bool File::Write(const void* data, size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    while (size) {
        DWORD written = 0;
        const DWORD wanted = static_cast<DWORD>(std::min<size_t>(size, 64u << 20));
        if (!WriteFile(handle_, bytes, wanted, &written, nullptr) || written == 0) return false;
        bytes += written;
        size -= written;
    }
    return true;
}

bool File::Seek(uint64_t offset) {
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    return SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) != FALSE;
}

uint64_t File::Size() const {
    LARGE_INTEGER size{};
    return GetFileSizeEx(handle_, &size) ? static_cast<uint64_t>(size.QuadPart) : 0;
}

bool File::Flush() { return FlushFileBuffers(handle_) != FALSE; }

void File::Close() {
    if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    handle_ = INVALID_HANDLE_VALUE;
}

std::string HashSha256(const std::string* key, std::string_view value) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr,
                                    key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0) != 0)
        return {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> digest{};
    bool ok = BCryptCreateHash(
        algorithm, &hash, nullptr, 0,
        key ? reinterpret_cast<PUCHAR>(const_cast<char*>(key->data())) : nullptr,
        key ? static_cast<ULONG>(key->size()) : 0, 0) == 0;
    ok = ok && BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(value.data())),
                              static_cast<ULONG>(value.size()), 0) == 0;
    ok = ok && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok ? HexDigest(digest.data(), digest.size()) : std::string{};
}

Sha256::Sha256() {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    ok_ = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    algorithm_ = algorithm;
    hash_ = hash;
}

Sha256::~Sha256() {
    if (hash_) BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(hash_));
    if (algorithm_) BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(algorithm_), 0);
}

bool Sha256::Update(const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    while (ok_ && size) {
        const ULONG chunk = static_cast<ULONG>(std::min<size_t>(size, 1u << 30));
        ok_ = BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(hash_),
                             const_cast<PUCHAR>(bytes), chunk, 0) == 0;
        bytes += chunk;
        size -= chunk;
    }
    return ok_;
}

std::string Sha256::Finish() {
    std::array<unsigned char, 32> digest{};
    ok_ = ok_ && BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(hash_), digest.data(),
                                  static_cast<ULONG>(digest.size()), 0) == 0;
    return ok_ ? HexDigest(digest.data(), digest.size()) : std::string{};
}

bool ProcessIsRunning(uint32_t processId) {
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    const bool running = process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    if (process) CloseHandle(process);
    return running;
}

uint32_t CurrentProcessId() { return GetCurrentProcessId(); }

fs::path ProgramFolder() { return ExecutableDirectory(); }

std::string EmbeddedManual() {
    constexpr int kManualResource = 201;  // RenderMesh.rc
    const HRSRC resource =
        FindResourceW(nullptr, MAKEINTRESOURCEW(kManualResource), MAKEINTRESOURCEW(10));
    const HGLOBAL loaded = resource ? LoadResource(nullptr, resource) : nullptr;
    const void* data = loaded ? LockResource(loaded) : nullptr;
    if (!data) return {};
    return std::string(static_cast<const char*>(data), SizeofResource(nullptr, resource));
}

std::tm LocalTime(std::time_t value) {
    std::tm local{};
    localtime_s(&local, &value);
    return local;
}

std::string ComputerName() {
    wchar_t hostname[256]{};
    DWORD hostnameSize = 256;
    GetComputerNameW(hostname, &hostnameSize);
    return WideToUtf8(std::wstring(hostname, hostnameSize));
}

PathAttributes QueryPathAttributes(const fs::path& path) {
    PathAttributes result;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) result.error = error;
        return result;
    }
    result.exists = true;
    result.directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    result.link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    return result;
}

bool MovePath(const fs::path& source, const fs::path& destination, MoveMode mode) {
    const DWORD flags = mode == MoveMode::New ? 0
        : mode == MoveMode::Replace ? MOVEFILE_REPLACE_EXISTING
        : mode == MoveMode::ReplaceDurable
            ? MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH : MOVEFILE_WRITE_THROUGH;
    return MoveFileExW(source.c_str(), destination.c_str(), flags) != FALSE;
}

bool RemoveFile(const fs::path& path) {
    return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

std::optional<uint64_t> FreeDiskBytes(const fs::path& directory) {
    ULARGE_INTEGER freeBytes{};
    if (!GetDiskFreeSpaceExW(directory.c_str(), &freeBytes, nullptr, nullptr))
        return std::nullopt;
    return freeBytes.QuadPart;
}

namespace {

DWORD CALLBACK CopyProgress(
    LARGE_INTEGER totalFileSize, LARGE_INTEGER totalBytesTransferred,
    LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, LPVOID context) {
    const auto& progress =
        *static_cast<const std::function<bool(uint64_t, uint64_t)>*>(context);
    const uint64_t total = std::max<int64_t>(0, totalFileSize.QuadPart);
    const uint64_t transferred = std::min<uint64_t>(
        total, std::max<int64_t>(0, totalBytesTransferred.QuadPart));
    return !progress || progress(total, transferred) ? PROGRESS_CONTINUE : PROGRESS_CANCEL;
}

}  // namespace

bool CopyToNewFile(const fs::path& source, const fs::path& destination,
                   const std::function<bool(uint64_t, uint64_t)>& progress) {
    return CopyFileExW(source.c_str(), destination.c_str(), CopyProgress,
                       const_cast<void*>(static_cast<const void*>(&progress)), nullptr,
                       COPY_FILE_FAIL_IF_EXISTS) != FALSE;
}

bool AppendFileText(const fs::path& path, std::string_view text) {
    HANDLE output = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written,
                              nullptr);
    CloseHandle(output);
    return ok && written == text.size();
}

bool IsTransientFileContention(SystemError error) {
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
        error == ERROR_ACCESS_DENIED || error == ERROR_BUSY ||
        error == ERROR_USER_MAPPED_FILE;
}

void ProtectPrivateDirectory(const fs::path&) {}

std::wstring FoldPathCase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

bool SamePathName(const fs::path& left, const fs::path& right) {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

std::wstring PortablePathText(std::wstring value) { return value; }

bool IsShellMetadataFile(const fs::path&) { return false; }

std::vector<NetworkAddress> LocalNetworkAddresses() {
    ULONG size = 15 * 1024;
    std::vector<unsigned char> storage(size);
    auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                  GAA_FLAG_SKIP_DNS_SERVER;
    ULONG status = GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &size);
    if (status == ERROR_BUFFER_OVERFLOW) {
        storage.resize(size);
        adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
        status = GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &size);
    }
    std::vector<NetworkAddress> addresses;
    if (status != NO_ERROR) return addresses;
    for (auto* adapter = adapters; adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp ||
            adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        for (auto* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
            if (!unicast->Address.lpSockaddr ||
                unicast->Address.lpSockaddr->sa_family != AF_INET)
                continue;
            auto* socketAddress = reinterpret_cast<sockaddr_in*>(unicast->Address.lpSockaddr);
            char text[INET_ADDRSTRLEN]{};
            if (!inet_ntop(AF_INET, &socketAddress->sin_addr, text, sizeof(text))) continue;
            addresses.push_back({text, unicast->OnLinkPrefixLength});
        }
    }
    return addresses;
}

std::vector<fs::path> InstalledBlenderCandidates() {
    std::vector<fs::path> candidates;
    candidates.push_back(ExecutableDirectory() / L"Blender" / L"blender.exe");
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"blender.exe", nullptr, MAX_PATH, found, nullptr) > 0)
        candidates.emplace_back(found);
    for (const wchar_t* variable : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        wchar_t root[MAX_PATH]{};
        if (!GetEnvironmentVariableW(variable, root, MAX_PATH)) continue;
        std::error_code ec;
        std::vector<fs::path> installs;
        for (const auto& entry :
             fs::directory_iterator(fs::path(root) / L"Blender Foundation", ec)) {
            fs::path executable = entry.path() / L"blender.exe";
            if (fs::is_regular_file(executable, ec)) installs.push_back(executable);
        }
        std::sort(installs.rbegin(), installs.rend());
        candidates.insert(candidates.end(), installs.begin(), installs.end());
    }
    return candidates;
}

fs::path ResolveBlenderExecutable(const fs::path& selection) {
    std::error_code error;
    fs::path executable = selection;
    if (fs::is_directory(executable, error)) executable /= L"blender.exe";
    executable = fs::absolute(executable, error).lexically_normal();
    if (FoldPathCase(executable.filename().wstring()) == L"blender-launcher.exe")
        executable = executable.parent_path() / L"blender.exe";
    if (error || FoldPathCase(executable.filename().wstring()) != L"blender.exe" ||
        !fs::is_regular_file(executable, error))
        return {};
    return executable;
}

namespace {

// Named mutex; the batch script opens the same name through kernel32.
class NamedMutexPhaseLock final : public FramePhaseLock {
public:
    NamedMutexPhaseLock(std::wstring name, HANDLE handle)
        : name_(std::move(name)), handle_(handle) {}
    ~NamedMutexPhaseLock() override { CloseHandle(handle_); }
    std::wstring Name() const override { return name_; }
    bool TryLock() override {
        const DWORD phase = WaitForSingleObject(handle_, 0);
        return phase == WAIT_OBJECT_0 || phase == WAIT_ABANDONED;
    }
    void Unlock() override { ReleaseMutex(handle_); }

private:
    std::wstring name_;
    HANDLE handle_;
};

}  // namespace

std::unique_ptr<FramePhaseLock> FramePhaseLock::Create(const fs::path&, std::wstring& error) {
    std::wstring name = L"Local\\RenderMesh-frame-phase-" + Utf8ToWide(NewRandomHex(12));
    HANDLE handle = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!handle) {
        error = L"无法创建帧阶段同步对象：" + LastErrorMessage();
        return nullptr;
    }
    return std::make_unique<NamedMutexPhaseLock>(std::move(name), handle);
}

// Windows keeps its existing power behaviour.
void SetSleepPrevention(SleepPrevention) {}

fs::path ExecutablePath() {
    std::vector<wchar_t> path(32768);
    DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    return fs::path(std::wstring(path.data(), size));
}

fs::path DefaultDataDirectory() {
    wchar_t configured[32768]{};
    const DWORD length = GetEnvironmentVariableW(
        L"RENDERMESH_DATA_DIR", configured, static_cast<DWORD>(std::size(configured)));
    if (length > 0 && length < std::size(configured) && fs::path(configured).is_absolute())
        return fs::path(configured).lexically_normal();
    // FOLDERID_LocalAppData, defined locally instead of linking libuuid.
    constexpr KNOWNFOLDERID kLocalAppData = {
        0xf1b32785, 0x6fba, 0x4fcf, {0x9d, 0x55, 0x7b, 0x8e, 0x7f, 0x15, 0x70, 0x91}};
    PWSTR value = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(kLocalAppData, 0, nullptr, &value))) {
        fs::path result = fs::path(value) / L"RenderMesh";
        CoTaskMemFree(value);
        return result;
    }
    return ExecutableDirectory() / L"data";
}

double IdleSeconds() {
#ifdef RM_DEV_TOOLS
    // Tests on a computer that somebody uses: report it as idle. Only builds
    // with developer tools read this variable.
    static const bool testIdle =
        GetEnvironmentVariableW(L"RENDERMESH_TEST_IDLE", nullptr, 0) > 0;
    if (testIdle) return 3600;
#endif
    LASTINPUTINFO info{};
    info.cbSize = sizeof(info);
    if (!GetLastInputInfo(&info)) return 0;
    // Both values deliberately use the 32-bit tick domain. Unsigned subtraction
    // remains correct across GetTickCount's 49.7-day rollover.
    DWORD elapsed = GetTickCount() - info.dwTime;
    return static_cast<double>(elapsed) / 1000.0;
}

HardwareInfo QueryHardwareInfo() {
    HardwareInfo result;
    wchar_t cpu[512]{};
    DWORD cpuBytes = sizeof(cpu);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
                     L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu, &cpuBytes) ==
        ERROR_SUCCESS) {
        result.cpuModel = TrimAscii(WideToUtf8(cpu));
    }
    if (result.cpuModel.empty()) result.cpuModel = "Unknown CPU";

    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                     reinterpret_cast<void**>(&factory)))) {
        for (UINT index = 0;; ++index) {
            IDXGIAdapter1* adapter = nullptr;
            HRESULT status = factory->EnumAdapters1(index, &adapter);
            if (status == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(status)) break;
            DXGI_ADAPTER_DESC1 description{};
            if (SUCCEEDED(adapter->GetDesc1(&description)) &&
                !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                std::string name = TrimAscii(WideToUtf8(description.Description));
                if (!name.empty() &&
                    std::find(result.gpuModels.begin(), result.gpuModels.end(), name) ==
                        result.gpuModels.end())
                    result.gpuModels.push_back(std::move(name));
            }
            adapter->Release();
        }
        factory->Release();
    }
    return result;
}

}  // namespace rm

#endif  // _WIN32
