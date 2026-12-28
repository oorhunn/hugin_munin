import SwiftUI

enum Format {
    static func bytes(_ value: UInt64) -> String {
        let units = ["B", "KB", "MB", "GB", "TB"]
        var value = Double(value)
        var unit = 0
        while value >= 1024 && unit < units.count - 1 {
            value /= 1024
            unit += 1
        }
        return String(format: unit >= 3 ? "%.1f %@" : "%.0f %@", value, units[unit])
    }

    /// A size always in GB, such as "7.8 GB", or "12 GB" from ten up to stay short.
    static func gigabytes(_ value: UInt64?) -> String {
        guard let value else { return "–" }
        let size = Double(value) / 1_073_741_824
        return String(format: size < 9.95 ? "%.1f GB" : "%.0f GB", size)
    }

    /// Names the unit once, such as "12.4 of 16.0 GB", to fit under a narrow stat.
    static func usedGigabytes(_ used: UInt64, of total: UInt64) -> String {
        String(format: "%.1f of %.1f GB", Double(used) / 1_073_741_824, Double(total) / 1_073_741_824)
    }

    /// A signed size, such as "+1.2 GB".
    static func change(_ value: Int64) -> String {
        guard value != 0 else { return "0 B" }
        return (value > 0 ? "+" : "−") + bytes(value.magnitude)
    }

    /// Elapsed time, such as "42s", "3m", or "1h 5m".
    static func duration(_ seconds: Double) -> String {
        let seconds = max(0, Int(seconds))
        if seconds < 60 { return "\(seconds)s" }
        let minutes = seconds / 60
        return minutes < 60 ? "\(minutes)m" : "\(minutes / 60)h \(minutes % 60)m"
    }

    static func percent(_ value: Double?) -> String {
        guard let value else { return "–" }
        return String(format: "%.0f%%", value)
    }
}

extension Color {
    /// Green below 50%, yellow below 80%, red above.
    static func level(_ percent: Double?) -> Color {
        guard let percent else { return .secondary }
        return percent < 50 ? .green : percent < 80 ? .yellow : .red
    }
}

/// Horizontal meter with a rounded track.
struct Meter: View {
    let percent: Double?

    var body: some View {
        GeometryReader { geometry in
            ZStack(alignment: .leading) {
                Capsule().fill(.quaternary)
                Capsule().fill(Color.level(percent))
                    .frame(width: geometry.size.width * min(max((percent ?? 0) / 100, 0), 1))
            }
        }
        .frame(height: 6)
    }
}

/// Notch button: a muted tinted fill with a soft border, so it stands out on the black notch
/// panel without glowing.
struct NotchButtonStyle: ButtonStyle {
    var tint: Color = .notchSlate

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.callout.weight(.medium))
            .foregroundStyle(.white.opacity(0.85))
            .padding(.horizontal, 10)
            .padding(.vertical, 4)
            .background(tint.opacity(configuration.isPressed ? 0.3 : 0.15),
                        in: RoundedRectangle(cornerRadius: 6))
            .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(tint.opacity(0.6), lineWidth: 1))
            .contentShape(RoundedRectangle(cornerRadius: 6))
    }
}

extension Color {
    /// Desaturated blue-gray for ordinary notch buttons.
    static let notchSlate = Color(red: 0.55, green: 0.62, blue: 0.72)
    /// Soft green for jobs in progress.
    static let notchActive = Color(red: 0.49, green: 0.78, blue: 0.58)
    /// Dusty red for destructive notch buttons.
    static let notchClay = Color(red: 0.72, green: 0.45, blue: 0.43)
}

extension ButtonStyle where Self == NotchButtonStyle {
    static var notch: NotchButtonStyle { NotchButtonStyle() }
    static func notch(_ tint: Color) -> NotchButtonStyle { NotchButtonStyle(tint: tint) }
}
