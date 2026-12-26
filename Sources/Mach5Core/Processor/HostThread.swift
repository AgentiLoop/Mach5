import Foundation

/// What the computer's own threads ask of this Mac.
public enum HostThread {
    /// Requests elevated scheduling priority for latency-sensitive emulation work.
    /// macOS may reject or override these requests; they do not guarantee deadlines.
    public static func goFirst() {
        // Out of the classes of service, whose threads share the processors with everybody's of the same class.
        var parameters = sched_param()
        parameters.sched_priority = sched_get_priority_max(SCHED_RR)
        pthread_setschedparam(pthread_self(), SCHED_RR, &parameters)
        let thread = pthread_mach_thread_np(pthread_self())
        func set<Policy>(_ policy: Policy, _ flavor: Int32) {
            var policy = policy
            let count = mach_msg_type_number_t(MemoryLayout<Policy>.size / MemoryLayout<integer_t>.size)
            _ = withUnsafeMutablePointer(to: &policy) { $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { thread_policy_set(thread, thread_policy_flavor_t(flavor), $0, count) } }
        }
        set(thread_extended_policy(timeshare: 0), THREAD_EXTENDED_POLICY)                       // it does not sink the longer it runs
        set(thread_precedence_policy(importance: 32), THREAD_PRECEDENCE_POLICY)                 // the most there is without real time
    }
}

/// A thread that goes first and does what it is given, one thing after the other. The threads of a dispatch queue stand in
/// line with those of all other programs.
public final class HostQueue: @unchecked Sendable {
    /// What the thread has too, so that it does not keep the queue.
    private final class Line: @unchecked Sendable {
        let condition = NSCondition()
        var waiting: [() -> Void] = [], isEnding = false

        func serve() {
            HostThread.goFirst()
            while true {
                condition.lock()
                while waiting.isEmpty && !isEnding { condition.wait() }
                guard !waiting.isEmpty else { condition.unlock(); return }
                let work = waiting.removeFirst()
                condition.unlock()
                autoreleasepool(invoking: work)
            }
        }
    }
    private let line = Line()

    public init(_ name: String) {
        let thread = Thread { [line] in line.serve() }
        thread.name = name
        thread.stackSize = 1 << 20
        thread.start()
    }
    /// What it was given is still done.
    deinit { line.condition.withLock { line.isEnding = true; line.condition.signal() } }

    public func async(_ work: @escaping () -> Void) { line.condition.withLock { line.waiting.append(work); line.condition.signal() } }
    /// Until all that it was given before is done.
    public func finish() {
        let done = DispatchSemaphore(value: 0)
        async { done.signal() }
        done.wait()
    }
}
