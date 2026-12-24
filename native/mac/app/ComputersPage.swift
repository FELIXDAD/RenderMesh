import SwiftUI

struct ComputersPage: View {
    @EnvironmentObject private var model: AppModel
    @State private var endpoint = ""
    @State private var connecting = false
    @State private var connectionMessage = ""
    @State private var connectionFailed = false

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            if let overview = model.overview {
                HStack(alignment: .top, spacing: 14) {
                    MatchingIDCard(overview: overview)
                    SummaryCard(overview: overview)
                }
                .fixedSize(horizontal: false, vertical: true)
                if !overview.rendererReady {
                    Banner(symbol: "cube.transparent", tone: .error,
                           text: "没有找到 Blender。本机暂时不能提交工程，也不能为其他电脑渲染。") {
                        Button("设置 Blender…") { model.showsBlenderInstaller = true }
                    }
                }
                if !overview.libraryMessage.isEmpty {
                    Banner(symbol: "externaldrive.badge.xmark", tone: .error,
                           text: "NAS 共享库不可用：\(overview.libraryMessage)。任务会等待，恢复后自动继续。")
                }
                if !overview.newerVersion.isEmpty {
                    Banner(symbol: "arrow.down.circle", tone: .active,
                           text: "“\(overview.newerVersionComputer)”正在运行更新的 RenderMesh \(overview.newerVersion)。"
                               + "Mac 版不从局域网更新，请从发布页下载。") {
                        Link("打开发布页", destination: ProjectLinks.releases)
                    }
                }
            }
            table
            manualConnection
        }
        .padding(18)
    }

    private var table: some View {
        Table(model.computers) {
            TableColumn("电脑") { computer in
                VStack(alignment: .leading, spacing: 1) {
                    HStack(spacing: 6) {
                        Image(systemName: computer.isMac ? "desktopcomputer" : "pc")
                            .foregroundStyle(.secondary)
                            .help(computer.isMac ? "macOS" : "Windows")
                        Text(computer.name).lineLimit(1)
                    }
                    Text(computer.version.isEmpty ? computer.trust
                         : "\(computer.trust) · \(computer.version)")
                        .font(.caption).foregroundStyle(.secondary)
                }
                .padding(.vertical, 3)
            }
            .width(min: 140, ideal: 180)
            TableColumn("算力状态") { StatusLabel(text: $0.status, tone: $0.tone) }
                .width(min: 90, ideal: 120)
            TableColumn("当前任务") { computer in
                Text(computer.activity).lineLimit(2).help(computer.activity)
            }
            .width(min: 110, ideal: 190)
            TableColumn("硬件") { computer in
                VStack(alignment: .leading, spacing: 1) {
                    Text(computer.graphics.isEmpty ? "未报告 GPU" : computer.graphics).lineLimit(1)
                    // Apple silicon has one name for both.
                    if computer.processor != computer.graphics {
                        Text(computer.processor).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    }
                }
                .help("\(computer.processor)\n\(computer.graphics)")
            }
            .width(min: 120, ideal: 200)
            TableColumn("地址") { computer in
                Text(computer.address).monospacedDigit().textSelection(.enabled).lineLimit(1)
            }
            .width(min: 120, ideal: 170)
        }
        .overlay(alignment: .bottom) {
            if model.computers.count == 1 {
                NoPeersHint()
                    .padding(16)
                    .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
                    .padding(20)
            }
        }
    }

    private var manualConnection: some View {
        HStack(spacing: 10) {
            Text("手动连接")
            TextField("另一台电脑的地址，例如 192.168.1.20:8391", text: $endpoint)
                .frame(maxWidth: 300)
                .onSubmit(connect)
            Button("连接", action: connect)
                .disabled(endpoint.trimmingCharacters(in: .whitespaces).isEmpty || connecting)
            if connecting { ProgressView().controlSize(.small) }
            Text(connectionMessage)
                .font(.callout)
                .foregroundStyle(connectionFailed ? Color.red : .secondary)
                .lineLimit(2)
            Spacer()
        }
    }

    private func connect() {
        connecting = true
        connectionMessage = ""
        model.node.connect(to: endpoint) { ok, message in
            connecting = false
            connectionFailed = !ok
            connectionMessage = message
            model.refresh()
        }
    }
}

private struct NoPeersHint: View {
    var body: some View {
        VStack(spacing: 8) {
            Text("还没有发现其他电脑").font(.headline)
            Text("在其他电脑的 RenderMesh 中填入相同的匹配 ID。若仍然看不到，"
                + "请确认已允许 RenderMesh 访问本地网络。")
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
            Button("打开本地网络设置") {
                NSWorkspace.shared.open(URL(string:
                    "x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork")!)
            }
        }
        .frame(maxWidth: 420)
    }
}

private struct MatchingIDCard: View {
    @EnvironmentObject private var model: AppModel
    let overview: RMOverview
    @State private var editing = false
    @State private var draft = ""
    @FocusState private var focused: Bool

    var body: some View {
        GroupBox {
            VStack(alignment: .leading, spacing: 6) {
                Text("匹配 ID").font(.callout).foregroundStyle(.secondary)
                HStack(spacing: 10) {
                    if editing {
                        TextField("6 位数字", text: $draft)
                            .font(.system(size: 24, weight: .semibold).monospacedDigit())
                            .textFieldStyle(.plain)
                            .frame(width: 130)
                            .focused($focused)
                            .onSubmit(save)
                            .onExitCommand { editing = false }
                            .onChange(of: draft) { _, value in
                                let digits = String(value.filter(\.isNumber).prefix(6))
                                if digits != value { draft = digits }
                            }
                        Button("使用", action: save).disabled(draft.count != 6)
                        Button("取消") { editing = false }
                    } else {
                        Text(overview.matchID)
                            .font(.system(size: 24, weight: .semibold).monospacedDigit())
                            .textSelection(.enabled)
                        Button {
                            NSPasteboard.general.clearContents()
                            NSPasteboard.general.setString(overview.matchID, forType: .string)
                        } label: { Image(systemName: "doc.on.doc") }
                            .help("复制匹配 ID")
                        Button("更改") {
                            draft = ""
                            editing = true
                            focused = true
                        }
                    }
                }
                .frame(height: 30)
                Text(editing ? "更改后，仍使用旧 ID 的电脑会断开。"
                     : overview.pairing ? "正在等待使用相同 ID 的电脑…"
                     : "匹配 ID 相同的电脑会自动互相发现。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
            .padding(6)
        }
        .frame(maxWidth: 380)
    }

    private func save() {
        guard draft.count == 6 else { return }
        if model.report("无法更改匹配 ID", model.node.setMatchID(draft)) { editing = false }
    }
}

private struct SummaryCard: View {
    let overview: RMOverview

    var body: some View {
        GroupBox {
            HStack(spacing: 0) {
                figure("\(overview.computers)", "在线电脑")
                Divider()
                figure("\(overview.activeJobs)", "进行中的任务")
                Divider()
                figure("\(overview.completedFrames) / \(overview.totalFrames)", "已完成帧")
            }
            .frame(maxHeight: .infinity)
            .padding(6)
        }
    }

    private func figure(_ value: String, _ label: String) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(label).font(.callout).foregroundStyle(.secondary)
            Text(value).font(.title2.weight(.semibold).monospacedDigit()).lineLimit(1)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 12)
    }
}
