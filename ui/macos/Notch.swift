import AppKit
import Observation
import SwiftUI

/// Where the notch is on a screen, in AppKit screen coordinates (origin bottom-left).
struct NotchGeometry: Equatable {
    static let metricWidth: CGFloat = 62
    static let wingPadding: CGFloat = 14
    static let expandedWidth: CGFloat = 640
    static let expandedHeightWithShelf: CGFloat = 446
    /// Drops the shelf and the gap above it, so the jobs list keeps its height.
    static let expandedHeightWithoutShelf: CGFloat = 319
    /// Height of the slides at the top of the expanded panel. Fixed so that a swipe can be told
    /// apart from one over the file shelf below, which scrolls sideways itself.
    static let slideHeight: CGFloat = 62
    static let slideTop: CGFloat = 8

    let screenFrame: NSRect
    let notchWidth: CGFloat // 0 on screens without a notch
    let height: CGFloat // notch or menu bar height

    init(screen: NSScreen?) {
        guard let screen else {
            screenFrame = .zero
            notchWidth = 0
            height = 24
            return
        }
        screenFrame = screen.frame
        if screen.safeAreaInsets.top > 0, let left = screen.auxiliaryTopLeftArea,
           let right = screen.auxiliaryTopRightArea {
            notchWidth = screen.frame.width - left.width - right.width
            height = screen.safeAreaInsets.top
        } else {
            // No notch: sit in the middle of the menu bar as a small pill.
            notchWidth = 0
            height = max(screen.frame.maxY - screen.visibleFrame.maxY, 24)
        }
    }

    /// Width beside the notch for `metrics` labels. An empty side keeps room to catch the pointer.
    static func wingWidth(metrics: Int) -> CGFloat {
        wingPadding + metricWidth * CGFloat(max(metrics, 1))
    }

    /// Both wings match the wider one, so the panel stays centred on the notch.
    func collapsedSize(wingMetrics: Int) -> CGSize {
        CGSize(width: notchWidth + 2 * Self.wingWidth(metrics: wingMetrics), height: height)
    }

    /// Full expanded size including the notch or menu bar strip.
    func expandedSize(showingShelf: Bool) -> CGSize {
        CGSize(width: Self.expandedWidth,
               height: (showingShelf ? Self.expandedHeightWithShelf : Self.expandedHeightWithoutShelf) + height)
    }

    /// Rectangle of the given size hanging from the top centre of the screen.
    func rect(_ size: CGSize) -> NSRect {
        NSRect(x: screenFrame.midX - size.width / 2, y: screenFrame.maxY - size.height,
               width: size.width, height: size.height)
    }
}

/// A slide of the expanded panel. The declaration order is the order on screen.
enum NotchPage: String, CaseIterable, Identifiable {
    case system = "System", disk = "Disk"

    var id: Self { self }
}

@MainActor @Observable
final class NotchState {
    var expanded = false
    var dragging = false {
        didSet { if oldValue, !dragging { onDragEnd?() } }
    }

    /// The queued job being moved in the jobs list.
    var jobDrag: JobDrag?

    @ObservationIgnored var onDragEnd: (() -> Void)?
    let shelf = FileShelf()
    var geometry: NotchGeometry
    var page = NotchPage.system

    init(geometry: NotchGeometry) { self.geometry = geometry }

    /// Moves to the slide `offset` places along, and stays put at either end.
    func movePage(by offset: Int) {
        let pages = NotchPage.allCases
        guard let index = pages.firstIndex(of: page), pages.indices.contains(index + offset) else { return }
        show(pages[index + offset])
    }

    func show(_ page: NotchPage) {
        withAnimation(.easeInOut(duration: 0.25)) { self.page = page }
    }
}

/// Borderless panel that floats over the menu bar around the notch and expands on hover.
///
/// Hover is detected with tracking areas rather than a system-wide mouse-move monitor, so the
/// app only hears about the pointer when it crosses the notch or the expanded panel.
@MainActor
final class NotchController {
    private let panel: NSPanel
    /// Catches the pointer over the collapsed notch while `panel` lets clicks through.
    private let trigger: NSPanel
    private let state: NotchState
    private let settings: Settings
    private let triggerTracker = HoverTracker()
    private let panelTracker = HoverTracker()
    private var screenObserver: NSObjectProtocol?
    private var collapseWork: DispatchWorkItem?
    private var swipeDistance: CGFloat = 0
    private var swipeUsed = false

