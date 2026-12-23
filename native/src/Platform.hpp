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
inline SystemError LastSystemError() { return GetLastError(); }
inline void SetLastSystemError(SystemError code) { SetLastError(code); }
#else
using SystemError = int;
using FileHandle = int;
inline constexpr FileHandle kInvalidFileHandle = -1;
inline constexpr char kPlatformName[] = "macOS";
inline constexpr bool kSupportsLanUpdate = false;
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
