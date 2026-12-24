import AppKit
import ServiceManagement

/// "Open at login" through the system's login items, visible to the user in
/// System Settings.
enum LoginItem {
    static var isEnabled: Bool { simulated || SMAppService.mainApp.status == .enabled }

    /// Development builds can check the hidden start without a real login item.
    private static var simulated: Bool {
        #if RM_DEV_TOOLS
        return ProcessInfo.processInfo.environment["RENDERMESH_TEST_LOGIN"] == "1"
        #else
        return false
        #endif
    }

    /// The program runs from a temporary read-only copy when it was opened
    /// directly from the download folder.
    static var isTranslocated: Bool { Bundle.main.bundlePath.contains("/AppTranslocation/") }

    static func set(_ enabled: Bool) -> String? {
        if enabled && isTranslocated {
            return "请先把 RenderMesh 移到“应用程序”文件夹，再开启登录时启动。"
        }
        guard enabled != isEnabled else { return nil }
        do {
            if enabled {
                try SMAppService.mainApp.register()
                if SMAppService.mainApp.status == .requiresApproval {
                    SMAppService.openSystemSettingsLoginItems()
                    return "请在“系统设置 → 通用 → 登录项与扩展”中允许 RenderMesh。"
                }
            } else {
                try SMAppService.mainApp.unregister()
            }
            return nil
        } catch {
            return "无法更改登录时启动：\(error.localizedDescription)"
        }
    }

    static var launchedAtLogin: Bool {
        if simulated { return true }
        guard let event = NSAppleEventManager.shared().currentAppleEvent,
              event.eventID == kAEOpenApplication else { return false }
        return event.paramDescriptor(forKeyword: keyAEPropData)?.enumCodeValue ==
            keyAELaunchedAsLogInItem
    }
}