    init(monitor: Monitor, disk: DiskTracker, settings: Settings,
         openSettings: @escaping () -> Void, openDisk: @escaping () -> Void) {
        self.settings = settings
        state = NotchState(geometry: NotchGeometry(screen: Self.preferredScreen()))
        panel = Self.makePanel(level: Int(CGWindowLevelForKey(.mainMenuWindow)) + 3)
        panel.ignoresMouseEvents = true

        // Sits just under the panel, which draws the notch over it. A fully transparent window
        // would let the pointer through, so it gets an invisible sliver of alpha.
        trigger = Self.makePanel(level: Int(CGWindowLevelForKey(.mainMenuWindow)) + 2)
        let catcher = ShelfDropHosting(rootView: AnyView(Color.clear))
        catcher.wantsLayer = true
        catcher.layer?.backgroundColor = NSColor.black.withAlphaComponent(0.01).cgColor
        trigger.contentView = catcher

        state.onDragEnd = { [weak self] in self?.dragEnded() }
        state.shelf.onChange = { [weak self] in self?.layout() }

        let hosting = ShelfDropHosting(rootView: AnyView(NotchView(monitor: monitor, disk: disk, settings: settings,
                                                                   state: state, openSettings: openSettings,
                                                                   openDisk: openDisk)))
        hosting.sizingOptions = []
        panel.contentView = hosting
        for receiver in [hosting, catcher] {
            receiver.onEnter = { [weak self] in self?.setExpanded(true) }
            receiver.onExit = { [weak self] in self?.scheduleCollapse() }
            receiver.onDrop = { [weak self] urls in
                self?.state.shelf.add(urls)
                self?.setExpanded(true)
            }
        }

        triggerTracker.onEnter = { [weak self] in self?.setExpanded(true) }
        triggerTracker.attach(to: catcher)
        panelTracker.onEnter = { [weak self] in self?.cancelCollapse() }
        panelTracker.onExit = { [weak self] in self?.scheduleCollapse() }
        NSEvent.addLocalMonitorForEvents(matching: .scrollWheel) { [weak self] event in
            MainActor.assumeIsolated { self?.handleScroll(event) }
            return event
        }
        layout()
    }

    /// True when the pointer is over the slides, as opposed to the lists below them.
    private func isOverSlides(_ event: NSEvent) -> Bool {
        let fromTop = panel.frame.height - event.locationInWindow.y - state.geometry.height
        return (0...(NotchGeometry.slideTop + NotchGeometry.slideHeight)).contains(fromTop)
    }

    /// Turns a horizontal swipe over the slides into one change of slide. A trackpad swipe reports
    /// phases and a mouse does not, so a mouse wheel can move on again once it has travelled as far.
    private func handleScroll(_ event: NSEvent) {
        guard event.window === panel, state.expanded,
              isOverSlides(event), event.momentumPhase == [] else { return }
        if event.phase == .began {
            swipeDistance = 0
            swipeUsed = false
        }
        guard !swipeUsed else { return }
        swipeDistance += event.scrollingDeltaX
        guard abs(swipeDistance) >= 30 else { return }
        state.movePage(by: swipeDistance < 0 ? 1 : -1)
        swipeDistance = 0
        swipeUsed = event.phase != []
    }

    private static func makePanel(level: Int) -> NSPanel {
        let panel = NSPanel(contentRect: .zero, styleMask: [.borderless, .nonactivatingPanel],
                            backing: .buffered, defer: false)
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = false
        panel.level = .init(level)
        // Not .fullScreenAuxiliary, so it stays out of the way of full-screen apps.
        panel.collectionBehavior = [.canJoinAllSpaces, .stationary, .ignoresCycle]
        panel.isMovable = false
        return panel
    }

