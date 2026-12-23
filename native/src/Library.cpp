// Shared NAS library: path translation between computers, library identity,
// project manifests and cleanup. See Library.hpp for the folder layout.

#include "Library.hpp"

#include <algorithm>
#include <array>
#include <cwctype>

namespace rm {
namespace {

constexpr wchar_t kMarkerName[] = L"rendermesh-library.json";
constexpr wchar_t kManifestName[] = L"project.json";
constexpr uint64_t kMinimumFreeBytes = 1ull << 30;
constexpr uint64_t kStampToleranceTicks = 2ull * 10'000'000;  // two seconds

#ifdef RM_DEV_TOOLS
std::atomic<bool> gAllowLocalLibrary{false};
#endif

bool IsUncPath(const std::wstring& text) {
    return text.size() > 2 && (text[0] == L'\\' || text[0] == L'/') &&
        (text[1] == L'\\' || text[1] == L'/') && text[2] != L'?' && text[2] != L'.';
}

bool SafeIdentifier(const std::string& value) {
    return !value.empty() && value.size() <= 128 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '-' || ch == '_';
        });
}

bool SameComponent(const fs::path& left, const fs::path& right) {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

fs::path Normal(const fs::path& path) {
    fs::path normal = path.lexically_normal();
    // "\\server\share\folder\" and "\\server\share\folder" are the same.
    if (!normal.has_filename() && normal.has_relative_path()) normal = normal.parent_path();
    return normal;
}

fs::path RelativeTo(const fs::path& root, const fs::path& candidate) {
    auto part = candidate.begin();
    for (auto rootPart = root.begin(); rootPart != root.end(); ++rootPart) ++part;
    fs::path relative;
    for (; part != candidate.end(); ++part) relative /= *part;
    return relative;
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

bool ReadSmallFile(const fs::path& path, std::string& contents, DWORD& error) {
    contents.clear();
    File file = File::OpenRead(path);
    if (!file) {
        error = GetLastError();
        return false;
    }
    const uint64_t size = file.Size();
    if (size > (256ull << 20)) {
        error = ERROR_FILE_TOO_LARGE;
        return false;
    }
    contents.resize(static_cast<size_t>(size));
    if (size && !file.ReadExact(contents.data(), contents.size())) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_READ_FAULT;
        return false;
    }
    error = ERROR_SUCCESS;
    return true;
}

// Reads the identity. Returns the Windows error; ERROR_INVALID_DATA means that
// the file exists but does not describe a library this version understands.
DWORD ReadMarker(const fs::path& root, std::string& id) {
    std::string text;
    DWORD error = ERROR_SUCCESS;
    if (!ReadSmallFile(root / kMarkerName, text, error)) return error;
    const json marker = json::parse(text, nullptr, false);
    if (!marker.is_object()) return ERROR_INVALID_DATA;
    try {
        id = marker.value("library_id", "");
        return SafeIdentifier(id) && marker.value("format", 0) == kLibraryFormat
            ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    } catch (...) {
        return ERROR_INVALID_DATA;
    }
}

bool IsMissing(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool MakeFolder(const fs::path& path, DWORD& error) {
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    error = GetLastError();
    if (error != ERROR_ALREADY_EXISTS) return false;
    error = ERROR_SUCCESS;
    return true;
}

bool FolderIsEmpty(const fs::path& path) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(path, error)) {
        const std::wstring name = entry.path().filename().wstring();
        // Folders that file servers and Windows create on their own.
        if (name.starts_with(L"#") || name.starts_with(L"@") || name.starts_with(L".") ||
            _wcsicmp(name.c_str(), L"Thumbs.db") == 0 ||
            _wcsicmp(name.c_str(), L"desktop.ini") == 0)
            continue;
        return false;
    }
    return !error;
}

json StampJson(const FileStamp& stamp) {
    return {{"size", stamp.size}, {"modified", stamp.modified}, {"directory", stamp.directory}};
}

