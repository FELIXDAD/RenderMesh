// Converts NodeApp state into the Objective-C snapshots of Bridge.h.

#import "Bridge.h"

#include "BlenderInstallerMac.hpp"
#include "Instance.hpp"
#include "LocalFiles.hpp"

#include "../src/Library.hpp"
#include "../src/Render.hpp"
#include "../src/UiModel.hpp"

#include <set>

NSString* const RMLocalComputerIdentifier = @"local";

namespace {

using namespace rm;
using SystemTime = std::chrono::system_clock::time_point;

NSString* Text(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size()
                                  encoding:NSUTF8StringEncoding] ?: @"";
}
NSString* Text(const std::wstring& value) { return Text(WideToUtf8(value)); }
std::string Narrow(NSString* value) { return value.UTF8String ?: ""; }

NSDate* Date(SystemTime value) {
    const auto elapsed = value.time_since_epoch();
    if (elapsed == SystemTime::duration::zero()) return nil;
    return [NSDate dateWithTimeIntervalSince1970:
        std::chrono::duration<double>(elapsed).count()];
}

NSURL* FileUrl(const fs::path& path) {
    return path.empty() ? nil : [NSURL fileURLWithPath:Text(path.string())];
}

fs::path Path(NSURL* url) { return url.fileSystemRepresentation; }

std::string Join(const std::vector<std::string>& values, const char* separator) {
    std::string result;
    for (const auto& value : values) {
        if (!result.empty()) result += separator;
        result += value;
    }
    return result;
}

// 1–5, 8, 10–12
std::wstring FrameRanges(const std::vector<int>& frames) {
    std::wstring result;
    for (size_t index = 0; index < frames.size(); ++index) {
        const int first = frames[index];
        while (index + 1 < frames.size() && frames[index + 1] == frames[index] + 1) ++index;
        if (!result.empty()) result += L", ";
        result += std::to_wstring(first);
        if (frames[index] != first) result += L"–" + std::to_wstring(frames[index]);
    }
    return result;
}

bool IsMacHardware(const std::string& cpuModel) { return cpuModel.ends_with(kMacHardwareSuffix); }

std::string ProcessorName(const std::string& cpuModel) {
    return IsMacHardware(cpuModel)
        ? cpuModel.substr(0, cpuModel.size() - std::strlen(kMacHardwareSuffix)) : cpuModel;
}

std::wstring ActivityText(const WorkerActivity& activity, int assigned) {
    if (!activity.Active()) return assigned > 0 ? L"排队中" : L"—";
    return ui::FormatWorkerActivity({Utf8ToWide(activity.jobName), activity.frames,
                                     activity.completedFrames, activity.rendering});
}

RMTone StageTone(JobStage stage) {
    switch (stage) {
        case JobStage::Rendering: case JobStage::Testing: case JobStage::Uploading:
            return RMToneActive;
        case JobStage::Completed: case JobStage::TestCompleted: return RMToneSuccess;
        case JobStage::ReadyToConfigure: return RMToneWarning;
        case JobStage::UploadFailed: case JobStage::TestFailed: case JobStage::Failed:
            return RMToneError;
        case JobStage::Stopped: return RMToneMuted;
    }
    return RMToneNeutral;
}

RMTone FrameTone(TaskState state) {
    switch (state) {
        case TaskState::Pending: return RMToneMuted;
        case TaskState::Dispatching: case TaskState::Assigned: return RMToneWarning;
        case TaskState::Rendering: return RMToneActive;
        case TaskState::Completed: return RMToneSuccess;
        case TaskState::Failed: return RMToneError;
        case TaskState::Stopped: return RMToneMuted;
    }
    return RMToneNeutral;
}

std::wstring TransferText(ProjectTransferState state) {
    switch (state) {
        case ProjectTransferState::Pending: return L"等待同步";
        case ProjectTransferState::Checking: return L"检查缓存";
        case ProjectTransferState::Uploading: return L"同步中";
        case ProjectTransferState::Cached: return L"已有缓存";
        case ProjectTransferState::Completed: return L"已同步";
        case ProjectTransferState::Failed: return L"同步失败";
        case ProjectTransferState::Offline: return L"已离线";
        case ProjectTransferState::Excluded: return L"已移出";
    }
    return {};
}

// Library jobs are not copied; the participants only prove their access.
std::wstring LibraryAccessText(ProjectTransferState state) {
    switch (state) {
        case ProjectTransferState::Pending: return L"等待检查";
        case ProjectTransferState::Checking:
        case ProjectTransferState::Uploading: return L"检查 NAS";
        case ProjectTransferState::Cached:
        case ProjectTransferState::Completed: return L"可读取";
        case ProjectTransferState::Failed: return L"无法读取";
        case ProjectTransferState::Offline: return L"不可用";
        case ProjectTransferState::Excluded: return L"已移出";
    }
    return {};
}

RMTone TransferTone(ProjectTransferState state) {
    switch (state) {
        case ProjectTransferState::Cached: case ProjectTransferState::Completed:
            return RMToneSuccess;
        case ProjectTransferState::Failed: case ProjectTransferState::Offline: return RMToneError;
        case ProjectTransferState::Excluded: return RMToneMuted;
        default: return RMToneActive;
    }
}

NSString* ErrorOrNil(bool ok, const std::wstring& error) {
    return ok ? nil : Text(error.empty() ? std::wstring(L"操作失败") : error);
}

}  // namespace


@interface RMComputer () {
@public
    NSString *_identifier, *_name, *_trust, *_status, *_activity;
    NSString *_processor, *_graphics, *_address, *_version;
    RMTone _tone;
    BOOL _isLocal, _isMac;
}
@end
@implementation RMComputer
@end

@interface RMTransfer () {
@public
    NSString *_identifier, *_name, *_hardware, *_status, *_detail;
    RMTone _tone;
    double _progress, _bytesPerSecond;
    BOOL _participating, _selectable, _retryable, _isMac;
}
@end
@implementation RMTransfer
@end

