#pragma once

// Shared NAS library ("company NAS mode").
//
// Every computer of a studio opens the same folder on a file server:
//
//   <library>/rendermesh-library.json     identity of the library
//   <library>/jobs/<job-id>/              one job; written by its submitter
//       project.json                      manifest: project and asset stamps
//       job.json                          copy of the job record (submitter)
//       <project>.blend, assets/, tex/    files that were not on the NAS yet
//       work/<package-id>/                frames that are not published yet
//   <library>/outputs/<name>-<id>/        finished images (default location)
//   <library>/nodes/<node-id>.json        last contact of each computer
//   <library>/preflight/<node-id>-<n>/    project that is being submitted
//
// There is no database file with several writers: SMB locks are not reliable
// enough for that. Each file has one writer and is replaced atomically.
//
// Computers may see the NAS through different drive letters or server names,
// so everything stored for other computers is a reference with forward
// slashes instead of a local path:
//
//   library://jobs/ab12/shot.blend        below the library folder
//   share://Projects/shot/tex/wood.png    below the share that holds it
//   net://server/share/path               on another server or share
//   path://Z:/x.png                       fixed path that cannot be translated

#include "Core.hpp"

namespace rm {

inline constexpr int kLibraryFormat = 1;
// Version of the shared-library worker API that peers advertise.
inline constexpr int kLibraryProtocol = 1;

// A library as this computer reaches it.
struct SharedLibrary {
    std::string id;
    fs::path root;
    fs::path shareRoot;

    explicit operator bool() const { return !id.empty() && !root.empty(); }
    fs::path JobsDir() const { return root / L"jobs"; }
    fs::path JobDir(const std::string& jobId) const { return JobsDir() / Utf8ToWide(jobId); }
    fs::path OutputsDir() const { return root / L"outputs"; }
    fs::path PreflightDir() const { return root / L"preflight"; }
};

enum class LibraryHealth {
    Disabled,      // local mode
    Checking,      // no answer yet
    Online,
    Offline,       // server or share is not reachable
    Missing,       // the NAS answers, but the library folder is not there
    WrongLibrary,  // the folder now contains a different library
    ReadOnly,      // no permission to write
    LowSpace,
};

struct LibraryStatus {
    LibraryHealth health = LibraryHealth::Disabled;
    std::wstring message;
    uint64_t freeBytes = 0;

    bool Online() const { return health == LibraryHealth::Online; }
    bool operator==(const LibraryStatus& other) const {
        return health == other.health && message == other.message;
    }
};

// ------------------------------------------------------------------- paths

// Network form of a path that other computers can also reach: a UNC path stays
// as it is and a mapped drive letter becomes \\server\share\... . Returns
// nothing for a path on a disk of this computer.
std::optional<fs::path> ToNetworkPath(const fs::path& path);
// Drive letters of this computer that point to a network share, for example
// {"Z:", "\\server\share"}.
std::map<std::string, std::string> MappedNetworkDrives();
// \\server\share of a network path.
fs::path NetworkShareRoot(const fs::path& path);
bool PathIsInside(const fs::path& root, const fs::path& candidate);
// Builds the library description without touching the network.
SharedLibrary LibraryAt(const fs::path& networkRoot, std::string id);

std::string MakeLibraryReference(const SharedLibrary& library, const fs::path& path);
// Empty when the reference is not valid or escapes its root.
fs::path ResolveLibraryReference(const SharedLibrary& library, std::string_view reference);
// True for a relative path with forward slashes and without "..", drive or
// stream parts.
bool IsSafeRelativePath(std::string_view path);

// Chinese explanation of a Windows file error on a network path.
std::wstring DescribeNetworkError(DWORD code);
// The server or the connection failed, as opposed to a missing file or a
// permission problem. Such errors are worth a retry.
bool IsNetworkOutage(DWORD code);

// ----------------------------------------------------------------- library

// Opens the library in `folder`, or creates one. A folder that already has
// other content is never mixed with library folders: the library then lives in
// its subfolder "RenderMesh".
bool OpenOrCreateLibrary(const fs::path& folder, const std::string& createdBy,
                         SharedLibrary& library, std::wstring& error);
// Reads the identity file and the free space. Can block while SMB waits for a
// server that does not answer; call it from a background thread.
LibraryStatus ProbeLibrary(const SharedLibrary& library);
// Somebody moved or renamed the library, or put another one in its place. False
// when the NAS does not answer: then nobody knows.
bool LibraryMoved(const SharedLibrary& library);
// Writes nodes/<node-id>.json; doubles as the write permission test.
bool WriteLibraryNodeRecord(const SharedLibrary& library, const std::string& nodeId,
                            const std::string& nodeName, std::wstring& error);

struct LibraryNodeRecord {
    std::string nodeId;
    std::string name;
    std::string version;
    int64_t seenAt = 0;
};
// Computers that used the library, the last contact first.
std::vector<LibraryNodeRecord> ReadLibraryNodeRecords(const SharedLibrary& library);

struct LibraryFolderCheck {
    fs::path path;          // network form
    std::string libraryId;  // empty when the folder is not a library yet
    uint64_t freeBytes = 0;
};
// Tests whether a folder could be a library: on the network, readable and
// writable. Leaves nothing behind.
bool CheckLibraryFolder(const fs::path& folder, LibraryFolderCheck& result,
                        std::wstring& error);

// -------------------------------------------------------- company defaults

inline constexpr wchar_t kCompanyFileName[] = L"RenderMesh.company.ini";

// A studio can put this file next to the program:
//   shared_library = \\server\share\folder
// A new computer then connects to this library without a question. The file
// never changes a computer that already has a storage mode.
struct CompanyDefaults {
    fs::path library;
    std::wstring error;  // the file exists, but it cannot be used