FileStamp ParseStamp(const json& value) {
    return {value.value("size", uint64_t{0}), value.value("modified", uint64_t{0}),
            value.value("directory", false)};
}

}  // namespace

#ifdef RM_DEV_TOOLS
void AllowLocalLibraryForSelfTest(bool allow) { gAllowLocalLibrary = allow; }
#endif  // RM_DEV_TOOLS

// ------------------------------------------------------------------- paths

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

bool PathIsInside(const fs::path& root, const fs::path& candidate) {
    if (root.empty()) return false;
    auto part = candidate.begin();
    for (auto rootPart = root.begin(); rootPart != root.end(); ++rootPart, ++part)
        if (part == candidate.end() || !SameComponent(*rootPart, *part)) return false;
    return true;
}

SharedLibrary LibraryAt(const fs::path& networkRoot, std::string id) {
    SharedLibrary library;
    library.root = Normal(networkRoot);
    library.shareRoot = NetworkShareRoot(library.root);
    library.id = std::move(id);
    return library;
}

bool IsSafeRelativePath(std::string_view path) {
    if (path.empty() || path.size() > 4096 || path.front() == '/' || path.back() == '/' ||
        path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos ||
        path.find('\0') != std::string_view::npos)
        return false;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = std::min(path.find('/', start), path.size());
        const std::string_view part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        start = end + 1;
    }
    return true;
}

std::string MakeLibraryReference(const SharedLibrary& library, const fs::path& path) {
    if (path.empty()) return {};
    const auto network = ToNetworkPath(path);
    if (!network) return "path://" + WideToUtf8(Normal(path).generic_wstring());
    auto below = [&](const char* scheme, const fs::path& root) -> std::string {
        const std::string relative =
            WideToUtf8(RelativeTo(root, *network).generic_wstring());
        return IsSafeRelativePath(relative) ? scheme + relative : std::string{};
    };
    if (PathIsInside(library.root, *network)) return below("library://", library.root);
    if (PathIsInside(library.shareRoot, *network)) return below("share://", library.shareRoot);
    std::string text = WideToUtf8(network->generic_wstring());
    text.erase(0, std::min(text.find_first_not_of('/'), text.size()));
    return IsSafeRelativePath(text) ? "net://" + text
                                    : "path://" + WideToUtf8(network->generic_wstring());
}

fs::path ResolveLibraryReference(const SharedLibrary& library, std::string_view reference) {
    auto below = [&](std::string_view scheme, const fs::path& root) -> fs::path {
        const std::string_view relative = reference.substr(scheme.size());
        if (!IsSafeRelativePath(relative) || root.empty()) return {};
        return Normal(root / fs::path(Utf8ToWide(std::string(relative))));
    };
    for (const auto& [scheme, root] :
         {std::pair<std::string_view, fs::path>{"library://", library.root},
          std::pair<std::string_view, fs::path>{"share://", library.shareRoot}})
        if (reference.starts_with(scheme)) return below(scheme, root);
    constexpr std::string_view net = "net://";
    if (reference.starts_with(net)) {
        const std::string_view rest = reference.substr(net.size());
        if (!IsSafeRelativePath(rest) || rest.find('/') == std::string_view::npos) return {};
        return Normal(fs::path(L"\\\\" + Utf8ToWide(std::string(rest))));
    }
    constexpr std::string_view fixed = "path://";
    if (reference.starts_with(fixed)) {
        const fs::path path = Utf8ToWide(std::string(reference.substr(fixed.size())));
        return path.is_absolute() ? Normal(path) : fs::path{};
    }
    return {};
}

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

// ----------------------------------------------------------------- library

