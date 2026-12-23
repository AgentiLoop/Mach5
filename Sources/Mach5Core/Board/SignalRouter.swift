/// The signal router: collects the devices' interrupt lines into the processor's one input.
/// Lines are levels; a device keeps its line up until the guest deals with the cause.
final class SignalRouter: RegisterDevice {
    private(set) var pendingSources: UInt32 = 0
    private(set) var enabledSources: UInt32 = 0
    /// An Arm64 processor's own timer comes this way too and cannot be turned off here; the
    /// PowerPC's never leaves the processor.
    var timerIsDue = false
    static let timerSource: UInt32 = 0x20, timerSetOffset: UInt32 = 0x0C

    private var activeSources: UInt32 { pendingSources & enabledSources | (timerIsDue ? Self.timerSource : 0) }
    var interruptsProcessor: Bool { activeSources != 0 }

    func reset() { pendingSources = 0; enabledSources = 0; timerIsDue = false }

    @inline(__always) func setLine(_ source: SignalSource, _ raised: Bool) {
        let bit = UInt32(1) << UInt32(source.rawValue)
        pendingSources = raised ? pendingSources | bit : pendingSources & ~bit
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return pendingSources
        case 0x04: return enabledSources
        case 0x08: return activeSources
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        if offset == 0x04 { enabledSources = value }
    }
}
