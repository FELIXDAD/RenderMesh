// Application entry, windows, menus and life cycle.

import AppKit
import SwiftUI

/// Called by Main.mm when the program starts without a command.
@_cdecl("RenderMeshRunApplication")
public func runApplication() {
    RenderMeshApplication.main()
}

struct RenderMeshApplication: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate
    @StateObject private var model = AppModel.shared

    var body: some Scene {
        Window("RenderMesh", id: MainWindow.identifier) {
            MainWindow()
                .environmentObject(model)
                .preferredColorScheme(model.colorScheme)
        }
        .defaultSize(width: 1180, height: 760)
        .commands { AppCommands(model: model) }

        WindowGroup(id: FrameLogWindow.identifier, for: FrameReference.self) { reference in
            if let reference = reference.wrappedValue {
                FrameLogWindow(reference: reference)
                    .environmentObject(model)
                    .preferredColorScheme(model.colorScheme)
            }
        }
        .defaultSize(width: 820, height: 560)
        .commandsRemoved()

        Settings {
            SettingsWindow()
                .environmentObject(model)
                .preferredColorScheme(model.colorScheme)
        }

        MenuBarExtra {
            MenuBarContent()
                .environmentObject(model)
        } label: {
            MenuBarLabel(model: model)
        }
    }
}

/// The menu bar icon stays while the window is closed, like the notification
/// area icon on Windows.
struct MenuBarLabel: View {
    @ObservedObject var model: AppModel
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        Image(systemName: model.menuBarSymbol)
            .accessibilityLabel("RenderMesh：\(model.overview?.statusText ?? "正在启动")")
            // The label exists as long as the program runs, so it can open the
            // window for the application delegate.
            .onAppear { model.openMainWindow = { openWindow(id: MainWindow.identifier) } }
    }
}

struct MenuBarContent: View {
    @EnvironmentObject private var model: AppModel
    @Environment(\.openSettings) private var openSettings

    var body: some View {
        if let overview = model.overview {
            Text(overview.statusText)
            if overview.activeJobs > 0 {
                Text("任务进度 \(overview.completedFrames) / \(overview.totalFrames) 帧")
            }
            Text("匹配 ID \(overview.matchID) · \(overview.computers) 台电脑")
            Divider()
            Toggle("共享本机算力", isOn: Binding(
                get: { overview.sharing },
                set: { model.setSharing($0) }))
        } else {
            Text("节点未运行")
        }
        Divider()
        Button("打开 RenderMesh") { model.showMainWindow() }
        Button("设置…") {
            NSApp.activate(ignoringOtherApps: true)
            openSettings()
        }
        Divider()
        Button("退出 RenderMesh") { NSApp.terminate(nil) }
    }
}

struct AppCommands: Commands {
    @ObservedObject var model: AppModel

    var body: some Commands {
        CommandGroup(replacing: .newItem) {
            Button("添加 Blender 工程…") { model.chooseProject() }
                .keyboardShortcut("o")
                .disabled(!model.canImport)
        }
        CommandGroup(after: .toolbar) {
            ForEach(Page.allCases) { page in
                Button(page.title) { model.page = page }
                    .keyboardShortcut(page.shortcut, modifiers: .command)
            }
            Divider()
        }
        CommandGroup(replacing: .help) {
            Link("使用指南", destination: ProjectLinks.guide)
            Link("反馈问题", destination: ProjectLinks.issues)
            Divider()
            Button("显示日志") { model.revealLog() }
        }
    }
}

enum ProjectLinks {
    static let guide = URL(string: "https://github.com/FELIXDAD/RenderMesh/blob/main/docs/USER_GUIDE.md")!
    static let issues = URL(string: "https://github.com/FELIXDAD/RenderMesh/issues")!
    static let releases = URL(string: "https://github.com/FELIXDAD/RenderMesh/releases")!
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    private var startedHidden = false

    func applicationWillFinishLaunching(_ notification: Notification) {
        NSWindow.allowsAutomaticWindowTabbing = false
        let model = AppModel.shared
        model.start()
        startedHidden = LoginItem.launchedAtLogin && model.startsHidden
        if startedHidden { NSApp.setActivationPolicy(.accessory) }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        DispatchQueue.main.async {
            let windows = NSApp.windows.filter { $0.canBecomeMain }
            if self.startedHidden {
                windows.forEach { $0.close() }
            } else if !windows.contains(where: { $0.isVisible || $0.isMiniaturized }) {
                // macOS restores a window that was closed before the last quit
                // as closed.
                AppModel.shared.openMainWindow?()
            }
        }
        NotificationCenter.default.addObserver(
            self, selector: #selector(windowWillClose),
            name: NSWindow.willCloseNotification, object: nil)
        AppModel.shared.presentStartupProblem()
    }

    /// Without a window the program continues in the menu bar only.
    @objc private func windowWillClose(_ notification: Notification) {
        guard let closing = notification.object as? NSWindow, closing.canBecomeMain else { return }
        DispatchQueue.main.async {
            let open = NSApp.windows.contains {
                $0 !== closing && $0.canBecomeMain && ($0.isVisible || $0.isMiniaturized)
            }
            if !open && !AppModel.shared.quitsOnClose { NSApp.setActivationPolicy(.accessory) }
        }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        AppModel.shared.quitsOnClose
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        if !hasVisibleWindows { AppModel.shared.showMainWindow() }
        return false
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        let model = AppModel.shared
        guard let overview = model.overview, overview.activeJobs > 0 || overview.assignedFrames > 0
        else { return .terminateNow }
        NSApp.activate(ignoringOtherApps: true)
        let alert = NSAlert()
        alert.messageText = "仍有渲染任务在进行"
        alert.informativeText =
            "退出会停止本机的渲染，并让其他电脑无法交回结果。未完成的帧会在下次打开后继续。"
        alert.addButton(withTitle: "退出")
        alert.addButton(withTitle: "取消")
        return alert.runModal() == .alertFirstButtonReturn ? .terminateNow : .terminateCancel
    }

    func applicationWillTerminate(_ notification: Notification) {
        AppModel.shared.stop()
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        AppModel.shared.importProjects(urls)
    }
}