@interface RMFrame () {
@public
    NSString *_identifier, *_status, *_computer, *_package, *_error;
    NSInteger _number;
    RMTone _tone;
    NSDate *_startedAt, *_endedAt;
    NSURL *_output, *_log;
    BOOL _retryable;
}
@end
@implementation RMFrame
@end

@interface RMJob () {
@public
    NSString *_identifier, *_name, *_displayName, *_sceneName, *_stageText, *_software;
    NSString *_outputFormat, *_testFrames;
    RMStage _stage;
    RMTone _tone;
    NSInteger _priority, _frameCount, _completed, _active, _failed, _stopped;
    NSInteger _firstFrame, _lastFrame, _frameStep, _packageSize;
    NSDate *_createdAt, *_startedAt, *_endedAt;
    NSURL *_source, *_outputFolder;
    NSString* _waitingReason;
    BOOL _requiresGpu, _purged, _mixedSystems, _usesLibrary, _outputsPublished, _startsAfterTest;
    NSArray<RMTransfer*>* _transfers;
    NSArray<RMFrame*>* _frames;
}
@end
@implementation RMJob
@end

@interface RMContribution () {
@public
    NSString *_identifier, *_package, *_jobName, *_origin, *_address;
    NSString *_frames, *_completedFrames, *_status, *_error;
    RMTone _tone;
    NSDate *_startedAt, *_endedAt;
}
@end
@implementation RMContribution
@end

@interface RMOverview () {
@public
    NSString *_statusText, *_matchID, *_localAddress, *_manualStatus;
    NSString *_newerVersion, *_newerVersionComputer;
    RMTone _statusTone;
    NSInteger _computers, _activeJobs, _totalFrames, _completedFrames, _failedJobs, _assignedFrames;
    BOOL _sharing, _pairing, _rendererReady, _rendering, _paused;
    BOOL _usesLibrary, _libraryOnline, _needsStorageChoice, _hasCompanyFile;
    NSString *_libraryMessage, *_companyLibrary, *_companyProblem;
    double _idleSeconds;
}
@end
@implementation RMOverview
// "new..." getters would otherwise follow the ownership rules of -new.
- (NSString*)newerVersion { return _newerVersion; }
- (NSString*)newerVersionComputer { return _newerVersionComputer; }
@end

@implementation RMProfile
- (instancetype)init {
    if ((self = [super init])) {
        _identifier = Text("profile-" + NewRandomHex(6));
        _name = @"";
        _software = @"Blender";
        _path = @"";
    }
    return self;
}
- (id)copyWithZone:(NSZone*)zone {
    RMProfile* copy = [RMProfile new];
    copy.identifier = _identifier;
    copy.name = _name;
    copy.software = _software;
    copy.path = _path;
    return copy;
}
@end

@interface RMSettings () {
@public
    NSString *_blenderPath, *_storagePath, *_dataPath, *_logPath;
    NSString *_libraryPath, *_libraryState, *_outputPath;
    RMTone _libraryTone;
    BOOL _usesLibrary, _defaultOutput;
}
@end
@implementation RMSettings
@end

@interface RMImportResult () {
@public
    NSString *_jobIdentifier, *_message;
    BOOL _cancelled, _canIgnoreWarnings;
}
@end
@implementation RMImportResult
@end

@interface RMBlenderRelease () {
@public
    BlenderCatalogEntry _entry;
}
@end
@implementation RMBlenderRelease
- (NSString*)version { return Text(_entry.version); }
- (NSString*)title { return Text("Blender " + _entry.version); }
- (BOOL)longTermSupport { return _entry.lts; }
@end

@implementation RMNode {
    InstanceLock _lock;
    std::unique_ptr<NodeApp> _app;
    // One queue per kind of blocking work, so a preview never waits for an import.
    dispatch_queue_t _operations, _previews, _network;
    std::atomic<bool> _cancel, _stopPreviews;
    std::atomic<double> _progress;
    std::atomic<bool> _notifyPending, _moving;
    fs::path _rendererPath, _rendererProfile;
    std::chrono::steady_clock::time_point _rendererCheckedAt;
}

+ (RMNode*)shared {
    static RMNode* node;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ node = [RMNode new]; });
    return node;
}

+ (NSString*)applicationVersion { return Text(std::string(kRenderMeshAppVersion)); }

+ (NSString*)developmentView { return Text(CurrentLaunchOptions().openView); }

- (instancetype)init {
    if ((self = [super init])) {
        _operations = dispatch_queue_create("rendermesh.operations", DISPATCH_QUEUE_SERIAL);
        _previews = dispatch_queue_create("rendermesh.previews", DISPATCH_QUEUE_SERIAL);
        _network = dispatch_queue_create("rendermesh.network", DISPATCH_QUEUE_SERIAL);
        _progress = -1;
    }
    return self;
}

