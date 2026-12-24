#pragma once

// Operating system services used by the shared RenderMesh sources.
//
// PlatformWindows.cpp and mac/PlatformMac.mm implement the same functions, so
// the farm code (scheduling, transfer, cache, CLI) exists only once. Socket
// differences live in Sockets.hpp; the process, file and hash classes are
// declared in Core.hpp and implemented by each platform.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#endif

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace rm {

namespace fs = std::filesystem;

#ifdef _WIN32
using SystemError = DWORD;
using FileHandle = HANDLE;
inline const FileHandle kInvalidFileHandle = INVALID_HANDLE_VALUE;
inline constexpr char kPlatformName[] = "Windows";
// The LAN updater replaces a single EXE; only Windows nodes take part in it.
inline constexpr bool kSupportsLanUpdate = true;
// Paths such as \\server\share open without a mounted share.
inline constexpr bool kOpensServerPaths = true;
inline SystemError LastSystemError() { return GetLastError(); }
inline void SetLastSystemError(SystemError code) { SetLastError(code); }
#else
using SystemError = int;
using FileHandle = int;
inline constexpr FileHandle kInvalidFileHandle = -1;
inline constexpr char kPlatformName[] = "macOS";
inline constexpr bool kSupportsLanUpdate = false;
inline constexpr bool kOpensServerPaths = false;
inline SystemError LastSystemError() { return errno; }
inline void SetLastSystemError(SystemError code) { errno = code; }
#endif

inline void SleepMilliseconds(int milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

// Cryptographically secure random bytes; throws when the system source fails.
void FillRandomBytes(void* data, size_t size);
// SHA-256 of `value`, or HMAC-SHA256 when `key` is given. Lowercase hex.
std::string HashSha256(const std::string* key, std::string_view value);

std::tm LocalTime(std::time_t value);
bool ProcessIsRunning(uint32_t processId);
uint32_t CurrentProcessId();
// The folder in which the user sees the program: that of the EXE, or on macOS
// the one that contains RenderMesh.app.
fs::path ProgramFolder();
// docs/CLI.md, which every build contains.
std::string EmbeddedManual();
std::string ComputerName();

// ------------------------------------------------------------------- files

struct PathAttributes {
    bool exists = false;
    bool directory = false;
    // Symbolic link, junction or another reparse point; never followed.
    bool link = false;
    // Set when the attributes could not be read for another reason than a
    // missing path.
    SystemError error = 0;

    // Existing entry that is neither missing, unreadable nor a link.
    bool Plain() const { return exists && !link; }
};
PathAttributes QueryPathAttributes(const fs::path& path);

enum class MoveMode {
    Replace,         // replace an existing file
    ReplaceDurable,  // replace and wait until the rename is on disk
    NewDurable,      // fail when the destination exists
    New,             // the same without the wait; also for folders
};
// Renames within one volume. Never copies data to another volume.
bool MovePath(const fs::path& source, const fs::path& destination, MoveMode mode);
// True when the file was removed or did not exist.
bool RemoveFile(const fs::path& path);
std::optional<uint64_t> FreeDiskBytes(const fs::path& directory);
// Copies to a new file. `progress` receives (file size, bytes copied) and
// returns false to cancel.
bool CopyToNewFile(const fs::path& source, const fs::path& destination,
                   const std::function<bool(uint64_t, uint64_t)>& progress);
bool AppendFileText(const fs::path& path, std::string_view text);
// Sharing and locking conflicts that usually disappear within seconds.
bool IsTransientFileContention(SystemError error);
// Limits a folder that RenderMesh created to the current user. On Windows the
// folder inherits the access list of the user profile.
void ProtectPrivateDirectory(const fs::path& directory);

// Case-insensitive comparison key for a path or path component, matching the
// default behaviour of the platform's file system.
std::wstring FoldPathCase(std::wstring value);
bool SamePathName(const fs::path& left, const fs::path& right);
// Relative file name in the form that goes to other computers. macOS stores
// some names decomposed; every platform receives the composed form (NFC).
std::wstring PortablePathText(std::wstring value);
// Files that the desktop shell creates on its own (.DS_Store, AppleDouble).
bool IsShellMetadataFile(const fs::path& path);

// ---------------------------------------------------------- shared folders
//
// The company NAS mode works on files of a server. The "network form" of a path
// is the one that this computer opens: \\server\share\folder on Windows, the
// mounted folder (/Volumes/share/folder) on macOS.

// Meanings that every system reports with its own number.
inline constexpr SystemError kNoSystemError = 0;
extern const SystemError kErrorNotFound;
extern const SystemError kErrorInvalidData;
extern const SystemError kErrorFileTooLarge;
extern const SystemError kErrorReadFault;
extern const SystemError kErrorNotConnected;
bool IsMissingError(SystemError code);
bool IsAccessDeniedError(SystemError code);
bool IsOtherVolumeError(SystemError code);
// The server or the connection failed, as opposed to a missing file or a
// permission problem. Such errors are worth a retry.
bool IsNetworkOutage(SystemError code);
// Chinese explanation of a file error on a network path.
std::wstring DescribeNetworkError(SystemError code);
// Example of a folder that can be selected, for error messages.
inline constexpr wchar_t kNetworkFolderHint[] =
#ifdef _WIN32
    L"请选择 NAS 上的文件夹，例如 Z:\\RenderMesh 或 \\\\服务器\\共享\\RenderMesh。";
#else
    L"请先在访达中选择“前往 → 连接服务器”打开 NAS 共享，再选择它里面的文件夹，"
    L"例如 /Volumes/共享/RenderMesh。";
#endif
// Error of the last file operation on `path`. macOS reports a share that is not
// mounted as a missing file; here it is an outage.
SystemError LastNetworkError(const fs::path& path);

// Network form of a path that other computers can also reach. Returns nothing
// for a path on a disk of this computer. Windows: a UNC path stays as it is and a
// mapped drive letter becomes \\server\share\... . macOS: also accepts
// \\server\share\... and smb://server/share/... of a mounted share.
std::optional<fs::path> ToNetworkPath(const fs::path& path);
// The path is on a file server, not on a disk of this computer.
bool IsOnFileServer(const fs::path& path);
// macOS: text such as \\server\share\folder or smb://server/share/folder that
// names a server. It becomes a path only while the share is mounted. Windows
// opens such paths itself, so the answer there is always false.
bool IsServerAddress(const fs::path& path);
// fs::absolute() that leaves a server address as it is.
fs::path AbsolutePath(const fs::path& path);
// Root of the share: \\server\share, or the folder where macOS mounted it.
fs::path NetworkShareRoot(const fs::path& path);
// macOS can mount a folder of a share instead of the whole share. "folder/" in
// that case, otherwise empty.
std::string NetworkSharePrefix(const fs::path& path);
// "server/share/folder", the same on every computer. Empty when unknown, on
// macOS also while the share is not mounted.
std::string NetworkServerPath(const fs::path& path);
// The reverse. Empty when this computer cannot reach the server path.
fs::path FromNetworkServerPath(const std::string& serverPath);
// Drive letters of this computer that point to a network share, for example
// {"Z:", "\\server\share"}. Empty on macOS.
std::map<std::string, std::string> MappedNetworkDrives();

struct MountedShare {
    std::string server;
    std::string share;   // "share" or "share/folder"
    std::string folder;  // where it is mounted
};
// Shares that macOS mounted. Empty on Windows, which opens server paths itself.
std::vector<MountedShare> MountedNetworkShares();
// Mounts the share of "server/share/folder" again with the login that the user
// saved in the keychain; never asks for a password. Can take a long time.
// Windows connects on its own, so this does nothing there.
bool ReconnectNetworkShare(const std::string& serverPath);

struct FileStamp {
    uint64_t size = 0;
    uint64_t modified = 0;  // 100 ns since 1601 (FILETIME) of the server
    bool directory = false;

    // File servers can round the time by up to two seconds.
    bool Matches(const FileStamp& other) const;
};
// Asks the server for the current values.
bool ReadFileStamp(const fs::path& path, FileStamp& stamp, SystemError& error);
// Creates one folder level. True when the folder exists afterwards.
bool MakeFolder(const fs::path& path, SystemError& error);
// macOS keeps extended attributes in a second file "._name" when the server
// cannot store them. Removes that file, so that image sequences and the library
// contain only what RenderMesh wrote. Does nothing for local files and Windows.
void RemoveCompanionFile(const fs::path& path);
// The same for all files in a folder that RenderMesh created.
void RemoveCompanionFiles(const fs::path& folder);
// Fails for a folder with content. True when it did not exist.
bool RemoveEmptyFolder(const fs::path& path);
// Deletes a folder without following links or junctions.
bool RemoveTree(const fs::path& path);

// Thread that can hang in a file operation while the system waits for a server.
// Join() cancels such an operation, so the application still closes quickly.
class NetworkThread {
public:
    NetworkThread();
    ~NetworkThread();
    void Start(std::function<void()> function);
    void Join();

private:
    struct State;
    std::unique_ptr<State> state_;
};

#ifdef RM_DEV_TOOLS
// The self-test has no NAS: treat folders on a local disk as network folders.
void AllowLocalLibraryForSelfTest(bool allow);
#endif

// ----------------------------------------------------------------- network

struct NetworkAddress {
    std::string address;
    unsigned long prefixLength = 32;
};
// IPv4 addresses of active, non-loopback interfaces.
std::vector<NetworkAddress> LocalNetworkAddresses();

// --------------------------------------------------------------- rendering

// Suffix of the CPU model that a macOS node reports. The model is display text,
// so every version of RenderMesh shows it and the protocol stays the same.
inline constexpr char kMacHardwareSuffix[] = " (macOS)";

// Default Blender locations, best candidate first.
std::vector<fs::path> InstalledBlenderCandidates();
// Turns a user selection (folder, launcher or .app bundle) into the Blender
// executable; empty when the selection is not Blender.
fs::path ResolveBlenderExecutable(const fs::path& selection);
inline constexpr wchar_t kBlenderSelectionName[] =
#ifdef _WIN32
    L"blender.exe";
#else
    L"Blender.app";
#endif

// Limit for the first launch of a Blender installation. macOS verifies the
// whole application bundle before it runs for the first time.
inline constexpr std::chrono::seconds kBlenderFirstLaunchTimeout{
#ifdef _WIN32
    15
#else
    120
#endif
};

// Lock shared with the batch render script. The script holds it from the start
// of a frame until its end, so a package can only be aborted between frames.
class FramePhaseLock {
public:
    virtual ~FramePhaseLock() = default;
    static std::unique_ptr<FramePhaseLock> Create(const fs::path& directory,
                                                  std::wstring& error);
    // Argument for the batch script: a mutex name or a lock file path.
    virtual std::wstring Name() const = 0;
    virtual bool TryLock() = 0;
    virtual void Unlock() = 0;
};

// Keeps the computer awake; the display may still turn off. A computer that
// only waits for work must not drain its battery, hence OnAcPower.
enum class SleepPrevention { Off, OnAcPower, Always };
void SetSleepPrevention(SleepPrevention mode);

}  // namespace rm
