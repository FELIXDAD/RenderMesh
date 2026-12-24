import SwiftUI

struct JobsPage: View {
    @EnvironmentObject private var model: AppModel
    @State private var deleting: [String] = []

    var body: some View {
        Group {
            if model.jobs.isEmpty {
                ContentUnavailableView {
                    Label("还没有渲染任务", systemImage: "film.stack")
                } description: {
                    Text("把 .blend 工程拖到这里，或点按“添加工程”。先渲染测试帧，确认画面后再渲染全部帧。")
                } actions: {
                    Button("添加工程…") { model.chooseProject() }.disabled(!model.canImport)
                }
            } else {
                HSplitView {
                    jobList.frame(minWidth: 240, idealWidth: 280, maxWidth: 320)
                    detail.frame(minWidth: 460, maxWidth: .infinity, maxHeight: .infinity)
                }
            }
        }
        .onAppear {
            if model.jobSelection.isEmpty, let first = model.jobs.first {
                model.jobSelection = [first.identifier]
            }
        }
        .confirmationDialog(
            deleting.count == 1 ? "删除这个任务？" : "删除 \(deleting.count) 个任务？",
            isPresented: Binding(get: { !deleting.isEmpty }, set: { if !$0 { deleting = [] } })
        ) {
            Button("删除", role: .destructive) { model.delete(deleting) }
        } message: {
            Text("未完成的帧会停止，RenderMesh 保存的工程副本和其他电脑上的缓存会删除。"
                + "原始 .blend、素材和已经写入输出文件夹的图像会保留。")
        }
    }

    private var jobList: some View {
        List(model.jobs, selection: $model.jobSelection) { JobRow(job: $0) }
            .contextMenu(forSelectionType: String.self) { items in
                JobMenu(items: model.jobs.filter { items.contains($0.identifier) },
                        delete: { deleting = $0 })
            }
            .onDeleteCommand { deleting = Array(model.jobSelection) }
    }

    @ViewBuilder private var detail: some View {
        if let job = model.selectedJob {
            JobDetail(job: job, delete: { deleting = [job.identifier] })
                .id(job.identifier)
        } else {
            Text(model.jobSelection.count > 1 ? "已选择 \(model.jobSelection.count) 个任务"
                 : "选择一个任务查看每一帧")
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }
}

private struct JobRow: View {
    let job: RMJob

    var body: some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack(spacing: 6) {
                if job.priority > 0 {
                    Image(systemName: "arrow.up.circle.fill").foregroundStyle(.orange).help("优先渲染")
                }
                Text(job.displayName).fontWeight(.medium).lineLimit(1)
                Spacer(minLength: 4)
                StatusBadge(text: job.stageText, tone: job.tone)
            }
            ProgressBar(value: Double(job.completed) / Double(max(1, job.frameCount)),
                        tint: job.tone == .error ? .red : .accentColor)
            HStack {
                Text("\(job.completed) / \(job.frameCount) 帧"
                    + (job.failed > 0 ? " · \(job.failed) 帧失败" : ""))
                Spacer()
                Text(job.startedAt == nil ? Format.date(job.createdAt)
                     : Format.duration(from: job.startedAt, to: job.endedAt))
            }
            .font(.caption.monospacedDigit())
            .foregroundStyle(.secondary)
        }
        .padding(.vertical, 5)
        .help(job.source?.path ?? job.name)
    }
}

/// Actions of the job list and of the "more" button in the detail view.
struct JobMenu: View {
    @EnvironmentObject private var model: AppModel
    let items: [RMJob]
    let delete: ([String]) -> Void

    var body: some View {
        if items.count == 1, let job = items.first {
            if job.stage == .ready {
                Button("设置并测试…") { model.sheet = JobSheet(kind: .configure, job: job.identifier) }
            }
            if job.stage == .testCompleted {
                Button("全速渲染") { model.startFullRender([job.identifier]) }
            }
            if job.stage == .testing && !job.startsAfterTest {
                Button("测试成功后自动全速渲染") {
                    model.report("无法开始全速渲染", model.node.startJob(job.identifier))
                }
            }
            if job.failed > 0 {
                Button("重新渲染失败帧") { model.report("无法重新渲染", model.node.retryJob(job.identifier)) }
            }
            if job.stopped > 0 {
                Button("恢复渲染") { model.report("无法恢复渲染", model.node.resumeJob(job.identifier)) }
            }
            Button(job.priority > 0 ? "取消优先" : "优先渲染") {
                model.report("无法调整优先级",
                             model.node.setPriority(job.priority == 0, forJob: job.identifier))
            }
            Button("渲染主机…") { model.sheet = JobSheet(kind: .hosts, job: job.identifier) }
                .disabled(job.stage == .completed || job.purged)
            Divider()
            Button("另存渲染结果…") { model.saveCopy(of: job) }.disabled(job.completed == 0)
            Button("在访达中显示输出") { reveal(job.outputFolder) }
                .disabled(!exists(job.outputFolder))
            Button("在访达中显示源工程") { reveal(job.source) }.disabled(!exists(job.source))
            Menu("复制") {
                Button("任务 ID") { copy(job.identifier) }
                Button("场景名") { copy(job.sceneName) }
            }
            Divider()
            Button("删除任务…", role: .destructive) { delete([job.identifier]) }
        } else if !items.isEmpty {
            Button("批量全速渲染") { model.startFullRender(items.map(\.identifier)) }
                .disabled(!items.contains { $0.stage == .testCompleted })
            Button("删除 \(items.count) 个任务…", role: .destructive) { delete(items.map(\.identifier)) }
        }
    }

