import SwiftUI

/// Finds an installed Blender or installs an official release.
struct BlenderInstallerSheet: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.dismiss) private var dismiss
    @State private var releases: [RMBlenderRelease] = []
    @State private var selection = ""
    @State private var loading = false
    @State private var fraction: Double?
    @State private var detail = ""
    @State private var error = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("设置 Blender").font(.title3.weight(.semibold))
            Text("RenderMesh 使用单独安装的 Blender 渲染。各台电脑的主、次版本要相同。")
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            GroupBox("已经安装") {
                HStack {
                    Text("选择这台 Mac 上的 Blender.app。")
                    Spacer()
                    Button("选择 Blender…") { choose() }.disabled(fraction != nil)
                }
                .padding(6)
            }
            GroupBox("从 blender.org 下载") {
                VStack(alignment: .leading, spacing: 10) {
                    if let fraction {
                        ProgressView(value: fraction)
                        Text(detail).font(.callout).foregroundStyle(.secondary)
                    } else if loading {
                        ProgressView("正在读取官方版本…").controlSize(.small)
                    } else if releases.isEmpty {
                        HStack {
                            Text("读取官方镜像中的 Apple 芯片版本。")
                            Spacer()
                            Button("查看版本") { fetch() }
                        }
                    } else {
                        Picker("版本", selection: $selection) {
                            ForEach(releases) { release in
                                Text(release.title + (release.longTermSupport ? "（长期支持）" : ""))
                                    .tag(release.version)
                            }
                        }
                        HStack {
                            Text("下载后校验 SHA-256 和代码签名，再放入“应用程序”文件夹。")
                                .font(.caption).foregroundStyle(.secondary)
                            Spacer()
                            Button("下载并安装") { install() }.keyboardShortcut(.defaultAction)
                        }
                    }
                }
                .padding(6)
            }
            if !error.isEmpty {
                Text(error).foregroundStyle(.red).fixedSize(horizontal: false, vertical: true)
            }
            HStack {
                Spacer()
                Button(fraction == nil && !loading ? "稍后" : "取消") {
                    if fraction != nil || loading { model.node.cancelOperation() }
                    dismiss()
                }
                .keyboardShortcut(.cancelAction)
            }
        }
        .padding(20)
        .frame(width: 500)
        .interactiveDismissDisabled(fraction != nil)
    }

    private func choose() {
        guard let path = BlenderPanel.choose() else { return }
        use(path)
    }

    private func use(_ path: String) {
        error = model.node.useBlender(at: path) ?? ""
        model.reloadSettings()
        model.refresh()
        if error.isEmpty { dismiss() }
    }

    private func fetch() {
        loading = true
        error = ""
        model.node.fetchBlenderReleases { values, problem in
            loading = false
            releases = values
            error = problem ?? ""
            selection = (values.first(where: \.longTermSupport) ?? values.first)?.version ?? ""
        }
    }

    private func install() {
        guard let release = releases.first(where: { $0.version == selection }) else { return }
        fraction = 0
        error = ""
        model.node.installBlender(release, progress: { value, text in
            fraction = value
            detail = text
        }, completion: { path, problem in
            fraction = nil
            if let path { use(path) } else { error = problem ?? "安装失败" }
        })
    }
}
