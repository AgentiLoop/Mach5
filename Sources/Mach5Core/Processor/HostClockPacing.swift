/// Caps live guest time at host time, allowing at most 30 ms of catch-up after a stall.
/// Supply monotonic host timestamps; deterministic/headless execution does not use this.
public struct HostClockPacing {
    private var deadline: Double

    public init(hostTime: Double) {
        deadline = hostTime
    }

    public mutating func restart(at hostTime: Double) {
        deadline = hostTime
    }

    /// Account for all elapsed guest cycles, including idle skips and accelerated redraws.
    public mutating func wait(cycles: UInt64, rate: Double, started: Double, now: Double) -> Double {
        deadline = max(deadline, started - 0.03) + Double(cycles) / rate
        return max(0, deadline - now)
    }

    /// How far the guest's clock is behind the host's, up to `limit` seconds, now counted
    /// as having passed: the caller lets that much guest time pass without executing it, as
    /// a slower real machine's time base keeps counting while its processor falls behind.
    public mutating func catchUp(now: Double, limit: Double) -> Double {
        let behind = min(limit, max(0, now - deadline))
        deadline += behind
        return behind
    }
}
