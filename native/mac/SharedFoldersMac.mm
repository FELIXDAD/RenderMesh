// macOS implementation of the shared folder part of Platform.hpp.

#include "../src/Core.hpp"

#import <Foundation/Foundation.h>
#import <NetFS/NetFS.h>

#include <pthread.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <set>

namespace rm {

const SystemError kErrorNotFound = ENOENT;
const SystemError kErrorInvalidData = EFTYPE;
const SystemError kErrorFileTooLarge = EFBIG;
const SystemError kErrorReadFault = EIO;
const SystemError kErrorNotConnected = ENOTCONN;

bool IsMissingError(SystemError code) { return code == ENOENT || code == ENOTDIR; }
bool IsAccessDeniedError(SystemError code) { return code == EACCES || code == EPERM; }
bool IsOtherVolumeError(SystemError code) { return code == EXDEV; }

namespace {

#ifdef RM_DEV_TOOLS
std::atomic<bool> gAllowLocalLibrary{false};
#endif

// Mount points of the shares that this process has seen.
std::mutex gSeenMutex;
std::set<std::string> gSeenShares;

fs::path Normal(const fs::path& path) {
    fs::path normal = path.lexically_normal();
    if (!normal.has_filename() && normal.has_relative_path()) normal = normal.parent_path();
    return normal;
}

std::string PercentDecoded(const std::string& value) {
    @autoreleasepool {
        NSString* text = [NSString stringWithUTF8String:value.c_str()];
        NSString* decoded = text.stringByRemovingPercentEncoding ?: text;
        return decoded ? std::string(decoded.precomposedStringWithCanonicalMapping.UTF8String)
                       : value;
    }
}

#ifdef RM_DEV_TOOLS
std::vector<std::string> Split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find(separator, start), text.size());
        parts.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}
#endif

bool SameText(const std::string& left, const std::string& right) {
    return left == right || SamePathName(Utf8ToWide(left), Utf8ToWide(right));
}

std::vector<std::string> Parts(const std::string& path) {
    std::vector<std::string> parts;
    for (size_t start = 0; start <= path.size();) {
        const size_t end = std::min(path.find_first_of("/\\", start), path.size());
        const std::string part = path.substr(start, end - start);
        if (part == "..") return {};
        if (!part.empty() && part != ".") parts.push_back(part);
        start = end + 1;
    }
    return parts;
}

// "//user@server/share/folder" (SMB, AFP), "server:/export" (NFS) and
// "http://server/folder" (WebDAV).
bool ParseMountSource(std::string source, MountedShare& result) {
    if (const size_t scheme = source.find("://"); scheme != std::string::npos)
        source.erase(0, scheme + 3);
    else if (source.starts_with("//"))
        source.erase(0, 2);
    else if (const size_t colon = source.find(":/"); colon != std::string::npos)
        source.replace(colon, 2, "/");
    else
        return false;
    const size_t slash = source.find('/');
    if (slash == std::string::npos) return false;
    std::string server = source.substr(0, slash);
    if (const size_t user = server.rfind('@'); user != std::string::npos)
        server.erase(0, user + 1);
    if (const size_t port = server.find(':');
        port != std::string::npos && server.find(':', port + 1) == std::string::npos)
        server.erase(port);
    std::string share;
    for (const auto& part : Parts(source.substr(slash))) {
        if (!share.empty()) share += '/';
        share += PercentDecoded(part);
    }
    if (server.empty() || share.empty()) return false;
    result.server = PercentDecoded(server);
    result.share = share;
    return true;
}

// Part of `path` below `root`; nothing when it is outside.
std::optional<fs::path> Below(const fs::path& root, const fs::path& path) {
    auto part = path.begin();
    for (const auto& name : root) {
        if (part == path.end() || !SamePathName(*part, name)) return std::nullopt;
        ++part;
    }
    fs::path relative;
    for (; part != path.end(); ++part) relative /= *part;
    return relative;
}

std::optional<MountedShare> ShareOf(const fs::path& path) {
    std::optional<MountedShare> best;
    for (const auto& share : MountedNetworkShares())
        if (Below(share.folder, path) &&
            (!best || share.folder.size() > best->folder.size()))
            best = share;
    return best;
}

bool IsServerText(const std::wstring& text) {
    return text.starts_with(L"\\\\") || text.starts_with(L"//") || text.starts_with(L"smb://");
}