bool OpenOrCreateLibrary(const fs::path& folder, const std::string& createdBy,
                         SharedLibrary& library, std::wstring& error) {
    const auto network = ToNetworkPath(folder);
    if (!network) {
        error = L"所选位置在本机硬盘上，其他电脑读不到：" + folder.wstring() +
            L"\n请选择 NAS 上的文件夹，例如 Z:\\RenderMesh 或 \\\\服务器\\共享\\RenderMesh。";
        return false;
    }
    fs::path root = *network;
    const DWORD attributes = GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        const DWORD code = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError()
                                                                 : ERROR_PATH_NOT_FOUND;
        error = L"无法打开 NAS 文件夹 " + root.wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    std::string id;
    DWORD code = ReadMarker(root, id);
    if (IsMissing(code) && (root == NetworkShareRoot(root) || !FolderIsEmpty(root))) {
        // Do not spread library folders between the studio's own files.
        root /= L"RenderMesh";
        DWORD created = ERROR_SUCCESS;
        if (!MakeFolder(root, created)) {
            error = L"无法在 NAS 上新建文件夹 " + root.wstring() + L"：" +
                DescribeNetworkError(created);
            return false;
        }
        code = ReadMarker(root, id);
        if (IsMissing(code) && !FolderIsEmpty(root)) {
            error = L"NAS 上已有一个别的文件夹叫 " + root.wstring() +
                L"。请另选或新建一个空文件夹作为共享库。";
            return false;
        }
    }
    if (IsMissing(code)) {
        json marker = {{"format", kLibraryFormat},
                       {"library_id", "lib-" + NewRandomHex(12)},
                       {"created_by", createdBy},
                       {"created_at", std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count()}};
        const fs::path temporary =
            root / Utf8ToWide(".rendermesh-library-" + NewRandomHex(6) + ".tmp");
        {
            File file = File::Create(temporary);
            if (!file || !file.Write(marker.dump(2)) || !file.Flush()) {
                code = GetLastError();
                file.Close();
                DeleteFileW(temporary.c_str());
                error = L"无法在 NAS 文件夹里写入文件 " + root.wstring() + L"：" +
                    DescribeNetworkError(code);
                return false;
            }
        }
        // Without REPLACE_EXISTING the first of two simultaneous computers
        // wins and the other one joins its library.
        if (!MoveFileExW(temporary.c_str(), (root / kMarkerName).c_str(),
                         MOVEFILE_WRITE_THROUGH))
            DeleteFileW(temporary.c_str());
        code = ReadMarker(root, id);
    }
    if (code != ERROR_SUCCESS) {
        error = code == ERROR_INVALID_DATA
            ? L"这个文件夹的 RenderMesh 共享库标识损坏，或由更新的版本创建：" + root.wstring()
            : L"无法读取 NAS 共享库 " + root.wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    library = LibraryAt(root, id);
    for (const wchar_t* name : {L"jobs", L"outputs", L"nodes", L"preflight"}) {
        DWORD created = ERROR_SUCCESS;
        if (!MakeFolder(root / name, created)) {
            error = L"无法在 NAS 共享库里新建文件夹 " + (root / name).wstring() + L"：" +
                DescribeNetworkError(created);
            return false;
        }
    }
    return true;
}

bool LibraryMoved(const SharedLibrary& library) {
    std::string id;
    const DWORD code = ReadMarker(library.root, id);
    return IsMissing(code) || (code == ERROR_SUCCESS && id != library.id);
}

LibraryStatus ProbeLibrary(const SharedLibrary& library) {
    LibraryStatus status;
    std::string id;
    const DWORD code = ReadMarker(library.root, id);
    if (code != ERROR_SUCCESS) {
        status.health = IsMissing(code) ? LibraryHealth::Missing : LibraryHealth::Offline;
        if (IsMissing(code))
            status.message = L"NAS 上找不到共享库 " + library.root.wstring() +
                L"（文件夹可能被移动或改名）";
        else if (code == ERROR_INVALID_DATA)
            status.message = L"NAS 共享库的标识文件损坏：" + library.root.wstring();
        else
            status.message = L"NAS 共享库不可用：" + DescribeNetworkError(code);
        return status;
    }
    if (id != library.id) {
        status.health = LibraryHealth::WrongLibrary;
        status.message = L"这个位置现在是另一个 RenderMesh 共享库，请在设置里重新选择：" +
            library.root.wstring();
        return status;
    }
    ULARGE_INTEGER available{};
    if (GetDiskFreeSpaceExW(library.root.c_str(), &available, nullptr, nullptr)) {
        status.freeBytes = available.QuadPart;
        if (available.QuadPart < kMinimumFreeBytes) {
            status.health = LibraryHealth::LowSpace;
            status.message = L"NAS 剩余空间不足 1 GB，已暂停渲染；清理空间后会自动继续";
            return status;
        }
    }
    status.health = LibraryHealth::Online;
    return status;
}

bool WriteLibraryNodeRecord(const SharedLibrary& library, const std::string& nodeId,
                            const std::string& nodeName, std::wstring& error) {
    if (!SafeIdentifier(nodeId)) return false;
    const json record = {
        {"node_id", nodeId}, {"name", nodeName}, {"version", kRenderMeshAppVersion},
        {"seen_at", std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch()).count()}};
    const fs::path path = library.root / L"nodes" / Utf8ToWide(nodeId + ".json");
    const fs::path temporary = path.wstring() + L".tmp";
    DWORD code = ERROR_SUCCESS;
    {
        File file = File::Create(temporary);
        if (!file || !file.Write(record.dump(2))) code = GetLastError();
    }
    if (code == ERROR_SUCCESS &&
        !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        code = GetLastError();
    if (code == ERROR_SUCCESS) return true;
    DeleteFileW(temporary.c_str());
    error = DescribeNetworkError(code);
    SetLastError(code);
    return false;
}

std::vector<LibraryNodeRecord> ReadLibraryNodeRecords(const SharedLibrary& library) {
    std::vector<LibraryNodeRecord> records;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(library.root / L"nodes", error)) {
        if (entry.path().extension() != L".json" || records.size() >= 1000) continue;
        std::string text;
        DWORD code = ERROR_SUCCESS;
        if (!ReadSmallFile(entry.path(), text, code)) continue;
        const json value = json::parse(text, nullptr, false);
        if (!value.is_object()) continue;
        try {
            records.push_back({value.value("node_id", ""), value.value("name", ""),
                               value.value("version", ""), value.value("seen_at", int64_t{0})});
        } catch (...) {
        }
    }
    std::sort(records.begin(), records.end(), [](const auto& left, const auto& right) {
        return left.seenAt > right.seenAt;
    });
    return records;
}

