// Self-test of the company NAS mode. Two nodes in this process share a folder
// that stands for the NAS; the mock renderer replaces Blender.

#include "Library.hpp"

#ifdef RM_DEV_TOOLS

#include "Http.hpp"

#include <functional>

namespace rm {
namespace {

int FreePort() {
    http::Server probe;
    const int port = probe.bind_to_any_port("127.0.0.1");
    probe.stop();
    return port;
}

bool WaitUntil(const std::function<bool()>& condition, int seconds) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < deadline) {
        if (condition()) return true;
        SleepMilliseconds(50);
    }
    return condition();
}

// Project data or images that were left on a local disk.
std::vector<fs::path> LocalLeftovers(const fs::path& root) {
    std::vector<fs::path> found;
    std::error_code error;
    for (const auto& entry : fs::recursive_directory_iterator(root, error)) {
        const std::wstring extension = entry.path().extension().wstring();
        if (extension == L".blend" || extension == L".png" || extension == L".exr" ||
            extension == L".rmp" || extension == L".rmbundle")
            found.push_back(entry.path());
    }
    return found;
}

#ifdef _WIN32
std::wstring CheckPaths(const fs::path&) {
    const fs::path one = L"\\\\nas\\media", two = L"\\\\10.0.0.5\\media";
    const fs::path other = L"\\\\nas\\other\\t.png";
    const auto use = [](int) {};
#else
// Two computers that mounted the same share in different folders and know its
// server by another name.
std::wstring CheckPaths(const fs::path& root) {
    const fs::path one = root / "mounts-1" / "Media", two = root / "mounts-2" / "Media-1";
    const fs::path other = root / "mounts-1" / "other" / "t.png";
    const char* before = getenv("RENDERMESH_TEST_SHARES");
    const std::string saved = before ? before : "";
    for (const auto& folder : {one, two, other.parent_path()}) fs::create_directories(folder);
    const auto use = [&](int computer) {
        const std::string shares = computer == 1
            ? one.string() + "=nas/media;" + other.parent_path().string() + "=nas/other"
            : two.string() + "=10.0.0.5/Media;" + other.parent_path().string() + "=nas/other";
        setenv("RENDERMESH_TEST_SHARES", shares.c_str(), 1);
    };
    struct Restore {
        std::string value;
        ~Restore() {
            if (value.empty()) unsetenv("RENDERMESH_TEST_SHARES");
            else setenv("RENDERMESH_TEST_SHARES", value.c_str(), 1);
        }
    } restore{saved};
#endif
    use(2);
    const SharedLibrary numbered = LibraryAt(two / L"RenderMesh", "lib-1");
    use(1);
    const SharedLibrary named = LibraryAt(one / L"RenderMesh", "lib-1");
    struct Case {
        fs::path path;
        const char* reference;
        fs::path elsewhere;
    };
    const Case cases[] = {
        {one / L"RenderMesh" / L"jobs" / L"a" / L"s.blend", "library://jobs/a/s.blend",
         two / L"RenderMesh" / L"jobs" / L"a" / L"s.blend"},
        {one.parent_path() / L"MEDIA" / L"Projects" / L"t.png", "share://Projects/t.png",
         two / L"Projects" / L"t.png"},
        {other, "net://nas/other/t.png", other},
    };
    for (const auto& value : cases) {
        use(1);
        const std::string reference = MakeLibraryReference(named, value.path);
        use(2);
        const fs::path resolved = ResolveLibraryReference(numbered, reference);
        if (reference != value.reference || resolved != value.elsewhere)
            return L"路径换算不正确：" + value.path.wstring() + L" → " + Utf8ToWide(reference) +
                L" → " + resolved.wstring();
    }
    use(1);
    for (const char* reference :
         {"library://../secret", "library://a/../../b", "share://", "library:///abs",
          "library://a\\..\\b", "library://C:/x", "net://server", "file:///c:/x"})
        if (!ResolveLibraryReference(named, reference).empty())
            return L"危险路径没有被拒绝：" + Utf8ToWide(reference);
    if (NetworkShareRoot(one / L"a" / L"b") != one) return L"共享根目录识别错误";
#ifndef _WIN32
    // Text that a Windows user would send, and a share that is not mounted.
    if (ToNetworkPath(L"\\\\NAS\\media\\Projects\\t.png") != one / "Projects" / "t.png" ||
        ToNetworkPath(L"smb://user@nas/Media/a%20b") != one / "a b" ||
        ToNetworkPath(L"\\\\renamed\\other\\t.png") != other ||
        ToNetworkPath(L"\\\\nas\\absent\\t.png") || ToNetworkPath(root / "local.png"))
        return L"服务器地址没有换算成宗卷位置";
    fs::rename(one, root / "mounts-1" / "away");
    FileStamp stamp;
    SystemError code = kNoSystemError;
    const bool found = ReadFileStamp(one / "RenderMesh", stamp, code);
    if (found || !IsNetworkOutage(code) ||
        MakeLibraryReference(named, one / "RenderMesh" / "a.png") != "library://a.png")
        return L"没有连接的共享被当作文件已删除";
    // Only a folder of the share is mounted.
    setenv("RENDERMESH_TEST_SHARES", (two.string() + "=nas/media/Projects").c_str(), 1);
    const SharedLibrary part = LibraryAt(two / "RenderMesh", "lib-1");
    if (MakeLibraryReference(part, two / "t.png") != "share://Projects/t.png" ||
        ResolveLibraryReference(part, "share://Projects/t.png") != two / "t.png" ||
        !ResolveLibraryReference(part, "share://Other/t.png").empty())
        return L"只连接共享里的一个文件夹时，路径换算不正确";
#endif
    FileStamp base{100, 50'000'000'000ull, false};
    FileStamp rounded{100, 50'010'000'000ull, false};
    FileStamp later{100, 50'100'000'000ull, false};
    FileStamp longer{101, 50'000'000'000ull, false};
    if (!base.Matches(rounded) || base.Matches(later) || base.Matches(longer))
        return L"素材时间比较错误";
    return {};
}

// A renderer writes its temporary files to the folder of this computer that the
// user selected, and nothing stays there.
std::wstring CheckTemporaryFolder(const fs::path& root) {
    const fs::path folder = root / L"temp of renderer" / L"package";
    const fs::path log = root / L"temporary-folder.log";
#ifdef _WIN32
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const fs::path program = fs::path(system) / L"cmd.exe";
    const std::vector<std::wstring> arguments{L"/d", L"/c", L"set", L"T"};
    const std::vector<std::string> variables{"TEMP=", "TMP="};
#else
    const fs::path program = "/usr/bin/env";
    const std::vector<std::wstring> arguments;
    const std::vector<std::string> variables{"TMPDIR="};
#endif
    const ProcessResult process = RunProcess(
        program, arguments, log, nullptr, std::chrono::seconds(20),
        [&] { WriteFileText(folder / L"tile.exr", "tile"); }, folder);
    const std::string text = ReadFileText(log);
    const std::string expected = WideToUtf8(folder.wstring());
    if (!process.started ||
        !std::all_of(variables.begin(), variables.end(), [&](const std::string& name) {
            return text.find(name + expected) != std::string::npos;
        }))
        return L"渲染程序的临时文件夹没有改到本机文件的位置：" + Utf8ToWide(text);
    if (fs::exists(folder)) return L"渲染程序的临时文件没有清理";
    return {};
}

class TestFarm {
public:
    explicit TestFarm(const fs::path& root)
        : root_(root), share_(root / L"nas"), projects_(share_ / L"Projects" / L"shot") {}

    std::wstring Run() {
        fs::create_directories(projects_ / L"tex");
        WriteFileText(projects_ / L"shot.blend", "PROJECT-V1");
        WriteFileText(projects_ / L"tex" / L"wood.png", "TEXTURE-V1");
        std::wstring error = Start();
        if (error.empty()) error = RenderInPlace();
        if (error.empty()) error = RejectBadResults();
        if (error.empty()) error = NeverBlockOtherJobs();
        if (error.empty()) error = RetryFailedFrames();
        if (error.empty()) error = StopAtOnce("stop at once");
        if (error.empty()) error = MoveLocalFiles();
        if (error.empty()) error = StopOnChangedAsset();
        if (error.empty()) error = PauseWhileAway();
        if (error.empty()) error = DeleteOnlyOwnFiles();
        if (error.empty()) error = StopAtOnceInLocalMode();
        if (origin_) origin_->Stop();
        if (worker_) worker_->Stop();
        return error;
    }

private:
    std::unique_ptr<NodeApp> MakeNode(const wchar_t* folder, const std::string& id) {
        ConfigStore store(root_ / folder);
        Config config = store.Load();
        config.nodeId = id;
        config.nodeName = id;
        config.inviteCode = "246810";
        config.clusterToken = "library-self-test-token";
        config.httpPort = FreePort();
        config.discoveryPort = 0;
        config.shareEnabled = true;
        config.idleAfterSeconds = 1;
        return std::make_unique<NodeApp>(std::move(store), config, true,
                                         std::chrono::milliseconds(4000));
    }

    std::wstring Start() {
        if (!ConfigStore(root_ / L"fresh").Load().storageMode.empty())
            return L"新安装没有进入首次选择";
        fs::create_directories(root_ / L"upgraded");
        WriteFileText(root_ / L"upgraded" / L"config.json",
                      R"({"node_id":"old","cluster_token":"0123456789abcdef","invite_code":"123456"})");
        if (ConfigStore(root_ / L"upgraded").Load().storageMode != "local")
            return L"0.3.0 的配置升级后没有保持本地模式";
        origin_ = MakeNode(L"origin", "library-origin");
        worker_ = MakeNode(L"worker", "library-worker");
        std::wstring error, workerLibrary;
        if (!worker_->Start(error) || !origin_->Start(error)) return error;
        // The share has other content, so both must end up in its subfolder.
        if (!origin_->ConfigureLibrary(share_, error) ||
            !worker_->ConfigureLibrary(share_ / L"RenderMesh", workerLibrary))
            return L"无法建立共享库：" + error + workerLibrary;
        const Config config = origin_->GetConfig();
        library_ = LibraryAt(config.sharedLibraryPath, config.sharedLibraryId);
        if (library_.root.filename() != L"RenderMesh" ||
            worker_->GetConfig().sharedLibraryId != library_.id)
            return L"两台电脑没有连接到同一个共享库";
        if (!origin_->AddManualPeer(
                "127.0.0.1:" + std::to_string(worker_->GetConfig().httpPort), error))
            return error;
        if (!WaitUntil([&] {
                return origin_->LibraryState().Online() && worker_->LibraryState().Online() &&
                    WorkerIsReady();
            }, 15))
            return L"共享库没有上线：" + origin_->LibraryState().message;
        return {};
    }

    bool WorkerIsReady() const {
        for (const auto& peer : origin_->Peers())
            if (peer.nodeId == "library-worker")
                return peer.libraryReady && peer.libraryId == library_.id &&
                    !peer.supportsProjectCache;
        return false;
    }

    std::string Submit(const std::string& name, std::wstring& error, int firstFrame = 1) {
        PreflightReport report;
        if (!local_ && !origin_->BeginLibraryPreparation(report.library, error)) return {};
        report.passed = true;
        report.software = "blender";
        report.sourceProject = projects_ / L"shot.blend";
        report.preparedProject = report.sourceProject;
        report.sceneName = "Scene";
        report.softwareVersion = "5.2";
        report.renderEngine = "CYCLES";
        report.outputFormat = "PNG";
        report.outputExtension = ".png";
        report.frameStart = firstFrame;
        report.frameEnd = 12;
        for (int frame = firstFrame; frame <= 12; ++frame)
            report.primaryOutputs[frame] =
                projects_ / L"render" / (L"img_" + std::to_wstring(frame) + L".png");
        OutputTarget target;
        target.id = "output-0";
        target.name = "File Output";
        target.directory = projects_ / L"render" / L"AOV";
        target.sceneName = "Scene";
        target.nodePath = {0};
        report.compositorOutputs.push_back(target);
        if (!local_) report.library.assets.push_back(projects_ / L"tex" / L"wood.png");
        return origin_->CreatePreparedDraft(name, report, error);
    }

    bool WaitStage(const std::string& id, JobStage stage, int seconds) const {
        return WaitUntil([&] {
            const auto job = origin_->FindJob(id);
            return job && job->stage == stage;
        }, seconds);
    }

    std::wstring Describe(const std::string& id) const {
        const auto job = origin_->FindJob(id);
        if (!job) return L"任务不存在";
        std::wstring text = L"stage=" + std::to_wstring(static_cast<int>(job->stage));
        for (const auto& frame : job->frames)
            text += L"; " + std::to_wstring(frame.frame) + L"=" +
                std::to_wstring(static_cast<int>(frame.state)) +
                (frame.error.empty() ? L"" : L" " + Utf8ToWide(frame.error));
        for (const auto& transfer : job->projectTransfers)
            text += L"; " + Utf8ToWide(transfer.nodeName + "=" + transfer.error);
        return text;
    }

    // Submits a job and renders its test frame.
    std::string StartJob(const std::string& name, int lastFrame, std::wstring& error) {
        const std::string id = Submit(name, error);
        if (id.empty()) return {};
        if (!WaitStage(id, JobStage::ReadyToConfigure, 15) ||
            !origin_->ConfigureAndStartTest(id, 1, lastFrame, 1, 2, L"1", error) ||
            !WaitStage(id, JobStage::TestCompleted, 20)) {
            error += L" " + Describe(id);
            return {};
        }
        return id;
    }

    std::wstring RenderInPlace() {
        std::wstring error;
        const std::string id = StartJob("shot 010", 6, error);
        if (id.empty()) return L"NAS 任务没有完成测试帧：" + error;
        // The artist keeps working on the original; the job keeps its version.
        WriteFileText(projects_ / L"shot.blend", "PROJECT-V2-EDITED");
        if (!origin_->StartFullRender(id, error)) return error;
        if (origin_->SourceChangeNotice(id).empty()) return L"没有提示原工程已更新";
        if (!WaitStage(id, JobStage::Completed, 30))
            return L"NAS 任务没有完成：" + Describe(id);
        const auto job = origin_->FindJob(id);
        bool worker = false;
        const fs::path folder = library_.OutputsDir() / Utf8ToWide("shot 010-" + id.substr(0, 6));
        for (const auto& frame : job->frames) {
            worker = worker || frame.assignedNodeId == "library-worker";
            const std::string number = std::to_string(frame.frame);
            if (frame.output != folder / Utf8ToWide("img_" + number + ".png") ||
                ReadFileText(frame.output) != "PROJECT-V1 frame " + number)
                return L"输出位置或工程版本不正确：" + frame.output.wstring();
            if (!fs::is_regular_file(folder / L"AOV" / Utf8ToWide("pass_" + number + ".exr")))
                return L"合成器输出没有写到任务文件夹";
        }
        if (!worker) return L"远端电脑没有参与 NAS 渲染：" + Describe(id);
        std::error_code ignored;
        const fs::path work = library_.JobDir(id) / L"work";
        if (!WaitUntil([&] { return !fs::exists(work) || fs::is_empty(work, ignored); }, 5))
            return L"NAS 临时文件没有清理";
        for (const wchar_t* node : {L"origin", L"worker"}) {
            const auto leftovers = LocalLeftovers(root_ / node);
            if (!leftovers.empty())
                return L"本机留下了工程或图片：" + leftovers.front().wstring();
        }
        if (!WaitUntil([&] { return fs::is_regular_file(library_.JobDir(id) / L"job.json"); }, 20))
            return L"任务记录没有写入共享库";
        finished_ = id;
        WriteFileText(projects_ / L"shot.blend", "PROJECT-V1");
        // A restart reads the same paths back.
        ConfigStore store(root_ / L"origin");
        const Config config = store.Load();
        NodeApp reopened(std::move(store), config, true);
        const auto stored = reopened.FindJob(id);
        if (!stored || !stored->Library() || stored->outputDirectory != job->outputDirectory ||
            stored->preparedProject != job->preparedProject ||
            stored->frames.front().output != job->frames.front().output)
            return L"NAS 任务记录重新读取后路径不一致";
        return {};
    }

    bool WaitForText(const std::string& id, const wchar_t* text, int seconds) const {
        return WaitUntil([&] {
            return origin_->Waiting(id).reason.find(text) != std::wstring::npos;
        }, seconds);
    }

    bool Share(NodeApp& node, bool enabled, std::wstring& error) const {
        Config config = node.GetConfig();
        config.shareEnabled = enabled;
        if (!node.UpdateConfig(std::move(config), error)) return false;
        return WaitUntil([&] {
            for (const auto& peer : origin_->Peers())
                if (peer.nodeId == "library-worker") return peer.shareEnabled == enabled;
            return false;
        }, 20);
    }

    // A test frame 0, or a job without a usable computer, once stopped every
    // job that was submitted later.
    std::wstring NeverBlockOtherJobs() {
        std::wstring error;
        const std::string zero = Submit("frame zero", error, 0);
        if (zero.empty() || !WaitStage(zero, JobStage::ReadyToConfigure, 15) ||
            !origin_->ConfigureAndStartTest(zero, 0, 6, 1, 2, L"0,1,3", error) ||
            !WaitStage(zero, JobStage::TestCompleted, 20))
            return L"测试帧含第 0 帧的任务没有完成：" + error + Describe(zero);
        const std::string first = Submit("waits", error), second = Submit("goes on", error);
        if (first.empty() || second.empty() ||
            !WaitStage(first, JobStage::ReadyToConfigure, 15) ||
            !WaitStage(second, JobStage::ReadyToConfigure, 15))
            return L"无法准备排队测试：" + error;
        // The first job waits for the other computer; the second needs none.
        if (!Share(*worker_, false, error) ||
            !origin_->ConfigureAndStartTest(first, 1, 4, 1, 2, L"1,2", error) ||
            !origin_->ConfigureAndStartTest(second, 1, 4, 1, 2, L"1", error) ||
            !origin_->SetJobParticipants(second, {}, error))
            return L"无法开始排队测试：" + error + Describe(second);
        if (!WaitStage(second, JobStage::TestCompleted, 20))
            return L"前一个任务在等待时，后面的任务也被堵住：" + Describe(second);
        if (origin_->FindJob(first)->stage != JobStage::Testing ||
            !WaitForText(first, L"共享", 5))
            return L"没有说明任务为什么等待：" + origin_->Waiting(first).reason;
        if (!Share(*worker_, true, error) || !WaitStage(first, JobStage::TestCompleted, 30))
            return L"电脑恢复共享后任务没有继续：" + error + Describe(first);
        if (!origin_->Waiting(first).reason.empty()) return L"完成的任务仍显示等待";
        for (const auto& id : {zero, first, second})
            if (!origin_->DeleteJob(id, error)) return error;
        return {};
    }

    std::wstring RejectBadResults() {
        http::Client client("127.0.0.1", origin_->GetConfig().httpPort);
        const http::Headers headers = {{"X-RM-Token", origin_->GetConfig().clusterToken}};
        auto post = [&](const json& body) {
            const auto response =
                client.Post("/v6/library/result", headers, body.dump(), "application/json");
            return response ? response->status : 0;
        };
        json body = {{"task", finished_ + "-2"}, {"package", "stale"}, {"attempt", "stale"},
                     {"outcome", "completed"},
                     {"artifacts", {{{"logical", "primary"}, {"file", "work/stale/x.png"}}}}};
        if (post(body) != 409) return L"过期的结果没有被拒绝";
        body["artifacts"][0]["file"] = "work/stale/../../../x.png";
        if (post(body) != 422) return L"越界的结果路径没有被拒绝";
        Peer legacy;
        legacy.supportsProjectCache = true;
        if (PeerAcceptsJob(*origin_->FindJob(finished_), legacy))
            return L"NAS 任务会被派给不支持的旧版本";
        return {};
    }

    // The mock renderer fails this frame the given number of times.
    void Fail(int frame, int times) const {
        WriteFileText(FaultFile(frame), std::to_string(times));
    }
    fs::path FaultFile(int frame) const {
        return library_.root.parent_path() / (L"mock-fault-" + std::to_wstring(frame) + L".txt");
    }

    // Failed frames get three new tries on other computers, frames behind them
    // in the package do not fail, and all of it needs nobody who watches.
    // Both computers are in the middle of a frame that takes very long.
    std::wstring RenderLongFrames(const std::string& id) {
        std::wstring error;
        gMockFrameTime = 60000;
        const bool rendering = origin_->StartFullRender(id, error) && WaitUntil([&] {
            return origin_->CurrentActivity().rendering && worker_->CurrentActivity().rendering;
        }, 30);
        gMockFrameTime = 150;
        return rendering ? std::wstring{}
                         : L"两台电脑没有同时开始渲染：" + error + Describe(id);
    }

    bool BothAreFree(int seconds) const {
        return WaitUntil([&] {
            return origin_->AssignedCount() == 0 && worker_->AssignedCount() == 0;
        }, seconds);
    }

    // Closing the switch, or "stop --now", does not wait for the current frame.
    std::wstring StopAtOnce(const std::string& name) {
        std::wstring error;
        const std::string id = StartJob(name, 12, error);
        if (id.empty()) return L"无法准备立即停止的测试：" + error;
        if (error = RenderLongFrames(id); !error.empty()) return error;
        Config config = worker_->GetConfig();
        config.shareEnabled = false;  // as the switch does
        if (!worker_->UpdateConfig(std::move(config), error) ||
            !origin_->PauseRendering(true, error))
            return L"不能停止本机渲染：" + error;
        if (!BothAreFree(5)) return L"关闭开关后没有立即停止渲染：" + Describe(id);
        if (!WaitForText(id, L"本机已停止渲染", 10))
            return L"没有说明本机已停止渲染：" + origin_->Waiting(id).reason;
        SleepMilliseconds(1500);
        if (origin_->AssignedCount() || worker_->AssignedCount() ||
            ConfigStore(root_ / L"origin").Load().renderPaused != true)
            return L"停止渲染后又接了新的帧";
        if (!worker_->PauseRendering(false, error) || !worker_->GetConfig().shareEnabled)
            return L"恢复渲染后没有恢复共享：" + error;
        if (!WaitStage(id, JobStage::Completed, 60))
            return L"放回队列的帧没有由其他电脑渲染完：" + Describe(id);
        for (const auto& frame : origin_->FindJob(id)->frames)
            if (frame.autoRetries || frame.assignedNodeId != "library-worker")
                return L"立即停止被算成了失败，或停止的电脑仍在渲染：" + Describe(id);
        if (!origin_->PauseRendering(false, error) || origin_->GetConfig().renderPaused ||
            !origin_->GetConfig().shareEnabled)
            return L"本机没有恢复渲染：" + error;

        // Somebody opens the switch again at once: still no failed frame.
        const std::string toggled = StartJob(name + " toggled", 8, error);
        if (toggled.empty()) return L"无法准备快速开关的测试：" + error;
        if (error = RenderLongFrames(toggled); !error.empty()) return error;
        for (NodeApp* node : {origin_.get(), worker_.get()}) {
            if (!node->PauseRendering(true, error)) return error;
            SleepMilliseconds(130);
            if (!node->PauseRendering(false, error)) return error;
        }
        if (!WaitStage(toggled, JobStage::Completed, 60))
            return L"快速关闭再打开后任务没有完成：" + Describe(toggled);
        for (const auto& frame : origin_->FindJob(toggled)->frames)
            if (frame.autoRetries) return L"快速关闭再打开被算成了失败：" + Describe(toggled);

        const std::string stopped = StartJob(name + " again", 12, error);
        if (stopped.empty()) return L"无法准备强制停止任务的测试：" + error;
        if (error = RenderLongFrames(stopped); !error.empty()) return error;
        if (!origin_->StopJob(stopped, error, true)) return error;
        if (!BothAreFree(5)) return L"强制停止任务后电脑还在渲染：" + Describe(stopped);
        if (origin_->FindJob(stopped)->stage != JobStage::Stopped)
            return L"强制停止后任务状态不对：" + Describe(stopped);
        if (!origin_->ResumeStoppedJob(stopped, error) ||
            !WaitStage(stopped, JobStage::Completed, 60))
            return L"强制停止的任务不能继续：" + error + Describe(stopped);
        for (const auto& job : {id, toggled, stopped})
            if (!origin_->DeleteJob(job, error)) return error;
        return {};
    }

    // The same with projects that are copied to the computers.
    std::wstring StopAtOnceInLocalMode() {
        std::wstring error;
        if (!worker_->UseLocalStorage(error)) return error;
        if (!WaitUntil([&] {
                for (const auto& peer : origin_->Peers())
                    if (peer.nodeId == "library-worker")
                        return peer.supportsProjectCache && peer.shareEnabled;
                return false;
            }, 30))
            return L"切换到本地模式后电脑没有重新连接";
        local_ = true;
        error = StopAtOnce("local stop");
        return error.empty() ? error : L"本地模式：" + error;
    }

    // The files of this computer move to another folder in the middle of a job.
    std::wstring MoveLocalFiles() {
        std::wstring error, message;
        const fs::path before = origin_->ProjectStorageDir();
        const fs::path after = root_ / L"origin local files";
        if (origin_->CheckStorageDestination(L"\\\\nas\\media\\local", error))
            return L"本机文件可以放到 NAS 上";
        if (!origin_->CheckStorageDestination(after, error)) return error;
        const std::string id = Submit("move local files", error);
        if (id.empty() || !WaitStage(id, JobStage::ReadyToConfigure, 15) ||
            !origin_->ConfigureAndStartTest(id, 1, 12, 1, 3, L"1", error, {}, true) ||
            !WaitUntil([&] { return origin_->AssignedCount() > 0; }, 30))
            return L"本机没有开始渲染：" + error + Describe(id);
        std::atomic<bool> cancel = true;
        if (origin_->HoldWork(&cancel)) return L"等待本机渲染时不能取消";
        cancel = false;
        if (!origin_->HoldWork(&cancel) || origin_->AssignedCount() != 1)
            return L"没有等到本机渲染完手上的帧";
        origin_->Stop();
        const bool moved = origin_->MigrateProjectStorage(after, {}, &cancel, message);
        origin_->ReleaseWork();
        if (!origin_->Start(error) || !moved)
            return L"本机文件没有移到新位置：" + message + error;
        if (origin_->ProjectStorageDir() != after || fs::exists(before / L"jobs") ||
            !fs::is_directory(after / L"jobs"))
            return L"本机文件的位置没有切换：" + message;
        if (!WaitStage(id, JobStage::Completed, 90))
            return L"移动本机文件后任务没有完成：" + Describe(id);
        for (const auto& frame : origin_->FindJob(id)->frames)
            if (frame.autoRetries != 0) return L"移动本机文件让帧失败了：" + Describe(id);
        if (!WaitUntil([&] { return origin_->LibraryState().Online() && WorkerIsReady(); }, 30))
            return L"移动本机文件后电脑没有重新连接";
        return {};
    }

    std::wstring RetryFailedFrames() {
        std::wstring error;
        const std::string id = Submit("retries", error);
        Fail(1, 1);
        Fail(3, 2);
        if (id.empty() || !WaitStage(id, JobStage::ReadyToConfigure, 15) ||
            !origin_->ConfigureAndStartTest(id, 1, 8, 1, 4, L"1", error, {}, true) ||
            !WaitStage(id, JobStage::Completed, 60))
            return L"失败的帧没有自动重试，或测试帧完成后没有自动全速渲染：" + error +
                Describe(id);
        const auto job = origin_->FindJob(id);
        for (const auto& frame : job->frames) {
            const int expected = frame.frame == 1 ? 1 : frame.frame == 3 ? 2 : 0;
            if (frame.autoRetries != expected)
                return L"第 " + std::to_wstring(frame.frame) + L" 帧自动重试了 " +
                    std::to_wstring(frame.autoRetries) + L" 次，应为 " + std::to_wstring(expected);
        }
        if (job->frames[2].assignedNodeId == job->frames[2].failedNodeId)
            return L"失败的帧又分给了同一台电脑";

        // A frame that always fails ends as failed, with its reason in the log.
        const std::string broken = Submit("broken frame", error);
        Fail(2, 100);
        if (broken.empty() || !WaitStage(broken, JobStage::ReadyToConfigure, 15) ||
            !origin_->ConfigureAndStartTest(broken, 1, 6, 1, 3, L"1", error) ||
            // The start may come before the test frame is complete.
            !origin_->StartFullRender(broken, error) ||
            !WaitStage(broken, JobStage::Failed, 60))
            return L"一直失败的帧没有结束：" + error + Describe(broken);
        const auto failed = origin_->FindJob(broken);
        for (const auto& frame : failed->frames)
            if (frame.state != (frame.frame == 2 ? TaskState::Failed : TaskState::Completed) ||
                frame.autoRetries != (frame.frame == 2 ? 3 : 0))
                return L"失败影响了其他帧，或重试次数不对：" + Describe(broken);
        if (ReadFileText(FaultFile(2)) != "96") return L"失败的帧不是正好渲染四次";
        const std::string log = ReadFileText(CurrentLogPath());
        if (!CurrentLogPath().empty() &&
            (log.find("frame failed; job=" + broken) == std::string::npos ||
             (log.find("error=RuntimeError: mock fault\r") == std::string::npos &&
              log.find("error=RuntimeError: mock fault;") == std::string::npos)))
            return L"日志里没有失败的帧和原因";
        // A new try by hand works as before.
        fs::remove(FaultFile(2));
        if (!origin_->RetryFailedFrames(broken, error) ||
            !WaitStage(broken, JobStage::Completed, 30) ||
            origin_->FindJob(broken)->frames[1].autoRetries != 0)
            return L"手动重试没有完成：" + error + Describe(broken);

        // Without --then-start, the job stops after the test frames.
        const std::string stops = StartJob("stops", 4, error);
        if (stops.empty()) return L"测试帧没有完成：" + error;
        SleepMilliseconds(700);
        if (origin_->FindJob(stops)->stage != JobStage::TestCompleted)
            return L"没有等待确认就开始了全速渲染";
        for (int frame : {1, 3}) fs::remove(FaultFile(frame));
        for (const auto& key : {id, broken, stops})
            if (!origin_->DeleteJob(key, error)) return error;
        return {};
    }

    std::wstring StopOnChangedAsset() {
        std::wstring error;
        const std::string id = StartJob("changed", 12, error);
        if (id.empty()) return L"素材变更测试没有开始：" + error;
        WriteFileText(projects_ / L"tex" / L"wood.png", "TEXTURE-V2-LONGER");
        if (!origin_->StartFullRender(id, error)) return error;
        if (!WaitStage(id, JobStage::Failed, 30))
            return L"素材被修改后任务没有停止：" + Describe(id);
        size_t explained = 0;
        const auto stopped = origin_->FindJob(id);
        for (const auto& frame : stopped->frames)
            explained += frame.error.find(WideToUtf8(L"被修改")) != std::string::npos;
        if (!explained) return L"没有说明素材被修改：" + Describe(id);
        WriteFileText(projects_ / L"tex" / L"wood.png", "TEXTURE-V1");
        return {};
    }

    std::wstring PauseWhileAway() {
        std::wstring error;
        const std::string id = StartJob("outage", 12, error);
        if (id.empty()) return L"断线测试没有开始：" + error;
        const fs::path away = share_ / L"RenderMesh-away";
        if (!origin_->StartFullRender(id, error)) return error;
        // Take the library away between two files that are in use.
        if (!WaitUntil([&] {
                std::error_code renameError;
                fs::rename(library_.root, away, renameError);
                return !renameError;
            }, 15))
            return L"无法模拟 NAS 断开";
        const bool noticed = WaitUntil([&] { return !origin_->LibraryState().Online(); }, 10);
        SleepMilliseconds(2500);
        const auto paused = origin_->FindJob(id);
        size_t completed = 0, failed = 0;
        for (const auto& frame : paused->frames) {
            completed += frame.state == TaskState::Completed;
            failed += frame.state == TaskState::Failed;
        }
        PreflightReport blocked;
        const bool refused = !origin_->BeginLibraryPreparation(blocked.library, error);
        const bool recreated = fs::exists(library_.root);
        std::error_code restoreError;
        if (recreated) RemoveTree(library_.root);
        fs::rename(away, library_.root, restoreError);
        if (restoreError) return L"无法恢复模拟的 NAS";
        if (!noticed || !refused) return L"NAS 断开没有被发现";
        if (failed || completed == paused->frames.size())
            return L"NAS 断开时任务没有暂停：" + Describe(id);
        for (const wchar_t* node : {L"origin", L"worker", L"origin local files"})
            if (const auto leftovers = LocalLeftovers(root_ / node); !leftovers.empty())
                return L"NAS 断开后写到了本机：" + leftovers.front().wstring();
        if (!WaitStage(id, JobStage::Completed, 60))
            return L"NAS 恢复后任务没有继续：" + Describe(id);
        deleted_ = id;
        return {};
    }

    std::wstring DeleteOnlyOwnFiles() {
        std::wstring error;
        const fs::path images = origin_->FindJob(deleted_)->outputDirectory;
        // Another computer owns this one.
        if (RetireLibraryJob(library_, finished_, "library-worker", error))
            return L"删掉了别的电脑提交的任务";
        if (!origin_->DeleteJob(deleted_, error)) return error;
        if (!WaitUntil([&] { return !fs::exists(library_.JobDir(deleted_)); }, 10))
            return L"任务文件没有从共享库删除";
        if (!fs::is_regular_file(images / L"img_1.png") ||
            !fs::is_regular_file(library_.JobDir(finished_) / L"project.json") ||
            !fs::is_regular_file(projects_ / L"shot.blend") ||
            !fs::is_regular_file(projects_ / L"tex" / L"wood.png"))
            return L"删除任务时误删了成片、原工程或其他任务";
        if (!origin_->UseLocalStorage(error) || origin_->GetConfig().UsesLibrary() ||
            !origin_->FindJob(finished_))
            return L"切换回本地模式失败";
        return {};
    }

    fs::path root_, share_, projects_;
    SharedLibrary library_;
    std::unique_ptr<NodeApp> origin_, worker_;
    std::string finished_, deleted_;
    bool local_ = false;
};

}  // namespace

std::wstring CheckCompanyDefaults() {
    struct Case {
        const char* text;
        const wchar_t* library;
    };
    const Case cases[] = {
        {"shared_library = \\\\nas\\media\\Farm\n", L"\\\\nas\\media\\Farm"},
        {"\xEF\xBB\xBF# note\r\n[RenderMesh]\r\nshared_library=\"//nas/media/\xE5\xBA\x93\"\r\n",
#ifdef _WIN32
         L"\\\\nas\\media\\\u5E93"},
        {"shared_library=Z:\\Farm", L"Z:\\Farm"},
#else
         L"//nas/media/\u5E93"},
        {"shared_library=Z:\\Farm", L""},  // a drive letter names no server
        {"shared_library=smb://nas/media/Farm", L"smb://nas/media/Farm"},
        {"shared_library=/Volumes/media/Farm/", L"/Volumes/media/Farm/"},
#endif
        {"", L""},
        {"shared_library=\nother=1", L""},
        {"shared_library=Farm", L""},
        {"shared_library=\\\\nas\\media\\\xB9\xB2", L""},
    };
    for (const auto& value : cases) {
        const CompanyDefaults result = ParseCompanyDefaults(value.text);
        if (result.library.wstring() != value.library ||
            result.error.empty() != (*value.library != 0))
            return L"company file read as " + result.library.wstring() + L" / " + result.error;
    }
    if (ReadCompanyDefaults().Present())
        return L"a company file is next to the test program";
    return {};
}

bool RunLibrarySelfTest(const fs::path& root, std::wstring& report) {
    std::wstring error = CheckPaths(root);
    if (error.empty()) error = CheckCompanyDefaults();
    if (error.empty()) error = CheckTemporaryFolder(root);
    if (error.empty()) {
        AllowLocalLibraryForSelfTest(true);
        error = TestFarm(root).Run();
        AllowLocalLibraryForSelfTest(false);
    }
    if (error.empty()) return true;
    report = L"NAS 模式自检失败：" + error;
    return false;
}

}  // namespace rm

#endif  // RM_DEV_TOOLS
