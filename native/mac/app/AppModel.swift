// Main-thread state of the application. RMNode owns the farm node.

import AppKit
import SwiftUI
import UniformTypeIdentifiers

enum Page: String, CaseIterable, Identifiable {
    case computers, jobs, contributions
    var id: String { rawValue }

    var title: String {
        switch self {
        case .computers: return "电脑"
        case .jobs: return "渲染任务"
        case .contributions: return "本机贡献"
        }
    }

    var symbol: String {
        switch self {
        case .computers: return "desktopcomputer"
        case .jobs: return "film.stack"
        case .contributions: return "clock.arrow.circlepath"
        }
    }

    var shortcut: KeyEquivalent {
        switch self {
        case .computers: return "1"
        case .jobs: return "2"
        case .contributions: return "3"
        }
    }
}

struct Notice: Identifiable {
    let id = UUID()
    let title: String
    let message: String
}

/// A long operation that covers the window with progress and a cancel button.
struct Activity: Equatable {
    enum Kind { case reading, saving, migrating }
    var kind: Kind
    var title: String
    var detail: String
    var cancelling = false
}

struct ImportWarning: Identifiable {
    let id = UUID()
    let project: URL
    let name: String
    let message: String
}

struct FrameReference: Codable, Hashable {
    let job: String
    let frame: String
}

struct JobSheet: Identifiable {
    enum Kind { case configure, hosts }
    let kind: Kind
    let job: String
    var id: String { "\(kind)-\(job)" }
}

@MainActor
final class AppModel: ObservableObject {
    static let shared = AppModel()

    @Published var page: Page = .computers
    @Published private(set) var overview: RMOverview?
    @Published private(set) var computers: [RMComputer] = []
    @Published private(set) var jobs: [RMJob] = []
    @Published private(set) var contributions: [RMContribution] = []
    @Published private(set) var selectedJob: RMJob?
    @Published private(set) var settings: RMSettings?
    @Published var jobSelection: Set<String> = [] {
        didSet { if jobSelection != oldValue { refreshSelectedJob() } }
    }

    @Published var notice: Notice?
    @Published var importWarning: ImportWarning?
    @Published var activity: Activity?
    @Published var sheet: JobSheet?
    @Published var showsBlenderInstaller = false
    @Published private(set) var progress = -1.0
    /// Result of the project check for jobs added since the program started.
    private(set) var importNotes: [String: String] = [:]

    let node = RMNode.shared
    private(set) var running = false
    private var startupProblem: Notice?
    private var jobRevision: UInt64 = 0
    private var timer: Timer?
    private var activityToken: NSObjectProtocol?
    private var ticks = 0

    // MARK: Life cycle

    func start() {
        guard !running, startupProblem == nil else { return }
        var busy: ObjCBool = false
        if let error = node.start(withBusy: &busy) {
            if busy.boolValue { activateRunningCopy() }
            startupProblem = Notice(title: "无法启动 RenderMesh", message: error)
            return
        }
        running = true
        // App Nap would slow down discovery and the scheduler.
        activityToken = ProcessInfo.processInfo.beginActivity(
            options: [.userInitiatedAllowingIdleSystemSleep], reason: "RenderMesh node")
        node.changed = { [weak self] in MainActor.assumeIsolated { self?.refresh() } }
        settings = node.settings()
        refresh()
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
        if let settings, settings.launchAtLogin != LoginItem.isEnabled {
            // The user can change the login item in System Settings.
            settings.launchAtLogin = LoginItem.isEnabled
            _ = node.save(settings)
        }
    }

    func stop() {
        timer?.invalidate()
        if running { node.stop() }
        running = false
    }

    func presentStartupProblem() {
        guard let problem = startupProblem else {
            if let overview, !overview.rendererReady { showsBlenderInstaller = true }
            return
        }
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = problem.title
        alert.informativeText = problem.message
        alert.addButton(withTitle: "退出")
        alert.runModal()
        NSApp.terminate(nil)
    }

    private func activateRunningCopy() {
        let current = NSRunningApplication.current
        guard let identifier = Bundle.main.bundleIdentifier else { return }
        let others = NSRunningApplication.runningApplications(withBundleIdentifier: identifier)
        if let other = others.first(where: { $0 != current }) {
            other.activate()
            exit(0)
        }
    }

    var openMainWindow: (() -> Void)?

    func showMainWindow() {
        NSApp.setActivationPolicy(.regular)
        openMainWindow?()
        NSApp.activate(ignoringOtherApps: true)
    }

    var startsHidden: Bool { settings?.launchHidden ?? false }
    var quitsOnClose: Bool { settings?.quitOnClose ?? false }

    // MARK: Refresh

    private func tick() {
        ticks += 1
        if activity != nil { progress = node.operationProgress }
        // Peers expire and idle time changes without a notification.
        if ticks % 2 == 0 || activity != nil { refresh() }
    }

    func refresh() {
        guard running else { return }
        overview = node.overview()
        computers = node.computers()
        let revision = node.jobRevision()
        let transferring = jobs.contains { $0.stage == .uploading }
        if revision != jobRevision || transferring || jobs.isEmpty {
            jobRevision = revision
            jobs = node.jobs()
            let known = Set(jobs.map(\.identifier))
            if !jobSelection.isSubset(of: known) { jobSelection.formIntersection(known) }
            refreshSelectedJob()
        }
        if page == .contributions { refreshContributions() }
    }

    func refreshContributions() {
        guard running else { return }
        contributions = node.contributions()
    }

    private func refreshSelectedJob() {
        guard running else { return }
        selectedJob = jobSelection.count == 1 ? node.job(jobSelection.first!) : nil
    }

