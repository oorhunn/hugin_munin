import Foundation
import HMBridge
import Observation

struct RegisteredJob: Decodable, Identifiable, Sendable {
    let id: String
    let agent_name: String
    let project: String
    let title: String
    let state: String
    let remaining_seconds: Double?
    let estimated_duration_seconds: Double?
    let overdue: Bool
    // Missing from a service started before job history existed.
    let elapsed_seconds: Double?
    let finished_seconds_ago: Double?
    /// Why a queued job has not started. An older service does not say.
    var waiting_reason: String?

    /// Only waiting jobs have an order to change.
    var isQueued: Bool { state == "queued" }
}

/// A drag of one queued job. It keeps the list as it was when the drag began, so a new sample
/// cannot move rows under the pointer.
struct JobDrag {
    let jobs: [RegisteredJob]
    let source: Int
    private let queue: ClosedRange<Int>
    private(set) var target: Int
    private(set) var offset: CGFloat = 0

    /// Nil when the job is not waiting.
    init?(_ id: String, in jobs: [RegisteredJob]) {
        guard let source = jobs.firstIndex(where: { $0.id == id }), jobs[source].isQueued,
              let first = jobs.firstIndex(where: \.isQueued),
              let last = jobs.lastIndex(where: \.isQueued) else { return nil }
        self.jobs = jobs
        self.source = source
        queue = first...last
        target = source
    }

    /// Follows the pointer, stopping at the ends of the queue. `pitch` is the distance between rows.
    mutating func move(by distance: CGFloat, pitch: CGFloat) {
        offset = min(max(distance, CGFloat(queue.lowerBound - source) * pitch),
                     CGFloat(queue.upperBound - source) * pitch)
        target = source + Int((offset / pitch).rounded())
    }

    /// How far the row at `index` moves to show where the dragged one would land.
    func offset(at index: Int, pitch: CGFloat) -> CGFloat {
        if index == source { return offset }
        if index > source, index <= target { return -pitch }
        if index < source, index >= target { return pitch }
        return 0
    }

    var reordered: [RegisteredJob] {
        var result = jobs
        result.insert(result.remove(at: source), at: target)
        return result
    }

    /// The queued job that follows the dragged one in the new order, or nil at the end.
    var nextID: String? { target < queue.upperBound ? reordered[target + 1].id : nil }
}

struct ObservedProcess: Decodable, Identifiable, Sendable {
    let id: String
    let pid: Int
    let name: String
    let cpu_percent: Double?
    let memory_bytes: UInt64
}

private struct ProcessSnapshot: Decodable {
    let processes: [ObservedProcess]
    let error: String?
}

private struct CoordinationSnapshot: Decodable {
    struct Capacity: Decodable {
        let pressure: String
        let paused: Bool?
        let limits_enabled: Bool?
    }

    let jobs: [RegisteredJob]
    let history: [RegisteredJob]?
    let capacity: Capacity?
    let registered_agents: Int?
    let error: String?
}

/// The latest sample from the core, for the UI to display.
struct SystemState: Sendable {
    var cpuPercent: Double?
    var memoryPercent: Double?
    var diskPercent: Double?
    var gpuPercent: Double?
    /// The busiest fan, from 0 at its minimum speed to 100 at its maximum.
    var fanPercent: Double?
    var memoryUsed: UInt64 = 0
    var memoryTotal: UInt64 = 0
    var diskFree: UInt64 = 0
    /// Nil until known. The total is what macOS has allocated so far, not a limit.
    var swapUsed: UInt64?
    var swapTotal: UInt64 = 0
    var jobs: [RegisteredJob] = []
    /// Completed, cancelled, and abandoned jobs, newest first.
    var finishedJobs: [RegisteredJob] = []
    var processes: [ObservedProcess] = []
    var processError: String?
    var pressure = "Connecting"
    var admissionsPaused = false
    /// Nil until known, and with a service too old to turn its limits off.
    var limitsEnabled: Bool?
    var registeredAgents = 0
    var coreCount = 0
    var gpuCoreCount = 0
    var fanCount = 0

