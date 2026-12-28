import AppKit
import Carbon.HIToolbox
import HMBridge
import Observation
import ServiceManagement
import SwiftUI

/// A metric the notch can show. The declaration order is the order on screen.
enum Metric: String, CaseIterable, Identifiable {
    case cpu, gpu, memory, swap, disk, fan

    var id: Self { self }

    var title: String {
        switch self {
        case .cpu: "CPU"
        case .memory: "Memory"
        case .swap: "Swap"
        case .disk: "Disk"
        case .gpu: "GPU"
        case .fan: "Fan"
        }
    }

    var symbol: String {
        switch self {
        case .cpu: "cpu"
        case .memory: "memorychip"
        case .swap: "arrow.left.arrow.right"
        case .disk: "internaldrive"
        case .gpu: "display"
        case .fan: "fan"
        }
    }

    /// Nil when unknown, and always for swap: macOS grows it on demand, so it has no fixed total.
    func percent(in state: SystemState) -> Double? {
        switch self {
        case .cpu: state.cpuPercent
        case .memory: state.memoryPercent
        case .swap: nil
        case .disk: state.diskPercent
        case .gpu: state.gpuPercent
        case .fan: state.fanPercent
        }
    }

    /// The reading as text: a size for swap and a percentage for the rest.
    func reading(in state: SystemState) -> String {
        self == .swap ? Format.gigabytes(state.swapUsed) : Format.percent(percent(in: state))
    }
}

/// User preferences, saved between launches.
@MainActor @Observable
final class Settings {
    @ObservationIgnored private let defaults: UserDefaults
    let monitoring = MonitoringPreferences()

    static let intervals: [Double] = [0.5, 1, 2, 5, 10]
    static let clipboardCapacities: [Int] = [10, 25, 50, 100, 200]

    @ObservationIgnored var onIntervalChange: ((Double) -> Void)?
    @ObservationIgnored var onWingMetricsChange: (() -> Void)?
    @ObservationIgnored var onClipboardCapacityChange: ((Int) -> Void)?
    @ObservationIgnored var onShortcutChange: ((HotKey) -> Void)?
    @ObservationIgnored var onKeepClipboardHistoryChange: (() -> Void)?

    var interval: Double {
        didSet {
            defaults.set(interval, forKey: "interval")
            onIntervalChange?(interval)
        }
    }

    /// Shown beside the notch until the user chooses. Fan is left out, because many Macs have none
    /// and it would widen both wings.
    static let defaultWingMetrics: Set<Metric> = [.cpu, .gpu, .memory, .disk]

    /// The metrics beside the collapsed notch.
    var wingMetrics: Set<Metric> {
        didSet {
            defaults.set(wingMetrics.map(\.rawValue), forKey: "wingMetrics")
            onWingMetricsChange?()
        }
    }

    /// How many copies the clipboard history keeps.
    var clipboardCapacity: Int {
        didSet {
            defaults.set(clipboardCapacity, forKey: "clipboardCapacity")
            onClipboardCapacityChange?(clipboardCapacity)
        }
    }

    /// Whether the clipboard history survives quitting the app.
    var keepClipboardHistory: Bool {
        didSet {
            defaults.set(keepClipboardHistory, forKey: "keepClipboardHistory")
            onKeepClipboardHistoryChange?()
        }
    }

    /// Where the history is saved, or nil when it should stay in memory.
    var clipboardHistoryFile: URL? {
        guard keepClipboardHistory else { return nil }
        return FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first?
            .appendingPathComponent("HuginMunin/clipboard-history.bin")
    }

    /// The shortcut that opens the clipboard history.
    var shortcut: HotKey {
        didSet {
            defaults.set(Int(shortcut.keyCode), forKey: "shortcutKeyCode")
            defaults.set(Int(shortcut.modifiers), forKey: "shortcutModifiers")
            onShortcutChange?(shortcut)
        }
    }