    func show() {
        trigger.orderFrontRegardless()
        panel.orderFrontRegardless()
        screenObserver = NotificationCenter.default.addObserver(
            forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.layout() }
        }
    }

    /// Prefer the built-in display, which is the one with the notch.
    private static func preferredScreen() -> NSScreen? {
        NSScreen.screens.first { $0.safeAreaInsets.top > 0 } ?? NSScreen.main ?? NSScreen.screens.first
    }

    func layout() {
        state.geometry = NotchGeometry(screen: Self.preferredScreen())
        // The window keeps its expanded size while collapsed, when the transparent part ignores
        // clicks. It follows the shelf so an empty shelf leaves no invisible area catching the pointer.
        let size = state.geometry.expandedSize(showingShelf: !state.shelf.urls.isEmpty)
        panel.setFrame(state.geometry.rect(size), display: true)
        let collapsed = state.geometry.collapsedSize(wingMetrics: settings.leftMetrics.count)
        trigger.setFrame(state.geometry.rect(collapsed), display: false)
    }

    /// The pointer's exit is ignored during a drag, so check for it when the drag ends.
    private func dragEnded() {
        if !panel.frame.contains(NSEvent.mouseLocation) { scheduleCollapse() }
    }

    private func scheduleCollapse() {
        guard state.expanded, !state.dragging, collapseWork == nil else { return }
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.collapseWork = nil
            if !self.state.dragging { self.setExpanded(false) }
        }
        collapseWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2, execute: work)
    }

    private func cancelCollapse() {
        collapseWork?.cancel()
        collapseWork = nil
    }

    private func setExpanded(_ expanded: Bool) {
        cancelCollapse()
        guard state.expanded != expanded else { return }
        withAnimation(.spring(response: 0.35, dampingFraction: 0.8)) { state.expanded = expanded }
        panel.ignoresMouseEvents = !expanded
        if expanded, let view = panel.contentView {
            // The pointer is already over the panel, so only its exit is reported.
            panelTracker.attach(to: view, assumeInside: true)
        } else {
            panelTracker.detach()
        }
    }
}

/// Owns one tracking area that reports the pointer entering and leaving a view.
@MainActor
private final class HoverTracker: NSResponder {
    var onEnter: (() -> Void)?
    var onExit: (() -> Void)?
    private var area: NSTrackingArea?
    private weak var view: NSView?

    func attach(to view: NSView, assumeInside: Bool = false) {
        detach()
        var options: NSTrackingArea.Options = [.mouseEnteredAndExited, .activeAlways, .inVisibleRect]
        if assumeInside { options.insert(.assumeInside) }
        let area = NSTrackingArea(rect: .zero, options: options, owner: self, userInfo: nil)
        view.addTrackingArea(area)
        self.area = area
        self.view = view
    }

    func detach() {
        if let area { view?.removeTrackingArea(area) }
        area = nil
        view = nil
    }

    override func mouseEntered(with event: NSEvent) { onEnter?() }
    override func mouseExited(with event: NSEvent) { onExit?() }
}

struct NotchView: View {
    let monitor: Monitor
    let disk: DiskTracker
    let settings: Settings
    let state: NotchState
    let openSettings: () -> Void
    let openDisk: () -> Void