std::string ServerPathOfText(const std::wstring& text) {
    std::string value = WideToUtf8(text);
    if (value.starts_with("smb://")) value = PercentDecoded(value.substr(6));
    std::string result;
    for (const auto& part : Parts(value)) result += (result.empty() ? "" : "/") + part;
    if (const size_t user = result.substr(0, result.find('/')).rfind('@');
        user != std::string::npos)
        result.erase(0, user + 1);
    return result;
}

}  // namespace

#ifdef RM_DEV_TOOLS
void AllowLocalLibraryForSelfTest(bool allow) { gAllowLocalLibrary = allow; }
#endif

std::vector<MountedShare> MountedNetworkShares() {
    std::vector<MountedShare> shares;
    struct statfs* mounts = nullptr;
    // MNT_NOWAIT: a server that does not answer must not block the caller.
    const int count = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    for (int index = 0; index < count; ++index) {
        if (mounts[index].f_flags & MNT_LOCAL) continue;
        MountedShare share;
        share.folder = mounts[index].f_mntonname;
        if (ParseMountSource(mounts[index].f_mntfromname, share)) shares.push_back(share);
    }
    free(mounts);
    {
        std::scoped_lock lock(gSeenMutex);
        for (const auto& share : shares) gSeenShares.insert(share.folder);
    }
#ifdef RM_DEV_TOOLS
    // Tests without a server: "<folder>=<server>/<share>", separated by ';'.
    // A folder that is not there counts as a share that is not mounted.
    if (const char* test = getenv("RENDERMESH_TEST_SHARES")) {
        for (const auto& entry : Split(test, ';')) {
            const size_t equals = entry.find('='), slash = entry.find('/', equals + 1);
            if (equals == std::string::npos || slash == std::string::npos) continue;
            struct stat info{};
            if (stat(entry.substr(0, equals).c_str(), &info) != 0) continue;
            shares.push_back({entry.substr(equals + 1, slash - equals - 1),
                              entry.substr(slash + 1), entry.substr(0, equals)});
        }
    }
#endif
    return shares;
}

std::optional<fs::path> ToNetworkPath(const fs::path& path) {
    if (path.empty()) return std::nullopt;
    const std::wstring text = path.wstring();
    if (IsServerText(text)) {
        const fs::path mounted = FromNetworkServerPath(ServerPathOfText(text));
        return mounted.empty() ? std::nullopt : std::optional(mounted);
    }
    std::error_code error;
    const fs::path absolute = Normal(fs::absolute(path, error));
    if (error) return std::nullopt;
    if (ShareOf(absolute)) return absolute;
#ifdef RM_DEV_TOOLS
    if (gAllowLocalLibrary.load()) return absolute;
#endif
    return std::nullopt;
}

bool IsOnFileServer(const fs::path& path) { return ShareOf(path).has_value(); }
bool IsServerAddress(const fs::path& path) { return IsServerText(path.wstring()); }
fs::path AbsolutePath(const fs::path& path) {
    return IsServerAddress(path) ? path : fs::absolute(path);
}

fs::path NetworkShareRoot(const fs::path& path) {
    if (const auto share = ShareOf(path)) return share->folder;
    // Not mounted now. The usual place is known.
    auto part = path.begin();
    if (path.is_absolute() && ++part != path.end() && *part == "Volumes" && ++part != path.end())
        return fs::path("/Volumes") / *part;
    {
        std::scoped_lock lock(gSeenMutex);
        for (const auto& folder : gSeenShares)
            if (Below(folder, path)) return folder;
    }
#ifdef RM_DEV_TOOLS
    if (gAllowLocalLibrary.load()) return path.root_path();
#endif
    return {};
}

std::string NetworkSharePrefix(const fs::path& path) {
    const auto share = ShareOf(path);
    if (!share) return {};
    const size_t slash = share->share.find('/');
    return slash == std::string::npos ? std::string{} : share->share.substr(slash + 1) + "/";
}

std::string NetworkServerPath(const fs::path& path) {
    if (IsServerAddress(path)) return ServerPathOfText(path.wstring());
    const auto share = ShareOf(path);
    if (!share) return {};
    const std::string below =
        WideToUtf8(PortablePathText(Below(share->folder, path)->generic_wstring()));
    return share->server + "/" + share->share + (below.empty() ? "" : "/" + below);
}