- (NSString*)startWithBusy:(BOOL*)busy {
    const LaunchOptions& options = CurrentLaunchOptions();
    InitializeLogging(options.dataDir);
    std::wstring error;
    const auto lock = _lock.Acquire(options.dataDir, error);
    *busy = lock == InstanceLock::Result::Busy;
    if (*busy) return @"另一个 RenderMesh 正在使用同一个数据目录。";
    if (lock == InstanceLock::Result::Failed) return Text(error);
    ConfigStore store(options.dataDir);
    Config config = store.Load();
    if (options.port) config.httpPort = options.port;
    if (options.discoveryPort) config.discoveryPort = options.discoveryPort;
    _app = std::make_unique<NodeApp>(std::move(store), config);
    __weak RMNode* weakSelf = self;
    _app->SetChangedCallback([weakSelf] { [weakSelf scheduleChange]; });
    NodeApp::HostHooks hooks;
    hooks.applySettings = [weakSelf](Config changed, std::wstring& problem) {
        RMNode* node = weakSelf;
        if (!node) return false;
        // Called on a server thread; the login item belongs to the interface.
        if (changed.autoStart != node->_app->GetConfig().autoStart) {
            __block NSString* message = @"RenderMesh 正忙，没有更改登录时打开。";
            const BOOL enabled = changed.autoStart;
            // Limited, because the main thread waits for this one when it quits.
            dispatch_semaphore_t finished = dispatch_semaphore_create(0);
            dispatch_async(dispatch_get_main_queue(), ^{
                message = node.setLoginItem ? node.setLoginItem(enabled) : nil;
                dispatch_semaphore_signal(finished);
            });
            if (dispatch_semaphore_wait(
                    finished, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) {
                problem = L"RenderMesh 正忙，没有更改登录时打开";
                return false;
            }
            if (message) {
                problem = Utf8ToWide(Narrow(message));
                return false;
            }
        }
        return node->_app->UpdateConfig(std::move(changed), problem);
    };
    hooks.settingsChanged = [weakSelf] {
        dispatch_async(dispatch_get_main_queue(), ^{
            RMNode* node = weakSelf;
            if (node.settingsChanged) node.settingsChanged();
        });
    };
    hooks.moveStorage = [weakSelf](const fs::path& folder, std::wstring& problem) {
        RMNode* node = weakSelf;
        if (!node) return false;
        if (node->_moving.load()) problem = L"本机文件正在移动";
        else if (node->_app->CheckStorageDestination(folder, problem)) problem.clear();
        if (!problem.empty()) return false;
        WriteStorageMoveState(*node->_app, "running", 0, {});
        NSURL* url = FileUrl(folder);
        dispatch_async(dispatch_get_main_queue(), ^{
            RMNode* current = weakSelf;
            if (current.moveRequested) current.moveRequested(url);
        });
        return true;
    };
    _app->SetHostHooks(std::move(hooks));
    if (!_app->Start(error)) {
        _app.reset();
        return Text(error);
    }
    return nil;
}

// Transfers and logs report many changes; the interface needs only a few.
- (void)scheduleChange {
    if (_notifyPending.exchange(true)) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        self->_notifyPending = false;
        if (self.changed) self.changed();
    });
}

- (void)stop {
    _cancel = true;
    _stopPreviews = true;
    if (!_app) return;
    _app->SetChangedCallback({});
    _app->SetHostHooks({});
    _app->Stop();
    // The queued blocks use _app; wait until they noticed the cancellation.
    dispatch_sync(_operations, ^{});
    dispatch_sync(_previews, ^{});
    dispatch_sync(_network, ^{});
    _lock.Release();
}

- (const fs::path&)rendererPath:(const Config&)config {
    const auto now = std::chrono::steady_clock::now();
    if (_rendererCheckedAt == std::chrono::steady_clock::time_point{} ||
        config.blenderPath != _rendererProfile ||
        now - _rendererCheckedAt > std::chrono::seconds(5)) {
        _rendererPath = BlenderRenderAdapter().LocateExecutable(config);
        _rendererProfile = config.blenderPath;
        _rendererCheckedAt = now;
    }
    return _rendererPath;
}

// ----------------------------------------------------------------- snapshots

- (RMOverview*)overview {
    RMOverview* value = [RMOverview new];
    const Config config = _app->GetConfig();
    const auto peers = _app->Peers();
    const JobAggregate stats = _app->JobStats();
    const WorkerActivity activity = _app->CurrentActivity();
    const std::wstring manual = _app->ManualPeerStatus();
    value->_matchID = Text(config.inviteCode);
    value->_localAddress = Text(LocalEndpointSummary(config.httpPort));
    value->_manualStatus = Text(manual);
    value->_sharing = config.shareEnabled;
    value->_pairing = config.pairingPending;
    value->_rendererReady = ![self rendererPath:config].empty();
    value->_rendering = activity.rendering;
    value->_assignedFrames = _app->AssignedCount();
    value->_idleSeconds = IdleSeconds();
    value->_computers = static_cast<NSInteger>(peers.size()) + 1;
    value->_activeJobs = stats.activeJobs;
    value->_totalFrames = stats.totalFrames;
    value->_completedFrames = stats.completedFrames;
    for (const auto& job : _app->Jobs())
        value->_failedJobs += StageTone(job.stage) == RMToneError;
    std::string newest = kRenderMeshAppVersion, newestComputer;
    for (const auto& peer : peers)
        if (peer.trusted && IsNewerAppVersion(peer.appVersion, newest)) {
            newest = peer.appVersion;
            newestComputer = peer.name;
        }
    value->_newerVersion = newestComputer.empty() ? @"" : Text(newest);
    value->_newerVersionComputer = Text(newestComputer);
    const LibraryStatus library = _app->LibraryState();
    const CompanyDefaults& company = _app->Company();
    value->_paused = config.renderPaused;
    value->_usesLibrary = config.UsesLibrary();
    value->_libraryOnline = library.Online();
    value->_libraryMessage = Text(value->_usesLibrary && !library.Online()
        ? library.message : std::wstring{});
    value->_needsStorageChoice = config.storageMode.empty();
    value->_hasCompanyFile = company.Present();
    value->_companyLibrary = Text(company.library.wstring());
    value->_companyProblem = Text(_app->CompanyLibraryProblem());
    if (!value->_rendererReady) {
        value->_statusText = @"未检测到 Blender";
        value->_statusTone = RMToneError;
    } else if (value->_paused && value->_assignedFrames == 0) {
        value->_statusText = @"已停止渲染 · 打开开关后继续";
        value->_statusTone = RMToneWarning;
    } else if (value->_usesLibrary && !library.Online()) {
        const bool checking = library.health == LibraryHealth::Checking;
        value->_statusText = checking ? @"正在连接 NAS 共享库" : @"NAS 未连接";
        value->_statusTone = checking ? RMToneWarning : RMToneError;
    } else if (config.pairingPending) {
        value->_statusText = @"正在等待匹配 ID 相同的电脑";
        value->_statusTone = RMToneWarning;
    } else if (value->_assignedFrames > 0) {
        value->_statusText = activity.rendering ? @"正在渲染" : @"正在准备渲染";
        value->_statusTone = RMToneActive;
    } else {
        value->_statusText = config.shareEnabled ? @"已就绪 · 等待空闲任务" : @"已就绪 · 算力共享已关闭";
        value->_statusTone = config.shareEnabled ? RMToneSuccess : RMToneMuted;
    }
    return value;
}