    var body: some View {
        let geometry = state.geometry
        let size = state.expanded
            ? geometry.expandedSize(showingShelf: !state.shelf.urls.isEmpty)
            : geometry.collapsedSize(wingMetrics: settings.leftMetrics.count)
        let radius: CGFloat = state.expanded ? 24 : 10
        VStack(spacing: 0) {
            ZStack(alignment: .top) {
                UnevenRoundedRectangle(bottomLeadingRadius: radius, bottomTrailingRadius: radius)
                    .fill(.black)
                VStack(spacing: 0) {
                    wings.frame(height: geometry.height)
                        .overlay(alignment: .trailing) {
                            if !state.expanded, geometry.notchWidth > 0, let scan = disk.activeScan {
                                Image(systemName: "externaldrive.fill")
                                    .font(.system(size: 9, weight: .semibold))
                                    .foregroundStyle(.cyan)
                                    .padding(.trailing, 3)
                                    .accessibilityLabel("Scanning \(scan.drive)")
                            }
                        }
                    if state.expanded {
                        VStack(spacing: 10) {
                            // An explicit closure avoids Swift 6.3's IR-generation crash when
                            // adapting the isolated bound method to a Boolean callback.
                            NotchPanel(system: monitor.state, disk: disk, state: state,
                                       openSettings: openSettings, openDisk: openDisk,
                                       setPaused: { monitor.setAdmissionsPaused($0) },
                                       setLimits: { monitor.setLimitsEnabled($0) },
                                       moveJob: { monitor.moveJob($0) },
                                       releaseJob: { monitor.releaseStuckJob($0) },
                                       clearHistory: { monitor.clearJobHistory() })
                            if !state.shelf.urls.isEmpty {
                                FileShelfView(state: state)
                            }
                        }
                        .padding(.horizontal, 20)
                        .padding(.bottom, 12)
                        .transition(.opacity.combined(with: .scale(scale: 0.9, anchor: .top)))
                    }
                }
            }
            .frame(width: size.width, height: size.height)
            Spacer(minLength: 0)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .foregroundStyle(.white)
        .environment(\.colorScheme, .dark)
    }

    /// The metrics chosen in Settings, split across the two sides of the notch.
    private var wings: some View {
        let width = NotchGeometry.wingWidth(metrics: settings.leftMetrics.count)
        return HStack(spacing: 0) {
            wing(settings.leftMetrics).frame(width: width)
            Spacer(minLength: state.geometry.notchWidth)
            wing(settings.rightMetrics).frame(width: width)
        }
        .padding(.horizontal, state.expanded ? 12 : 0)
    }
}

private extension NotchView {
    func wing(_ metrics: [Metric]) -> some View {
        HStack(spacing: 0) {
            ForEach(metrics) { metric in
                WingLabel(symbol: metric.symbol, percent: metric.percent(in: monitor.state),
                          reading: metric.reading(in: monitor.state))
                    .frame(width: NotchGeometry.metricWidth)
            }
        }
    }
}

private struct WingLabel: View {
    let symbol: String
    let percent: Double?
    let reading: String

    var body: some View {
        HStack(spacing: 4) {
            Image(systemName: symbol).font(.system(size: 11, weight: .semibold))
                .foregroundStyle(Color.level(percent))
            Text(reading)
                .font(.system(size: 12, weight: .semibold, design: .rounded))
                .monospacedDigit()
                .contentTransition(.numericText())
                .lineLimit(1)
        }
    }
}

/// Compact readout shown when the notch is expanded, with the jobs list below it. The top is a
/// row of slides navigated by swiping or using the segmented control in the footer. Each slide's
/// position comes straight from the current page, because a ScrollView rebuilt on every expand
/// came to rest a few points out of place.
private struct NotchPanel: View {
    let system: SystemState
    let disk: DiskTracker
    let state: NotchState
    let openSettings: () -> Void
    let openDisk: () -> Void
    let setPaused: (Bool) -> Void
    let setLimits: (Bool) -> Void
    let moveJob: (JobDrag) -> Void
    let releaseJob: (String) -> Void
    let clearHistory: () -> Void

