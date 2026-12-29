import Foundation

/// The Mach5: a PowerPC 750 or Arm64 processors, main memory, a boot ROM, and the board's own
/// devices. The boot ROM is written for one of the two, and that is the one the computer has.
public final class Mach5Computer {
    /// Guest seconds are counted in these: eight processor cycles to one time-base tick.
    public static let coreFrequency = 200_000_000
    public static let timeBaseFrequency = 25_000_000
    /// Main memory. An Arm64 Mach5 has with its video memory as much as a Raspberry Pi 5 with 4 GB; a PowerPC's kernel reaches
    /// no more than one gigabyte.
    public static func defaultMemorySize(_ kind: ProcessorKind) -> Int { kind == .arm64 ? 2560 << 20 : 1024 << 20 }
    /// At the addresses after main memory's. On a PowerPC only pictures are there; on Arm64 they are there first, and X51 gives
    /// programs and pictures what they need of both.
    public static func defaultVideoMemorySize(_ kind: ProcessorKind) -> Int { kind == .arm64 ? 1536 << 20 : 2048 << 20 }
    /// The board is behind the first three gigabytes, and an Arm64 kernel reaches so much of them in front of video memory.
    /// What does not fit there is behind the first four (MemoryBus.moreMemoryBase).
    private static let mostFirstMemory = 1536 << 20

    public let bus: MemoryBus
    public enum ProcessorKind { case powerPC, arm64 }
    public let processorKind: ProcessorKind
    /// How many processors it has: 1, or with Arm64 also 2 or 4.
    public let processorCount: Int
    public static let arm64ProcessorCounts = [1, 2, 4]
    public let powerPC: PowerPC750?
    /// The PowerPC, for those who know that the computer has one.
    public var cpu: PowerPC750 { powerPC! }
    #if arch(arm64)
    private var arm64: Arm64Processor?
    #endif
    public let console = SerialConsole()
    public let storage: VaultStorage
    public let display: PrismDisplay
    public let input = TouchInput()
    public let porthole: Porthole
    public let chime: Chime
    public let causeway: Causeway
    public let satchel: Satchel
    public let facet: Facet
    public let antenna: Antenna
    let keystone: Keystone
    let signalRouter = SignalRouter()

    /// The guest switched the machine off; `run` does nothing more.
    public var isPoweredOff: Bool { keystone.powerOffRequested }
    public private(set) var restartCount = 0
    /// Signalled when a device has done something that takes long: at least once for each.
    private let workDone = DispatchSemaphore(value: 0)
    private static let nudgeQueue = HostQueue("Mach5 nudge")
    /// Cycles between looks at the devices.
    private static let sliceLength = 256