- (NSArray<RMComputer*>*)computers {
    NSMutableArray<RMComputer*>* values = [NSMutableArray array];
    const Config config = _app->GetConfig();
    const HardwareInfo hardware = _app->Hardware();
    const WorkerActivity activity = _app->CurrentActivity();
    const int assigned = _app->AssignedCount();
    auto describe = [](bool ready, bool sharing, int assignedCount, bool rendering, bool idle,
                       RMTone& tone) -> NSString* {
        if (!ready) { tone = RMToneError; return @"未检测到 Blender"; }
        if (!sharing) { tone = RMToneMuted; return @"未共享"; }
        if (assignedCount > 0) {
            tone = rendering ? RMToneActive : RMToneWarning;
            return rendering ? @"正在渲染" : @"排队中";
        }
        tone = idle ? RMToneSuccess : RMToneWarning;
        return idle ? @"可接单" : @"使用中";
    };
    RMComputer* local = [RMComputer new];
    local->_identifier = RMLocalComputerIdentifier;
    local->_name = Text(config.nodeName);
    local->_trust = @"本机";
    local->_status = describe(![self rendererPath:config].empty(), config.shareEnabled, assigned,
                              activity.rendering,
                              IsComputerIdleForSharedWork(IdleSeconds(), config.idleAfterSeconds),
                              local->_tone);
    local->_activity = Text(ActivityText(activity, assigned));
    local->_processor = Text(ProcessorName(hardware.cpuModel));
    local->_graphics = Text(Join(hardware.gpuModels, " / "));
    local->_address = Text(LocalEndpointSummary(config.httpPort));
    local->_version = Text(std::string(kRenderMeshAppVersion));
    local->_isLocal = YES;
    local->_isMac = YES;
    [values addObject:local];
    for (const auto& peer : _app->Peers()) {
        RMComputer* value = [RMComputer new];
        value->_identifier = Text(peer.nodeId);
        value->_name = Text(peer.name.empty() ? peer.nodeId : peer.name);
        value->_trust = peer.trusted ? @"已信任" : @"匹配 ID 不同";
        value->_status = describe(peer.rendererReady, peer.shareEnabled, peer.assigned,
                                  peer.activity.rendering, peer.idleReadyKnown && peer.idleReady,
                                  value->_tone);
        if (!peer.trusted) value->_tone = RMToneError;
        value->_activity = Text(ActivityText(peer.activity, peer.assigned));
        value->_processor = Text(ProcessorName(peer.cpuModel));
        value->_graphics = Text(Join(peer.gpuModels, " / "));
        value->_address = Text(peer.address + ":" + std::to_string(peer.httpPort));
        value->_version = Text(peer.appVersion);
        value->_isMac = IsMacHardware(peer.cpuModel);
        [values addObject:value];
    }
    return values;
}

- (RMTransfer*)transfer:(const ProjectTransfer&)transfer ofLibraryJob:(BOOL)library {
    RMTransfer* value = [RMTransfer new];
    value->_identifier = Text(transfer.nodeId);
    value->_name = Text(transfer.nodeName.empty() ? transfer.nodeId : transfer.nodeName);
    value->_isMac = IsMacHardware(transfer.cpuModel);
    std::string hardware = ProcessorName(transfer.cpuModel);
    // Apple silicon has one name for both.
    if (!transfer.gpuModels.empty() && transfer.gpuModels.front() != hardware)
        hardware += (hardware.empty() ? "" : " · ") + transfer.gpuModels.front();
    value->_hardware = Text(hardware);
    value->_status = Text(library ? LibraryAccessText(transfer.state)
                                  : TransferText(transfer.state));
    value->_tone = TransferTone(transfer.state);
    const bool active = !library && transfer.state == ProjectTransferState::Uploading;
    value->_progress = active && transfer.totalBytes
        ? static_cast<double>(transfer.transferredBytes) / static_cast<double>(transfer.totalBytes)
        : -1;
    value->_bytesPerSecond = active ? transfer.bytesPerSecond : 0;
    value->_detail = Text(transfer.error);
    value->_participating = transfer.state != ProjectTransferState::Excluded;
    value->_selectable = YES;
    value->_retryable = transfer.state == ProjectTransferState::Failed ||
        transfer.state == ProjectTransferState::Offline;
    return value;
}