bool CheckLibraryFolder(const fs::path& folder, LibraryFolderCheck& result,
                        std::wstring& error) {
    const auto network = ToNetworkPath(folder);
    if (!network) {
        error = L"所选位置在本机硬盘上，其他电脑读不到：" + folder.wstring();
        return false;
    }
    result.path = *network;
    const DWORD attributes = GetFileAttributesW(network->c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        error = L"无法打开 NAS 文件夹 " + network->wstring() + L"：" +
            DescribeNetworkError(attributes == INVALID_FILE_ATTRIBUTES ? GetLastError()
                                                                       : ERROR_PATH_NOT_FOUND);
        return false;
    }
    const DWORD marker = ReadMarker(*network, result.libraryId);
    if (marker != ERROR_SUCCESS && !IsMissing(marker)) {
        error = L"无法读取 NAS 文件夹 " + network->wstring() + L"：" +
            (marker == ERROR_INVALID_DATA ? L"共享库标识损坏或版本更新"
                                          : DescribeNetworkError(marker));
        return false;
    }
    const fs::path probe = *network / Utf8ToWide(".rendermesh-check-" + NewRandomHex(6));
    DWORD code = ERROR_SUCCESS;
    {
        File file = File::Create(probe);
        if (!file || !file.Write("check")) code = GetLastError();
    }
    DeleteFileW(probe.c_str());
    if (code != ERROR_SUCCESS) {
        error = L"NAS 文件夹不能写入 " + network->wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    ULARGE_INTEGER available{};
    if (GetDiskFreeSpaceExW(network->c_str(), &available, nullptr, nullptr))
        result.freeBytes = available.QuadPart;
    return true;
}

// -------------------------------------------------------- company defaults

CompanyDefaults ParseCompanyDefaults(std::string_view text) {
    CompanyDefaults result;
    const std::wstring file = std::wstring(L"公司配置文件 ") + kCompanyFileName;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    if (!text.empty() &&
        (text.find('\0') != std::string_view::npos ||
         !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                              static_cast<int>(text.size()), nullptr, 0))) {
        result.error = file + L" 不是 UTF-8 编码，请用记事本另存为 UTF-8";
        return result;
    }
    auto trim = [](std::string_view value) {
        const size_t first = value.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) return std::string_view{};
        return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
    };
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const size_t equals = line.find('=');
        if (line.empty() || line.front() == '#' || line.front() == ';' ||
            line.front() == '[' || equals == std::string_view::npos ||
            trim(line.substr(0, equals)) != "shared_library")
            continue;
        std::string_view value = trim(line.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        result.library =
            fs::path(Utf8ToWide(std::string(value))).make_preferred().lexically_normal();
    }
    if (result.library.empty()) {
        result.error = file + L" 里没有写 shared_library = 共享库的路径";
    } else if (!result.library.is_absolute()) {
        result.error = file + L" 里的共享库路径不完整：" + result.library.wstring();
        result.library.clear();
    }
    return result;
}