    func reloadSettings() { settings = node.settings() }

    // MARK: Appearance

    var colorScheme: ColorScheme? {
        switch settings?.theme {
        case "light": return .light
        case "dark": return .dark
        default: return nil
        }
    }

    var menuBarSymbol: String {
        guard let overview else { return "exclamationmark.triangle" }
        if !overview.rendererReady || overview.failedJobs > 0 { return "exclamationmark.square" }
        if overview.assignedFrames > 0 || overview.activeJobs > 0 { return "square.grid.3x3.fill" }
        return overview.sharing ? "square.grid.3x3.square" : "square.grid.3x3"
    }

    // MARK: Actions

    /// Shows the error of an operation; returns true when there was none.
    @discardableResult
    func report(_ title: String, _ error: String?) -> Bool {
        if let error { notice = Notice(title: title, message: error) }
        refresh()
        return error == nil
    }

    func setSharing(_ sharing: Bool) {
        report("无法更改算力共享", node.setSharing(sharing))
        reloadSettings()
    }

    func revealLog() {
        guard let path = settings?.logPath else { return }
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
    }

    // MARK: Import

    static let projectType = UTType(filenameExtension: "blend") ?? .data
    var canImport: Bool { running && activity == nil && sheet == nil }

    func chooseProject() {
        let panel = NSOpenPanel()
        panel.title = "选择 Blender 工程"
        panel.prompt = "添加"
        panel.allowedContentTypes = [Self.projectType]
        panel.allowsMultipleSelection = false
        if panel.runModal() == .OK, let url = panel.url { importProjects([url]) }
    }

    @discardableResult
    func importProjects(_ urls: [URL]) -> Bool {
        let projects = urls.filter { $0.pathExtension.lowercased() == "blend" }
        guard let project = projects.first, canImport else {
            if projects.isEmpty && !urls.isEmpty {
                notice = Notice(title: "无法读取工程", message: "请选择或拖入 .blend 工程文件。")
            }
            return false
        }
        beginImport(project, name: project.deletingPathExtension().lastPathComponent,
                    ignoreWarnings: false)
        if projects.count > 1 {
            notice = Notice(title: "一次添加一个工程",
                            message: "已使用第一个文件：\(project.lastPathComponent)")
        }
        return true
    }

    func beginImport(_ project: URL, name: String, ignoreWarnings: Bool) {
        if !NSApp.windows.contains(where: { $0.canBecomeMain && $0.isVisible }) { showMainWindow() }
        page = .jobs
        progress = -1
        activity = Activity(kind: .reading, title: "正在读取并检查工程",
                            detail: "\(project.lastPathComponent) · 大型工程可能需要数十秒")
        node.importProject(project, name: name, ignoreWarnings: ignoreWarnings) { [weak self] result in
            guard let self else { return }
            self.activity = nil
            if let job = result.jobIdentifier {
                self.importNotes[job] = result.message
                self.refresh()
                self.jobSelection = [job]
                self.sheet = JobSheet(kind: .configure, job: job)
            } else if result.cancelled {
                return
            } else if result.canIgnoreWarnings {
                self.importWarning = ImportWarning(project: project, name: name,
                                                   message: result.message)
            } else {
                self.notice = Notice(title: "无法添加工程", message: result.message)
            }
        }
    }

    func cancelActivity() {
        activity?.cancelling = true
        node.cancelOperation()
    }

    // MARK: Jobs

    func startFullRender(_ identifiers: some Collection<String>) {
        let ready = jobs.filter { identifiers.contains($0.identifier) && $0.stage == .testCompleted }
        for job in ready where !report("无法开始全速渲染", node.startJob(job.identifier)) { return }
        if ready.count < identifiers.count && identifiers.count > 1 {
            notice = Notice(title: "已开始 \(ready.count) 个任务",
                            message: "其余 \(identifiers.count - ready.count) 个任务尚未完成测试，已跳过。")
        }
    }

    func delete(_ identifiers: some Collection<String>) {
        let problems = identifiers.compactMap { node.deleteJob($0) }
        jobSelection.subtract(identifiers)
        report("部分任务没有删除", problems.isEmpty ? nil : problems.joined(separator: "\n"))
    }

    func saveCopy(of job: RMJob) {
        let panel = NSOpenPanel()
        panel.title = "选择另存位置"
        panel.prompt = "另存到这里"
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        guard panel.runModal() == .OK, let folder = panel.url else { return }
        progress = -1
        activity = Activity(kind: .saving, title: "正在另存渲染结果", detail: job.name)
        node.saveJob(job.identifier, toFolder: folder) { [weak self] error in
            self?.activity = nil
            if self?.report("另存失败", error) == true {
                NSWorkspace.shared.activateFileViewerSelecting([folder])
            }
        }
    }

    // MARK: Storage

    func chooseStorageFolder() {
        let panel = NSOpenPanel()
        panel.title = "选择新的工程存储文件夹"
        panel.message = "请选择一个空文件夹。现有工程和缓存会复制过去，校验后再切换。"
        panel.prompt = "移动到这里"
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        guard panel.runModal() == .OK, let folder = panel.url else { return }
        progress = 0
        activity = Activity(kind: .migrating, title: "正在移动工程存储",
                            detail: "节点服务会短暂停止；校验完成前不会切换文件夹。")
        node.moveStorage(to: folder) { [weak self] ok, message in
            self?.activity = nil
            self?.reloadSettings()
            self?.notice = Notice(title: ok ? "工程存储已移动" : "没有移动工程存储", message: message)
        }
    }
}