- (RMJob*)convert:(const RenderJob&)job waiting:(const WaitingInfo&)waiting
       withFrames:(BOOL)withFrames {
    RMJob* value = [RMJob new];
    const auto now = std::chrono::system_clock::now();
    value->_identifier = Text(job.id);
    value->_name = Text(job.name);
    value->_displayName = Text(ui::DisplayJobName(
        {Utf8ToWide(job.id), Utf8ToWide(job.name), job.priority, job.createdAt, job.finishedAt},
        now));
    value->_sceneName = Text(job.sceneName);
    value->_stage = static_cast<RMStage>(job.stage);
    // "上传完成" would be misleading when no other computer takes part.
    value->_stageText = job.stage == JobStage::ReadyToConfigure
        ? @"待设置" : Text(JobStageLabel(job.stage));
    value->_tone = StageTone(job.stage);
    // Say why nothing happens instead of showing "rendering".
    value->_usesLibrary = job.Library();
    value->_startsAfterTest = job.startAfterTest;
    value->_waitingReason = @"";
    if (job.stage == JobStage::Testing || job.stage == JobStage::Rendering) {
        const LibraryStatus library = _app->LibraryState();
        const bool otherLibrary = job.libraryId != _app->GetConfig().sharedLibraryId;
        if (job.Library() && (!library.Online() || otherLibrary)) {
            value->_stageText = @"等待 NAS";
            value->_tone = RMToneWarning;
            value->_waitingReason = Text(!library.message.empty() ? library.message
                : std::wstring(L"这个任务在另一个 NAS 共享库里，请先在设置里切换到该共享库"));
        } else if (!waiting.reason.empty() && !waiting.ready) {
            value->_stageText = @"等待电脑";
            value->_tone = RMToneWarning;
            value->_waitingReason = Text(waiting.reason);
        }
    } else if (job.stage == JobStage::TestCompleted) {
        // Nothing goes on until somebody starts the other frames.
        value->_stageText = @"待全速渲染";
        value->_tone = RMToneWarning;
    }
    std::string engine = job.renderEngine == "CYCLES" ? "Cycles"
        : job.renderEngine.starts_with("BLENDER_EEVEE") ? "Eevee"
        : job.renderEngine == "BLENDER_WORKBENCH" ? "Workbench" : job.renderEngine;
    if (job.renderEngine == "CYCLES") engine += job.requiresGpu ? " GPU" : " CPU";
    value->_software = Text("Blender " + job.softwareVersion + " · " + engine);
    value->_outputFormat = Text(job.outputFormat);
    value->_requiresGpu = job.requiresGpu;
    value->_priority = job.priority;
    value->_packageSize = static_cast<NSInteger>(job.packageSize);
    value->_testFrames = Text(FrameRanges(job.testFrames));
    value->_frameCount = static_cast<NSInteger>(job.frames.size());
    value->_createdAt = Date(job.createdAt);
    value->_source = FileUrl(job.sourceProject);
    value->_purged = job.artifactsPurgedAt.time_since_epoch() != SystemTime::duration::zero();
    if (job.Library())
        value->_outputFolder = FileUrl(job.outputDirectory);
    else if (!job.primaryOutputs.empty())
        value->_outputFolder = FileUrl(job.primaryOutputs.begin()->second.parent_path());

    std::set<std::string> macNodes, nodes;
    NSMutableArray<RMTransfer*>* transfers = [NSMutableArray array];
    for (const auto& transfer : job.projectTransfers) {
        if (IsMacHardware(transfer.cpuModel)) macNodes.insert(transfer.nodeId);
        if (transfer.state == ProjectTransferState::Excluded) continue;
        nodes.insert(transfer.nodeId);
        [transfers addObject:[self transfer:transfer ofLibraryJob:job.Library()]];
    }
    value->_transfers = transfers;
    const std::string localNode = _app->GetConfig().nodeId;
    // This Mac renders every frame that no other computer takes.
    macNodes.insert(localNode);
    nodes.insert(localNode);

    SystemTime started{}, ended{};
    NSMutableArray<RMFrame*>* frames = withFrames
        ? [NSMutableArray arrayWithCapacity:job.frames.size()] : nil;
    for (const auto& frame : job.frames) {
        value->_completed += frame.state == TaskState::Completed;
        value->_failed += frame.state == TaskState::Failed;
        value->_stopped += frame.state == TaskState::Stopped;
        value->_active += frame.state == TaskState::Assigned ||
            frame.state == TaskState::Rendering || frame.state == TaskState::Dispatching;
        if (frame.startedAt.time_since_epoch() != SystemTime::duration::zero() &&
            (started.time_since_epoch() == SystemTime::duration::zero() ||
             frame.startedAt < started))
            started = frame.startedAt;
        ended = std::max(ended, frame.endedAt);
        if (!withFrames) continue;
        RMFrame* row = [RMFrame new];
        row->_identifier = Text(frame.taskId);
        row->_number = frame.frame;
        row->_status = frame.state == TaskState::Pending
            ? @"等待" : Text(TaskStateLabel(frame.state));
        row->_tone = FrameTone(frame.state);
        row->_computer = Text(frame.assignedNodeName);
        row->_package = Text(frame.assignedPackageId);
        row->_error = Text(frame.error);
        row->_startedAt = Date(frame.startedAt);
        row->_endedAt = Date(frame.endedAt);
        row->_output = frame.state == TaskState::Completed ? FileUrl(frame.output) : nil;
        row->_log = FileUrl(frame.log);
        row->_retryable = frame.state == TaskState::Completed ||
            frame.state == TaskState::Failed || frame.state == TaskState::Stopped;
        [frames addObject:row];
    }
    value->_frames = frames ?: @[];
    value->_startedAt = Date(started);
    value->_endedAt = value->_active ? nil : Date(ended);
    if (!job.frames.empty()) {
        value->_firstFrame = job.frames.front().frame;
        value->_lastFrame = job.frames.back().frame;
        value->_frameStep = job.frames.size() > 1
            ? job.frames[1].frame - job.frames[0].frame : 1;
    }
    value->_mixedSystems = std::any_of(nodes.begin(), nodes.end(), [&](const std::string& node) {
        return !macNodes.contains(node);
    });
    return value;
}

- (NSArray<RMJob*>*)jobs {
    auto jobs = _app->Jobs();
    std::stable_sort(jobs.begin(), jobs.end(), [](const RenderJob& left, const RenderJob& right) {
        return left.createdAt != right.createdAt ? left.createdAt > right.createdAt
                                                 : left.id > right.id;
    });
    NSMutableArray<RMJob*>* values = [NSMutableArray arrayWithCapacity:jobs.size()];
    const auto waiting = _app->WaitingJobs();
    for (const auto& job : jobs) {
        const auto info = waiting.find(job.id);
        [values addObject:[self convert:job
                                waiting:info == waiting.end() ? WaitingInfo{} : info->second
                             withFrames:NO]];
    }
    return values;
}

- (RMJob*)jobWithIdentifier:(NSString*)identifier {
    const auto job = _app->FindJob(Narrow(identifier));
    return job ? [self convert:*job waiting:_app->Waiting(job->id) withFrames:YES] : nil;
}

- (uint64_t)jobRevision { return _app->JobRevision(); }

- (NSArray<RMContribution*>*)contributions {
    const auto records = _app->Contributions();
    NSMutableArray<RMContribution*>* values = [NSMutableArray arrayWithCapacity:records.size()];
    for (auto record = records.rbegin(); record != records.rend(); ++record) {
        RMContribution* value = [RMContribution new];
        value->_identifier = Text(record->jobId + ":" + record->packageId);
        value->_package = Text(record->packageId);
        value->_jobName = Text(record->jobName);
        value->_origin = Text(record->originName);
        value->_address = Text(record->originAddress);
        value->_frames = Text(FrameRanges(record->frames));
        value->_completedFrames = Text(FrameRanges(record->completedFrames));
        value->_error = Text(record->error);
        value->_startedAt = Date(record->startedAt);
        value->_endedAt = Date(record->endedAt);
        if (record->state == "completed") {
            value->_status = @"已完成";
            value->_tone = RMToneSuccess;
        } else if (record->state == "stopped") {
            value->_status = @"恢复使用后停止";
            value->_tone = RMToneMuted;
        } else if (record->state == "partial") {
            value->_status = @"部分完成";
            value->_tone = RMToneWarning;
        } else {
            value->_status = @"失败";
            value->_tone = RMToneError;
        }
        [values addObject:value];
    }
    return values;
}