    private func exists(_ url: URL?) -> Bool {
        url.map { FileManager.default.fileExists(atPath: $0.path) } ?? false
    }

    private func reveal(_ url: URL?) {
        if let url { NSWorkspace.shared.activateFileViewerSelecting([url]) }
    }

    private func copy(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
    }
}

struct JobDetail: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.openWindow) private var openWindow
    let job: RMJob
    let delete: () -> Void
    @State private var selection: String?

    private var selectedFrame: RMFrame? { job.frames.first { $0.identifier == selection } }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            header
            if !job.waitingReason.isEmpty {
                Banner(symbol: "hourglass", tone: .warning, text: job.waitingReason)
            }
            if job.mixedSystems && job.stage != .completed { MixedSystemsNotice() }
            transfers
            VSplitView {
                frameTable.frame(minHeight: 150)
                FramePreview(frame: selectedFrame).frame(minHeight: 130, idealHeight: 260)
            }
        }
        .padding(16)
        .onAppear { selectInterestingFrame() }
        .onChange(of: job.stage) { _, _ in if selection == nil { selectInterestingFrame() } }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Text(job.displayName).font(.title2.weight(.semibold)).lineLimit(1)
                StatusBadge(text: job.stageText, tone: job.tone)
                Spacer()
                actions
            }
            HStack(spacing: 14) {
                Text(job.software)
                Text("帧 \(job.firstFrame)–\(job.lastFrame)"
                    + (job.frameStep > 1 ? "，步长 \(job.frameStep)" : ""))
                Text("输出 \(job.outputFormat)")
                Text("用时 \(Format.duration(from: job.startedAt, to: job.endedAt))")
                Text("提交于 \(Format.date(job.createdAt))")
                if job.usesLibrary { Text("工程在 NAS 上") }
                if job.startsAfterTest && job.stage == .testing { Text("测试成功后自动全速渲染") }
            }
            .font(.callout.monospacedDigit())
            .foregroundStyle(.secondary)
            .lineLimit(1)
            HStack(spacing: 10) {
                ProgressBar(value: Double(job.completed) / Double(max(1, job.frameCount)))
                Text("\(job.completed) / \(job.frameCount)").monospacedDigit().font(.callout)
            }
            if job.stage == .testing || job.stage == .rendering, job.requiresGpu, job.completed == 0 {
                Text("首次在一台 Mac 上使用 Cycles GPU 时，Blender 要先编译 Metal 内核，第一帧可能需要几分钟。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
    }

    @ViewBuilder private var actions: some View {
        switch job.stage {
        case .ready:
            Button("设置并测试…") { model.sheet = JobSheet(kind: .configure, job: job.identifier) }
                .buttonStyle(.borderedProminent)
        case .testCompleted:
            Button("全速渲染") { model.startFullRender([job.identifier]) }
                .buttonStyle(.borderedProminent)
        case .failed, .testFailed:
            Button("重新渲染失败帧") { model.report("无法重新渲染", model.node.retryJob(job.identifier)) }
                .buttonStyle(.borderedProminent)
        case .stopped:
            Button("恢复渲染") { model.report("无法恢复渲染", model.node.resumeJob(job.identifier)) }
                .buttonStyle(.borderedProminent)
        default: EmptyView()
        }
        if [.testing, .rendering, .uploading].contains(job.stage) {
            Button("停止") { model.report("无法停止任务", model.node.stopJob(job.identifier)) }
                .help("正在渲染的当前帧完成后停止")
        }
        Menu {
            JobMenu(items: [job], delete: { _ in delete() })
        } label: { Image(systemName: "ellipsis.circle") }
            .menuIndicator(.hidden)
            .fixedSize()
            .help("更多操作")
    }

    @ViewBuilder private var transfers: some View {
        let pending = job.transfers.filter { $0.tone != .success }
        if job.stage == .uploading || job.stage == .uploadFailed || !pending.isEmpty {
            VStack(alignment: .leading, spacing: 6) {
                ForEach(job.transfers) { transfer in
                    HStack(spacing: 10) {
                        Text(transfer.name).frame(width: 150, alignment: .leading).lineLimit(1)
                        if transfer.progress >= 0 {
                            ProgressBar(value: transfer.progress).frame(maxWidth: 220)
                            Text(Format.speed(transfer.bytesPerSecond)).font(.caption.monospacedDigit())
                        } else {
                            StatusLabel(text: transfer.status, tone: transfer.tone)
                        }
                        Text(transfer.detail).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                        Spacer()
                    }
                }
            }
            .font(.callout)
        }
    }

    private var frameTable: some View {
        Table(job.frames, selection: $selection) {
            TableColumn("帧") { Text("\($0.number)").monospacedDigit() }.width(min: 40, ideal: 52)
            TableColumn("状态") { StatusLabel(text: $0.status, tone: $0.tone) }.width(min: 76, ideal: 90)
            TableColumn("渲染电脑") { Text($0.computer.isEmpty ? "—" : $0.computer).lineLimit(1) }
                .width(min: 90, ideal: 130)
            TableColumn("时长") {
                Text($0.startedAt == nil ? "—" : Format.duration(from: $0.startedAt, to: $0.endedAt))
                    .monospacedDigit()
            }
            .width(min: 64, ideal: 84)
            TableColumn("开始时间") { Text(Format.date($0.startedAt)).monospacedDigit() }
                .width(min: 70, ideal: 90)
            TableColumn("输出 / 错误") { frame in
                Text(frame.error.isEmpty ? frame.output?.lastPathComponent ?? "" : frame.error)
                    .foregroundStyle(frame.error.isEmpty ? Color.primary : .red)
                    .lineLimit(1)
                    .help(frame.error.isEmpty ? frame.output?.path ?? "" : frame.error)
            }
            .width(min: 110, ideal: 200)
        }
        .contextMenu(forSelectionType: String.self) { items in
            if let frame = job.frames.first(where: { items.contains($0.identifier) }) {
                Button("查看日志") { showLog(frame) }
                Button("在访达中显示图像") {
                    if let output = frame.output { NSWorkspace.shared.activateFileViewerSelecting([output]) }
                }
                .disabled(frame.output == nil)
                Divider()
                Button("重新渲染此帧") {
                    model.report("无法重新渲染此帧",
                                 model.node.retryFrame(frame.identifier, inJob: job.identifier))
                }
                .disabled(!frame.retryable)
            }
        } primaryAction: { items in
            if let frame = job.frames.first(where: { items.contains($0.identifier) }) { showLog(frame) }
        }
    }

    private func showLog(_ frame: RMFrame) {
        openWindow(value: FrameReference(job: job.identifier, frame: frame.identifier))
    }

    private func selectInterestingFrame() {
        selection = (job.frames.first { $0.tone == .error } ?? job.frames.last { $0.output != nil }
            ?? job.frames.first)?.identifier
    }
}