fs::path FromNetworkServerPath(const std::string& serverPath) {
    const std::vector<std::string> parts = Parts(serverPath);
    if (parts.size() < 2) return {};
    // Computers can know a server by address, name or Bonjour name. Without the
    // same name, accept a share name that exists only once here.
    fs::path exact, other;
    size_t exactLength = 0;
    std::set<std::string> others;
    for (const auto& mounted : MountedNetworkShares()) {
        const std::vector<std::string> names = Parts(mounted.share);
        if (names.empty() || parts.size() < names.size() + 1 ||
            !std::equal(names.begin(), names.end(), parts.begin() + 1, SameText))
            continue;
        fs::path path = mounted.folder;
        for (size_t index = names.size() + 1; index < parts.size(); ++index) path /= parts[index];
        if (SameText(mounted.server, parts[0]) && names.size() > exactLength) {
            exact = path;
            exactLength = names.size();
        }
        others.insert(mounted.folder);
        other = path;
    }
    return exact.empty() && others.size() == 1 ? other : exact;
}

std::map<std::string, std::string> MappedNetworkDrives() { return {}; }

bool ReconnectNetworkShare(const std::string& serverPath) {
    const std::vector<std::string> parts = Parts(serverPath);
    if (parts.size() < 2) return false;
    if (!FromNetworkServerPath(serverPath).empty()) return true;
    @autoreleasepool {
        NSURLComponents* address = [NSURLComponents new];
        address.scheme = @"smb";
        address.host = [NSString stringWithUTF8String:parts[0].c_str()];
        address.path = [@"/" stringByAppendingString:
            [NSString stringWithUTF8String:parts[1].c_str()] ?: @""];
        NSURL* url = address.URL;
        if (!url) return false;
        // Without a login in the keychain this fails; it never shows a window.
        NSMutableDictionary* open = [@{
            (__bridge NSString*)kNAUIOptionKey: (__bridge NSString*)kNAUIOptionNoUI} mutableCopy];
        NSMutableDictionary* options = [@{
            (__bridge NSString*)kNetFSSoftMountKey: @YES} mutableCopy];
        CFArrayRef mounted = nullptr;
        const int status = NetFSMountURLSync(
            (__bridge CFURLRef)url, nullptr, nullptr, nullptr,
            (__bridge CFMutableDictionaryRef)open, (__bridge CFMutableDictionaryRef)options,
            &mounted);
        if (mounted) CFRelease(mounted);
        return status == 0 || status == EEXIST;
    }
}

bool IsNetworkOutage(SystemError code) {
    switch (code) {
        case ENOTCONN:
        case ETIMEDOUT:
        case EHOSTDOWN:
        case EHOSTUNREACH:
        case ENETDOWN:
        case ENETUNREACH:
        case ENETRESET:
        case ECONNRESET:
        case ECONNABORTED:
        case ECONNREFUSED:
        case EPIPE:
        case EIO:
        case ENXIO:
        case ENODEV:
        case ESTALE:
        case EINTR:
            return true;
        default:
            return false;
    }
}

std::wstring DescribeNetworkError(SystemError code) {
    switch (code) {
        case EACCES:
            return L"没有权限（请让管理员给登录 NAS 的账号开放读写权限）";
        case EPERM:
            return L"macOS 没有允许 RenderMesh 访问网络宗卷，或登录 NAS 的账号没有权限（请查看"
                   L"“系统设置 → 隐私与安全性 → 文件与文件夹”）";
        case ENOENT:
        case ENOTDIR:
            return L"找不到这个文件夹或文件";
        case EAUTH:
        case ENEEDAUTH:
            return L"还没有登录这台 NAS（请在访达中选择“前往 → 连接服务器”打开该共享，"
                   L"登录时选择“在我的钥匙串中记住此密码”）";
        case ENOTCONN:
            return L"没有连接这个 NAS 共享（请在访达中选择“前往 → 连接服务器”打开它）";
        case ENOSPC:
        case EDQUOT:
            return L"NAS 空间不足或超出配额";
        case EROFS:
            return L"NAS 是只读的";
        default:
            break;
    }
    if (IsNetworkOutage(code))
        return L"连接不上 NAS（请检查网线、交换机和 NAS 是否开机），代码 " + std::to_wstring(code);
    return LastErrorMessage(code);
}

