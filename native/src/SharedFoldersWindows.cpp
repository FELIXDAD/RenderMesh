// Windows implementation of the shared folder part of Platform.hpp.

#ifdef _WIN32

#include "Core.hpp"

#include <algorithm>
#include <atomic>
#include <cwctype>

namespace rm {

const SystemError kErrorNotFound = ERROR_PATH_NOT_FOUND;
const SystemError kErrorInvalidData = ERROR_INVALID_DATA;
const SystemError kErrorFileTooLarge = ERROR_FILE_TOO_LARGE;
const SystemError kErrorReadFault = ERROR_READ_FAULT;
const SystemError kErrorNotConnected = ERROR_BAD_NETPATH;

bool IsMissingError(SystemError code) {
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
}
bool IsAccessDeniedError(SystemError code) { return code == ERROR_ACCESS_DENIED; }
bool IsOtherVolumeError(SystemError code) { return code == ERROR_NOT_SAME_DEVICE; }
SystemError LastNetworkError(const fs::path&) { return GetLastError(); }

namespace {

#ifdef RM_DEV_TOOLS
std::atomic<bool> gAllowLocalLibrary{false};
#endif

bool IsUncPath(const std::wstring& text) {
    return text.size() > 2 && (text[0] == L'\\' || text[0] == L'/') &&
        (text[1] == L'\\' || text[1] == L'/') && text[2] != L'?' && text[2] != L'.';
}

fs::path Normal(const fs::path& path) {
    fs::path normal = path.lexically_normal();
    // "\\server\share\folder\" and "\\server\share\folder" are the same.
    if (!normal.has_filename() && normal.has_relative_path()) normal = normal.parent_path();
    return normal;
}

// Remembered network drive of this user. An elevated process does not see the
// mapped drives of the desktop session, but it can read this key.
std::wstring RememberedDrive(wchar_t letter) {
    const std::wstring key = std::wstring(L"Network\\") + letter;
    wchar_t value[1024]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"RemotePath", RRF_RT_REG_SZ, nullptr,
                     value, &size) != ERROR_SUCCESS)
        return {};
    return value;
}

std::wstring ConnectedDrive(wchar_t letter) {
    using GetConnection = DWORD(WINAPI*)(LPCWSTR, LPWSTR, LPDWORD);
    static const GetConnection getConnection = [] {
        const HMODULE module = LoadLibraryExW(L"mpr.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module ? reinterpret_cast<GetConnection>(reinterpret_cast<void*>(
                            GetProcAddress(module, "WNetGetConnectionW")))
                      : nullptr;
    }();
    if (!getConnection) return {};
    const std::wstring drive = std::wstring(1, letter) + L":";
    wchar_t remote[1024]{};
    DWORD size = static_cast<DWORD>(std::size(remote));
    const DWORD result = getConnection(drive.c_str(), remote, &size);
    return result == NO_ERROR || result == ERROR_CONNECTION_UNAVAIL ? remote : L"";
}

// Network target of a drive letter, or empty for a disk of this computer.
std::wstring DriveTarget(wchar_t letter, int depth = 0) {
    letter = static_cast<wchar_t>(std::towupper(letter));
    if (letter < L'A' || letter > L'Z' || depth > 4) return {};
    const std::wstring drive = std::wstring(1, letter) + L":";
    wchar_t device[1024]{};
    if (QueryDosDeviceW(drive.c_str(), device, static_cast<DWORD>(std::size(device)))) {
        // `subst` creates a link to a folder: \??\UNC\server\share or \??\X:\folder.
        const std::wstring target = device;
        constexpr std::wstring_view unc = L"\\??\\UNC\\";
        constexpr std::wstring_view link = L"\\??\\";
        if (target.starts_with(unc)) return L"\\\\" + target.substr(unc.size());
        if (target.starts_with(link) && target.size() > link.size() + 1 &&
            target[link.size() + 1] == L':') {
            const std::wstring inner = DriveTarget(target[link.size()], depth + 1);
            return inner.empty() ? std::wstring{} : inner + target.substr(link.size() + 2);
        }
    }
    switch (GetDriveTypeW((drive + L"\\").c_str())) {
        case DRIVE_FIXED:
        case DRIVE_REMOVABLE:
        case DRIVE_CDROM:
        case DRIVE_RAMDISK:
            return {};
        default:
            break;
    }
    std::wstring remote = ConnectedDrive(letter);
    if (remote.empty()) remote = RememberedDrive(letter);
    return IsUncPath(remote) ? remote : std::wstring{};
}