CompanyDefaults ReadCompanyDefaults() {
    const fs::path path = ExecutableDirectory() / kCompanyFileName;
    std::string text;
    DWORD code = ERROR_SUCCESS;
    if (ReadSmallFile(path, text, code)) return ParseCompanyDefaults(text);
    if (IsMissing(code)) return {};
    CompanyDefaults result;
    result.error = L"无法读取公司配置文件 " + path.wstring() + L"：" + LastErrorMessage(code);
    return result;
}

// ---------------------------------------------------------------- manifest

bool FileStamp::Matches(const FileStamp& other) const {
    if (directory || other.directory) return directory == other.directory;
    const uint64_t difference = modified > other.modified ? modified - other.modified
                                                          : other.modified - modified;
    return size == other.size && difference <= kStampToleranceTicks;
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

std::string SerializeLibraryManifest(const LibraryManifest& manifest) {
    json assets = json::array();
    for (const auto& asset : manifest.assets) {
        json row = StampJson(asset.stamp);
        row["ref"] = asset.reference;
        assets.push_back(std::move(row));
    }
    return json{
        {"format", kLibraryFormat}, {"library_id", manifest.libraryId},
        {"job_id", manifest.jobId}, {"owner_node", manifest.ownerNodeId},
        {"owner_name", manifest.ownerName}, {"project", manifest.project},
        {"source", manifest.source}, {"source_stamp", StampJson(manifest.sourceStamp)},
        {"assets", std::move(assets)}, {"known_missing", manifest.knownMissing},
    }.dump(1);
}

bool ParseLibraryManifest(const std::string& text, LibraryManifest& manifest) {
    const json value = json::parse(text, nullptr, false);
    if (!value.is_object()) return false;
    try {
        if (value.value("format", 0) != kLibraryFormat) return false;
        manifest = {};
        manifest.libraryId = value.value("library_id", "");
        manifest.jobId = value.value("job_id", "");
        manifest.ownerNodeId = value.value("owner_node", "");
        manifest.ownerName = value.value("owner_name", "");
        manifest.project = value.value("project", "");
        manifest.source = value.value("source", "");
        manifest.sourceStamp = ParseStamp(value.value("source_stamp", json::object()));
        const json assets = value.value("assets", json::array());
        for (const auto& row : assets)
            manifest.assets.push_back({row.value("ref", ""), ParseStamp(row)});
        manifest.knownMissing = value.value("known_missing", std::vector<std::string>{});
        return SafeIdentifier(manifest.libraryId) && SafeIdentifier(manifest.jobId) &&
            manifest.project.starts_with("library://");
    } catch (...) {
        return false;
    }
}

AssetVerdict LoadLibraryManifest(const SharedLibrary& library, const std::string& jobId,
                                 const std::string& sha256, LibraryManifest& manifest) {
    if (!SafeIdentifier(jobId)) return {AssetState::NoAccess, L"任务 ID 无效"};
    std::string text;
    DWORD code = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (ReadSmallFile(library.JobDir(jobId) / kManifestName, text, code)) break;
        if (!IsNetworkOutage(code)) break;
        Sleep(500);
    }
    if (code != ERROR_SUCCESS) {
        if (code == ERROR_ACCESS_DENIED)
            return {AssetState::NoAccess, L"本机不能读取 NAS 共享库：" + DescribeNetworkError(code)};
        if (IsMissing(code) && ProbeLibrary(library).Online())
            return {AssetState::Changed, L"NAS 共享库里的任务文件已被删除，请重新提交工程"};
        return {AssetState::Unavailable, L"NAS 暂时不可用：" + DescribeNetworkError(code)};
    }
    if (Sha256Prefix(text, 64) != sha256 || !ParseLibraryManifest(text, manifest) ||
        manifest.jobId != jobId || manifest.libraryId != library.id)
        return {AssetState::Changed, L"NAS 共享库里的任务清单被改动过，请重新提交工程"};
    return {};
}

