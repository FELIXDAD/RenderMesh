// macOS implementation of Platform.hpp and of the process, file and hash
// classes declared in Core.hpp.

#include "../src/Core.hpp"

#import <AppKit/AppKit.h>
#import <CommonCrypto/CommonCrypto.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/ps/IOPSKeys.h>
#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <Metal/Metal.h>
#import <Security/Security.h>
#import <SystemConfiguration/SystemConfiguration.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <net/if.h>
#include <signal.h>
#include <spawn.h>
#include <sys/clonefile.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <set>

extern char** environ;

namespace rm {

namespace {

NSString* ToNSString(const std::wstring& value) {
    return [[NSString alloc] initWithBytes:value.data()
                                    length:value.size() * sizeof(wchar_t)
                                  encoding:NSUTF32LittleEndianStringEncoding] ?: @"";
}

NSString* ToNSString(const fs::path& value) {
    return [NSFileManager.defaultManager stringWithFileSystemRepresentation:value.c_str()
                                                                     length:value.native().size()];
}

std::wstring ToWide(NSString* value) {
    const char* text = value.UTF8String;
    return text ? Utf8ToWide(text) : std::wstring{};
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

int OpenRetry(const char* path, int flags, mode_t mode = 0) {
    int handle;
    do handle = ::open(path, flags | O_CLOEXEC, mode);
    while (handle < 0 && errno == EINTR);
    return handle;
}

void SyncParentDirectory(const fs::path& path) {
    const int saved = errno;
    const fs::path parent = path.parent_path();
    const int directory = OpenRetry(parent.empty() ? "." : parent.c_str(), O_RDONLY);
    if (directory >= 0) {
        fsync(directory);
        ::close(directory);
    }
    errno = saved;
}

}  // namespace

// ------------------------------------------------------------------- text

std::string WideToUtf8(const std::wstring& value) {
    std::string output;
    output.reserve(value.size());
    for (wchar_t ch : value) {
        uint32_t code = static_cast<uint32_t>(ch);
        if (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) code = 0xfffd;
        if (code < 0x80) {
            output.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            output.push_back(static_cast<char>(0xc0 | (code >> 6)));
            output.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else if (code < 0x10000) {
            output.push_back(static_cast<char>(0xe0 | (code >> 12)));
            output.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else {
            output.push_back(static_cast<char>(0xf0 | (code >> 18)));
            output.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        }
    }
    return output;
}

// Returns an empty string for invalid UTF-8, like MB_ERR_INVALID_CHARS.
std::wstring Utf8ToWide(const std::string& value) {
    std::wstring output;
    output.reserve(value.size());
    for (size_t index = 0; index < value.size();) {
        const unsigned char lead = static_cast<unsigned char>(value[index]);
        const int extra = lead < 0x80 ? 0 : lead >= 0xc2 && lead <= 0xdf ? 1
            : (lead & 0xf0) == 0xe0 ? 2 : lead >= 0xf0 && lead <= 0xf4 ? 3 : -1;
        if (extra < 0 || index + static_cast<size_t>(extra) >= value.size()) return {};
        uint32_t code = extra == 0 ? lead : lead & (0x3f >> extra);
        for (int offset = 1; offset <= extra; ++offset) {
            const unsigned char next = static_cast<unsigned char>(value[index + offset]);
            if ((next & 0xc0) != 0x80) return {};
            code = (code << 6) | (next & 0x3f);
        }
        if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) || code > 0x10ffff ||
            (code >= 0xd800 && code <= 0xdfff))
            return {};
        output.push_back(static_cast<wchar_t>(code));
        index += static_cast<size_t>(extra) + 1;
    }
    return output;
}

std::wstring LastErrorMessage(SystemError code) {
    switch (code) {
        case ENOENT: return L"文件或文件夹不存在";
        case EACCES: return L"没有访问权限";
        case EPERM:
            return L"macOS 不允许此操作；如果文件在桌面、文稿、下载或外接磁盘，请在"
                   L"“系统设置 → 隐私与安全性 → 文件与文件夹”中允许 RenderMesh";
        case EEXIST: return L"目标已存在";
        case ENOTDIR: return L"路径中包含不是文件夹的项目";
        case EISDIR: return L"目标是文件夹";
        case ENOSPC: return L"磁盘空间不足";
        case EDQUOT: return L"磁盘配额不足";
        case EROFS: return L"磁盘为只读";
        case ENOTEMPTY: return L"文件夹不为空";
        case EXDEV: return L"源和目标不在同一磁盘";
        case EBUSY: return L"文件或磁盘正在使用";
        case EIO: return L"磁盘读写错误";
        case EMFILE: case ENFILE: return L"打开的文件过多";
        case ENAMETOOLONG: return L"路径过长";
        case ECANCELED: return L"操作已取消";
        default: break;
    }
    return Utf8ToWide(std::strerror(code)) + L"（错误 " + std::to_wstring(code) + L"）";
}

std::tm LocalTime(std::time_t value) {
    std::tm local{};
    localtime_r(&value, &local);
    return local;
}

bool ProcessIsRunning(uint32_t processId) {
    return processId > 0 &&
        (kill(static_cast<pid_t>(processId), 0) == 0 || errno == EPERM);
}

uint32_t CurrentProcessId() { return static_cast<uint32_t>(getpid()); }

fs::path ProgramFolder() {
    const fs::path directory = ExecutableDirectory();  // RenderMesh.app/Contents/MacOS
    const fs::path contents = directory.parent_path();
    return directory.filename() == "MacOS" && contents.filename() == "Contents"
        ? contents.parent_path().parent_path() : directory;
}

std::string EmbeddedManual() {
    unsigned long size = 0;  // -sectcreate in mac/Makefile
    const uint8_t* data = getsectiondata(&_mh_execute_header, "__TEXT", "__manual", &size);
    return data ? std::string(reinterpret_cast<const char*>(data), size) : std::string{};
}

std::string ComputerName() {
    std::string result;
    if (CFStringRef name = SCDynamicStoreCopyComputerName(nullptr, nullptr)) {
        result = ((__bridge NSString*)name).UTF8String ?: "";
        CFRelease(name);
    }
    if (result.empty()) {
        char host[256]{};
        gethostname(host, sizeof(host) - 1);
        result = host;
    }
    return result.empty() ? "Mac" : result;
}

// ------------------------------------------------------------------ crypto

void FillRandomBytes(void* data, size_t size) {
    if (SecRandomCopyBytes(kSecRandomDefault, size, data) != errSecSuccess)
        throw std::runtime_error("SecRandomCopyBytes failed");
}

std::string HashSha256(const std::string* key, std::string_view value) {
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{};
    if (key) {
        CCHmac(kCCHmacAlgSHA256, key->data(), key->size(), value.data(), value.size(),
               digest.data());
    } else {
        CC_SHA256_CTX context;
        CC_SHA256_Init(&context);
        for (size_t offset = 0; offset < value.size();) {
            const size_t chunk = std::min<size_t>(value.size() - offset, 1u << 30);
            CC_SHA256_Update(&context, value.data() + offset, static_cast<CC_LONG>(chunk));
            offset += chunk;
        }
        CC_SHA256_Final(digest.data(), &context);
    }
    return HexDigest(digest.data(), digest.size());
}

Sha256::Sha256() {
    auto* context = new CC_SHA256_CTX;
    ok_ = CC_SHA256_Init(context) == 1;
    hash_ = context;
}

Sha256::~Sha256() { delete static_cast<CC_SHA256_CTX*>(hash_); }

bool Sha256::Update(const void* data, size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    while (ok_ && size) {
        const size_t chunk = std::min<size_t>(size, 1u << 30);
        ok_ = CC_SHA256_Update(static_cast<CC_SHA256_CTX*>(hash_), bytes,
                               static_cast<CC_LONG>(chunk)) == 1;
        bytes += chunk;
        size -= chunk;
    }
    return ok_;
}

std::string Sha256::Finish() {
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{};
    ok_ = ok_ && CC_SHA256_Final(digest.data(), static_cast<CC_SHA256_CTX*>(hash_)) == 1;
    return ok_ ? HexDigest(digest.data(), digest.size()) : std::string{};
}

// ------------------------------------------------------------------- files

File File::OpenRead(const fs::path& path) {
    const int handle = OpenRetry(path.c_str(), O_RDONLY);
    struct stat info{};
    if (handle >= 0 && fstat(handle, &info) == 0 && S_ISDIR(info.st_mode)) {
        ::close(handle);
        errno = EISDIR;
        return {};
    }
    return File(handle);
}

File File::Create(const fs::path& path) {
    return File(OpenRetry(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644));
}

File File::CreatePrivate(const fs::path& path) {
    // An older file could have wider permissions; O_CREAT keeps those.
    ::unlink(path.c_str());
    return File(OpenRetry(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600));
}

File File::OpenWrite(const fs::path& path) {
    return File(OpenRetry(path.c_str(), O_RDWR | O_CREAT, 0644));
}

bool File::Read(void* data, size_t size, size_t& read) {
    ssize_t count;
    do count = ::read(handle_, data, std::min<size_t>(size, 64u << 20));
    while (count < 0 && errno == EINTR);
    read = count > 0 ? static_cast<size_t>(count) : 0;
    return count >= 0;
}

bool File::Write(const void* data, size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    while (size) {
        const ssize_t written = ::write(handle_, bytes, std::min<size_t>(size, 64u << 20));
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        bytes += written;
        size -= static_cast<size_t>(written);
    }
    return true;
}

bool File::Seek(uint64_t offset) {
    return lseek(handle_, static_cast<off_t>(offset), SEEK_SET) >= 0;
}

uint64_t File::Size() const {
    struct stat info{};
    return fstat(handle_, &info) == 0 ? static_cast<uint64_t>(info.st_size) : 0;
}

bool File::Flush() {
    // fsync() alone leaves the data in the drive cache. Some network volumes
    // do not support F_FULLFSYNC.
    return fcntl(handle_, F_FULLFSYNC) == 0 || fsync(handle_) == 0;
}

void File::Close() {
    if (handle_ != kInvalidFileHandle) ::close(handle_);
    handle_ = kInvalidFileHandle;
}

fs::path ExecutablePath() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return {};
    path.resize(std::strlen(path.c_str()));
    std::error_code error;
    const fs::path resolved = fs::canonical(path, error);
    return error ? fs::path(path) : resolved;
}

fs::path DefaultDataDirectory() {
    if (const char* configured = getenv("RENDERMESH_DATA_DIR"); configured && *configured == '/')
        return fs::path(configured).lexically_normal();
    @autoreleasepool {
        NSString* support = NSSearchPathForDirectoriesInDomains(
            NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
        if (support.length) return fs::path(support.fileSystemRepresentation) / "RenderMesh";
    }
    return ExecutableDirectory() / "data";
}

PathAttributes QueryPathAttributes(const fs::path& path) {
    PathAttributes result;
    struct stat info{};
    if (lstat(path.c_str(), &info) != 0) {
        if (errno != ENOENT && errno != ENOTDIR) result.error = errno;
        return result;
    }
    result.exists = true;
    result.directory = S_ISDIR(info.st_mode);
    result.link = S_ISLNK(info.st_mode);
    return result;
}

bool MovePath(const fs::path& source, const fs::path& destination, MoveMode mode) {
    int status;
    if (mode == MoveMode::NewDurable || mode == MoveMode::New) {
        status = renamex_np(source.c_str(), destination.c_str(), RENAME_EXCL);
        if (status != 0 && (errno == ENOTSUP || errno == EINVAL)) {
            // exFAT and some network volumes have no exclusive rename.
            if (QueryPathAttributes(destination).exists) {
                errno = EEXIST;
                return false;
            }
            status = rename(source.c_str(), destination.c_str());
        }
    } else {
        status = rename(source.c_str(), destination.c_str());
    }
    if (status != 0) return false;
    RemoveCompanionFile(source);
    RemoveCompanionFile(destination);
    if (mode == MoveMode::ReplaceDurable || mode == MoveMode::NewDurable)
        SyncParentDirectory(destination);
    return true;
}

bool RemoveFile(const fs::path& path) {
    return ::unlink(path.c_str()) == 0 || errno == ENOENT;
}

std::optional<uint64_t> FreeDiskBytes(const fs::path& directory) {
    std::error_code error;
    const auto space = fs::space(directory, error);
    if (error) {
        errno = error.value();
        return std::nullopt;
    }
    return static_cast<uint64_t>(space.available);
}

bool CopyToNewFile(const fs::path& source, const fs::path& destination,
                   const std::function<bool(uint64_t, uint64_t)>& progress) {
    if (progress && !progress(0, 0)) {
        errno = ECANCELED;
        return false;
    }
    // On APFS a clone shares the data blocks and is immediate.
    if (clonefile(source.c_str(), destination.c_str(), 0) == 0) {
        std::error_code ignored;
        const uint64_t size = fs::file_size(destination, ignored);
        if (progress) progress(size, size);
        return true;
    }
    if (errno == EEXIST) return false;
    File input = File::OpenRead(source);
    if (!input) return false;
    const int created = OpenRetry(destination.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (created < 0) return false;
    ::close(created);
    File output = File::OpenWrite(destination);
    const uint64_t total = input.Size();
    uint64_t copied = 0;
    std::vector<char> buffer(4u << 20);
    bool ok = static_cast<bool>(output);
    while (ok) {
        size_t read = 0;
        ok = input.Read(buffer.data(), buffer.size(), read);
        if (!ok || read == 0) break;
        ok = output.Write(buffer.data(), read);
        copied += read;
        if (ok && progress && !progress(std::max(total, copied), copied)) {
            errno = ECANCELED;
            ok = false;
        }
    }
    if (!ok) {
        const int error = errno;
        output.Close();
        ::unlink(destination.c_str());
        errno = error;
    }
    return ok;
}

bool AppendFileText(const fs::path& path, std::string_view text) {
    const int handle = OpenRetry(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (handle < 0) return false;
    const ssize_t written = ::write(handle, text.data(), text.size());
    ::close(handle);
    return written == static_cast<ssize_t>(text.size());
}

bool IsTransientFileContention(SystemError error) {
    return error == EBUSY || error == EAGAIN || error == ETXTBSY || error == EDEADLK;
}

void ProtectPrivateDirectory(const fs::path& directory) { chmod(directory.c_str(), 0700); }

std::wstring PortablePathText(std::wstring value) {
    if (std::all_of(value.begin(), value.end(), [](wchar_t ch) { return ch < 0x80; }))
        return value;
    @autoreleasepool {
        return ToWide(ToNSString(value).precomposedStringWithCanonicalMapping);
    }
}

std::wstring FoldPathCase(std::wstring value) {
    if (std::all_of(value.begin(), value.end(), [](wchar_t ch) { return ch < 0x80; })) {
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
            return ch >= L'A' && ch <= L'Z' ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
        });
        return value;
    }
    @autoreleasepool {
        NSMutableString* text = [ToNSString(value) mutableCopy];
        CFStringNormalize((__bridge CFMutableStringRef)text, kCFStringNormalizationFormC);
        CFStringFold((__bridge CFMutableStringRef)text, kCFCompareCaseInsensitive, nullptr);
        return ToWide(text);
    }
}

bool SamePathName(const fs::path& left, const fs::path& right) {
    return left == right || FoldPathCase(left.wstring()) == FoldPathCase(right.wstring());
}

bool IsShellMetadataFile(const fs::path& path) {
    const std::string name = path.filename().string();
    return name == ".DS_Store" || name == ".localized" || name.starts_with("._");
}

// ----------------------------------------------------------------- process

namespace {

int64_t ElapsedMilliseconds(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - since).count();
}

// Ends the Blender process group when RenderMesh disappears without cleaning
// up (crash, kill -9). Windows uses a kill-on-close job object for this. The
// shell waits on a pipe: a line means normal completion, end of file means that
// RenderMesh is gone.
class ProcessGroupGuard {
public:
    explicit ProcessGroupGuard(pid_t group) {
        int ends[2];
        if (pipe(ends) != 0) return;
        fcntl(ends[0], F_SETFD, FD_CLOEXEC);
        fcntl(ends[1], F_SETFD, FD_CLOEXEC);
        fcntl(ends[1], F_SETNOSIGPIPE, 1);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, ends[0], STDIN_FILENO);
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT);
        posix_spawnattr_setpgroup(&attributes, 0);
        const std::string script =
            "IFS= read -r done || kill -KILL -- -" + std::to_string(group);
        const char* arguments[] = {"/bin/sh", "-c", script.c_str(), nullptr};
        if (posix_spawn(&pid_, "/bin/sh", &actions, &attributes,
                        const_cast<char* const*>(arguments), environ) != 0)
            pid_ = -1;
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
        ::close(ends[0]);
        if (pid_ > 0) signal_ = ends[1];
        else ::close(ends[1]);
    }

