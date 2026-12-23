import SwiftUI

struct ContributionsPage: View {
    @EnvironmentObject private var model: AppModel
    @State private var selection: Set<String> = []
    @State private var confirming = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("本机为其他电脑渲染过的任务包。清理只删除这里的记录，不影响工程和结果。")
                .font(.callout)
                .foregroundStyle(.secondary)
            Table(model.contributions, selection: $selection) {
                TableColumn("任务", value: \.jobName)
                TableColumn("来源电脑") { Text($0.origin).help($0.address) }
                TableColumn("完成 / 分配帧") {
                    Text("\($0.completedFrames.isEmpty ? "—" : $0.completedFrames) / \($0.frames)")
                        .monospacedDigit()
                }
                TableColumn("状态") { StatusLabel(text: $0.status, tone: $0.tone).help($0.error) }
                    .width(min: 90, ideal: 120)
                TableColumn("时长") { Text(Format.duration(from: $0.startedAt, to: $0.endedAt)).monospacedDigit() }
                    .width(min: 70, ideal: 90)
                TableColumn("开始时间") { Text(Format.date($0.startedAt)).monospacedDigit() }
                TableColumn("错误") { Text($0.error).lineLimit(1).help($0.error) }
            }
            .contextMenu(forSelectionType: String.self) { items in
                Button("清理 \(items.count) 条记录…", role: .destructive) {
                    selection = items
                    confirming = true
                }
                .disabled(items.isEmpty)
            }
            .overlay {
                if model.contributions.isEmpty {
                    ContentUnavailableView("还没有贡献记录", systemImage: "clock.arrow.circlepath",
                        description: Text("开启“共享本机算力”，本机空闲时就会为其他电脑渲染。"))
                }
            }
        }
        .padding(18)
        .onAppear { model.refreshContributions() }
        .confirmationDialog("清理 \(selection.count) 条贡献记录？", isPresented: $confirming) {
            Button("清理", role: .destructive) {
                let packages = model.contributions.filter { selection.contains($0.identifier) }.map(\.package)
                model.report("没有清理记录", model.node.deleteContributions(packages))
                selection = []
                model.refreshContributions()
            }
        }
    }
}

extension RMComputer: @retroactive Identifiable { public var id: String { identifier } }
extension RMTransfer: @retroactive Identifiable { public var id: String { identifier } }
extension RMFrame: @retroactive Identifiable { public var id: String { identifier } }
extension RMJob: @retroactive Identifiable { public var id: String { identifier } }
extension RMContribution: @retroactive Identifiable { public var id: String { identifier } }
extension RMBlenderRelease: @retroactive Identifiable { public var id: String { version } }