/// Image of the selected frame. Formats that macOS cannot show are converted
/// with Blender.
private struct FramePreview: View {
    @EnvironmentObject private var model: AppModel
    let frame: RMFrame?
    @State private var image: NSImage?
    @State private var message = ""
    @State private var loading = false

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 8).fill(.quaternary.opacity(0.5))
            if let image {
                Image(nsImage: image).resizable().aspectRatio(contentMode: .fit).padding(8)
            } else if loading {
                ProgressView("正在用 Blender 生成预览…").controlSize(.small)
            } else {
                Text(message).foregroundStyle(.secondary).padding()
            }
        }
        .task(id: "\(frame?.identifier ?? "")|\(frame?.output?.path ?? "")|\(frame?.endedAt?.description ?? "")") {
            await load()
        }
    }

    private func load() async {
        image = nil
        loading = false
        guard let frame else { message = "选择一帧查看图像"; return }
        guard let output = frame.output, FileManager.default.fileExists(atPath: output.path) else {
            message = "帧 \(frame.number) 还没有图像"
            return
        }
        // NSImage decodes the scene-linear EXR data without a view transform.
        if output.pathExtension.lowercased() != "exr", let direct = NSImage(contentsOf: output) {
            image = direct
            return
        }
        loading = true
        let result: (URL?, String?) = await withCheckedContinuation { continuation in
            model.node.preview(forImage: output) { continuation.resume(returning: ($0, $1)) }
        }
        guard !Task.isCancelled else { return }
        loading = false
        image = result.0.flatMap { NSImage(contentsOf: $0) }
        if image == nil { message = result.1 ?? "无法显示这种图像格式" }
    }
}
