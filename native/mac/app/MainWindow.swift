import SwiftUI

struct MainWindow: View {
    static let identifier = "main"
    @EnvironmentObject private var model: AppModel
    @Environment(\.openWindow) private var openWindow
    @Environment(\.openSettings) private var openSettings
    @State private var dropTargeted = false

    var body: some View {
        NavigationSplitView {
            Sidebar()
                .navigationSplitViewColumnWidth(min: 190, ideal: 210, max: 280)
        } detail: {
            Group {
                switch model.page {
                case .computers: ComputersPage()
                case .jobs: JobsPage()
                case .contributions: ContributionsPage()
                }
            }
            .navigationTitle(model.page.title)
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    Button { model.chooseProject() } label: {
                        Label("添加工程", systemImage: "plus")
                    }
                    .help("选择 .blend 工程，也可以直接拖入窗口")
                    .disabled(!model.canImport)
                }
            }
        }
        .frame(minWidth: 900, minHeight: 560)
        .dropDestination(for: URL.self) { urls, _ in
            model.importProjects(urls)
        } isTargeted: { dropTargeted = $0 && model.canImport }
        .overlay { if dropTargeted { DropOverlay() } }
        .overlay { if let activity = model.activity { ActivityOverlay(activity: activity) } }
        .animation(.easeOut(duration: 0.15), value: dropTargeted)
        .sheet(item: $model.sheet) { sheet in
            switch sheet.kind {
            case .configure: ConfigureJobSheet(jobIdentifier: sheet.job)
            case .hosts: HostsSheet(jobIdentifier: sheet.job)
            }
        }
        .sheet(isPresented: $model.showsBlenderInstaller) { BlenderInstallerSheet() }
        .sheet(isPresented: $model.showsStorageSetup) { StorageSetupSheet() }
        .alert(item: $model.notice) { notice in
            Alert(title: Text(notice.title), message: Text(notice.message),
                  dismissButton: .default(Text("好")))
        }
        .sheet(item: $model.importWarning) { ImportWarningSheet(warning: $0) }
        .onAppear(perform: openDevelopmentView)
    }
}

extension MainWindow {
    private func openDevelopmentView() {
        guard !RMNode.developmentView.isEmpty else { return }
        model.page = .jobs
        guard let job = model.jobs.first else {
            model.showsBlenderInstaller = RMNode.developmentView == "installer"
            model.showsStorageSetup = RMNode.developmentView == "storage"
            return
        }
        model.jobSelection = [job.identifier]
        switch RMNode.developmentView {
        case "hosts": model.sheet = JobSheet(kind: .hosts, job: job.identifier)
        case "configure": model.sheet = JobSheet(kind: .configure, job: job.identifier)
        case "installer": model.showsBlenderInstaller = true
        case "settings": openSettings()
        case "log":
            if let frame = model.selectedJob?.frames.first {
                openWindow(value: FrameReference(job: job.identifier, frame: frame.identifier))
            }
        default: break
        }
    }
}

private struct Sidebar: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        List(selection: Binding(get: { model.page }, set: { if let page = $0 { model.page = page } })) {
            ForEach(Page.allCases) { page in
                Label(page.title, systemImage: page.symbol)
                    .badge(badge(page))
                    .tag(page)
            }
        }
        .safeAreaInset(edge: .bottom) {
            if let overview = model.overview {
                VStack(alignment: .leading, spacing: 8) {
                    Divider()
                    Toggle(isOn: Binding(get: { overview.sharing },
                                         set: { model.setSharing($0) })) {
                        Text("共享本机算力").frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .toggleStyle(.switch)
                    .controlSize(.small)
                    .help("开启后，本机空闲达到设定时间时为其他电脑渲染。"
                        + "关闭时立即停止本机的所有渲染，没做完的帧交还原任务")
                    StatusLabel(text: overview.statusText, tone: overview.statusTone)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .help(overview.libraryMessage)
                }
                .padding(.horizontal, 14)
                .padding(.bottom, 12)
            }
        }
    }

    private func badge(_ page: Page) -> Int {
        switch page {
        case .computers: return model.computers.count
        case .jobs: return model.overview?.activeJobs ?? 0
        case .contributions: return 0
        }
    }
}