    ~ProcessGroupGuard() {
        if (pid_ <= 0) return;
        (void)!::write(signal_, "done\n", 5);
        ::close(signal_);
        while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
    }

    ProcessGroupGuard(const ProcessGroupGuard&) = delete;
    ProcessGroupGuard& operator=(const ProcessGroupGuard&) = delete;

    bool Active() const { return pid_ > 0; }

private:
    pid_t pid_ = -1;
    int signal_ = -1;
};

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
    const int log = OpenRetry(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (log < 0) {
        result.error = L"无法创建日志：" + LastErrorMessage();
        return result;
    }
    std::vector<std::string> values{executable.string()};
    for (const auto& argument : arguments) values.push_back(WideToUtf8(argument));
    std::vector<char*> pointers;
    for (auto& value : values) pointers.push_back(value.data());
    pointers.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, log, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, log, STDERR_FILENO);
    posix_spawn_file_actions_addchdir_np(&actions, logPath.parent_path().c_str());
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t noSignals, defaultSignals;
    sigemptyset(&noSignals);
    sigemptyset(&defaultSignals);
    sigaddset(&defaultSignals, SIGPIPE);
    sigaddset(&defaultSignals, SIGINT);
    sigaddset(&defaultSignals, SIGTERM);
    posix_spawnattr_setsigmask(&attributes, &noSignals);
    posix_spawnattr_setsigdefault(&attributes, &defaultSignals);
    posix_spawnattr_setpgroup(&attributes, 0);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT |
                                              POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    // Blender reads TMPDIR for its tile buffers and other temporary files.
    std::error_code temporaryError;
    std::string temporaryVariable;
    std::vector<char*> environment;
    if (!temporaryFolder.empty()) {
        fs::create_directories(temporaryFolder, temporaryError);
        if (temporaryError) {
            LogWarning("temporary folder is not available; the folder of the system is used; "
                       "folder=" + temporaryFolder.string());
        } else {
            temporaryVariable = "TMPDIR=" + fs::absolute(temporaryFolder).string();
            for (char** entry = environ; *entry; ++entry)
                if (!std::string_view(*entry).starts_with("TMPDIR=")) environment.push_back(*entry);
            environment.push_back(temporaryVariable.data());
            environment.push_back(nullptr);
        }
    }
    pid_t pid = -1;
    const int spawned = posix_spawn(&pid, executable.c_str(), &actions, &attributes,
                                    pointers.data(),
                                    environment.empty() ? environ : environment.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    ::close(log);
    if (spawned != 0) {
        if (!environment.empty()) fs::remove_all(temporaryFolder, temporaryError);
        result.error = L"无法启动进程：" + LastErrorMessage(spawned);
        return result;
    }
    result.started = true;
    ProcessGroupGuard guard(pid);
    if (!guard.Active())
        LogWarning("Blender process guard unavailable; continuing without it");

    bool exited = false;
    int status = 0;
    auto poll = [&] {
        if (exited) return true;
        const pid_t waited = waitpid(pid, &status, WNOHANG);
        exited = waited == pid || (waited < 0 && errno != EINTR);
        return exited;
    };
    std::optional<uint32_t> forcedExitCode;
    auto terminateAndWait = [&](uint32_t exitCode) {
        forcedExitCode = exitCode;
        if (kill(-pid, SIGKILL) != 0 && kill(pid, SIGKILL) != 0 && !poll())
            result.error += L"；无法终止 Blender：" + LastErrorMessage();
        const auto started = std::chrono::steady_clock::now();
        while (!poll() && ElapsedMilliseconds(started) < 5000) SleepMilliseconds(5);
        if (!exited && result.error.empty()) result.error = L"等待 Blender 退出超时";
    };

    const auto started = std::chrono::steady_clock::now();
    auto lastProgress = started;
    while (!poll()) {
        if (stopRequested && stopRequested->load()) {
            result.error = L"任务因应用退出而中止";
            terminateAndWait(92);
            break;
        }
        if (timeout > std::chrono::milliseconds::zero() &&
            std::chrono::steady_clock::now() - started >= timeout) {
            result.timedOut = true;
            result.error = L"Blender 首次无界面初始化超时";
            terminateAndWait(94);
            break;
        }
        if (progress && ElapsedMilliseconds(lastProgress) >= 100) {
            progress();
            lastProgress = std::chrono::steady_clock::now();
        }
        SleepMilliseconds(10);
    }
    if (progress) progress();
    if (forcedExitCode) {
        result.exitCode = *forcedExitCode;
    } else if (WIFEXITED(status)) {
        result.exitCode = static_cast<uint32_t>(WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128u + static_cast<uint32_t>(WTERMSIG(status));
        result.error = L"Blender 被系统终止（信号 " + std::to_wstring(WTERMSIG(status)) +
            L"，可能是崩溃或内存不足）";
    }
    // A stopped Blender leaves its tile buffers behind, hundreds of megabytes.
    if (!environment.empty()) fs::remove_all(temporaryFolder, temporaryError);
    return result;
}

// ------------------------------------------------------------------ system

double IdleSeconds() {
#ifdef RM_DEV_TOOLS
    // Farm tests must not depend on whether somebody uses this Mac. The value
    // is a number of seconds, or a file that contains it and may change.
    if (const char* fixed = getenv("RENDERMESH_TEST_IDLE_SECONDS"))
        return std::atof(*fixed == '/' ? ReadFileText(fixed).c_str() : fixed);
    // The name that the tests of the Windows version use.
    if (getenv("RENDERMESH_TEST_IDLE")) return 3600;
#endif
    double idle = -1;
    if (io_registry_entry_t entry = IOServiceGetMatchingService(
            kIOMainPortDefault, IOServiceMatching("IOHIDSystem"))) {
        if (CFTypeRef value = IORegistryEntryCreateCFProperty(
                entry, CFSTR("HIDIdleTime"), kCFAllocatorDefault, 0)) {
            int64_t nanoseconds = 0;
            if (CFGetTypeID(value) == CFNumberGetTypeID() &&
                CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type,
                                 &nanoseconds))
                idle = static_cast<double>(nanoseconds) / 1e9;
            CFRelease(value);
        }
        IOObjectRelease(entry);
    }
    // Screen Sharing and other remote control reach the session without a
    // hardware event, so they count as activity through the session state.
    const double session = CGEventSourceSecondsSinceLastEventType(
        kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
    if (session >= 0 && std::isfinite(session)) idle = idle < 0 ? session : std::min(idle, session);
    return std::max(0.0, idle);
}

HardwareInfo QueryHardwareInfo() {
    HardwareInfo result;
    char brand[256]{};
    size_t size = sizeof(brand) - 1;
    if (sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0) == 0)
        result.cpuModel = brand;
    if (result.cpuModel.empty()) result.cpuModel = "Unknown CPU";
#ifdef RM_DEV_TOOLS
    // Lets one Mac show how mixed systems look in the interface.
    if (const char* model = getenv("RENDERMESH_TEST_CPU")) {
        result.cpuModel = model;
        result.gpuModels = {"NVIDIA GeForce RTX 4090"};
        return result;
    }
#endif
    // The model name is display text on every node. The suffix lets users of
    // Windows nodes see which computers run macOS without a protocol change.
    result.cpuModel += kMacHardwareSuffix;
    @autoreleasepool {
        for (id<MTLDevice> device in MTLCopyAllDevices()) {
            std::string name = device.name.UTF8String ?: "";
            if (!name.empty() && std::find(result.gpuModels.begin(), result.gpuModels.end(),
                                           name) == result.gpuModels.end())
                result.gpuModels.push_back(std::move(name));
        }
    }
    return result;
}

