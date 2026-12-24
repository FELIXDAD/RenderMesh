#include "LocalFiles.hpp"

namespace rm {

std::wstring PrepareLocalFilesFolder(const NodeApp& app, fs::path& destination) {
    std::error_code error;
    bool occupied = false;
    for (const auto& entry : fs::directory_iterator(destination, error))
        occupied = occupied || !IsShellMetadataFile(entry.path());
    if (!fs::equivalent(destination, app.ProjectStorageDir(), error) && occupied)
        destination /= "RenderMesh-local";
    std::wstring problem;
    app.CheckStorageDestination(destination, problem);
    return problem;
}

void WriteStorageMoveState(const NodeApp& app, const char* state, int percent,
                           const std::wstring& message) {
    std::wstring ignored;
    WriteFileAtomic(app.DataDir() / "storage-move.json",
                    json{{"state", state}, {"percent", percent},
                         {"message", WideToUtf8(message)},
                         {"process", CurrentProcessId()}}.dump(), ignored);
}

bool MoveLocalFiles(NodeApp& app, const fs::path& destination, std::atomic<bool>* cancel,
                    const std::function<void(int)>& progress, std::wstring& message) {
    // A computer that renders for hours would never be free by itself.
    const bool waits = app.AssignedCount() > 0;
    if (progress) progress(waits ? -1 : 0);
    WriteStorageMoveState(app, "running", 0, waits ? L"等本机渲染完手上的帧" : L"");
    if (!app.HoldWork(cancel)) {
        message = L"已取消，位置保持不变";
        WriteStorageMoveState(app, "failed", 0, message);
        return false;
    }
    app.Stop();
    int written = -1;
    bool ok = app.MigrateProjectStorage(
        destination,
        [&](int percent) {
            percent = std::clamp(percent, 0, 100);
            if (percent == written) return;
            written = percent;
            if (progress) progress(percent);
            WriteStorageMoveState(app, "running", percent, {});
        },
        cancel, message);
    app.ReleaseWork();
    std::wstring startError;
    if (!app.Start(startError)) {
        ok = false;
        message += (message.empty() ? L"" : L"\n\n") + (L"节点服务重新启动失败：" + startError);
    }
    WriteStorageMoveState(app, ok ? "done" : "failed", ok ? 100 : 0, message);
    return ok;
}

}  // namespace rm