private struct DropOverlay: View {
    var body: some View {
        RoundedRectangle(cornerRadius: 14)
            .strokeBorder(Color.accentColor, style: StrokeStyle(lineWidth: 2, dash: [8, 6]))
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 14))
            .overlay {
                VStack(spacing: 10) {
                    Image(systemName: "square.and.arrow.down").font(.largeTitle)
                    Text("松开以添加工程").font(.title3)
                }
                .foregroundStyle(Color.accentColor)
            }
            .padding(16)
            .allowsHitTesting(false)
    }
}

private struct ActivityOverlay: View {
    @EnvironmentObject private var model: AppModel
    let activity: Activity

    var body: some View {
        ZStack {
            Rectangle().fill(.black.opacity(0.18)).ignoresSafeArea()
            VStack(alignment: .leading, spacing: 14) {
                Text(title).font(.headline)
                if model.progress >= 0 {
                    ProgressView(value: min(1, model.progress))
                } else {
                    ProgressView().progressViewStyle(.linear)
                }
                Text(activity.cancelling ? "正在安全停止，请稍候…" : detail)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                HStack {
                    Spacer()
                    Button("取消") { model.cancelActivity() }
                        .keyboardShortcut(.cancelAction)
                        .disabled(activity.cancelling)
                }
            }
            .padding(20)
            .frame(width: 420)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 12))
            .shadow(radius: 20, y: 6)
        }
    }

    // The import has two steps; the second one reports written bytes.
    private var creating: Bool { activity.kind == .reading && model.progress >= 0 }
    private var usesLibrary: Bool { model.settings?.usesLibrary ?? false }
    private var title: String { creating ? "正在创建渲染任务" : activity.title }
    private var detail: String {
        !creating ? activity.detail : usesLibrary ? "把工程和本机素材写入 NAS 共享库" : "写入工程副本并计算校验值"
    }
}

private struct ImportWarningSheet: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.dismiss) private var dismiss
    let warning: ImportWarning

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Label("工程有需要注意的问题", systemImage: "exclamationmark.triangle.fill")
                .font(.headline)
                .foregroundStyle(.orange)
            ScrollView {
                Text(warning.message)
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .frame(minHeight: 90, maxHeight: 220)
            Text("继续添加会跳过全部检查警告，不会补齐缺失的文件。请用测试帧确认画面。")
                .font(.callout)
                .foregroundStyle(.secondary)
            HStack {
                Spacer()
                Button("取消") { dismiss() }.keyboardShortcut(.cancelAction)
                Button("无视警告并继续") {
                    dismiss()
                    model.beginImport(warning.project, name: warning.name, ignoreWarnings: true)
                }
            }
        }
        .padding(20)
        .frame(width: 520)
    }
}

/// The first question of a new computer; the settings can change it later.
private struct StorageSetupSheet: View {
    @EnvironmentObject private var model: AppModel

    private var company: Bool { model.overview?.hasCompanyFile ?? false }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(company ? "还没有连接公司共享库" : "工程放在哪里？").font(.title3.weight(.semibold))
            if company {
                Banner(symbol: "externaldrive.badge.xmark", tone: .warning,
                       text: model.overview?.companyProblem ?? "")
                Text("解决后点按“重新连接”。程序也会每 15 秒自动重试，连接成功后自动关闭这个窗口。")
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            } else {
                option("externaldrive.connected.to.line.below", "公司 NAS 模式（多人协作推荐）",
                       "工程和成片都放在 NAS 上，每台电脑直接从 NAS 打开渲染。本机只放临时文件和日志。"
                           + "公司里的每台电脑要选择同一个文件夹。")
                option("internaldrive", "本地模式（没有 NAS 时使用）",
                       "工程复制到每台参与渲染的电脑，成片写回提交工程的电脑。")
            }
            Text("以后可以在“设置 → 存储”里更改。").font(.caption).foregroundStyle(.secondary)
            HStack {
                Button("稍后") { model.postponeStorageChoice() }.keyboardShortcut(.cancelAction)
                Spacer()
                Button("使用本地模式") { model.useLocalStorage() }
                Button(company ? "重新连接" : "选择 NAS 文件夹…") {
                    company ? model.connectLibrary(nil) : model.chooseLibrary()
                }
                .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 540)
    }

    private func option(_ symbol: String, _ title: String, _ text: String) -> some View {
        HStack(alignment: .top, spacing: 12) {
            Image(systemName: symbol).font(.title2).foregroundStyle(Color.accentColor).frame(width: 30)
            VStack(alignment: .leading, spacing: 3) {
                Text(title).fontWeight(.medium)
                Text(text).font(.callout).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
    }
}