AssetVerdict VerifyLibraryAssets(const SharedLibrary& library,
                                 const LibraryManifest& manifest,
                                 const std::atomic<bool>* cancel) {
    for (const auto& asset : manifest.assets) {
        if (cancel && cancel->load()) return {AssetState::Cancelled, L"素材检查已取消"};
        const fs::path path = ResolveLibraryReference(library, asset.reference);
        if (path.empty())
            return {AssetState::NoAccess,
                    L"本机无法解析素材位置：" + Utf8ToWide(asset.reference)};
        FileStamp current;
        DWORD code = ERROR_SUCCESS;
        bool read = false;
        // A congested link can drop single requests; do not give up at once.
        for (int attempt = 0; attempt < 4 && !read; ++attempt) {
            if (attempt) Sleep(static_cast<DWORD>(400 * attempt));
            if (cancel && cancel->load()) return {AssetState::Cancelled, L"素材检查已取消"};
            read = ReadFileStamp(path, current, code);
            if (!read && !IsNetworkOutage(code) && code != ERROR_SHARING_VIOLATION) break;
        }
        if (read) {
            if (asset.stamp.Matches(current)) continue;
            return {AssetState::Changed,
                    L"素材在提交后被修改，已停止渲染以免前后帧不一致。"
                    L"请放回原文件后重试，或重新提交工程：" + path.wstring()};
        }
        const bool commonLocation = asset.reference.starts_with("library://") ||
            asset.reference.starts_with("share://");
        if (!commonLocation)
            return {AssetState::NoAccess,
                    L"本机打不开素材 " + path.wstring() + L"：" + DescribeNetworkError(code)};
        if (code == ERROR_ACCESS_DENIED)
            return {AssetState::NoAccess,
                    L"本机没有权限读取素材 " + path.wstring() + L"：" +
                        DescribeNetworkError(code)};
        if (IsMissing(code) && ProbeLibrary(library).Online())
            return {AssetState::Changed,
                    L"素材在提交后被删除或移动。请放回原位后重试，或重新提交工程：" +
                        path.wstring()};
        return {AssetState::Unavailable, L"NAS 暂时不可用：" + DescribeNetworkError(code)};
    }
    return {};
}