// ------------------------------------------------------------------ settings

- (RMSettings*)settings {
    const Config config = _app->GetConfig();
    RMSettings* value = [RMSettings new];
    value.computerName = Text(config.nodeName);
    value.matchID = Text(config.inviteCode);
    value.theme = Text(config.theme);
    value.idleAfterSeconds = config.idleAfterSeconds;
    value.sharing = config.shareEnabled;
    value.quitOnClose = config.closeBehavior == "exit";
    value.launchAtLogin = config.autoStart;
    value.launchHidden = config.silentAutoStart;
    value.preventSleep = config.preventSleepWhileSharing;
    NSMutableArray<RMProfile*>* profiles = [NSMutableArray array];
    for (const auto& profile : config.renderSoftwareProfiles) {
        RMProfile* row = [RMProfile new];
        row.identifier = Text(profile.id);
        row.name = Text(profile.name);
        row.software = Text(profile.renderSoftware);
        row.path = Text(profile.installPath.string());
        [profiles addObject:row];
    }
    value.profiles = profiles;
    value.activeProfile = Text(config.lastRenderSoftwareProfileId);
    value->_blenderPath = Text([self rendererPath:config].string());
    value->_storagePath = Text(_app->ProjectStorageDir().string());
    value->_dataPath = Text(_app->DataDir().string());
    value->_logPath = Text(CurrentLogPath().string());
    value->_usesLibrary = config.UsesLibrary();
    value->_libraryPath = Text(config.sharedLibraryPath.wstring());
    value->_defaultOutput = config.defaultOutputPath.empty();
    value->_outputPath = Text((value->_defaultOutput
        ? LibraryAt(config.sharedLibraryPath, config.sharedLibraryId).OutputsDir()
        : config.defaultOutputPath).wstring());
    const LibraryStatus library = _app->LibraryState();
    const bool checking = library.health == LibraryHealth::Checking;
    value->_libraryState = library.Online() ? @"已连接" : checking ? @"正在连接"
        : Text(library.message.empty() ? std::wstring(L"未连接") : library.message);
    value->_libraryTone = library.Online() ? RMToneSuccess
        : checking ? RMToneWarning : RMToneError;
    return value;
}