    /// The chosen metrics in screen order, with the first half left of the notch.
    private var orderedWingMetrics: [Metric] { Metric.allCases.filter(wingMetrics.contains) }
    private var leftCount: Int { (orderedWingMetrics.count + 1) / 2 }
    var leftMetrics: [Metric] { Array(orderedWingMetrics.prefix(leftCount)) }
    var rightMetrics: [Metric] { Array(orderedWingMetrics.dropFirst(leftCount)) }

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        let saved = defaults.double(forKey: "interval")
        interval = Self.intervals.contains(saved) ? saved : 1
        wingMetrics = defaults.stringArray(forKey: "wingMetrics")
            .map { Set($0.compactMap(Metric.init(rawValue:))) } ?? Self.defaultWingMetrics
        let savedCapacity = defaults.integer(forKey: "clipboardCapacity")
        clipboardCapacity = Self.clipboardCapacities.contains(savedCapacity) ? savedCapacity : 50
        keepClipboardHistory = defaults.object(forKey: "keepClipboardHistory") as? Bool ?? true
        if defaults.object(forKey: "shortcutKeyCode") == nil {
            shortcut = .standard
        } else {
            let saved = HotKey(keyCode: UInt32(exactly: defaults.integer(forKey: "shortcutKeyCode")) ?? UInt32.max,
                               modifiers: UInt32(exactly: defaults.integer(forKey: "shortcutModifiers")) ?? 0)
            // Migrate the former default while preserving custom combinations.
            let oldDefault = HotKey(keyCode: UInt32(kVK_ANSI_C), modifiers: UInt32(cmdKey | shiftKey))
            shortcut = saved.isValid && saved != oldDefault ? saved : .standard
        }
    }
}

/// The app's login item. macOS owns this state, because the user can also change it in System
/// Settings, so it is read from the system rather than saved with the other settings.
@MainActor @Observable
final class LoginItem {
    private(set) var status = SMAppService.mainApp.status
    private(set) var errorMessage: String?

    var isOn: Bool { status == .enabled || status == .requiresApproval }

    func refresh() { status = SMAppService.mainApp.status }

    func set(_ on: Bool) {
        do {
            if on {
                try SMAppService.mainApp.register()
            } else {
                try SMAppService.mainApp.unregister()
            }
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
        refresh()
    }
}

struct AgentIntegration: Decodable, Identifiable {
    let id: String
    let name: String
    let path: String
    let enabled: Bool
    let needs_update: Bool
    let error: String?
}

private struct MonitoringConfiguration: Decodable {
    let agents: [AgentIntegration]?
    let patterns: [String]?
    let runner_available: Bool?
    let error: String?
}

/// The core owns instruction files, matching rules, and persistence.
@MainActor @Observable
final class MonitoringPreferences {
    var agents: [AgentIntegration] = []
    var filters = ""
    var error: String?
    var runnerAvailable = false

    func refresh() { receive(hm_monitoring_settings()) }

    func setAgent(_ agent: AgentIntegration, enabled: Bool) {
        receive(hm_monitoring_set_agent(agent.id, enabled))
    }

    func saveFilters() {
        let values = filters.components(separatedBy: ",")
        guard let data = try? JSONEncoder().encode(values),
              let json = String(data: data, encoding: .utf8) else { return }
        receive(hm_monitoring_set_patterns(json))
    }

    private func receive(_ pointer: UnsafeMutablePointer<CChar>?) {
        guard let pointer else {
            error = "Unable to read monitoring settings."
            return
        }
        defer { hm_monitoring_free(pointer) }
        guard let data = String(cString: pointer).data(using: .utf8),
              let snapshot = try? JSONDecoder().decode(MonitoringConfiguration.self, from: data) else {
            error = "Unable to read monitoring settings."
            return
        }
        error = snapshot.error
        if let agents = snapshot.agents { self.agents = agents }
        if let patterns = snapshot.patterns { filters = patterns.joined(separator: ", ") }
        if let available = snapshot.runner_available { runnerAvailable = available }
    }
}

private struct MonitoringPreferencesView: View {
    @Bindable var preferences: MonitoringPreferences