SystemError LastNetworkError(const fs::path& path) {
    const SystemError code = errno;
    if (!IsMissingError(code)) return code;
#ifdef RM_DEV_TOOLS
    if (gAllowLocalLibrary.load()) return code;
#endif
    if (ShareOf(path)) return code;
    // Finder mounts shares in /Volumes; other folders are known after the first
    // use. A missing file elsewhere is just missing.
    if (path.string().starts_with("/Volumes/")) return ENOTCONN;
    {
        std::scoped_lock lock(gSeenMutex);
        for (const auto& folder : gSeenShares)
            if (Below(folder, path)) return ENOTCONN;
    }
#ifdef RM_DEV_TOOLS
    if (const char* test = getenv("RENDERMESH_TEST_SHARES"))
        for (const auto& folder : Split(test, ';'))
            if (Below(folder.substr(0, folder.find('=')), path)) return ENOTCONN;
#endif
    return code;
}

bool ReadFileStamp(const fs::path& path, FileStamp& stamp, SystemError& error) {
    struct stat info{};
    if (stat(path.c_str(), &info) != 0) {
        error = LastNetworkError(path);
        return false;
    }
    error = kNoSystemError;
    stamp.directory = S_ISDIR(info.st_mode);
    stamp.size = static_cast<uint64_t>(info.st_size);
    // FILETIME starts in 1601.
    const int64_t ticks = (static_cast<int64_t>(info.st_mtimespec.tv_sec) + 11'644'473'600) *
        10'000'000 + info.st_mtimespec.tv_nsec / 100;
    stamp.modified = static_cast<uint64_t>(std::max<int64_t>(0, ticks));
    return true;
}

bool MakeFolder(const fs::path& path, SystemError& error) {
    error = kNoSystemError;
    if (mkdir(path.c_str(), 0755) == 0) {
        RemoveCompanionFile(path);
        return true;
    }
    struct stat info{};
    if (errno == EEXIST && stat(path.c_str(), &info) == 0) return S_ISDIR(info.st_mode);
    error = LastNetworkError(path);
    return false;
}

void RemoveCompanionFile(const fs::path& path) {
    if (!IsOnFileServer(path)) return;
    const int saved = errno;
    ::unlink((path.parent_path() / ("._" + path.filename().string())).c_str());
    errno = saved;
}

void RemoveCompanionFiles(const fs::path& folder) {
    if (!IsOnFileServer(folder)) return;
    std::error_code error;
    std::vector<fs::path> companions;
    for (const auto& entry : fs::recursive_directory_iterator(folder, error))
        if (entry.path().filename().string().starts_with("._"))
            companions.push_back(entry.path());
    for (const auto& path : companions) ::unlink(path.c_str());
    RemoveCompanionFile(folder);
}

bool RemoveEmptyFolder(const fs::path& path) {
    if (rmdir(path.c_str()) == 0 || errno == ENOENT) return true;
    if (errno != ENOTEMPTY) return false;
    // Finder leaves its own files in every folder that it showed.
    std::error_code error;
    std::vector<fs::path> own;
    for (const auto& entry : fs::directory_iterator(path, error)) {
        if (!IsShellMetadataFile(entry.path())) return false;
        own.push_back(entry.path());
    }
    for (const auto& file : own) ::unlink(file.c_str());
    return !error && rmdir(path.c_str()) == 0;
}

bool RemoveTree(const fs::path& path) {
    std::error_code error;
    fs::remove_all(path, error);
    return !error;
}

// ------------------------------------------------------------------ thread

struct NetworkThread::State {
    std::thread thread;
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
};

NetworkThread::NetworkThread() : state_(std::make_unique<State>()) {}
NetworkThread::~NetworkThread() = default;

void NetworkThread::Start(std::function<void()> function) {
    // A signal interrupts a system call that waits for the server. The handler
    // is empty and SA_RESTART is off, so the call returns EINTR.
    static std::once_flag installed;
    std::call_once(installed, [] {
        struct sigaction action{};
        action.sa_handler = [](int) {};
        sigemptyset(&action.sa_mask);
        sigaction(SIGUSR2, &action, nullptr);
    });
    state_->done = false;
    state_->thread = std::thread([state = state_.get(), function = std::move(function)] {
        function();
        std::scoped_lock lock(state->mutex);
        state->done = true;
        state->changed.notify_all();
    });
}

void NetworkThread::Join() {
    if (!state_->thread.joinable()) return;
    {
        std::unique_lock lock(state_->mutex);
        for (int step = 0; !state_->done; ++step) {
            if (step >= 20) pthread_kill(state_->thread.native_handle(), SIGUSR2);
            state_->changed.wait_for(lock, std::chrono::milliseconds(100));
        }
    }
    state_->thread.join();
}

}  // namespace rm