- (NSString*)saveSettings:(RMSettings*)settings {
    Config config = _app->GetConfig();
    const Config previous = config;
    config.nodeName = Narrow([settings.computerName
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    config.inviteCode = Narrow(settings.matchID);
    config.theme = Narrow(settings.theme);
    config.idleAfterSeconds = static_cast<int>(settings.idleAfterSeconds);
    config.shareEnabled = settings.sharing;
    config.closeBehavior = settings.quitOnClose ? "exit" : "tray";
    config.autoStart = settings.launchAtLogin;
    config.silentAutoStart = settings.launchAtLogin && settings.launchHidden;
    config.preventSleepWhileSharing = settings.preventSleep;
    config.renderSoftwareProfiles.clear();
    for (RMProfile* profile in settings.profiles) {
        const auto known = std::find_if(
            previous.renderSoftwareProfiles.begin(), previous.renderSoftwareProfiles.end(),
            [&](const RenderSoftwareProfile& value) { return value.id == Narrow(profile.identifier); });
        RenderSoftwareProfile value;
        if (known != previous.renderSoftwareProfiles.end()) value = *known;
        value.id = Narrow(profile.identifier);
        value.name = Narrow(profile.name);
        value.renderSoftware = Narrow(profile.software);
        value.installPath = Narrow(profile.path);
        config.renderSoftwareProfiles.push_back(std::move(value));
    }
    config.lastRenderSoftwareProfileId = Narrow(settings.activeProfile);
    std::wstring error;
    return ErrorOrNil(_app->UpdateConfig(std::move(config), error), error);
}

- (NSString*)setSharing:(BOOL)sharing {
    Config config = _app->GetConfig();
    config.shareEnabled = sharing;
    std::wstring error;
    return ErrorOrNil(_app->UpdateConfig(std::move(config), error), error);
}

- (NSString*)setMatchID:(NSString*)matchID {
    Config config = _app->GetConfig();
    if (!IsInviteCode(Narrow(matchID))) return @"匹配 ID 必须是 6 位数字。";
    if (config.inviteCode == Narrow(matchID)) return nil;
    config.inviteCode = Narrow(matchID);
    std::wstring error;
    return ErrorOrNil(_app->UpdateConfig(std::move(config), error), error);
}

- (NSString*)useBlenderAt:(NSString*)path {
    Config config = _app->GetConfig();
    std::wstring error;
    const bool ok = BlenderRenderAdapter().ConfigureExecutable(config, Narrow(path), error) &&
        _app->UpdateConfig(std::move(config), error);
    return ErrorOrNil(ok, error);
}

- (void)connectTo:(NSString*)endpoint completion:(void (^)(BOOL, NSString*))completion {
    const std::string target = Narrow(endpoint);
    dispatch_async(_network, ^{
        std::wstring message;
        const bool ok = self->_app->AddManualPeer(target, message);
        dispatch_async(dispatch_get_main_queue(), ^{ completion(ok, Text(message)); });
    });
}

// ------------------------------------------------------------------- import

- (double)operationProgress { return _progress.load(); }
- (void)cancelOperation { _cancel = true; }

- (void)importProject:(NSURL*)project name:(NSString*)name ignoreWarnings:(BOOL)ignoreWarnings
           completion:(void (^)(RMImportResult*))completion {
    const fs::path source = Path(project);
    const std::string jobName = Narrow(name);
    _cancel = false;
    _progress = -1;
    dispatch_async(_operations, ^{
        RMImportResult* result = [RMImportResult new];
        result->_message = @"";
        const RenderAdapter* adapter = RenderAdapterForProject(source);
        if (!adapter || !fs::is_regular_file(source)) {
            result->_message = @"请选择存在的 .blend 工程文件。";
        } else {
            NodeApp& app = *self->_app;
            const fs::path work = app.ProjectStorageDir() / "preflight" / NewRandomHex(6);
            LibraryPreparation library;
            std::wstring libraryError;
            if (app.GetConfig().UsesLibrary() &&
                !app.BeginLibraryPreparation(library, libraryError)) {
                result->_message = Text(L"NAS 共享库不可用：" + libraryError +
                    L"\n\n工程没有提交，也没有写到本机硬盘。NAS 恢复后请重新添加。");
                dispatch_async(dispatch_get_main_queue(), ^{ completion(result); });
                return;
            }
            const PreflightReport report = adapter->Prepare(
                app.GetConfig(), app.DataDir(), source, work, ignoreWarnings, &self->_cancel,
                false, library.enabled ? &library : nullptr);
            result->_message = Text(report.summary);
            result->_canIgnoreWarnings = report.canIgnoreAssetWarnings;
            if (report.passed && !self->_cancel.load()) {
                self->_progress = 0;
                std::wstring error;
                const std::string id = app.CreatePreparedDraft(
                    jobName, report, error, &self->_cancel, [&](uint64_t done, uint64_t total) {
                        self->_progress = total
                            ? static_cast<double>(done) / static_cast<double>(total) : 0;
                    });
                if (!id.empty()) result->_jobIdentifier = Text(id);
                else result->_message = Text(L"工程检查通过，但任务创建失败：" + error);
                if (!id.empty() && report.assetWarningsIgnored)
                    LogWarning("user ignored all preflight warnings; source=" + source.string() +
                               "; missing=" + std::to_string(report.missing.size()) +
                               "; unpacked=" + std::to_string(report.unpacked.size()));
            }
            result->_cancelled = !result->_jobIdentifier && self->_cancel.load();
            std::error_code ignored;
            fs::remove_all(work, ignored);
            // Gone already when the job was created; the folder became the job.
            if (library.enabled) RemoveTree(library.work);
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(result); });
    });
}

// ---------------------------------------------------------------- job actions

- (NSString*)configureJob:(NSString*)identifier firstFrame:(NSInteger)first
                lastFrame:(NSInteger)last step:(NSInteger)step
              packageSize:(NSInteger)packageSize testFrames:(NSString*)testFrames
             outputParent:(NSURL*)outputParent startAfterTest:(BOOL)startAfterTest {
    std::wstring error;
    const bool ok = _app->ConfigureAndStartTest(
        Narrow(identifier), static_cast<int>(first), static_cast<int>(last),
        static_cast<int>(step), static_cast<size_t>(std::max<NSInteger>(0, packageSize)),
        Utf8ToWide(Narrow(testFrames)), error, outputParent ? Path(outputParent) : fs::path{},
        startAfterTest);
    return ErrorOrNil(ok, error);
}
- (NSURL*)outputFolderForJob:(NSString*)identifier inside:(NSURL*)parent {
    const auto job = _app->FindJob(Narrow(identifier));
    return job ? FileUrl(_app->PlannedOutputDirectory(*job, Path(parent))) : nil;
}
- (NSString*)sourceNoticeForJob:(NSString*)identifier {
    return Text(_app->SourceChangeNotice(Narrow(identifier)));
}
- (NSString*)startJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->StartFullRender(Narrow(identifier), error), error);
}
- (NSString*)stopJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->StopJob(Narrow(identifier), error), error);
}
- (NSString*)resumeJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->ResumeStoppedJob(Narrow(identifier), error), error);
}
- (NSString*)retryJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->RetryFailedFrames(Narrow(identifier), error), error);
}
- (NSString*)retryFrame:(NSString*)frame inJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->RetryFrame(Narrow(identifier), Narrow(frame), error), error);
}
- (NSString*)deleteJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->DeleteJob(Narrow(identifier), error), error);
}
- (NSString*)setPriority:(BOOL)prioritised forJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->SetJobPriority(Narrow(identifier), prioritised, error), error);
}

- (void)saveJob:(NSString*)identifier toFolder:(NSURL*)folder
     completion:(void (^)(NSString*))completion {
    const std::string id = Narrow(identifier);
    const fs::path destination = Path(folder);
    _cancel = false;
    _progress = -1;
    dispatch_async(_operations, ^{
        std::wstring error;
        const bool ok = self->_app->SaveJobAs(id, destination, error, &self->_cancel);
        dispatch_async(dispatch_get_main_queue(), ^{ completion(ErrorOrNil(ok, error)); });
    });
}

- (NSArray<RMTransfer*>*)hostsForJob:(NSString*)identifier {
    const auto job = _app->FindJob(Narrow(identifier));
    if (!job) return @[];
    NSMutableArray<RMTransfer*>* values = [NSMutableArray array];
    std::set<std::string> known;
    for (const auto& transfer : job->projectTransfers) {
        known.insert(transfer.nodeId);
        [values addObject:[self transfer:transfer ofLibraryJob:job->Library()]];
    }
    for (const auto& peer : _app->Peers()) {
        if (known.contains(peer.nodeId) || !peer.trusted) continue;
        ProjectTransfer candidate;
        candidate.nodeId = peer.nodeId;
        candidate.nodeName = peer.name;
        candidate.cpuModel = peer.cpuModel;
        candidate.gpuModels = peer.gpuModels;
        RMTransfer* value = [self transfer:candidate ofLibraryJob:job->Library()];
        const std::wstring problem = PeerJobProblem(*job, peer);
        const bool eligible = problem.empty();
        value->_participating = NO;
        value->_selectable = eligible;
        value->_status = eligible ? @"可加入" : @"不可用";
        value->_tone = eligible ? RMToneSuccess : RMToneMuted;
        value->_detail = Text(problem);
        [values addObject:value];
    }
    return values;
}