    bool Present() const { return !library.empty() || !error.empty(); }
};
CompanyDefaults ParseCompanyDefaults(std::string_view text);
CompanyDefaults ReadCompanyDefaults();

// ---------------------------------------------------------------- manifest

struct FileStamp {
    uint64_t size = 0;
    uint64_t modified = 0;  // FILETIME of the server
    bool directory = false;

    // File servers can round the time by up to two seconds.
    bool Matches(const FileStamp& other) const;
};
bool ReadFileStamp(const fs::path& path, FileStamp& stamp, DWORD& error);

struct LibraryAsset {
    std::string reference;
    FileStamp stamp;
};

// Immutable description of a submitted project. Workers receive its SHA-256
// from the submitter, so a changed manifest is rejected.
struct LibraryManifest {
    std::string libraryId;
    std::string jobId;
    std::string ownerNodeId;
    std::string ownerName;
    std::string project;  // reference of the .blend that is rendered
    std::string source;   // reference of the original project, may be empty
    FileStamp sourceStamp;
    std::vector<LibraryAsset> assets;
    std::vector<std::string> knownMissing;  // file names accepted by the user
};
std::string SerializeLibraryManifest(const LibraryManifest& manifest);
bool ParseLibraryManifest(const std::string& text, LibraryManifest& manifest);

enum class AssetState {
    Ok,
    Changed,      // a file has different content, or it was removed
    NoAccess,     // this computer cannot reach a file that others can
    Unavailable,  // the NAS does not answer; try again later
    Cancelled,
};
struct AssetVerdict {
    AssetState state = AssetState::Ok;
    std::wstring message;
};
// Loads jobs/<job-id>/project.json and checks its SHA-256.
AssetVerdict LoadLibraryManifest(const SharedLibrary& library, const std::string& jobId,
                                 const std::string& sha256, LibraryManifest& manifest);
// Compares every asset with the stamp taken when the job was submitted.
AssetVerdict VerifyLibraryAssets(const SharedLibrary& library,
                                 const LibraryManifest& manifest,
                                 const std::atomic<bool>* cancel = nullptr);

// ----------------------------------------------------------------- cleanup

// Deletes a folder without following links or junctions.
bool RemoveTree(const fs::path& path);
// Takes a job of `ownerNodeId` out of the library. The folder is renamed first
// and deleted by SweepLibrary. Refuses a job of another computer. Finished
// images are in the output folder and are never touched.
bool RetireLibraryJob(const SharedLibrary& library, const std::string& jobId,
                      const std::string& ownerNodeId, std::wstring& error);
// Deletes folders that this computer retired; with `includePreflight` also
// submissions that it left unfinished.
void SweepLibrary(const SharedLibrary& library, const std::string& nodeId,
                  bool includePreflight);

// Blender creates missing folders when it saves an image. When somebody moves
// the library during a render, that would leave an empty copy of its folders in
// the old place and keep the library from moving back. Removes such folders;
// anything that is not empty stays.
void RemoveStrayLibraryFolders(const SharedLibrary& library, const fs::path& below);

// Moves a folder; waits for virus scanners that still hold a new file.
bool MoveFolder(const fs::path& from, const fs::path& to, DWORD& error);

#ifdef RM_DEV_TOOLS
// The self-test has no NAS: treat folders on a local disk as network folders.
void AllowLocalLibraryForSelfTest(bool allow);
// Milliseconds that the mock renderer needs for one frame.
inline std::atomic<int> gMockFrameTime{150};
bool RunLibrarySelfTest(const fs::path& root, std::wstring& report);
#endif  // RM_DEV_TOOLS

}  // namespace rm