// ----------------------------------------------------------------- cleanup

bool RemoveTree(const fs::path& path) {
    const std::wstring target = ExtendedPath(path);
    const DWORD attributes = GetFileAttributesW(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return IsMissing(GetLastError());
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (attributes & FILE_ATTRIBUTE_READONLY)
            SetFileAttributesW(target.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
        return DeleteFileW(target.c_str()) || IsMissing(GetLastError());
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
    return (RemoveDirectoryW(target.c_str()) || IsMissing(GetLastError())) && ok;
}

void RemoveStrayLibraryFolders(const SharedLibrary& library, const fs::path& below) {
    std::string id;
    if (!IsMissing(ReadMarker(library.root, id)) || !PathIsInside(library.root, below)) return;
    for (fs::path folder = below; ; folder = folder.parent_path()) {
        // Fails for a folder with content and ends the cleanup there.
        if (!RemoveDirectoryW(folder.c_str()) && !IsMissing(GetLastError())) return;
        if (!PathIsInside(library.root, folder.parent_path())) return;
    }
}

bool MoveFolder(const fs::path& from, const fs::path& to, DWORD& error) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
        error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION &&
            error != ERROR_LOCK_VIOLATION && !IsNetworkOutage(error))
            return false;
        Sleep(250);
    }
    return false;
}

bool RetireLibraryJob(const SharedLibrary& library, const std::string& jobId,
                      const std::string& ownerNodeId, std::wstring& error) {
    if (!SafeIdentifier(jobId) || !SafeIdentifier(ownerNodeId)) {
        error = L"任务 ID 无效";
        return false;
    }
    const fs::path directory = library.JobDir(jobId);
    std::string id, text;
    DWORD code = ReadMarker(library.root, id);
    if (code != ERROR_SUCCESS || id != library.id) {
        error = L"NAS 共享库当前不可用，任务文件还没有清理：" +
            (code == ERROR_SUCCESS ? L"共享库标识不一致" : DescribeNetworkError(code));
        return false;
    }
    if (GetFileAttributesW(directory.c_str()) == INVALID_FILE_ATTRIBUTES &&
        IsMissing(GetLastError()))
        return true;
    LibraryManifest manifest;
    if (!ReadSmallFile(directory / kManifestName, text, code) ||
        !ParseLibraryManifest(text, manifest) || manifest.jobId != jobId ||
        manifest.ownerNodeId != ownerNodeId) {
        error = L"NAS 上的任务文件夹不是本机创建的，已拒绝删除：" + directory.wstring();
        return false;
    }
    const fs::path retired = library.JobsDir() /
        Utf8ToWide(".deleting-" + ownerNodeId + "-" + jobId + "-" + NewRandomHex(4));
    if (!MoveFolder(directory, retired, code)) {
        error = L"NAS 上的任务文件正被占用，请稍后重试：" + DescribeNetworkError(code);
        return false;
    }
    return true;
}

void SweepLibrary(const SharedLibrary& library, const std::string& nodeId,
                  bool includePreflight) {
    if (!SafeIdentifier(nodeId)) return;
    auto sweep = [](const fs::path& folder, const std::wstring& prefix) {
        std::error_code error;
        std::vector<fs::path> targets;
        for (const auto& entry : fs::directory_iterator(folder, error))
            if (entry.path().filename().wstring().starts_with(prefix))
                targets.push_back(entry.path());
        for (const auto& target : targets)
            if (!RemoveTree(target))
                LogWarning("library cleanup will be retried: " + WideToUtf8(target.wstring()));
    };
    sweep(library.JobsDir(), Utf8ToWide(".deleting-" + nodeId + "-"));
    if (includePreflight) sweep(library.PreflightDir(), Utf8ToWide(nodeId + "-"));
}

}  // namespace rm