    var body: some View {
        Section("Agent registration on this Mac") {
            ForEach(preferences.agents) { agent in
                Toggle(agent.name, isOn: Binding(get: { agent.enabled }, set: {
                    preferences.setAgent(agent, enabled: $0)
                }))
                .help(agent.path)
                if agent.needs_update {
                    Button("Update \(agent.name) setup") { preferences.setAgent(agent, enabled: true) }
                }
                if let error = agent.error {
                    Text(error).font(.caption).foregroundStyle(.red)
                }
            }
            Text("Requires registration for heavy tasks in every repo. Restart agent sessions after changing. Instructions guide agents; they do not enforce command execution.")
                .font(.caption).foregroundStyle(.secondary)
            if !preferences.runnerAvailable {
                Text("hm-run is missing. Reinstall the app to enable registration.")
                    .font(.caption).foregroundStyle(.red)
            }
        }
        Section("Observe processes") {
            TextField("Executable names", text: $preferences.filters, prompt: Text("python, node, cargo"))
            Button("Save process selection") { preferences.saveFilters() }
            Text("Comma-separated parts of executable names, ignoring case. Matches your account’s processes, including existing runs. Leave empty to turn off. Observed processes have no resource reservation.")
                .font(.caption).foregroundStyle(.secondary)
        }
        if let error = preferences.error {
            Text(error).font(.caption).foregroundStyle(.red)
        }
        // Refresh when opened, preserving unsaved filter edits during sampling.
        Text("Agent setup preserves existing instructions and keeps a backup before the first change.")
            .font(.caption).foregroundStyle(.secondary)
            .onAppear { preferences.refresh() }
    }
}

struct SettingsView: View {
    @Bindable var settings: Settings
    let clipboard: ClipboardStore
    let loginItem: LoginItem
    let shortcutRecorder: ShortcutRecorder

    var body: some View {
        ScrollView {
            Form {
                Picker("Update every", selection: $settings.interval) {
                    ForEach(Settings.intervals, id: \.self) { interval in
                        Text(interval.formatted() + " s").tag(interval)
                    }
                }
                LabeledContent("Beside the notch") {
                    HStack(spacing: 12) {
                        ForEach(Metric.allCases) { metric in
                            Toggle(metric.title, isOn: binding(for: metric))
                                .toggleStyle(.checkbox)
                        }
                    }
                }
                Toggle("Launch at login", isOn: Binding(get: { loginItem.isOn }, set: { loginItem.set($0) }))
                if loginItem.status == .requiresApproval {
                    HStack {
                        Text("Needs your approval in System Settings.")
                        Button("Open Login Items") { SMAppService.openSystemSettingsLoginItems() }
                    }
                    .font(.caption)
                }
                if let error = loginItem.errorMessage {
                    Text(error).font(.caption).foregroundStyle(.red)
                }
                MonitoringPreferencesView(preferences: settings.monitoring)
                Section("Clipboard") {
                    Picker("History length", selection: $settings.clipboardCapacity) {
                        ForEach(Settings.clipboardCapacities, id: \.self) { capacity in
                            Text("\(capacity)").tag(capacity)
                        }
                    }
                    ShortcutPicker(settings: settings, recorder: shortcutRecorder)
                    Toggle("Keep history after quitting", isOn: $settings.keepClipboardHistory)
                    Text("Saved on this Mac without encryption, readable only by your account.")
                        .font(.caption).foregroundStyle(.secondary)
                    LabeledContent("Automatic paste") {
                        Button("Allow Accessibility…") { ClipboardPasteDelivery.requestPermission() }
                    }
                    Text("Without Accessibility permission, choosing an entry copies it; paste with ⌘V.")
                        .font(.caption).foregroundStyle(.secondary)
                    LabeledContent("History") {
                        Button("Clear History") { clipboard.clear() }
                            .disabled(clipboard.entries.isEmpty)
                    }
                    if let error = clipboard.persistenceError {
                        Text(error).font(.caption).foregroundStyle(.red)
                        HStack {
                            if clipboard.persistenceRetryScheduled {
                                Text("Retrying automatically…").font(.caption)
                            }
                            Button("Retry History Storage") { clipboard.retryPersistence() }
                        }
                    }
                }
            }
            .onAppear { clipboard.refreshPersistenceStatus() }
            .onReceive(Timer.publish(every: 1, on: .main, in: .common).autoconnect()) { _ in
                clipboard.refreshPersistenceStatus()
            }
        }
        .pickerStyle(.segmented)
        .padding(20)
        .frame(width: 480, height: 650)
    }

