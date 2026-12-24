import SwiftUI

extension RMTone {
    var color: Color {
        switch self {
        case .success: return .green
        case .active: return .blue
        case .warning: return .orange
        case .error: return .red
        default: return .secondary
        }
    }
}

/// State as a coloured dot with text; the text alone also carries the meaning.
struct StatusLabel: View {
    let text: String
    let tone: RMTone

    var body: some View {
        HStack(spacing: 6) {
            Circle().fill(tone.color).frame(width: 7, height: 7).accessibilityHidden(true)
            Text(text).lineLimit(1)
        }
    }
}

struct StatusBadge: View {
    let text: String
    let tone: RMTone

    var body: some View {
        Text(text)
            .font(.caption.weight(.medium))
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(tone.color.opacity(0.16), in: Capsule())
            .foregroundStyle(tone == .neutral || tone == .muted ? Color.secondary : tone.color)
    }
}

/// Determinate progress without the delayed animation of ProgressView.
struct ProgressBar: View {
    let value: Double
    var tint: Color = .accentColor

    var body: some View {
        GeometryReader { geometry in
            Capsule().fill(.quaternary)
                .overlay(alignment: .leading) {
                    Capsule().fill(tint)
                        .frame(width: geometry.size.width * min(1, max(0, value)))
                }
        }
        .frame(height: 6)
        .accessibilityElement()
        .accessibilityLabel("进度")
        .accessibilityValue("\(Int(min(1, max(0, value)) * 100))%")
    }
}

struct Banner<Trailing: View>: View {
    let symbol: String
    let tone: RMTone
    let text: String
    @ViewBuilder var trailing: Trailing

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 10) {
            Image(systemName: symbol).foregroundStyle(tone.color)
            Text(text).fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 8)
            trailing
        }
        .font(.callout)
        .padding(.horizontal, 12)
        .padding(.vertical, 9)
        .background(tone.color.opacity(0.1), in: RoundedRectangle(cornerRadius: 8))
    }
}

extension Banner where Trailing == EmptyView {
    init(symbol: String, tone: RMTone, text: String) {
        self.init(symbol: symbol, tone: tone, text: text) { EmptyView() }
    }
}

/// Mixed systems produce slightly different images; see docs/USER_GUIDE.md.
struct MixedSystemsNotice: View {
    var body: some View {
        Banner(symbol: "exclamationmark.triangle", tone: .warning,
               text: "参与电脑同时有 macOS 和 Windows。Metal 与 OptiX/CUDA 等后端的噪点、降噪和 "
                   + "Eevee 效果可能略有差异，同一段动画混合渲染时可能出现帧间闪动。"
                   + "对一致性要求高的镜头，请在“渲染主机”里只保留同一种系统。")
    }
}

enum Format {
    private static let time: DateFormatter = {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "zh_CN")
        formatter.dateFormat = "M月d日 HH:mm:ss"
        return formatter
    }()

    private static let timeToday: DateFormatter = {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "zh_CN")
        formatter.dateFormat = "HH:mm:ss"
        return formatter
    }()

    static func date(_ value: Date?) -> String {
        guard let value else { return "—" }
        return (Calendar.current.isDateInToday(value) ? timeToday : time).string(from: value)
    }

    static func duration(from start: Date?, to end: Date?) -> String {
        guard let start else { return "—" }
        let seconds = max(0, (end ?? Date()).timeIntervalSince(start))
        if seconds < 60 { return String(format: "%.1f 秒", seconds) }
        let whole = Int(seconds)
        return whole < 3600
            ? String(format: "%d 分 %02d 秒", whole / 60, whole % 60)
            : String(format: "%d 小时 %02d 分", whole / 3600, whole % 3600 / 60)
    }

    static func speed(_ bytesPerSecond: Double) -> String {
        ByteCountFormatter.string(fromByteCount: Int64(bytesPerSecond), countStyle: .file) + "/秒"
    }

    static func shortPath(_ path: String) -> String { (path as NSString).abbreviatingWithTildeInPath }
}