    /// `processorCount` is for an Arm64 boot ROM; the PowerPC is always one.
    public init(rom: [UInt8], ramSize: Int? = nil, videoMemorySize: Int? = nil, processorCount: Int = 1) throws {
        guard Self.arm64ProcessorCounts.contains(processorCount) else { throw EmulationError.configuration("A Mach5 has 1, 2 or 4 processors, not \(processorCount)") }
        processorKind = Self.processorKind(for: rom)
        let ramSize = ramSize ?? Self.defaultMemorySize(processorKind), videoMemorySize = videoMemorySize ?? Self.defaultVideoMemorySize(processorKind)
        let firstSize = processorKind == .arm64 ? min(ramSize, Self.mostFirstMemory, (3 << 30) - videoMemorySize) : ramSize
        bus = try MemoryBus(ramSize: firstSize + videoMemorySize, moreSize: ramSize - firstSize, rom: rom)
        self.processorCount = processorKind == .arm64 ? processorCount : 1
        bus.isLittleEndian = processorKind == .arm64
        powerPC = processorKind == .powerPC ? PowerPC750(bus: bus) : nil
        powerPC?.timeBaseDivider = UInt32(Self.coreFrequency / Self.timeBaseFrequency)
        storage = VaultStorage(bus: bus)
        display = PrismDisplay(bus: bus, videoMemory: firstSize..<firstSize + videoMemorySize)
        porthole = Porthole(bus: bus)
        chime = Chime(bus: bus)
        causeway = Causeway(bus: bus)
        satchel = Satchel(bus: bus)
        facet = Facet(bus: bus)
        antenna = Antenna(bus: bus)
        #if arch(arm64)
        let timeBaseFrequency = processorKind == .powerPC ? Self.timeBaseFrequency : Arm64Processor.ticksPerSecond
        #else
        guard processorKind == .powerPC else { throw EmulationError.configuration("An Arm64 Mach5 runs only on a Mac with Apple silicon") }
        let timeBaseFrequency = Self.timeBaseFrequency
        #endif
        keystone = Keystone(memorySize: firstSize, moreMemorySize: ramSize - firstSize, timeBaseFrequency: timeBaseFrequency, coreMegahertz: processorKind == .powerPC ? Self.coreFrequency / 1_000_000 : HostProcessor.topMegahertz,
                            processorCount: self.processorCount)
        let devices: [(UInt32, RegisterDevice)] = [
            (BoardAddress.keystone, keystone), (BoardAddress.signalRouter, signalRouter), (BoardAddress.console, console),
            (BoardAddress.vault, storage), (BoardAddress.prism, display), (BoardAddress.touch, input),
            (BoardAddress.porthole, porthole), (BoardAddress.chime, chime), (BoardAddress.causeway, causeway),
            (BoardAddress.satchel, satchel), (BoardAddress.facet, facet), (BoardAddress.antenna, antenna)
        ]
        for (base, device) in devices { try bus.map(base: base, size: BoardAddress.pageSize, device: device) }
        #if arch(arm64)
        if processorKind == .arm64 {
            arm64 = try Arm64Processor(bus: bus, board: .init(
                advance: { [unowned self] in advanceDevices($0) },
                cyclesUntilEvent: { [unowned self] in min(storage.cyclesUntilEvent, display.cyclesUntilEvent, causeway.cyclesUntilEvent) },
                raisesInterrupt: { [unowned self] in signalRouter.interrupts($0) },
                isStopped: { [unowned self] in isPoweredOff },
                waitForWork: { [workDone, unowned self] in guard facet.isBusy || display.isDrawing || storage.isWorking else { return false }; _ = workDone.wait(timeout: .now() + $0); return true },
                setTimerIsDue: { [unowned self] in signalRouter.setTimerIsDue($0, $1) },
                selectProcessor: { [unowned self] in signalRouter.accessingProcessor = $0 }), processorCount: self.processorCount)
            // Whoever is done may be waited for by the processors' threads, so it does not wait for them.
            let tell: () -> Void = { [workDone, weak arm64] in workDone.signal(); Self.nudgeQueue.async { arm64?.nudge() } }
            facet.onDone = tell
            display.onDrawn = tell
            storage.onDone = tell
        }
        #endif
    }

    /// The bus and the devices are given back with the computer: the memory, above all. What the GPU still does
    /// with that memory is waited for first.
    deinit { facet.reset(); display.finishCopies(); bus.unmapDevices() }

    /// The Arm64 boot ROM begins with a jump over its name; the PowerPC's with the name itself.
    static func processorKind(for rom: [UInt8]) -> ProcessorKind {
        rom.dropFirst(4).starts(with: Array("Mach5 Boot ROM for Arm64".utf8)) ? .arm64 : .powerPC
    }

    /// For somebody who looks at the display while the computer starts: X51 leaves what it says there on the
    /// glass for so many milliseconds before the desktop, and a key in that time keeps the console alone.
    /// 0, as it is unless set: the desktop comes at once.
    public var startHoldMilliseconds: UInt32 {
        get { keystone.startHoldMilliseconds }
        set { keystone.startHoldMilliseconds = newValue }
    }

    /// Sets the clock the guest reads; tests use a fixed one so that runs repeat exactly.
    public func setWallClock(_ seconds: @escaping () -> UInt32) { keystone.wallClockSeconds = seconds }

    /// Run straight-line guest code as compiled host code (PowerPC750+JIT.swift) instead of
    /// interpreting it. Setting it has no effect on a host that cannot do that.
    public var compilesBlocks: Bool {
        get { powerPC?.jit != nil }
        set { if newValue { powerPC?.enableJIT() } else { powerPC?.disableJIT() } }
    }