// The classic API stops at 260 characters; deep asset folders can be longer.
std::wstring ExtendedPath(const fs::path& path) {
    std::wstring text = path.wstring();
    if (text.size() < 240 || text.starts_with(L"\\\\?\\")) return text;
    std::replace(text.begin(), text.end(), L'/', L'\\');
    return IsUncPath(text) ? L"\\\\?\\UNC\\" + text.substr(2) : L"\\\\?\\" + text;
}

}  // namespace

#ifdef RM_DEV_TOOLS
void AllowLocalLibraryForSelfTest(bool allow) { gAllowLocalLibrary = allow; }
#endif

std::optional<fs::path> ToNetworkPath(const fs::path& path) {
    if (path.empty()) return std::nullopt;
    std::error_code error;
    const fs::path absolute = Normal(fs::absolute(path, error));
    if (error) return std::nullopt;
    const std::wstring text = absolute.wstring();
    if (IsUncPath(text)) {
        // A server name without a share is not a folder.
        return NetworkShareRoot(absolute).empty() ? std::nullopt : std::optional(absolute);
    }
    if (text.size() >= 2 && text[1] == L':') {
        std::wstring target = DriveTarget(text[0]);
        if (!target.empty()) {
            while (!target.empty() && target.back() == L'\\') target.pop_back();
            return Normal(fs::path(target + text.substr(2)));
        }
    }
#ifdef RM_DEV_TOOLS
    if (gAllowLocalLibrary.load()) return absolute;
#endif
    return std::nullopt;
}

std::map<std::string, std::string> MappedNetworkDrives() {
    std::map<std::string, std::string> drives;
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        std::wstring target = DriveTarget(letter);
        while (!target.empty() && target.back() == L'\\') target.pop_back();
        if (!target.empty())
            drives[WideToUtf8(std::wstring(1, letter) + L":")] = WideToUtf8(target);
    }
    return drives;
}

fs::path NetworkShareRoot(const fs::path& path) {
    if (!IsUncPath(path.wstring())) return path.root_path();
    const fs::path relative = path.relative_path();
    if (relative.empty()) return {};
    return path.root_path() / *relative.begin();
}

bool IsOnFileServer(const fs::path& path) { return path.wstring().starts_with(L"\\\\"); }
bool IsServerAddress(const fs::path&) { return false; }
fs::path AbsolutePath(const fs::path& path) { return fs::absolute(path); }

std::string NetworkSharePrefix(const fs::path&) { return {}; }

std::string NetworkServerPath(const fs::path& path) {
    std::string text = WideToUtf8(path.generic_wstring());
    text.erase(0, std::min(text.find_first_not_of('/'), text.size()));
    return text;
}

fs::path FromNetworkServerPath(const std::string& serverPath) {
    return Normal(fs::path(L"\\\\" + Utf8ToWide(serverPath)));
}

std::vector<MountedShare> MountedNetworkShares() { return {}; }
bool ReconnectNetworkShare(const std::string&) { return false; }

bool IsNetworkOutage(DWORD code) {
    switch (code) {
        case ERROR_REM_NOT_LIST:
        case ERROR_BAD_NETPATH:
        case ERROR_NETWORK_BUSY:
        case ERROR_DEV_NOT_EXIST:
        case ERROR_UNEXP_NET_ERR:
        case ERROR_NETNAME_DELETED:
        case ERROR_BAD_NET_NAME:
        case ERROR_SEM_TIMEOUT:
        case ERROR_NOT_READY:
        case ERROR_DEVICE_NOT_CONNECTED:
        case ERROR_CONNECTION_UNAVAIL:
        case ERROR_NO_NET_OR_BAD_PATH:
        case ERROR_NO_NETWORK:
        case ERROR_CONNECTION_REFUSED:
        case ERROR_NETWORK_UNREACHABLE:
        case ERROR_HOST_UNREACHABLE:
        case ERROR_CONNECTION_ABORTED:
        case ERROR_TIMEOUT:
        case ERROR_OPERATION_ABORTED:
        case ERROR_IO_DEVICE:
            return true;
        default:
            return false;
    }
}