- (NSString*)setHosts:(NSArray<NSString*>*)hosts forJob:(NSString*)identifier {
    std::vector<std::string> nodes;
    for (NSString* host in hosts) nodes.push_back(Narrow(host));
    std::wstring error;
    return ErrorOrNil(_app->SetJobParticipants(Narrow(identifier), nodes, error), error);
}

- (NSString*)retryTransferTo:(NSString*)host forJob:(NSString*)identifier {
    std::wstring error;
    return ErrorOrNil(_app->RetryProjectTransfer(Narrow(identifier), Narrow(host), error), error);
}

- (NSString*)deleteContributions:(NSArray<NSString*>*)packages {
    std::vector<std::string> values;
    for (NSString* package in packages) values.push_back(Narrow(package));
    std::wstring error;
    return ErrorOrNil(_app->DeleteContributionHistory(values, error), error);
}

// ----------------------------------------------------------- long operations

- (void)previewForImage:(NSURL*)image completion:(void (^)(NSURL*, NSString*))completion {
    const fs::path source = Path(image);
    dispatch_async(_previews, ^{
        std::error_code ignored;
        const auto size = fs::file_size(source, ignored);
        const auto modified = fs::last_write_time(source, ignored).time_since_epoch().count();
        const fs::path storage = self->_app->ProjectStorageDir();
        const fs::path preview = storage / "previews" /
            (HmacSha256("RenderMesh-preview-cache-v1", source.string() + "|" +
                        std::to_string(size) + "|" +
                        std::to_string(static_cast<long long>(modified))) + ".png");
        std::wstring error;
        const bool ok = fs::is_regular_file(preview, ignored) ||
            BlenderRenderAdapter().ConvertPreview(self->_app->GetConfig(), storage, source, preview,
                                                  self->_stopPreviews, error);
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(ok ? FileUrl(preview) : nil, ErrorOrNil(ok, error));
        });
    });
}

- (void)useLibraryAt:(NSURL*)folder completion:(void (^)(BOOL, NSString*))completion {
    const fs::path path = folder ? Path(folder) : fs::path{};
    dispatch_async(_operations, ^{
        std::wstring message;
        const bool ok = path.empty() ? self->_app->ConnectCompanyLibrary(message)
                                     : self->_app->ConfigureLibrary(path, message);
        dispatch_async(dispatch_get_main_queue(), ^{ completion(ok, Text(message)); });
    });
}

- (NSString*)useLocalStorage {
    std::wstring error;
    return ErrorOrNil(_app->UseLocalStorage(error), error);
}

- (NSString*)setDefaultOutput:(NSURL*)folder {
    std::wstring error;
    return ErrorOrNil(_app->SetDefaultOutput(folder ? Path(folder) : fs::path{}, error), error);
}

- (BOOL)takeCompanyLibraryNews { return _app->TakeCompanyLibraryNews(); }

- (NSString*)problemWithStorageFolder:(NSURL*)folder {
    fs::path destination = Path(folder);
    const std::wstring problem = PrepareLocalFilesFolder(*_app, destination);
    return problem.empty() ? nil : Text(problem);
}

- (void)moveStorageTo:(NSURL*)folder completion:(void (^)(BOOL, NSString*))completion {
    fs::path destination = Path(folder);
    if (const std::wstring problem = PrepareLocalFilesFolder(*_app, destination);
        !problem.empty() || _moving.exchange(true)) {
        const std::wstring message = problem.empty() ? L"本机文件正在移动" : problem;
        if (!problem.empty()) WriteStorageMoveState(*_app, "failed", 0, message);
        completion(NO, Text(message));
        return;
    }
    _cancel = false;
    _progress = -1;
    dispatch_async(_operations, ^{
        std::wstring message;
        const bool ok = MoveLocalFiles(
            *self->_app, destination, &self->_cancel,
            [&](int percent) { self->_progress = percent < 0 ? -1 : percent / 100.0; }, message);
        self->_moving = false;
        dispatch_async(dispatch_get_main_queue(), ^{ completion(ok, Text(message)); });
    });
}

- (void)fetchBlenderReleases:(void (^)(NSArray<RMBlenderRelease*>*, NSString*))completion {
    _cancel = false;
    dispatch_async(_operations, ^{
        std::vector<BlenderCatalogEntry> releases;
        std::wstring error;
        const bool ok = FetchMacBlenderCatalog(releases, self->_cancel, error);
        NSMutableArray<RMBlenderRelease*>* values = [NSMutableArray array];
        for (const auto& release : releases) {
            RMBlenderRelease* value = [RMBlenderRelease new];
            value->_entry = release;
            [values addObject:value];
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(values, ErrorOrNil(ok, error)); });
    });
}

- (void)installBlender:(RMBlenderRelease*)release progress:(void (^)(double, NSString*))progress
            completion:(void (^)(NSString*, NSString*))completion {
    const BlenderCatalogEntry entry = release->_entry;
    _cancel = false;
    dispatch_async(_operations, ^{
        std::wstring error;
        const fs::path caches = [NSSearchPathForDirectoriesInDomains(
            NSCachesDirectory, NSUserDomainMask, YES).firstObject fileSystemRepresentation];
        auto lastReport = std::chrono::steady_clock::time_point{};
        const fs::path executable = InstallMacBlender(
            entry, caches / "RenderMesh", DefaultApplicationsDirectory(), self->_cancel,
            [&](double fraction, const std::wstring& detail) {
                const auto now = std::chrono::steady_clock::now();
                if (fraction < 1 && fraction > 0.02 && fraction < 0.7 &&
                    now - lastReport < std::chrono::milliseconds(200))
                    return;
                lastReport = now;
                NSString* text = Text(detail);
                dispatch_async(dispatch_get_main_queue(), ^{ progress(fraction, text); });
            }, error);
        dispatch_async(dispatch_get_main_queue(), ^{
            completion(executable.empty() ? nil : Text(executable.string()),
                       ErrorOrNil(!executable.empty(), error));
        });
    });
}

@end
