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

bool SafeIdentifier(const std::string& value) {
    return !value.empty() && value.size() <= 128 &&
        std::all_of(value.begin(), value.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '-' || ch == '_';
        });
}

bool SameComponent(const fs::path& left, const fs::path& right) {
    return SamePathName(left, right);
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

bool ReadSmallFile(const fs::path& path, std::string& contents, SystemError& error) {
    contents.clear();
    File file = File::OpenRead(path);
    if (!file) {
        error = LastNetworkError(path);
        return false;
    }
    const uint64_t size = file.Size();
    if (size > (256ull << 20)) {
        error = kErrorFileTooLarge;
        return false;
    }
    contents.resize(static_cast<size_t>(size));
    if (size && !file.ReadExact(contents.data(), contents.size())) {
        error = LastNetworkError(path);
        if (error == kNoSystemError) error = kErrorReadFault;
        return false;
    }
    error = kNoSystemError;
    return true;
}

// Reads the identity. Returns the system error; kErrorInvalidData means that
// the file exists but does not describe a library this version understands.
SystemError ReadMarker(const fs::path& root, std::string& id) {
    std::string text;
    SystemError error = kNoSystemError;
    if (!ReadSmallFile(root / kMarkerName, text, error))
        // macOS: the library is not missing, its share is not mounted.
        return IsMissingError(error) && !ToNetworkPath(root) ? kErrorNotConnected : error;
    const json marker = json::parse(text, nullptr, false);
    if (!marker.is_object()) return kErrorInvalidData;
    try {
        id = marker.value("library_id", "");
        return SafeIdentifier(id) && marker.value("format", 0) == kLibraryFormat
            ? kNoSystemError : kErrorInvalidData;
    } catch (...) {
        return kErrorInvalidData;
    }
}

// Network form of a folder that the user selected. macOS connects the share
// first when the login is in the keychain.
std::optional<fs::path> ReachNetworkFolder(const fs::path& folder, std::wstring& error) {
    auto network = ToNetworkPath(folder);
    if (!network && IsServerAddress(folder)) {
        const std::string server = NetworkServerPath(folder);
        if (ReconnectNetworkShare(server)) network = ToNetworkPath(folder);
        if (!network)
            error = L"还没有连接这个 NAS 共享：smb://" + Utf8ToWide(server);
    } else if (!network) {
        error = L"所选位置在本机硬盘上，其他电脑读不到：" + folder.wstring();
    }
    return network;
}

// Why the folder cannot be opened; kNoSystemError when it can.
SystemError FolderProblem(const fs::path& path) {
    const PathAttributes attributes = QueryPathAttributes(path);
    if (attributes.exists) return attributes.directory ? kNoSystemError : kErrorNotFound;
    return LastNetworkError(path);
}

bool FolderIsEmpty(const fs::path& path) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(path, error)) {
        const std::wstring name = entry.path().filename().wstring();
        // Folders that file servers and Windows create on their own.
        if (name.starts_with(L"#") || name.starts_with(L"@") || name.starts_with(L".") ||
            SamePathName(name, L"Thumbs.db") || SamePathName(name, L"desktop.ini"))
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

// ------------------------------------------------------------------- paths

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
    library.sharePrefix = NetworkSharePrefix(library.root);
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
    auto network = ToNetworkPath(path);
    // The share can be away. Its files keep their references.
    if (!network && (PathIsInside(library.root, Normal(path)) ||
                     PathIsInside(library.shareRoot, Normal(path))))
        network = Normal(path);
    if (!network) return "path://" + WideToUtf8(Normal(path).generic_wstring());
    auto below = [&](const std::string& prefix, const fs::path& root) -> std::string {
        const std::string relative = WideToUtf8(
            PortablePathText(RelativeTo(root, *network).generic_wstring()));
        return IsSafeRelativePath(relative) ? prefix + relative : std::string{};
    };
    if (PathIsInside(library.root, *network)) return below("library://", library.root);
    if (PathIsInside(library.shareRoot, *network))
        return below("share://" + library.sharePrefix, library.shareRoot);
    const std::string server = NetworkServerPath(*network);
    return IsSafeRelativePath(server) ? "net://" + server
                                      : "path://" + WideToUtf8(network->generic_wstring());
}

fs::path ResolveLibraryReference(const SharedLibrary& library, std::string_view reference) {
    auto below = [&](std::string_view relative, const fs::path& root) -> fs::path {
        if (!IsSafeRelativePath(relative) || root.empty()) return {};
        return Normal(root / fs::path(Utf8ToWide(std::string(relative))));
    };
    constexpr std::string_view own = "library://", share = "share://";
    if (reference.starts_with(own)) return below(reference.substr(own.size()), library.root);
    if (reference.starts_with(share)) {
        const std::string_view relative = reference.substr(share.size());
        // Only a folder of the share is mounted here, and the file is outside.
        if (!relative.starts_with(library.sharePrefix)) return {};
        return below(relative.substr(library.sharePrefix.size()), library.shareRoot);
    }
    constexpr std::string_view net = "net://";
    if (reference.starts_with(net)) {
        const std::string_view rest = reference.substr(net.size());
        if (!IsSafeRelativePath(rest) || rest.find('/') == std::string_view::npos) return {};
        return FromNetworkServerPath(std::string(rest));
    }
    constexpr std::string_view fixed = "path://";
    if (reference.starts_with(fixed)) {
        const fs::path path = Utf8ToWide(std::string(reference.substr(fixed.size())));
        return path.is_absolute() ? Normal(path) : fs::path{};
    }
    return {};
}