std::wstring DescribeNetworkError(DWORD code) {
    switch (code) {
        case ERROR_ACCESS_DENIED:
            return L"没有权限（请让管理员给当前 Windows 账号开放读写权限）";
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return L"找不到这个文件夹或文件";
        case ERROR_LOGON_FAILURE:
        case ERROR_INVALID_PASSWORD:
        case ERROR_PASSWORD_EXPIRED:
        case ERROR_ACCOUNT_DISABLED:
        case ERROR_ACCOUNT_RESTRICTION:
        case ERROR_NO_SUCH_LOGON_SESSION:
            return L"Windows 还没有登录这台 NAS（请先在资源管理器里打开该共享并登录，勾选“记住我的凭据”）";
        case ERROR_SESSION_CREDENTIAL_CONFLICT:
            return L"这台电脑已经用另一个账号连接了同一台 NAS，请先断开旧连接";
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
        case ERROR_DISK_QUOTA_EXCEEDED:
            return L"NAS 空间不足或超出配额";
        case ERROR_WRITE_PROTECT:
            return L"NAS 是只读的";
        default:
            break;
    }
    if (IsNetworkOutage(code))
        return L"连接不上 NAS（请检查网线、交换机和 NAS 是否开机），代码 " +
            std::to_wstring(code);
    return LastErrorMessage(code);
}

bool ReadFileStamp(const fs::path& path, FileStamp& stamp, DWORD& error) {
    // An opened handle returns the current values of the server; plain
    // attribute queries may answer from the SMB client cache.
    const HANDLE handle = CreateFileW(
        ExtendedPath(path).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        return false;
    }
    BY_HANDLE_FILE_INFORMATION information{};
    const bool ok = GetFileInformationByHandle(handle, &information) != FALSE;
    error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!ok) return false;
    stamp.directory = (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    stamp.size = (static_cast<uint64_t>(information.nFileSizeHigh) << 32) |
        information.nFileSizeLow;
    stamp.modified = (static_cast<uint64_t>(information.ftLastWriteTime.dwHighDateTime) << 32) |
        information.ftLastWriteTime.dwLowDateTime;
    return true;
}

bool MakeFolder(const fs::path& path, DWORD& error) {
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    error = GetLastError();
    if (error != ERROR_ALREADY_EXISTS) return false;
    error = ERROR_SUCCESS;
    return true;
}

void RemoveCompanionFile(const fs::path&) {}
void RemoveCompanionFiles(const fs::path&) {}

bool RemoveEmptyFolder(const fs::path& path) {
    return RemoveDirectoryW(path.c_str()) || IsMissingError(GetLastError());
}

bool RemoveTree(const fs::path& path) {
    const std::wstring target = ExtendedPath(path);
    const DWORD attributes = GetFileAttributesW(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return IsMissingError(GetLastError());
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (attributes & FILE_ATTRIBUTE_READONLY)
            SetFileAttributesW(target.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
        return DeleteFileW(target.c_str()) || IsMissingError(GetLastError());
    }
    bool ok = true;
    // Remove a link itself, never the folder behind it.
    if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW entry{};
        const HANDLE search = FindFirstFileW((target + L"\\*").c_str(), &entry);
        if (search != INVALID_HANDLE_VALUE) {
            std::vector<std::wstring> names;
            do {
                const std::wstring name = entry.cFileName;
                if (name != L"." && name != L"..") names.push_back(name);
            } while (FindNextFileW(search, &entry));
            FindClose(search);
            for (const auto& name : names) ok = RemoveTree(path / name) && ok;
        }
    }
    return (RemoveDirectoryW(target.c_str()) || IsMissingError(GetLastError())) && ok;
}

// ------------------------------------------------------------------ thread

struct NetworkThread::State {
    std::thread thread;
    std::atomic<HANDLE> handle{nullptr};
};

NetworkThread::NetworkThread() : state_(std::make_unique<State>()) {}
NetworkThread::~NetworkThread() = default;

void NetworkThread::Start(std::function<void()> function) {
    state_->thread = std::thread([state = state_.get(), function = std::move(function)] {
        HANDLE handle = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                        &handle, 0, FALSE, DUPLICATE_SAME_ACCESS);
        state->handle = handle;
        function();
    });
}

void NetworkThread::Join() {
    if (!state_->thread.joinable()) return;
    while (!state_->handle.load()) Sleep(1);
    const HANDLE handle = state_->handle.load();
    for (int step = 0; WaitForSingleObject(handle, 100) == WAIT_TIMEOUT; ++step)
        if (step >= 20) CancelSynchronousIo(handle);
    state_->thread.join();
    CloseHandle(handle);
    state_->handle = nullptr;
}

}  // namespace rm

#endif  // _WIN32