    init() {}

    init(_ sample: hm_sample) {
        if let json = sample.coordination_json,
           let data = String(cString: json).data(using: .utf8),
           let snapshot = try? JSONDecoder().decode(CoordinationSnapshot.self, from: data) {
            admissionsPaused = snapshot.capacity?.paused ?? false
            limitsEnabled = snapshot.capacity?.limits_enabled
            jobs = snapshot.jobs
            finishedJobs = snapshot.history ?? []
            pressure = snapshot.error ?? snapshot.capacity?.pressure ?? "unknown"
            registeredAgents = snapshot.registered_agents ?? 0
        }
        if let json = sample.processes_json,
           let data = String(cString: json).data(using: .utf8),
           let snapshot = try? JSONDecoder().decode(ProcessSnapshot.self, from: data) {
            processes = snapshot.processes
            processError = snapshot.error
        }
        cpuPercent = Self.known(sample.cpu_percent)
        memoryPercent = Self.known(sample.memory_percent)
        diskPercent = Self.known(sample.disk_percent)
        gpuPercent = Self.known(sample.gpu_percent)
        fanPercent = Self.known(sample.fan_percent)
        memoryUsed = sample.memory_used
        memoryTotal = sample.memory_total
        diskFree = sample.disk_free
        swapUsed = sample.swap_known != 0 ? sample.swap_used : nil
        swapTotal = sample.swap_total
        coreCount = sample.core_count
        gpuCoreCount = sample.gpu_core_count
        fanCount = sample.fan_count
    }

    private static func known(_ value: Double) -> Double? { value.isNaN ? nil : value }
}

/// Runs on the core's sampling thread, so it must stay outside the main actor. A closure written
/// inside `Monitor` would inherit that isolation and trap when the core calls it.
func receiveSample(_ sample: UnsafePointer<hm_sample>?, _ context: UnsafeMutableRawPointer?) {
    guard let sample, let context else { return }
    let state = SystemState(sample.pointee)
    let monitor = Unmanaged<Monitor>.fromOpaque(context).takeUnretainedValue()
    Task { @MainActor in monitor.state = state }
}

/// Publishes the core's samples on the main actor.
@MainActor @Observable
final class Monitor {
    fileprivate(set) var state = SystemState()
    @ObservationIgnored private var sampler: OpaquePointer?

    /// The monitor must stay alive until `stop` returns, since the core holds it unretained.
    func start(interval: Double) {
        guard sampler == nil else { return }
        sampler = hm_sampler_start(receiveSample, Unmanaged.passUnretained(self).toOpaque(), interval)
    }

    func setAdmissionsPaused(_ paused: Bool) {
        Task.detached { _ = hm_admissions_set_paused(paused ? 1 : 0) }
    }

    /// The next sample shows the result.
    func setLimitsEnabled(_ enabled: Bool) {
        Task.detached { _ = hm_limits_set_enabled(enabled ? 1 : 0) }
    }

    /// Shows the new order at once. The next sample replaces it with the service's order, which is
    /// the old one if the move failed.
    func moveJob(_ drag: JobDrag) {
        guard drag.target != drag.source else { return }
        let id = drag.jobs[drag.source].id
        let next = drag.nextID
        state.jobs = drag.reordered
        Task.detached { _ = hm_job_move(id, next) }
    }

    /// The next sample shows the result.
    func releaseStuckJob(_ id: String) {
        Task.detached { _ = hm_job_release_stuck(id) }
    }

    /// Empties the list at once. If clearing failed, the next sample brings the jobs back.
    func clearJobHistory() {
        state.finishedJobs = []
        Task.detached { _ = hm_job_history_clear() }
    }

    func setInterval(_ interval: Double) {
        hm_sampler_set_interval(sampler, interval)
    }

    func stop() {
        hm_sampler_stop(sampler)
        sampler = nil
    }
}