    var body: some View {
        VStack(spacing: 8) {
            GeometryReader { geometry in
                HStack(spacing: 0) {
                    ForEach(NotchPage.allCases) { page in
                        slide(page).frame(width: geometry.size.width, height: geometry.size.height)
                    }
                }
                .offset(x: -geometry.size.width * pageIndex)
            }
            .frame(height: NotchGeometry.slideHeight)
            .clipped()
            Divider().overlay(.white.opacity(0.15))
            if let scan = disk.activeScan {
                HStack(spacing: 8) {
                    ProgressView().progressViewStyle(.circular).controlSize(.small)
                    Text("Scanning \(scan.drive)")
                        .fontWeight(.semibold)
                        .lineLimit(1)
                    Spacer()
                    Text("\(scan.status.filesSeen.formatted()) files · \(Format.bytes(scan.status.bytesSeen))")
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                }
                .font(.caption)
            }
            HStack {
                Text("Jobs & processes").font(.caption.weight(.semibold))
                Spacer()
                Text("\(system.registeredAgents) agents · \(system.pressure)")
                    .font(.caption2).foregroundStyle(.secondary)
            }
            if system.jobs.isEmpty, system.finishedJobs.isEmpty, system.processes.isEmpty,
               system.processError == nil {
                Text("No registered jobs or matching processes")
                    .font(.caption).foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                JobsList(system: system, state: state, moveJob: moveJob, releaseJob: releaseJob,
                         clearHistory: clearHistory)
            }
            HStack {
                Text("Estimates supplied by apps").font(.caption2).foregroundStyle(.secondary)
                Spacer()
                if let limited = system.limitsEnabled {
                    Button(limited ? "Disable limits" : "Enable limits") { setLimits(!limited) }
                        .buttonStyle(.notch(limited ? .notchSlate : .orange))
                        .help(limited ? "Lets every queued job start at once, whatever the CPU and memory load."
                            : "Goes back to one job at a time, within the CPU, memory, disk, and GPU limits.")
                }
            }
            HStack(spacing: 8) {
                Button("Settings", action: openSettings)
                Button(system.admissionsPaused ? "Resume jobs" : "Pause new jobs") {
                    setPaused(!system.admissionsPaused)
                }
                Button("Disk Tracker", action: openDisk)
                Spacer()
                pagePicker
                Spacer()
                Button("Quit") { NSApp.terminate(nil) }
                    .buttonStyle(.notch(.notchClay))
            }
            .buttonStyle(.notch)
        }
        .padding(.top, NotchGeometry.slideTop)
    }

    private var pageIndex: CGFloat {
        CGFloat(NotchPage.allCases.firstIndex(of: state.page) ?? 0)
    }

    @ViewBuilder
    private func slide(_ page: NotchPage) -> some View {
        switch page {
        case .system: systemSlide
        case .disk: DiskSlide(tracker: disk)
        }
    }

    private var systemSlide: some View {
        HStack(alignment: .top, spacing: 16) {
            Stat(title: "CPU", percent: system.cpuPercent,
                 detail: system.coreCount == 0 ? "–" : "\(system.coreCount) cores")
            Stat(title: "GPU", percent: system.gpuPercent,
                 detail: system.gpuCoreCount == 0 ? "–" : "\(system.gpuCoreCount) cores")
            Stat(title: "Memory", percent: system.memoryPercent,
                 detail: system.memoryTotal == 0 ? "–"
                     : Format.usedGigabytes(system.memoryUsed, of: system.memoryTotal))
            Stat(title: "Swap", reading: Format.gigabytes(system.swapUsed),
                 detail: system.swapUsed == nil ? "–" : "\(Format.gigabytes(system.swapTotal)) allocated")
            Stat(title: "Disk", percent: system.diskPercent,
                 detail: system.diskPercent == nil ? "–" : "\(Format.bytes(system.diskFree)) free")
            // Macs without fans, such as the MacBook Air, have nothing to show.
            if system.fanCount > 0 {
                Stat(title: "Fan", percent: system.fanPercent,
                     detail: system.fanCount == 1 ? "1 fan" : "\(system.fanCount) fans")
            }
        }
        .frame(maxHeight: .infinity, alignment: .top)
    }

    private var pagePicker: some View {
        Picker("Metrics view", selection: Binding(
            get: { state.page },
            set: { state.show($0) }
        )) {
            ForEach(NotchPage.allCases) { page in
                Text(page.rawValue).tag(page)
            }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
    }
}

/// Active jobs, then finished ones, then observed processes. Dragging a queued job changes the order the queue runs in.
private struct JobsList: View {
    private static let spacing: CGFloat = 6
    private static let pitch = JobRow.height + spacing

    let system: SystemState
    let state: NotchState
    let moveJob: (JobDrag) -> Void
    let releaseJob: (String) -> Void
    let clearHistory: () -> Void
    private var drag: JobDrag? {
        get { state.jobDrag }
        nonmutating set { state.jobDrag = newValue }
    }