    private func binding(for metric: Metric) -> Binding<Bool> {
        Binding(get: { settings.wingMetrics.contains(metric) }, set: { shown in
            if shown {
                settings.wingMetrics.insert(metric)
            } else {
                settings.wingMetrics.remove(metric)
            }
        })
    }
}

/// Records a new global shortcut. A click starts listening; the next key combination that has
/// Cmd, Option, or Control in it becomes the shortcut, and Escape cancels. A class, because the
/// project keeps UI state in `@Observable` objects rather than `@State`.
@MainActor @Observable
final class ShortcutRecorder {
    private(set) var recording = false
    @ObservationIgnored private var monitor: Any?
    @ObservationIgnored var onRecord: ((HotKey) -> Void)?

    func toggle() { recording ? cancel() : begin() }

    func cancel() {
        if let monitor {
            NSEvent.removeMonitor(monitor)
            self.monitor = nil
        }
        recording = false
    }

    private func begin() {
        guard !recording else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak self] event in
            MainActor.assumeIsolated { self?.press(event) }
            return nil // the recorder swallows every key while it listens
        }
        recording = true
    }

    func press(_ event: NSEvent) {
        guard recording else { return }
        let pressed = HotKey(keyCode: UInt32(event.keyCode),
                             modifiers: HotKey.carbonModifiers(event.modifierFlags))
        if pressed.isEscape {
            cancel()
        } else if pressed.isValid {
            onRecord?(pressed)
            cancel()
        }
    }
}

/// Records a new global shortcut: click, press a key combination with Cmd, Option, or Control in
/// it, and it takes effect immediately. Escape cancels the recording.
private struct ShortcutPicker: View {
    @Bindable var settings: Settings
    let recorder: ShortcutRecorder

    var body: some View {
        LabeledContent("Open clipboard history") {
            HStack(spacing: 8) {
                Button(recorder.recording ? "Press keys…" : settings.shortcut.label) {
                    recorder.toggle()
                }
                .frame(minWidth: 130)
                if settings.shortcut != .standard {
                    Button("Reset") { settings.shortcut = .standard }
                }
            }
        }
        .onDisappear { recorder.cancel() }
    }
}

/// Owns the settings window. The app has no Dock icon, so opening it must activate the app.
@MainActor
final class SettingsWindowController {
    private let settings: Settings
    private let clipboard: ClipboardStore
    private let loginItem = LoginItem()
    private let shortcutRecorder: ShortcutRecorder
    private var window: NSWindow?

    init(settings: Settings, clipboard: ClipboardStore) {
        self.settings = settings
        self.clipboard = clipboard
        shortcutRecorder = ShortcutRecorder()
        shortcutRecorder.onRecord = { [weak settings] shortcut in
            settings?.shortcut = shortcut
        }
    }

    func show() {
        loginItem.refresh()
        settings.monitoring.refresh()
        let window = self.window ?? makeWindow()
        self.window = window
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
    }

    private func makeWindow() -> NSWindow {
        let window = NSWindow(contentViewController: NSHostingController(
            rootView: SettingsView(settings: settings, clipboard: clipboard, loginItem: loginItem,
                                   shortcutRecorder: shortcutRecorder)
        ))
        window.title = "Hugin & Munin Settings"
        window.styleMask = [.titled, .closable]
        window.isReleasedWhenClosed = false
        window.center()
        return window
    }
}