// ----------------------------------------------------------------- library

bool OpenOrCreateLibrary(const fs::path& folder, const std::string& createdBy,
                         SharedLibrary& library, std::wstring& error) {
    const auto network = ReachNetworkFolder(folder, error);
    if (!network) {
        error += std::wstring(L"\n") + kNetworkFolderHint;
        return false;
    }
    fs::path root = *network;
    if (const SystemError code = FolderProblem(root)) {
        error = L"无法打开 NAS 文件夹 " + root.wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    std::string id;
    SystemError code = ReadMarker(root, id);
    if (IsMissingError(code) && (root == NetworkShareRoot(root) || !FolderIsEmpty(root))) {
        // Do not spread library folders between the studio's own files.
        root /= L"RenderMesh";
        SystemError created = kNoSystemError;
        if (!MakeFolder(root, created)) {
            error = L"无法在 NAS 上新建文件夹 " + root.wstring() + L"：" +
                DescribeNetworkError(created);
            return false;
        }
        code = ReadMarker(root, id);
        if (IsMissingError(code) && !FolderIsEmpty(root)) {
            error = L"NAS 上已有一个别的文件夹叫 " + root.wstring() +
                L"。请另选或新建一个空文件夹作为共享库。";
            return false;
        }
    }
    if (IsMissingError(code)) {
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
                code = LastNetworkError(temporary);
                file.Close();
                RemoveFile(temporary);
                error = L"无法在 NAS 文件夹里写入文件 " + root.wstring() + L"：" +
                    DescribeNetworkError(code);
                return false;
            }
        }
        // Without REPLACE_EXISTING the first of two simultaneous computers
        // wins and the other one joins its library.
        if (!MovePath(temporary, root / kMarkerName, MoveMode::NewDurable))
            RemoveFile(temporary);
        code = ReadMarker(root, id);
    }
    if (code != kNoSystemError) {
        error = code == kErrorInvalidData
            ? L"这个文件夹的 RenderMesh 共享库标识损坏，或由更新的版本创建：" + root.wstring()
            : L"无法读取 NAS 共享库 " + root.wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    library = LibraryAt(root, id);
    for (const wchar_t* name : {L"jobs", L"outputs", L"nodes", L"preflight"}) {
        SystemError created = kNoSystemError;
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
    const SystemError code = ReadMarker(library.root, id);
    return IsMissingError(code) || (code == kNoSystemError && id != library.id);
}

LibraryStatus ProbeLibrary(const SharedLibrary& library) {
    LibraryStatus status;
    std::string id;
    const SystemError code = ReadMarker(library.root, id);
    if (code != kNoSystemError) {
        status.health = IsMissingError(code) ? LibraryHealth::Missing : LibraryHealth::Offline;
        if (IsMissingError(code))
            status.message = L"NAS 上找不到共享库 " + library.root.wstring() +
                L"（文件夹可能被移动或改名）";
        else if (code == kErrorInvalidData)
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
    if (const auto available = FreeDiskBytes(library.root)) {
        status.freeBytes = *available;
        if (*available < kMinimumFreeBytes) {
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
    SystemError code = kNoSystemError;
    {
        File file = File::Create(temporary);
        if (!file || !file.Write(record.dump(2))) code = LastNetworkError(temporary);
    }
    if (code == kNoSystemError && !MovePath(temporary, path, MoveMode::Replace))
        code = LastNetworkError(path);
    if (code == kNoSystemError) return true;
    RemoveFile(temporary);
    error = DescribeNetworkError(code);
    SetLastSystemError(code);
    return false;
}

std::vector<LibraryNodeRecord> ReadLibraryNodeRecords(const SharedLibrary& library) {
    std::vector<LibraryNodeRecord> records;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(library.root / L"nodes", error)) {
        if (entry.path().extension() != L".json" || records.size() >= 1000) continue;
        std::string text;
        SystemError code = kNoSystemError;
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
    const auto network = ReachNetworkFolder(folder, error);
    if (!network) return false;
    result.path = *network;
    if (const SystemError code = FolderProblem(*network)) {
        error = L"无法打开 NAS 文件夹 " + network->wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    const SystemError marker = ReadMarker(*network, result.libraryId);
    if (marker != kNoSystemError && !IsMissingError(marker)) {
        error = L"无法读取 NAS 文件夹 " + network->wstring() + L"：" +
            (marker == kErrorInvalidData ? L"共享库标识损坏或版本更新"
                                          : DescribeNetworkError(marker));
        return false;
    }
    const fs::path probe = *network / Utf8ToWide(".rendermesh-check-" + NewRandomHex(6));
    SystemError code = kNoSystemError;
    {
        File file = File::Create(probe);
        if (!file || !file.Write("check")) code = LastNetworkError(probe);
    }
    RemoveFile(probe);
    if (code != kNoSystemError) {
        error = L"NAS 文件夹不能写入 " + network->wstring() + L"：" + DescribeNetworkError(code);
        return false;
    }
    result.freeBytes = FreeDiskBytes(*network).value_or(0);
    return true;
}

// -------------------------------------------------------- company defaults

CompanyDefaults ParseCompanyDefaults(std::string_view text) {
    CompanyDefaults result;
    const std::wstring file = std::wstring(L"公司配置文件 ") + kCompanyFileName;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    if (!text.empty() &&
        (text.find('\0') != std::string_view::npos ||
         Utf8ToWide(std::string(text)).empty())) {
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
        result.library = Utf8ToWide(std::string(value));
        if (!IsServerAddress(result.library))
            result.library = result.library.make_preferred().lexically_normal();
    }
    if (result.library.empty()) {
        result.error = file + L" 里没有写 shared_library = 共享库的路径";
    } else if (!result.library.is_absolute() && !IsServerAddress(result.library)) {
        result.error = file + L" 里的共享库路径不完整：" + result.library.wstring();
        result.library.clear();
    }
    return result;
}

CompanyDefaults ReadCompanyDefaults() {
    const fs::path path = ProgramFolder() / kCompanyFileName;
    std::string text;
    SystemError code = kNoSystemError;
    if (ReadSmallFile(path, text, code)) return ParseCompanyDefaults(text);
    if (IsMissingError(code)) return {};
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
    SystemError code = kNoSystemError;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (ReadSmallFile(library.JobDir(jobId) / kManifestName, text, code)) break;
        if (!IsNetworkOutage(code)) break;
        SleepMilliseconds(500);
    }
    if (code != kNoSystemError) {
        if (IsAccessDeniedError(code))
            return {AssetState::NoAccess, L"本机不能读取 NAS 共享库：" + DescribeNetworkError(code)};
        if (IsMissingError(code) && ProbeLibrary(library).Online())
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
        SystemError code = kNoSystemError;
        bool read = false;
        // A congested link can drop single requests; do not give up at once.
        for (int attempt = 0; attempt < 4 && !read; ++attempt) {
            if (attempt) SleepMilliseconds(400 * attempt);
            if (cancel && cancel->load()) return {AssetState::Cancelled, L"素材检查已取消"};
            read = ReadFileStamp(path, current, code);
            if (!read && !IsNetworkOutage(code) &&
                (IsAccessDeniedError(code) || !IsTransientFileContention(code)))
                break;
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
        if (IsAccessDeniedError(code))
            return {AssetState::NoAccess,
                    L"本机没有权限读取素材 " + path.wstring() + L"：" +
                        DescribeNetworkError(code)};
        if (IsMissingError(code) && ProbeLibrary(library).Online())
            return {AssetState::Changed,
                    L"素材在提交后被删除或移动。请放回原位后重试，或重新提交工程：" +
                        path.wstring()};
        return {AssetState::Unavailable, L"NAS 暂时不可用：" + DescribeNetworkError(code)};
    }
    return {};
}

// ----------------------------------------------------------------- cleanup

void RemoveStrayLibraryFolders(const SharedLibrary& library, const fs::path& below) {
    std::string id;
    const SystemError code = ReadMarker(library.root, id);
    // Without the share, macOS shows the local folder that it was mounted on.
    const bool local = !kOpensServerPaths && code == kErrorNotConnected;
    if ((!IsMissingError(code) && !local) || !PathIsInside(library.root, below)) return;
    for (fs::path folder = below; ; folder = folder.parent_path()) {
        // Fails for a folder with content and ends the cleanup there.
        if (!RemoveEmptyFolder(folder)) return;
        if (!PathIsInside(library.root, folder.parent_path())) return;
    }
}

bool MoveFolder(const fs::path& from, const fs::path& to, SystemError& error) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MovePath(from, to, MoveMode::New)) return true;
        error = LastNetworkError(from);
        if (!IsTransientFileContention(error) && !IsNetworkOutage(error)) return false;
        SleepMilliseconds(250);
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
    SystemError code = ReadMarker(library.root, id);
    if (code != kNoSystemError || id != library.id) {
        error = L"NAS 共享库当前不可用，任务文件还没有清理：" +
            (code == kNoSystemError ? L"共享库标识不一致" : DescribeNetworkError(code));
        return false;
    }
    if (const PathAttributes attributes = QueryPathAttributes(directory);
        !attributes.exists && !attributes.error)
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