    var body: some View {
        let jobs = drag?.jobs ?? system.jobs
        let canReorder = jobs.count(where: \.isQueued) > 1
        ScrollView {
            // Not lazy, so scrolling cannot unload the row that owns a drag.
            VStack(spacing: Self.spacing) {
                if !jobs.isEmpty {
                    Text("Registered jobs").font(.caption2).foregroundStyle(.secondary)
                }
                ForEach(Array(jobs.enumerated()), id: \.element.id) { index, job in
                    let movable = canReorder && job.isQueued
                    JobRow(job: job, movable: movable, lifted: drag?.source == index, release: releaseJob)
                        .offset(y: drag?.offset(at: index, pitch: Self.pitch) ?? 0)
                        .animation(drag?.source == index ? nil : .easeOut(duration: 0.15), value: drag?.target)
                        .zIndex(drag?.source == index ? 1 : 0)
                        .gesture(reorder(job), including: movable ? .all : .subviews)
                }
                if !system.finishedJobs.isEmpty {
                    ZStack(alignment: .trailing) {
                        Text("Finished jobs").font(.caption2).foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity)
                        Button("Clear", action: clearHistory)
                            .buttonStyle(.notch)
                            .help("Removes finished jobs from this list. Running and queued jobs stay.")
                            .accessibilityLabel("Clear finished jobs")
                    }
                }
                ForEach(system.finishedJobs) { JobRow(job: $0).opacity(0.4) }
                if !system.processes.isEmpty {
                    Text("Observed processes · no reservation")
                        .font(.caption2).foregroundStyle(.secondary)
                }
                ForEach(system.processes) { ProcessRow(process: $0) }
                if let error = system.processError {
                    Text("Process monitoring: " + error).font(.caption2).foregroundStyle(.orange)
                }
            }
        }
        .onDisappear { endDrag() }
    }

    /// Measured in global space, because the row itself moves with the pointer.
    private func reorder(_ job: RegisteredJob) -> some Gesture {
        DragGesture(minimumDistance: 4, coordinateSpace: .global)
            .onChanged { value in
                if drag == nil {
                    drag = JobDrag(job.id, in: system.jobs)
                    state.dragging = drag != nil
                }
                drag?.move(by: value.translation.height, pitch: Self.pitch)
            }
            .onEnded { _ in
                if let drag { moveJob(drag) }
                endDrag()
            }
    }

    private func endDrag() {
        guard drag != nil else { return }
        drag = nil
        state.dragging = false
    }
}

/// One bordered entry of the jobs list. The list dims finished jobs, which show how long they ran.
private struct JobRow: View {
    /// Fixed, so that a drag can tell which row it is over.
    static let height: CGFloat = 42

    let job: RegisteredJob
    var movable = false
    var lifted = false
    var release: ((String) -> Void)?

    var body: some View {
        HStack(spacing: 8) {
            if movable {
                Image(systemName: "line.3.horizontal").font(.caption2).foregroundStyle(.secondary)
                    .accessibilityHidden(true)
            }
            VStack(alignment: .leading, spacing: 3) {
                Text(job.title).font(.caption.weight(.medium)).lineLimit(1)
                Text("\(job.agent_name) · \(job.project)")
                    .font(.caption2).foregroundStyle(.secondary).lineLimit(1)
            }
            Spacer()
            VStack(alignment: .trailing, spacing: 3) {
                HStack(spacing: 4) {
                    if job.state == "running" {
                        ProgressView().controlSize(.mini)
                    }
                    Text(job.state.capitalized)
                        .font(job.state == "running" ? .caption2.weight(.semibold) : .caption2)
                        .foregroundStyle(stateColor)
                }
                Text(timing).font(.caption2).foregroundStyle(.secondary)
            }
            if job.state == "unresponsive", let release {
                Button("Release") { release(job.id) }
                    .buttonStyle(.notch(.orange))
                    .help("Lets the next job start. This does not stop the command if it is still running.")
            }
        }
        .padding(.horizontal, 10)
        .frame(height: Self.height)
        // Opaque, so a lifted row hides the ones it passes over.
        .background(Color(white: lifted ? 0.2 : 0.08), in: RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8)
            .strokeBorder(border.opacity(lifted ? 1 : 0.6), lineWidth: 1))
        .contentShape(RoundedRectangle(cornerRadius: 8))
        .help(job.title + " — " + job.project + (movable ? "\nDrag to change the queue order" : ""))
    }

    private var border: Color {
        switch job.state {
        case "running": .notchActive
        case "unresponsive": .orange
        default: .notchSlate
        }
    }