std::vector<NetworkAddress> LocalNetworkAddresses() {
    std::vector<NetworkAddress> addresses;
    ifaddrs* first = nullptr;
    if (getifaddrs(&first) != 0) return addresses;
    for (const ifaddrs* entry = first; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
            (entry->ifa_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING) ||
            (entry->ifa_flags & IFF_LOOPBACK))
            continue;
        char text[INET_ADDRSTRLEN]{};
        if (!inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(entry->ifa_addr)->sin_addr, text,
                       sizeof(text)))
            continue;
        unsigned long prefix = 32;
        if (entry->ifa_netmask)
            prefix = static_cast<unsigned long>(__builtin_popcount(
                reinterpret_cast<sockaddr_in*>(entry->ifa_netmask)->sin_addr.s_addr));
        // A VPN tunnel has no broadcast domain, whatever its netmask says.
        if (entry->ifa_flags & IFF_POINTOPOINT) prefix = 32;
        addresses.push_back({text, prefix});
    }
    freeifaddrs(first);
    return addresses;
}

void SetSleepPrevention(SleepPrevention mode) {
    static std::mutex mutex;
    static IOPMAssertionID assertion = kIOPMNullAssertionID;
    bool active = mode == SleepPrevention::Always;
    if (mode == SleepPrevention::OnAcPower) {
        if (CFTypeRef info = IOPSCopyPowerSourcesInfo()) {
            const CFStringRef source = IOPSGetProvidingPowerSourceType(info);
            active = source && CFEqual(source, CFSTR(kIOPMACPowerKey));
            CFRelease(info);
        }
    }
    std::scoped_lock lock(mutex);
    if (active && assertion == kIOPMNullAssertionID) {
        if (IOPMAssertionCreateWithName(
                kIOPMAssertPreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                CFSTR("RenderMesh keeps this Mac available for rendering"),
                &assertion) != kIOReturnSuccess)
            assertion = kIOPMNullAssertionID;
    } else if (!active && assertion != kIOPMNullAssertionID) {
        IOPMAssertionRelease(assertion);
        assertion = kIOPMNullAssertionID;
    }
}

