import SwiftUI

struct SettingsWindow: View {
    @State private var tab = RMNode.developmentView == "settings" ? 3 : 0

    var body: some View {
        TabView(selection: $tab) {
            GeneralSettings().tabItem { Label("通用", systemImage: "gearshape") }.tag(0)
            SharingSettings().tabItem { Label("算力共享", systemImage: "square.grid.3x3") }.tag(1)
            BlenderSettings().tabItem { Label("Blender", systemImage: "cube.transparent") }.tag(2)
            StorageSettings().tabItem { Label("存储", systemImage: "internaldrive") }.tag(3)
        }
        .frame(width: 580, height: 520)
    }
}

/// Changes apply immediately, as in other macOS settings windows.
private struct SettingsEditor {
    let model: AppModel

    @MainActor func change(_ edit: (RMSettings) -> Void) {
        let settings = model.node.settings()
        edit(settings)
        model.report("无法保存设置", model.node.save(settings))
        model.reloadSettings()
    }
}

private struct GeneralSettings: View {
    @EnvironmentObject private var model: AppModel
    @State private var name = ""

    var body: some View {
        let editor = SettingsEditor(model: model)
        Form {
            if let settings = model.settings {
                Section {
                    TextField("电脑名称", text: $name)
                        .onSubmit { editor.change { $0.computerName = name } }
                } footer: {
                    Text("其他电脑的列表中显示的名称。按回车保存。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                Section {
                    Picker("外观", selection: Binding(
                        get: { settings.theme },
                        set: { value in editor.change { $0.theme = value } })) {
                        Text("跟随系统").tag("system")
                        Text("浅色").tag("light")
                        Text("深色").tag("dark")
                    }
                    Picker("关闭窗口后", selection: Binding(
                        get: { settings.quitOnClose },
                        set: { value in editor.change { $0.quitOnClose = value } })) {
                        Text("在菜单栏继续运行").tag(false)
                        Text("退出 RenderMesh").tag(true)
                    }
                }
                Section {
                    Toggle("登录时打开", isOn: Binding(
                        get: { settings.launchAtLogin },
                        set: { value in
                            if model.report("登录时打开", LoginItem.set(value)) {
                                editor.change { $0.launchAtLogin = value }
                            }
                        }))
                    Toggle("登录时只显示在菜单栏", isOn: Binding(
                        get: { settings.launchHidden },
                        set: { value in editor.change { $0.launchHidden = value } }))
                        .disabled(!settings.launchAtLogin)
                }
                Section {
                    LabeledContent("版本", value: RMNode.applicationVersion)
                    LabeledContent("更新") {
                        Link("打开发布页", destination: ProjectLinks.releases)
                    }
                } footer: {
                    Text("Mac 版不接收局域网更新。退出 RenderMesh 后，用新版本替换旧的应用程序。")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
        .onAppear { name = model.settings?.computerName ?? "" }
        .onDisappear {
            if let settings = model.settings, !name.isEmpty, settings.computerName != name {
                editor.change { $0.computerName = name }
            }
        }
    }
}

private struct SharingSettings: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        let editor = SettingsEditor(model: model)
        Form {
            if let settings = model.settings {
                Section {
                    Toggle("共享本机算力", isOn: Binding(
                        get: { settings.sharing }, set: { model.setSharing($0) }))
                    Picker("空闲多久后接收任务", selection: Binding(
                        get: { settings.idleAfterSeconds },
                        set: { value in editor.change { $0.idleAfterSeconds = value } })) {
                        ForEach(choices(settings.idleAfterSeconds), id: \.self) { Text(label($0)).tag($0) }
                    }
                } footer: {
                    Text("空闲指没有键盘、鼠标和触控板操作。恢复操作后，本机完成当前帧，再交回其余帧。"
                        + "关闭共享时立即停止本机的所有渲染，没做完的帧交还原任务。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                Section {
                    Toggle("共享时阻止 Mac 自动睡眠", isOn: Binding(
                        get: { settings.preventSleep },
                        set: { value in editor.change { $0.preventSleep = value } }))
                } footer: {
                    Text("仅在接通电源时生效，显示器仍可关闭。渲染进行中始终不会自动睡眠。"
                        + "合上笔记本的盖子仍会睡眠。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                Section {
                    LabeledContent("本机地址", value: model.overview?.localAddress ?? "")
                    LabeledContent("本地网络") {
                        Button("打开系统设置…") {
                            NSWorkspace.shared.open(URL(string:
                                "x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork")!)
                        }
                    }
                } footer: {
                    Text("RenderMesh 需要“本地网络”权限来发现其他电脑。只在可信的局域网中使用。")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
    }

    private func choices(_ current: Int) -> [Int] {
        Array(Set([60, 180, 300, 600, 1800, 3600, current])).sorted()
    }

    private func label(_ seconds: Int) -> String {
        if seconds % 3600 == 0 { return "\(seconds / 3600) 小时" }
        return seconds % 60 == 0 ? "\(seconds / 60) 分钟" : "\(seconds) 秒"
    }
}

private struct BlenderSettings: View {
    @EnvironmentObject private var model: AppModel
    @State private var editing: RMProfile?

    var body: some View {
        let editor = SettingsEditor(model: model)
        Form {
            if let settings = model.settings {
                Section {
                    LabeledContent("正在使用") {
                        Text(settings.blenderPath.isEmpty ? "没有找到 Blender"
                             : Format.shortPath(settings.blenderPath))
                            .foregroundStyle(settings.blenderPath.isEmpty ? Color.red : .secondary)
                            .lineLimit(2)
                            .multilineTextAlignment(.trailing)
                            .textSelection(.enabled)
                    }
                    HStack {
                        Button("选择 Blender…") { chooseBlender() }
                        Button("下载其他版本…") {
                            model.showMainWindow()
                            model.showsBlenderInstaller = true
                        }
                    }
                } footer: {
                    Text("各台电脑请使用相同的 Blender 主、次版本，例如都是 5.2。"
                        + "本地模式要求相同；公司 NAS 模式中，不同版本能正常打开工程时也会参与。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                Section("软件配置") {
                    ForEach(settings.profiles, id: \.identifier) { profile in
                        HStack {
                            Image(systemName: profile.identifier == settings.activeProfile
                                ? "checkmark.circle.fill" : "circle")
                                .foregroundStyle(profile.identifier == settings.activeProfile
                                    ? Color.accentColor : .secondary)
                            VStack(alignment: .leading) {
                                Text(profile.name)
                                Text(profile.path.isEmpty ? "自动查找" : Format.shortPath(profile.path))
                                    .font(.caption).foregroundStyle(.secondary).lineLimit(1)
                            }
                            Spacer()
                            Button("编辑…") { editing = profile.copy() as? RMProfile }
                            Button(role: .destructive) {
                                editor.change { value in
                                    value.profiles = value.profiles.filter { $0.identifier != profile.identifier }
                                }
                            } label: { Image(systemName: "trash") }
                                .disabled(settings.profiles.count < 2)
                                .help("删除配置")
                        }
                        .contentShape(Rectangle())
                        .onTapGesture { editor.change { $0.activeProfile = profile.identifier } }
                    }
                    Button("新建配置…") { editing = RMProfile() }
                }
            }
        }
        .formStyle(.grouped)
        .sheet(isPresented: Binding(get: { editing != nil }, set: { if !$0 { editing = nil } })) {
            if let editing {
                ProfileEditor(profile: editing) { changed in
                    editor.change { settings in
                        var profiles = settings.profiles
                        if let index = profiles.firstIndex(where: { $0.identifier == changed.identifier }) {
                            profiles[index] = changed
                        } else {
                            profiles.append(changed)
                        }
                        settings.profiles = profiles
                        settings.activeProfile = changed.identifier
                    }
                }
            }
        }
    }

    private func chooseBlender() {
        guard let path = BlenderPanel.choose() else { return }
        model.report("无法使用所选的 Blender", model.node.useBlender(at: path))
        model.reloadSettings()
    }
}

enum BlenderPanel {
    @MainActor static func choose() -> String? {
        let panel = NSOpenPanel()
        panel.title = "选择 Blender"
        panel.directoryURL = URL(fileURLWithPath: "/Applications")
        panel.allowedContentTypes = [.applicationBundle, .unixExecutable]
        return panel.runModal() == .OK ? panel.url?.path : nil
    }
}

private struct ProfileEditor: View {
    @Environment(\.dismiss) private var dismiss
    let profile: RMProfile
    let save: (RMProfile) -> Void
    @State private var name = ""
    @State private var path = ""

    var body: some View {
        VStack(spacing: 0) {
            Form {
                TextField("名称", text: $name, prompt: Text("例如 Blender 5.2"))
                LabeledContent("程序") {
                    VStack(alignment: .trailing) {
                        Text(path.isEmpty ? "自动查找" : Format.shortPath(path))
                            .foregroundStyle(.secondary).lineLimit(2)
                        Button("选择…") { if let chosen = BlenderPanel.choose() { path = chosen } }
                    }
                }
            }
            .formStyle(.grouped)
            HStack {
                Spacer()
                Button("取消") { dismiss() }.keyboardShortcut(.cancelAction)
                Button("保存") {
                    profile.name = name
                    profile.path = path
                    dismiss()
                    save(profile)
                }
                .keyboardShortcut(.defaultAction)
                .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            .padding(16)
        }
        .frame(width: 440)
        .onAppear { name = profile.name; path = profile.path }
    }
}

private struct StorageSettings: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        Form {
            if let settings = model.settings {
                if settings.usesLibrary { library(settings) } else { local(settings) }
                Section {
                    folder("配置和任务记录", settings.dataPath)
                    LabeledContent("日志") { Button("在访达中显示") { model.revealLog() } }
                } footer: {
                    Text("配置文件含有本机凭证，不要公开分享。").font(.caption).foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
    }

    private var busy: Bool { model.activity != nil }

    @ViewBuilder private func library(_ settings: RMSettings) -> some View {
        Section {
            LabeledContent("存储方式", value: "公司 NAS")
            LabeledContent("状态") {
                StatusLabel(text: state, tone: model.overview?.libraryOnline ?? false
                    ? .success : settings.libraryTone)
                    .help(model.overview?.libraryMessage ?? "")
            }
            folder("共享库", settings.libraryPath)
            HStack {
                Button("更换共享库…") { show { model.chooseLibrary() } }
                Button("切换到本地模式") { model.useLocalStorage() }
            }
            .disabled(busy)
        } footer: {
            Text("工程和成片都在 NAS 上，每台电脑直接从 NAS 打开渲染。切换到本地模式后，"
                + "NAS 上已有的任务和成片都保留。")
                .font(.caption).foregroundStyle(.secondary)
        }
        Section {
            folder("渲染输出", settings.outputPath)
            HStack {
                Button("更改…") { model.chooseDefaultOutput() }
                Button("恢复默认") { model.resetDefaultOutput() }.disabled(settings.defaultOutput)
            }
        } footer: {
            Text("对之后新建的任务生效。每个任务会在里面新建自己的文件夹。")
                .font(.caption).foregroundStyle(.secondary)
        }
        Section {
            folder("本机文件", settings.storagePath)
            Button("更改位置…") { show { model.chooseStorageFolder() } }.disabled(busy)
        } footer: {
            Text("只放渲染时的临时文件和日志，要在这台 Mac 自己的磁盘上。")
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    @ViewBuilder private func local(_ settings: RMSettings) -> some View {
        Section {
            LabeledContent("存储方式", value: "本地")
            HStack {
                Button("切换到公司 NAS 模式…") { show { model.chooseLibrary() } }
                if let company = model.overview?.companyLibrary, !company.isEmpty {
                    Button("连接公司默认共享库") { show { model.connectLibrary(nil) } }.help(company)
                }
            }
            .disabled(busy)
        } footer: {
            Text("工程复制到每台参与渲染的电脑。多人协作时，建议把工程和成片都放在公司 NAS 上。")
                .font(.caption).foregroundStyle(.secondary)
        }
        Section {
            folder("工程存储", settings.storagePath)
            Button("更改位置…") { show { model.chooseStorageFolder() } }.disabled(busy)
        } footer: {
            Text("保存工程副本、缓存、预览和渲染时的临时文件。最终图像写入工程自己的输出文件夹，不在这里。")
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    private var state: String {
        guard let overview = model.overview else { return "" }
        return overview.libraryOnline ? "已连接" : overview.statusText
    }

    /// Progress and results appear in the main window.
    private func show(_ action: () -> Void) {
        model.showMainWindow()
        action()
    }

    private func folder(_ title: String, _ path: String) -> some View {
        LabeledContent(title) {
            HStack {
                Text(Format.shortPath(path)).foregroundStyle(.secondary).lineLimit(2)
                    .multilineTextAlignment(.trailing).textSelection(.enabled)
                Button { NSWorkspace.shared.open(URL(fileURLWithPath: path)) } label: {
                    Image(systemName: "arrow.right.circle")
                }
                .buttonStyle(.borderless)
                .help("在访达中打开")
            }
        }
    }
}