    public func reset() {
        powerPC?.reset()
        #if arch(arm64)
        arm64?.reset()
        #endif
        keystone.reset(); signalRouter.reset(); console.reset(); storage.reset(); display.reset(); input.reset(); porthole.reset(); chime.reset(); causeway.reset(); satchel.reset(); facet.reset(); antenna.reset()
    }

    /// The computer will not run again. An Arm64 one gives its virtual machine back, of which this
    /// program can have only one, before the next computer is made.
    public func discardProcessor() {
        #if arch(arm64)
        arm64 = nil
        #endif
        storage.reset(); display.reset()
    }

    /// Lets `cycleCount` cycles pass; throws when the emulator itself cannot go on.
    public func run(_ cycleCount: Int) throws {
        #if arch(arm64)
        if let arm64 { if !isPoweredOff { try arm64.run(cycleCount) }; return }
        #endif
        guard let cpu = powerPC else { return }
        var remaining = cycleCount
        while remaining > 0 && !isPoweredOff {
            let slice = min(remaining, Self.sliceLength)
            let startCycles = cpu.elapsedCycles
            var executed = 0
            while executed < slice {
                if cpu.msr & PowerPC750.msrPOW != 0 {
                    // Resting: time passes, nothing runs until an interrupt can be taken.
                    let canInterrupt = cpu.msr & PowerPC750.msrEE != 0
                    if !(canInterrupt && (cpu.externalInterrupt || cpu.decrementerPending)) {
                        let untilTimer = canInterrupt ? max(1, Int(cpu.decrementer) * Int(cpu.timeBaseDivider)) : slice
                        let resting = min(slice - executed, untilTimer)
                        cpu.skipTime(resting)
                        executed += resting
                        continue
                    }
                }
                #if arch(arm64)
                if let jit = cpu.jitReference, cpu.hostCall == nil || cpu.pc != cpu.hostCallAddress, let host = cpu.codeAtPC() {
                    let count = jit._withUnsafeGuaranteedRef { $0.run(cpu, host: host, pc: cpu.pc, limit: slice - executed) }
                    if let fault = cpu.jitFault { cpu.jitFault = nil; throw fault }
                    if count > 0 { executed += count; continue }
                }
                #endif
                try cpu.step()
                executed += 1
            }
            remaining -= slice
            advanceDevices(Int(cpu.elapsedCycles - startCycles))
        }
    }

    /// Time passes that the processor had no chance to use: the host fell behind.
    public func letTimePass(_ cycles: Int) {
        guard cycles > 0, !isPoweredOff else { return }
        #if arch(arm64)
        if let arm64 { arm64.skipTime(cycles); return }     // the devices follow with the next run
        #endif
        powerPC?.skipTime(cycles)
        advanceDevices(cycles)
    }

    private func advanceDevices(_ cycles: Int) {
        storage.advance(cycles)
        display.advance(cycles)
        causeway.advance(cycles)
        facet.settle()
        signalRouter.setLine(.console, console.raisesInterrupt)
        signalRouter.setLine(.storage, storage.raisesInterrupt)
        signalRouter.setLine(.display, display.raisesInterrupt)
        signalRouter.setLine(.input, input.raisesInterrupt)
        signalRouter.setLine(.porthole, porthole.raisesInterrupt)
        signalRouter.setLine(.ethernet, causeway.raisesInterrupt)
        signalRouter.setLine(.facet, facet.raisesInterrupt)
        powerPC?.externalInterrupt = signalRouter.interruptsProcessor
        if keystone.restartRequested { restartCount += 1; reset() }
    }

    /// One line on where the processor is, for reports.
    public var processorSummary: String {
        #if arch(arm64)
        if let arm64 { return arm64.summary }
        #endif
        guard let cpu = powerPC else { return "" }
        return "pc \(hex(cpu.pc)) msr \(hex(cpu.msr)) lr \(hex(cpu.lr)) sp \(hex(cpu.gpr[1])) srr0 \(hex(cpu.srr0)) dar \(hex(cpu.dar)), \(cpu.retired) instructions, \(cpu.exceptionCounts.sorted { $0.key < $1.key }.map { "\(hex($0.key))×\($0.value)" }.joined(separator: " "))"
    }
}