// --------------------------------------------------------------- rendering

namespace {

fs::path BundleExecutable(const fs::path& bundle) {
    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:ToNSString(bundle) isDirectory:YES];
        NSString* identifier = [NSBundle bundleWithURL:url].bundleIdentifier;
        if (![identifier isEqualToString:@"org.blenderfoundation.blender"]) return {};
        NSString* executable = [NSBundle bundleWithURL:url].executablePath;
        return executable ? fs::path(executable.fileSystemRepresentation) : fs::path{};
    }
}

bool IsApplicationBundle(const fs::path& path) {
    return SamePathName(path.extension(), ".app");
}

}  // namespace

fs::path ResolveBlenderExecutable(const fs::path& selection) {
    std::error_code error;
    const fs::path path = fs::absolute(selection, error).lexically_normal();
    if (error) return {};
    // "Blender.app/" has an empty file name.
    const fs::path selected = path.has_filename() ? path : path.parent_path();
    if (fs::is_directory(selected, error)) {
        if (IsApplicationBundle(selected)) return BundleExecutable(selected);
        const fs::path nested = selected / "Blender.app";
        if (fs::is_directory(nested, error)) return BundleExecutable(nested);
        const fs::path executable = selected / "Blender";
        return fs::is_regular_file(executable, error) ? executable : fs::path{};
    }
    return SamePathName(selected.filename(), "blender") && fs::is_regular_file(selected, error)
        ? selected : fs::path{};
}

