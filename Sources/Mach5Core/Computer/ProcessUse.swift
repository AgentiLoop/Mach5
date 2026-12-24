import Darwin

/// What a process has used of this Mac since it started: for measuring.
public struct ProcessUse {
    public var processorSeconds = 0.0
    /// How often a processor was woken for it by a timer or another interrupt, and how often the whole chip was.
    public var wakeups = 0, chipWakeups = 0

    /// Nil if macOS does not say: a process of another user, or one that is gone.
    public init?(of process: pid_t = getpid()) {
        var info = rusage_info_v4(), units = mach_timebase_info_data_t()
        let result = withUnsafeMutablePointer(to: &info) { $0.withMemoryRebound(to: rusage_info_t?.self, capacity: 1) { proc_pid_rusage(process, RUSAGE_INFO_V4, $0) } }
        guard result == 0, mach_timebase_info(&units) == KERN_SUCCESS, units.denom != 0 else { return nil }
        processorSeconds = Double(info.ri_user_time + info.ri_system_time) * Double(units.numer) / Double(units.denom) / 1e9
        wakeups = Int(info.ri_interrupt_wkups)
        chipWakeups = Int(info.ri_pkg_idle_wkups)
    }

    /// For each second of `seconds` since `before`.
    public func line(since before: ProcessUse, seconds: Double) -> String {
        String(format: "%.1f ms of processor time, %.0f wakeups and %.0f wakeups of the whole chip a second (over %.1f s)", (processorSeconds - before.processorSeconds) * 1000 / seconds,
               Double(wakeups - before.wakeups) / seconds, Double(chipWakeups - before.chipWakeups) / seconds, seconds)
    }
}
