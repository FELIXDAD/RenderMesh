import Combine
import SwiftUI

/// Render settings before the test frames.
struct ConfigureJobSheet: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.dismiss) private var dismiss
    let jobIdentifier: String
    @State private var first = 1
    @State private var last = 1
    @State private var step = 1
    @State private var packageSize = 5
    @State private var testFrames = ""
    @State private var profile = ""
    @State private var error = ""
    @State private var loaded = false
    @State private var startAfterTest = false
    @State private var outputParent: URL?

    private var job: RMJob? { model.jobs.first { $0.identifier == jobIdentifier } }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let job {
                VStack(alignment: .leading, spacing: 4) {
                    Text(job.name).font(.title3.weight(.semibold))
                    Text("\(job.software) · 场景 \(job.sceneName)").foregroundStyle(.secondary)
                }
                .padding([.horizontal, .top], 20)
                form(job)
            }
            if !error.isEmpty {
                Text(error).foregroundStyle(.red).padding(.horizontal, 20).padding(.bottom, 8)
            }
            Divider()
            footer.padding(16)
        }
        .frame(width: 540)
        .onAppear(perform: load)
    }

    private func form(_ job: RMJob) -> some View {
        Form {
            if let settings = model.settings, settings.profiles.count > 1 {
                Picker("渲染软件", selection: $profile) {
                    ForEach(settings.profiles, id: \.identifier) { Text($0.name).tag($0.identifier) }
                }
            }
            Section {
                LabeledContent("帧范围") {
                    HStack {
                        TextField("起始帧", value: $first, format: .number.grouping(.never)).frame(width: 70)
                        Text("–")
                        TextField("结束帧", value: $last, format: .number.grouping(.never)).frame(width: 70)
                        Text("步长").padding(.leading, 8)
                        TextField("步长", value: $step, format: .number.grouping(.never)).frame(width: 44)
                    }
                    .labelsHidden()
                    .textFieldStyle(.roundedBorder)
                    .multilineTextAlignment(.trailing)
                }
                Stepper("每包 \(packageSize) 帧", value: $packageSize, in: 1...20)
            } footer: {
                Text("一包帧交给同一台电脑，只启动一次 Blender。")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section {
                TextField("测试帧", text: $testFrames, prompt: Text("例如 1,50,100 或 1-3"))
                Toggle("测试成功后自动全速渲染", isOn: $startAfterTest)
            } footer: {
                Text(startAfterTest ? "测试帧全部成功后，自动渲染其余的帧。"
                     : "测试完成后任务会暂停。确认图像后，再选择“全速渲染”。")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section("参与电脑") {
                if job.transfers.isEmpty {
                    Text("没有其他可用电脑，由本机渲染。").foregroundStyle(.secondary)
                }
                ForEach(job.transfers) { transfer in
                    HStack {
                        Image(systemName: transfer.isMac ? "desktopcomputer" : "pc").foregroundStyle(.secondary)
                        Text(transfer.name)
                        Spacer()
                        if transfer.progress >= 0 {
                            ProgressBar(value: transfer.progress).frame(width: 110)
                        }
                        StatusLabel(text: transfer.status, tone: transfer.tone).font(.callout)
                    }
                }
            }
            if job.mixedSystems { MixedSystemsNotice() }
            Section("输出") {
                if let folder = outputFolder(job) {
                    HStack {
                        Text(Format.shortPath(folder.path)).textSelection(.enabled)
                        if job.usesLibrary {
                            Spacer()
                            Button("更改…") { chooseOutput(folder) }
                        }
                    }
                }
                if let note = model.importNotes[job.identifier] {
                    Text(note).font(.caption).foregroundStyle(.secondary).textSelection(.enabled)
                }
            }
        }
        .formStyle(.grouped)
        .frame(height: 470)
    }

    private func outputFolder(_ job: RMJob) -> URL? {
        outputParent.flatMap { model.node.outputFolder(forJob: job.identifier, inside: $0) }
            ?? job.outputFolder
    }

    private func chooseOutput(_ current: URL) {
        let panel = NSOpenPanel()
        panel.title = "选择这个任务在 NAS 上的输出位置"
        panel.message = "会在里面为这个任务新建一个文件夹。"
        panel.prompt = "输出到这里"
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        panel.directoryURL = outputParent ?? current.deletingLastPathComponent()
        guard panel.runModal() == .OK, let folder = panel.url else { return }
        guard model.node.outputFolder(forJob: jobIdentifier, inside: folder) != nil else {
            error = "渲染输出需要放在 NAS 上，其他电脑才能写入：\(folder.path)"
            return
        }
        error = ""
        outputParent = folder
    }

    private var footer: some View {
        HStack {
            Button("渲染主机…") {
                dismiss()
                DispatchQueue.main.async { model.sheet = JobSheet(kind: .hosts, job: jobIdentifier) }
            }
            if job?.stage == .uploading {
                ProgressView().controlSize(.small)
                Text(job?.usesLibrary ?? false ? "正在检查其他电脑能否读取 NAS…" : "正在把工程同步到其他电脑…")
                    .font(.callout).foregroundStyle(.secondary)
            }
            Spacer()
            Button("稍后") { dismiss() }.keyboardShortcut(.cancelAction)
            Button("渲染测试帧", action: submit)
                .keyboardShortcut(.defaultAction)
                .disabled(job?.stage != .ready)
        }
    }

    private func load() {
        guard !loaded, let job else { return }
        loaded = true
        first = job.firstFrame
        last = job.lastFrame
        step = max(1, job.frameStep)
        packageSize = min(20, max(1, job.packageSize))
        testFrames = "\(job.firstFrame)"
        profile = model.settings?.activeProfile ?? ""
    }

    private func submit() {
        if let settings = model.settings, settings.activeProfile != profile, !profile.isEmpty {
            settings.activeProfile = profile
            if let problem = model.node.save(settings) { error = problem; return }
            model.reloadSettings()
        }
        let normalized = testFrames.replacingOccurrences(of: "，", with: ",")
            .replacingOccurrences(of: "–", with: "-")
        if let problem = model.node.configureJob(
            jobIdentifier, firstFrame: first, lastFrame: last, step: step,
            packageSize: packageSize, testFrames: normalized, outputParent: outputParent,
            startAfterTest: startAfterTest) {
            error = problem
            return
        }
        model.refresh()
        dismiss()
    }
}

/// Computers that take part in one job; can change while the job renders.
struct HostsSheet: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.dismiss) private var dismiss
    let jobIdentifier: String
    @State private var hosts: [RMTransfer] = []
    @State private var error = ""
    private let timer = Timer.publish(every: 1, on: .main, in: .common).autoconnect()

    private var usesLibrary: Bool {
        model.jobs.first { $0.identifier == jobIdentifier }?.usesLibrary ?? false
    }

    private var mixed: Bool {
        // This Mac always takes part as a fallback.
        hosts.contains { $0.participating && !$0.isMac }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("渲染主机").font(.title3.weight(.semibold))
            Text("勾选参与这个任务的电脑。"
                + (usesLibrary ? "新加入的电脑先检查能否读取 NAS 上的工程；" : "新加入的电脑先同步工程；")
                + "移出的电脑完成当前帧后不再接收新帧。没有可用的其他电脑时，由本机渲染。")
                .font(.callout)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            List(hosts) { host in
                HStack(spacing: 10) {
                    Toggle("", isOn: Binding(get: { host.participating },
                                             set: { set(host, $0) }))
                        .labelsHidden()
                        .disabled(!host.selectable && !host.participating)
                    Image(systemName: host.isMac ? "desktopcomputer" : "pc").foregroundStyle(.secondary)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(host.name)
                        Text(host.detail.isEmpty ? host.hardware : host.detail)
                            .font(.caption).foregroundStyle(.secondary).lineLimit(2)
                    }
                    Spacer()
                    if host.progress >= 0 {
                        ProgressBar(value: host.progress).frame(width: 100)
                        Text(Format.speed(host.bytesPerSecond)).font(.caption.monospacedDigit())
                    }
                    StatusLabel(text: host.status, tone: host.tone).font(.callout)
                    if host.retryable {
                        Button("重试") {
                            error = model.node.retryTransfer(to: host.identifier, forJob: jobIdentifier) ?? ""
                            reload()
                        }
                    }
                }
                .padding(.vertical, 3)
            }
            .frame(minHeight: 200)
            .overlay { if hosts.isEmpty { Text("没有发现其他电脑").foregroundStyle(.secondary) } }
            if mixed { MixedSystemsNotice() }
            if !error.isEmpty { Text(error).foregroundStyle(.red) }
            HStack {
                Spacer()
                Button("完成") { dismiss() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 620, height: 460)
        .onAppear(perform: reload)
        .onReceive(timer) { _ in reload() }
    }

    private func reload() { hosts = model.node.hosts(forJob: jobIdentifier) }

    private func set(_ host: RMTransfer, _ participates: Bool) {
        var selected = Set(hosts.filter(\.participating).map(\.identifier))
        if participates { selected.insert(host.identifier) } else { selected.remove(host.identifier) }
        error = model.node.setHosts(Array(selected), forJob: jobIdentifier) ?? ""
        reload()
    }
}