std::vector<fs::path> InstalledBlenderCandidates() {
    @autoreleasepool {
        std::vector<fs::path> candidates;
        std::set<std::string> known;
        auto add = [&](const fs::path& location) {
            const fs::path executable = ResolveBlenderExecutable(location);
            if (!executable.empty() && known.insert(executable.string()).second)
                candidates.push_back(executable);
        };
        // <folder>/RenderMesh.app next to a portable Blender.app
        const fs::path bundleParent =
            ExecutableDirectory().parent_path().parent_path().parent_path();
        if (!bundleParent.empty()) {
            add(bundleParent / "Blender" / "Blender.app");
            add(bundleParent / "Blender.app");
        }
        const fs::path home = NSHomeDirectory().fileSystemRepresentation;
        add("/Applications/Blender.app");
        add(home / "Applications" / "Blender.app");
        // Launch Services knows renamed bundles and other folders. Prefer the
        // newest version and local disks over mounted disk images.
        NSMutableArray<NSURL*>* registered = [[NSWorkspace.sharedWorkspace
            URLsForApplicationsWithBundleIdentifier:@"org.blenderfoundation.blender"] mutableCopy];
        [registered sortUsingComparator:^NSComparisonResult(NSURL* left, NSURL* right) {
            const BOOL leftVolume = [left.path hasPrefix:@"/Volumes/"];
            const BOOL rightVolume = [right.path hasPrefix:@"/Volumes/"];
            if (leftVolume != rightVolume)
                return leftVolume ? NSOrderedDescending : NSOrderedAscending;
            NSString* leftVersion = [NSBundle bundleWithURL:left]
                .infoDictionary[@"CFBundleShortVersionString"] ?: @"";
            NSString* rightVersion = [NSBundle bundleWithURL:right]
                .infoDictionary[@"CFBundleShortVersionString"] ?: @"";
            return [rightVersion compare:leftVersion options:NSNumericSearch];
        }];
        for (NSURL* url in registered)
            if (![url.path containsString:@"/.Trash/"]) add(url.fileSystemRepresentation);
        add(home / "Library/Application Support/Steam/steamapps/common/Blender/Blender.app");
        if (const char* searchPath = getenv("PATH")) {
            NSString* folders = [NSString stringWithUTF8String:searchPath] ?: @"";
            for (NSString* folder in [folders componentsSeparatedByString:@":"])
                if (folder.length) add(fs::path(folder.fileSystemRepresentation) / "blender");
        }
        return candidates;
    }
}

namespace {

// flock() on a file in the local temporary folder; project storage may be on a
// volume without lock support. The system releases it when a process ends.
class FilePhaseLock final : public FramePhaseLock {
public:
    FilePhaseLock(fs::path path, int handle) : path_(std::move(path)), handle_(handle) {}
    ~FilePhaseLock() override {
        ::close(handle_);
        ::unlink(path_.c_str());
    }
    std::wstring Name() const override { return path_.wstring(); }
    bool TryLock() override { return flock(handle_, LOCK_EX | LOCK_NB) == 0; }
    void Unlock() override { flock(handle_, LOCK_UN); }

private:
    fs::path path_;
    int handle_;
};

}  // namespace

std::unique_ptr<FramePhaseLock> FramePhaseLock::Create(const fs::path&, std::wstring& error) {
    std::error_code directoryError;
    const fs::path path = fs::temp_directory_path(directoryError) /
        ("RenderMesh-frame-phase-" + NewRandomHex(12) + ".lock");
    const int handle = OpenRetry(path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (handle < 0) {
        error = L"无法创建帧阶段同步对象：" + LastErrorMessage();
        return nullptr;
    }
    return std::make_unique<FilePhaseLock>(path, handle);
}

}  // namespace rm
