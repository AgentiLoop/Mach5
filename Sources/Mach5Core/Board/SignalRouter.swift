/// The signal router: collects the devices' interrupt lines into the processor's one input.
/// Lines are levels; a device keeps its line up until the guest deals with the cause.
///
/// An Arm64 Mach5 can have several processors. The devices' lines go to the first; each has a
/// timer of its own, and a line another processor raises to call it. Each reads its own state.
final class SignalRouter: RegisterDevice {
    static let processorLimit = 4
    private(set) var pendingSources: UInt32 = 0
    private(set) var enabledSources: UInt32 = 0
    /// An Arm64 processor's own timer comes this way too and cannot be turned off here; the
    /// PowerPC's never leaves the processor.
    private var timerIsDue = [Bool](repeating: false, count: SignalRouter.processorLimit)
    private var isCalled = [Bool](repeating: false, count: SignalRouter.processorLimit)
    /// Which processor reads or writes the registers at the moment.
    var accessingProcessor = 0
    static let timerSource: UInt32 = 0x20, calledSource: UInt32 = 0x100, timerSetOffset: UInt32 = 0x0C

    private func activeSources(of processor: Int) -> UInt32 {
        (processor == 0 ? pendingSources & enabledSources : 0) | (timerIsDue[processor] ? Self.timerSource : 0) | (isCalled[processor] ? Self.calledSource : 0)
    }
    func interrupts(_ processor: Int) -> Bool { activeSources(of: processor) != 0 }
    /// The first, or the only one.
    var interruptsProcessor: Bool { interrupts(0) }
    func setTimerIsDue(_ processor: Int, _ isDue: Bool) { timerIsDue[processor] = isDue }

    func reset() {
        pendingSources = 0; enabledSources = 0
        for processor in 0..<Self.processorLimit { timerIsDue[processor] = false; isCalled[processor] = false }
    }

    @inline(__always) func setLine(_ source: SignalSource, _ raised: Bool) {
        let bit = UInt32(1) << UInt32(source.rawValue)
        pendingSources = raised ? pendingSources | bit : pendingSources & ~bit
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return pendingSources
        case 0x04: return enabledSources
        case 0x08: return activeSources(of: accessingProcessor)
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x04: enabledSources = value
        case 0x10: if value < UInt32(Self.processorLimit) { isCalled[Int(value)] = true }
        case 0x14: isCalled[accessingProcessor] = false
        default: break
        }
    }
}
