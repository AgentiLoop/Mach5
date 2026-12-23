import Foundation

/// The Mach5: a PowerPC 750, main memory, a boot ROM, and the board's own devices.
public final class Mach5Computer {
    /// Guest seconds are counted in these: eight processor cycles to one time-base tick.
    public static let coreFrequency = 200_000_000
    public static let timeBaseFrequency = 25_000_000
    public static let defaultMemorySize = 512 << 20
    /// Pictures have a memory of their own, at the addresses after main memory's.
    public static let defaultVideoMemorySize = 1024 << 20

    public let bus: MemoryBus
    public let cpu: PowerPC750
    public let console = SerialConsole()
    public let storage: VaultStorage
    public let display: PrismDisplay
    public let input = TouchInput()
    public let porthole: Porthole
    public let chime: Chime
    let keystone: Keystone
    let signalRouter = SignalRouter()

    /// The guest switched the machine off; `run` does nothing more.
    public var isPoweredOff: Bool { keystone.powerOffRequested }
    public private(set) var restartCount = 0
    /// Cycles between looks at the devices.
    private static let sliceLength = 256

    public init(rom: [UInt8], ramSize: Int = Mach5Computer.defaultMemorySize, videoMemorySize: Int = Mach5Computer.defaultVideoMemorySize) throws {
        bus = try MemoryBus(ramSize: ramSize + videoMemorySize, rom: rom)
        cpu = PowerPC750(bus: bus)
        cpu.timeBaseDivider = UInt32(Self.coreFrequency / Self.timeBaseFrequency)
        storage = VaultStorage(bus: bus)
        display = PrismDisplay(bus: bus, videoMemory: ramSize..<ramSize + videoMemorySize)
        porthole = Porthole(bus: bus)
        chime = Chime(bus: bus)
        keystone = Keystone(memorySize: ramSize)
        let devices: [(UInt32, RegisterDevice)] = [
            (BoardAddress.keystone, keystone), (BoardAddress.signalRouter, signalRouter), (BoardAddress.console, console),
            (BoardAddress.vault, storage), (BoardAddress.prism, display), (BoardAddress.touch, input),
            (BoardAddress.porthole, porthole), (BoardAddress.chime, chime)
        ]
        for (base, device) in devices { try bus.map(base: base, size: BoardAddress.pageSize, device: device) }
    }

    /// Sets the clock the guest reads; tests use a fixed one so that runs repeat exactly.
    public func setWallClock(_ seconds: @escaping () -> UInt32) { keystone.wallClockSeconds = seconds }

    /// Run straight-line guest code as compiled host code (PowerPC750+JIT.swift) instead of
    /// interpreting it. Setting it has no effect on a host that cannot do that.
    public var compilesBlocks: Bool {
        get { cpu.jit != nil }
        set { if newValue { cpu.enableJIT() } else { cpu.disableJIT() } }
    }

    public func reset() {
        cpu.reset()
        keystone.reset(); signalRouter.reset(); console.reset(); storage.reset(); display.reset(); input.reset(); porthole.reset(); chime.reset()
    }

    /// Lets `cycleCount` cycles pass; throws when the emulator itself cannot go on.
    public func run(_ cycleCount: Int) throws {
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
        cpu.skipTime(cycles)
        advanceDevices(cycles)
    }

    private func advanceDevices(_ cycles: Int) {
        storage.advance(cycles)
        display.advance(cycles)
        signalRouter.setLine(.console, console.raisesInterrupt)
        signalRouter.setLine(.storage, storage.raisesInterrupt)
        signalRouter.setLine(.display, display.raisesInterrupt)
        signalRouter.setLine(.input, input.raisesInterrupt)
        signalRouter.setLine(.porthole, porthole.raisesInterrupt)
        cpu.externalInterrupt = signalRouter.interruptsProcessor
        if keystone.restartRequested { restartCount += 1; reset() }
    }

    /// One line on where the processor is, for reports.
    public var processorSummary: String {
        "pc \(hex(cpu.pc)) msr \(hex(cpu.msr)) lr \(hex(cpu.lr)) sp \(hex(cpu.gpr[1])) srr0 \(hex(cpu.srr0)) dar \(hex(cpu.dar)), \(cpu.retired) instructions, \(cpu.exceptionCounts.sorted { $0.key < $1.key }.map { "\(hex($0.key))×\($0.value)" }.joined(separator: " "))"
    }
}