struct FrameLogWindow: View {
    static let identifier = "frame-log"
    @EnvironmentObject private var model: AppModel
    let reference: FrameReference
    @State private var frame: RMFrame?
    @State private var text = ""
    @State private var search = ""
    private let timer = Timer.publish(every: 1, on: .main, in: .common).autoconnect()

    private var shown: String {
        guard !search.isEmpty else { return text }
        return text.split(separator: "\n", omittingEmptySubsequences: false)
            .filter { $0.localizedCaseInsensitiveContains(search) }.joined(separator: "\n")
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            if let frame {
                HStack(spacing: 14) {
                    StatusLabel(text: frame.status, tone: frame.tone)
                    Text(frame.computer.isEmpty ? "未分配" : frame.computer)
                    Text("时长 \(Format.duration(from: frame.startedAt, to: frame.endedAt))")
                    Text("开始 \(Format.date(frame.startedAt))")
                    Spacer()
                }
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
                if !frame.error.isEmpty {
                    Banner(symbol: "xmark.octagon", tone: .error, text: frame.error)
                }
            }
            LogText(text: shown.isEmpty ? placeholder : shown)
        }
        .padding(14)
        .navigationTitle("帧 \(frame.map { "\($0.number)" } ?? "") · Blender 日志")
        .searchable(text: $search, prompt: "只显示包含的行")
        .toolbar {
            Button("重新渲染此帧") {
                model.report("无法重新渲染此帧",
                             model.node.retryFrame(reference.frame, inJob: reference.job))
            }
            .disabled(!(frame?.retryable ?? false))
            Button("显示日志文件") {
                if let log = frame?.log { NSWorkspace.shared.activateFileViewerSelecting([log]) }
            }
            .disabled(text.isEmpty)
        }
        .onAppear(perform: load)
        .onReceive(timer) { _ in load() }
    }

    private var placeholder: String {
        if !search.isEmpty && !text.isEmpty { return "没有包含“\(search)”的行。" }
        guard let frame else { return "任务已不存在。" }
        return frame.startedAt == nil ? "该帧尚未开始渲染，还没有日志。"
            : frame.endedAt == nil ? "正在等待渲染电脑交回日志…" : "该帧没有收到日志。"
    }

    private func load() {
        frame = model.node.job(reference.job)?.frames.first { $0.identifier == reference.frame }
        let contents = frame?.log.flatMap { try? Data(contentsOf: $0) }
            .map { String(decoding: $0, as: UTF8.self) } ?? ""
        if contents != text { text = contents }
    }
}

/// NSTextView: SwiftUI's Text is slow for logs of several megabytes.
private struct LogText: NSViewRepresentable {
    let text: String

    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSTextView.scrollableTextView()
        let view = scroll.documentView as! NSTextView
        view.isEditable = false
        view.font = .monospacedSystemFont(ofSize: 11.5, weight: .regular)
        view.textContainerInset = NSSize(width: 6, height: 8)
        view.usesFindBar = true
        return scroll
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        let view = scroll.documentView as! NSTextView
        guard view.string != text else { return }
        let atEnd = scroll.contentView.bounds.maxY >= view.frame.height - 40
        view.string = text
        if atEnd { view.scrollToEndOfDocument(nil) }
    }
}