    private var stateColor: Color {
        switch job.state {
        case "running": .notchActive
        case "unresponsive": .orange
        default: .secondary
        }
    }

    private var timing: String {
        if let ago = job.finished_seconds_ago {
            let when = ago < 60 ? "just now" : "\(Format.duration(ago)) ago"
            // A cancelled job never started, and an abandoned one ended at an unknown time.
            guard job.state == "completed", let ran = job.elapsed_seconds else { return when }
            return "Ran \(Format.duration(ran)) · \(when)"
        }
        if job.state == "unresponsive" { return "Heartbeat overdue" }
        if job.overdue { return "Estimate exceeded" }
        let seconds = job.state == "queued" ? job.estimated_duration_seconds : job.remaining_seconds
        let waiting = job.waiting_reason.map { "Waiting: \($0)" }
        guard let seconds else { return waiting ?? "No estimate" }
        let minutes = max(1, Int(ceil(seconds / 60)))
        let duration = minutes < 60 ? "~\(minutes)m" : "~\(minutes / 60)h \(minutes % 60)m"
        return job.state == "queued" ? "\(duration) duration · \(waiting ?? "waiting")" : "\(duration) left"
    }
}

/// A process matched by name. It holds no reservation, so it has no border, state, or place in the queue.
private struct ProcessRow: View {
    let process: ObservedProcess

    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 3) {
                Text(process.name).font(.caption.weight(.medium)).lineLimit(1)
                Text("PID \(process.pid) · Observed").font(.caption2).foregroundStyle(.secondary)
            }
            Spacer()
            VStack(alignment: .trailing, spacing: 3) {
                Text(process.cpu_percent.map { String(format: "%.0f%% CPU", $0) } ?? "Sampling CPU…")
                Text(Format.bytes(process.memory_bytes))
            }
            .font(.caption2).foregroundStyle(.secondary)
        }
        .padding(.horizontal, 10)
    }
}

/// The disk tracker's summary: free space, and the top of what used it.
private struct DiskSlide: View {
    let tracker: DiskTracker

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text("Internal disk")
                Spacer()
                if !tracker.status.scanning {
                    if !tracker.status.error.isEmpty {
                        Label(tracker.status.error, systemImage: "exclamationmark.triangle")
                            .foregroundStyle(.orange)
                            .lineLimit(1)
                            .help(tracker.status.error)
                    } else if let lastScan = tracker.status.lastScan {
                        Text("Last scan \(lastScan.formatted(date: .abbreviated, time: .shortened))")
                    }
                }
            }
            .foregroundStyle(.secondary)
            if let report = tracker.report {
                Text(report.headline).font(.caption.weight(.semibold)).lineLimit(1)
                if report.hotspots.isEmpty {
                    Text(report.baseline == nil ? "One scan so far." : "Nothing grew by 50 MB or more.")
                        .foregroundStyle(.secondary)
                }
                ForEach(report.hotspots.prefix(3)) { item in
                    HStack(spacing: 6) {
                        Text(item.displayPath).lineLimit(1).truncationMode(.middle)
                        Spacer()
                        Text(Format.change(item.change)).monospacedDigit().foregroundStyle(.red)
                    }
                }
            } else if !tracker.status.scanning {
                Text("No scans yet").font(.caption.weight(.semibold))
                Text("Open Disk Tracker and click Scan Now.").foregroundStyle(.secondary)
            }
        }
        .font(.caption2)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

private struct Stat: View {
    let title: String
    var percent: Double?
    /// Shown instead of a percentage and its meter, for a value with no fixed total.
    var reading: String?
    let detail: String

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(alignment: .firstTextBaseline, spacing: 6) {
                Text(title).font(.caption).foregroundStyle(.secondary)
                Text(reading ?? Format.percent(percent))
                    .font(.system(size: 18, weight: .semibold, design: .rounded))
                    .foregroundStyle(reading == nil ? Color.level(percent) : .white)
                    .monospacedDigit()
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
            }
            // Hidden rather than removed, so the details stay in line.
            Meter(percent: percent).opacity(reading == nil ? 1 : 0)
            Text(detail).font(.caption2).foregroundStyle(.secondary).lineLimit(1)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}
