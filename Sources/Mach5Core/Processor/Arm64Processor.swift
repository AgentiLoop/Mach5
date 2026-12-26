import Foundation
#if arch(arm64)
import Hypervisor

/// The Arm64 processors of a Mach5: one, two or four of this Mac's own, in a virtual machine of the
/// Hypervisor framework. What they run is not translated; they come out here only for the board's
/// registers, their timers, when they rest, and to let the devices go on.
///
/// Their clock stands still between two calls of `run`, and is put forward while all of them rest, so
/// guest time is as independent of the clock on the wall as the PowerPC's. A Mac program can have one
/// virtual machine at a time, and needs the entitlement com.apple.security.hypervisor.
final class Arm64Processor {
    /// The board around them. Called on a processor's thread, one at a time, while the caller of `run` waits.
    struct Board {
        /// Lets that many cycles pass for the devices, and finds out which of them want something.
        var advance: (Int) -> Void
        var cyclesUntilEvent: () -> Int
        /// Whether the board interrupts the processor with that number.
        var raisesInterrupt: (Int) -> Bool
        var isStopped: () -> Bool
        /// A device works for the guest on this Mac's time: waits for it, but not longer than so many seconds. False: none does.
        var waitForWork: (Double) -> Bool
        /// That processor's own timer.
        var setTimerIsDue: (Int, Bool) -> Void
        /// It is the one whose reading or writing of a register comes next.
        var selectProcessor: (Int) -> Void
    }

    static let processorCounts = [1, 2, 4]
    private let machine: Machine

    init(bus: MemoryBus, board: Board, processorCount: Int = 1) throws {
        machine = try Machine(bus: bus, board: board, processorCount: processorCount)
    }

    deinit { machine.leave() }

    func run(_ cycles: Int) throws { try machine.run(cycles) }

    /// Time passes that the processors had no chance to use.
    func skipTime(_ cycles: Int) { machine.skip(cycles) }
    func nudge() { machine.nudge() }

    /// Back to the boot ROM; from within `run` too.
    func reset() { machine.requestReset() }

    /// Where the first one is.
    var summary: String { machine.summary }
    /// The clock the processors read.
    static let ticksPerSecond: Int = {
        var frequency: UInt64 = 0, size = MemoryLayout<UInt64>.size
        return sysctlbyname("hw.tbfrequency", &frequency, &size, nil, 0) == 0 ? Int(frequency) : 24_000_000
    }()
}

private func check(_ result: hv_return_t, _ what: String) throws {
    guard result != HV_SUCCESS else { return }
    if result == HV_DENIED { throw EmulationError.configuration("macOS allows a virtual machine only to a program signed with com.apple.security.hypervisor, as ./build.sh signs .build/Mach5.app") }
    if result == HV_BUSY { throw EmulationError.configuration("There is another Arm64 Mach5 in this program already") }
    throw EmulationError.configuration("The virtual machine cannot \(what): error \(String(UInt32(bitPattern: result), radix: 16))")
}

/// One processor. A virtual processor belongs to the thread that made it: only that one enters the guest with it
/// and reads or writes its registers. All else here is the machine's, under its lock.
private final class Core {
    let number: Int
    var processor = hv_vcpu_t()
    var exit: UnsafeMutablePointer<hv_vcpu_exit_t>!
    var thread: pthread_t?
    var isMade = false, failure: Error?
    /// The first runs from the start; the others wait in the boot ROM until the guest sends for them.
    var isStarted: Bool
    var needsReset = true
    /// The guest waits for an interrupt, and until when at most: then its timer is due. While it does, it is not entered at all.
    var isResting = false, restEnd = UInt64.max
    /// From before the lock is given up for it until it is taken again.
    var isInGuest = false
    /// It knows that the board interrupts it: it went in with that, or was fetched out for it.
    var knowsInterrupt = false
    /// What its clock is behind this Mac's, as it was told.
    var clockOffset: UInt64?
    /// Which call of `run` it is to take part in, and which it is done with.
    var wantedRun = 0, servedRun = 0

    init(number: Int) { self.number = number; isStarted = number == 0 }
}

/// Everything the processors' threads work with.
private final class Machine {
    private let bus: MemoryBus
    private let board: Arm64Processor.Board
    private let cores: [Core]
    /// For all that follows, the cores' states and the board with its devices. A processor's thread gives it up
    /// only while the processor is in the guest, and to wait.
    private let condition = NSCondition()
    private var runNumber = 0, clockRun = 0, isRunOver = true, isLeaving = false, threadsLeft = 0
    private var problem: Error?
    private var lastState = "not started"
    private let interrupter = Interrupter()
    private var isInterrupting = false, isWaitingForGuests = false

    /// The processors' clock while it stands still, and what this Mac's clock is ahead of it otherwise.
    private var ticks: UInt64 = 0, offset: UInt64 = 0
    /// How far the clock may go, and how far the devices have come. A processor at work is only out of the guest a
    /// little after the end: the devices are not, and the next call of `run` is so much shorter.
    private var endTicks: UInt64 = 0, deviceCycles: UInt64 = 0

    init(bus: MemoryBus, board: Arm64Processor.Board, processorCount: Int) throws {
        guard Arm64Processor.processorCounts.contains(processorCount) else { throw EmulationError.configuration("An Arm64 Mach5 has 1, 2 or 4 processors, not \(processorCount)") }
        self.bus = bus
        self.board = board
        cores = (0..<processorCount).map(Core.init)
        try check(hv_vm_create(nil), "be made")
        do {
            let anything = hv_memory_flags_t(HV_MEMORY_READ | HV_MEMORY_WRITE | HV_MEMORY_EXEC)
            try check(hv_vm_map(bus.ramPointer, 0, bus.ramSize, anything), "have its memory")
            if bus.memorySize > bus.ramSize { try check(hv_vm_map(bus.ramPointer + bus.ramSize, MemoryBus.moreMemoryBase, bus.memorySize - bus.ramSize, anything), "have more memory") }
            try check(hv_vm_map(bus.romPointer, UInt64(MemoryBus.romBase), MemoryBus.romSize, hv_memory_flags_t(HV_MEMORY_READ | HV_MEMORY_EXEC)), "have its boot ROM")
        } catch { hv_vm_destroy(); throw error }
        threadsLeft = cores.count
        for core in cores {
            let thread = Thread { self.serve(core) }
            thread.stackSize = 8 << 20
            thread.qualityOfService = .userInteractive
            thread.start()
        }
        condition.lock()
        while cores.contains(where: { !$0.isMade }) { condition.wait() }
        condition.unlock()
    }

    /// The caller's thread has the lock already if it is one of the processors'.
    private func locked<Result>(_ work: () -> Result) -> Result {
        let own = pthread_self()
        if cores.contains(where: { $0.thread == own }) { return work() }
        condition.lock()
        defer { condition.unlock() }
        return work()
    }

    var summary: String { locked { lastState } }

    func run(_ cycles: Int) throws {
        condition.lock()
        defer { condition.unlock() }
        if let failure = cores.lazy.compactMap(\.failure).first { throw failure }
        endTicks += Self.ticks(in: cycles)
        isRunOver = false
        runNumber += 1
        for core in cores where core.isStarted { core.wantedRun = runNumber }
        condition.broadcast()
        while cores.contains(where: { $0.servedRun != $0.wantedRun }) { condition.wait() }
        isRunOver = true
        if isInterrupting { isInterrupting = false; interrupter.stop() }
        if board.isStopped() { endTicks = ticks }       // a machine switched off has used up its time
        if let problem { self.problem = nil; throw problem }
    }

    func leave() {
        condition.lock()
        isLeaving = true
        condition.broadcast()
        while threadsLeft > 0 { condition.wait() }
        condition.unlock()
        interrupter.leave()
        hv_vm_destroy()
    }

    func requestReset() {
        locked {
            for core in cores {
                core.needsReset = true
                core.isResting = false
                if core.number != 0 { core.isStarted = false }
                fetch(core)
            }
            condition.broadcast()
        }
    }

    private func serve(_ core: Core) {
        HostThread.goFirst()
        var exists = false
        do {
            try check(hv_vcpu_create(&core.processor, &core.exit, nil), "have a processor")
            exists = true
            // What the boot ROM tells them apart by.
            try check(hv_vcpu_set_sys_reg(core.processor, HV_SYS_REG_MPIDR_EL1, 0x8000_0000 | UInt64(core.number)), "number its processors")
        } catch { core.failure = error }
        core.thread = pthread_self()
        condition.lock()
        core.isMade = true
        condition.broadcast()
        while true {
            while core.wantedRun == core.servedRun && !isLeaving { condition.wait() }
            if isLeaving { break }
            let serving = core.wantedRun
            do { try run(core) } catch {
                if problem == nil { problem = error }
                endRun()
            }
            if core.number == 0 { lastState = state(core) }
            core.servedRun = serving
            condition.broadcast()
        }
        condition.unlock()
        if exists { hv_vcpu_destroy(core.processor) }
        condition.lock()
        threadsLeft -= 1
        condition.broadcast()
        condition.unlock()
    }

    // MARK: Time

    private static func ticks(in cycles: Int) -> UInt64 { UInt64(cycles) * UInt64(Arm64Processor.ticksPerSecond) / UInt64(Mach5Computer.coreFrequency) }
    /// The number of cycles that begin before `ticks`.
    private static func cycles(at ticks: UInt64) -> UInt64 {
        let rate = UInt64(Arm64Processor.ticksPerSecond), core = UInt64(Mach5Computer.coreFrequency)
        return ticks / rate * core + ticks % rate * core / rate
    }

    func skip(_ cycles: Int) { locked { ticks += Self.ticks(in: cycles); endTicks += Self.ticks(in: cycles) } }

    /// Every processor takes the offset along when it next enters the guest.
    private func startClock() { offset = mach_absolute_time() &- ticks }

    /// Reads the clock and lets the devices catch up with it.
    private func passTime() {
        ticks = mach_absolute_time() &- offset
        advanceDevices()
    }

    private func advanceDevices() {
        let cycles = max(deviceCycles, Self.cycles(at: min(ticks, endTicks)))
        board.advance(Int(cycles - deviceCycles))
        deviceCycles = cycles
    }

    // MARK: Running

    /// Has it leave the guest, now or as soon as it is there.
    private func fetch(_ core: Core) {
        guard core.isInGuest else { return }
        var processor = core.processor
        hv_vcpus_exit(&processor, 1)
    }

    /// A device has something new: so that it is looked at now, and not only when the processors come out by themselves. On any thread that has no lock of theirs.
    func nudge() { locked { cores.forEach(fetch); condition.broadcast() } }

    private func endRun() {
        guard !isRunOver else { return }
        isRunOver = true
        cores.forEach(fetch)
        condition.broadcast()
    }

    /// What the board or the clock has for the other processors by now: those that rest go on, those in the guest
    /// are fetched to be told. Whether any that rested goes on.
    @discardableResult
    private func tellOthers(but teller: Core) -> Bool {
        var wokeOne = false
        for core in cores where core !== teller && core.isStarted {
            let isInterrupted = board.raisesInterrupt(core.number)
            if core.isResting {
                if isInterrupted || ticks >= core.restEnd { core.isResting = false; wokeOne = true }
            } else if isInterrupted && !core.knowsInterrupt {
                core.knowsInterrupt = true
                fetch(core)
            }
        }
        if wokeOne { condition.broadcast() }
        return wokeOne
    }

    /// One processor's part in a call of `run`, on its own thread.
    private func run(_ core: Core) throws {
        if clockRun != runNumber { clockRun = runNumber; startClock() }
        while !isRunOver {
            if ticks >= endTicks { advanceDevices(); endRun(); break }
            if board.isStopped() { endRun(); break }
            guard core.isStarted else { break }     // nobody has sent for it, or not again since the restart
            if core.needsReset {
                if core.number == 0 {
                    // The boot ROM writes what the others still run until they are out.
                    isWaitingForGuests = true
                    while cores.contains(where: { $0 !== core && $0.isInGuest }) { condition.wait() }
                    isWaitingForGuests = false
                }
                try reset(core)
                continue
            }
            if core.isResting { rest(core); if core.isResting { continue } }
            if !isInterrupting { isInterrupting = true; interrupter.start(cores.filter { $0.failure == nil }.map(\.processor)) }
            if core.clockOffset != offset { hv_vcpu_set_vtimer_offset(core.processor, offset); core.clockOffset = offset }
            core.knowsInterrupt = board.raisesInterrupt(core.number)
            hv_vcpu_set_pending_interrupt(core.processor, HV_INTERRUPT_TYPE_IRQ, core.knowsInterrupt)
            core.isInGuest = true
            condition.unlock()
            let result = hv_vcpu_run(core.processor)
            condition.lock()
            core.isInGuest = false
            if isWaitingForGuests { condition.broadcast() }
            try check(result, "go on")
            // The clock runs on while a register is seen to, as it does for a slow device.
            if core.needsReset || !core.isStarted { passTime(); continue }      // what it did since the restart was asked for is nothing
            switch core.exit.pointee.reason {
            case HV_EXIT_REASON_EXCEPTION: try handleException(core)
            case HV_EXIT_REASON_VTIMER_ACTIVATED: board.setTimerIsDue(core.number, true)    // no more of these until timerWasSet
            case HV_EXIT_REASON_CANCELED: break
            default: throw EmulationError.configuration("The virtual machine stopped for no known reason: \(state(core))")
            }
            passTime()
            tellOthers(but: core)
        }
    }

    private func reset(_ core: Core) throws {
        core.needsReset = false
        core.isResting = false
        core.restEnd = .max
        try check(hv_vcpu_set_reg(core.processor, HV_REG_PC, UInt64(MemoryBus.romBase)), "be reset")
        try check(hv_vcpu_set_reg(core.processor, HV_REG_CPSR, 0x3C5), "be reset")                   // exception level 1, its own stack, no interrupts
        try check(hv_vcpu_set_sys_reg(core.processor, HV_SYS_REG_SCTLR_EL1, 0x30D0_0800), "be reset") // translation and caches off
        try check(hv_vcpu_set_sys_reg(core.processor, HV_SYS_REG_CNTV_CTL_EL0, 0), "be reset")
        timerWasSet(core)
    }

    /// The guest has dealt with that processor's timer.
    private func timerWasSet(_ core: Core) {
        board.setTimerIsDue(core.number, false)
        hv_vcpu_set_vtimer_mask(core.processor, false)
    }

    /// The guest sends for the processors after the first: each begins in the boot ROM, like the first.
    private func startOthers() {
        for core in cores where !core.isStarted {
            core.isStarted = true
            core.wantedRun = runNumber
        }
        condition.broadcast()
    }

    private func register(_ core: Core, _ number: hv_reg_t) -> UInt64 {
        var value: UInt64 = 0
        hv_vcpu_get_reg(core.processor, number, &value)
        return value
    }
    private func general(_ number: UInt32) -> hv_reg_t { hv_reg_t(rawValue: HV_REG_X0.rawValue + number) }
    private func systemRegister(_ core: Core, _ number: hv_sys_reg_t) -> UInt64 {
        var value: UInt64 = 0
        hv_vcpu_get_sys_reg(core.processor, number, &value)
        return value
    }

    private func handleException(_ core: Core) throws {
        let exception = core.exit.pointee.exception
        switch exception.syndrome >> 26 & 63 {
        case 0x24: try accessBoard(core, exception)
        case 0x01: if exception.syndrome & 1 == 0 { beginRest(core) }      // wfi; a wfe that comes out here has waited long enough by that
        default: throw EmulationError.configuration("The processor did something the Mach5 has no answer to: \(state(core))")
        }
        hv_vcpu_set_reg(core.processor, HV_REG_PC, register(core, HV_REG_PC) + 4)
    }

    private func accessBoard(_ core: Core, _ exception: hv_vcpu_exit_exception_t) throws {
        let syndrome = exception.syndrome, width = 1 << Int(syndrome >> 22 & 3), number = UInt32(syndrome >> 16 & 31)
        let isWrite = syndrome >> 6 & 1 != 0, isDescribed = syndrome >> 24 & 1 != 0
        guard isDescribed, width <= 4, let address = UInt32(exactly: exception.physical_address) else {
            throw EmulationError.configuration("Nothing answers at \(String(exception.physical_address, radix: 16)): \(state(core))")
        }
        if isWrite {
            let value = number == 31 ? 0 : UInt32(truncatingIfNeeded: register(core, general(number)))
            if address == BoardAddress.signalRouter + SignalRouter.timerSetOffset { timerWasSet(core); return }
            passTime()
            board.selectProcessor(core.number)
            try bus.write(address, width: width, value: value)
            if address == BoardAddress.keystone + Keystone.startProcessorsOffset { startOthers() }
        } else {
            passTime()
            board.selectProcessor(core.number)
            let value = try bus.read(address, width: width)
            if number != 31 { hv_vcpu_set_reg(core.processor, general(number), UInt64(value)) }
        }
    }

    /// wfi. Its timer cannot change while that processor stands still.
    private func beginRest(_ core: Core) {
        let control = systemRegister(core, HV_SYS_REG_CNTV_CTL_EL0)
        core.restEnd = control & 3 == 1 ? systemRegister(core, HV_SYS_REG_CNTV_CVAL_EL0) : .max
        core.isResting = true
    }

    /// While all processors rest, the clock goes straight from one thing that can happen to the next, and the devices
    /// with it, until one of them wants a processor or a timer is due. While another is at work, the clock is this
    /// Mac's, and one that rests waits on it. Only for an interrupt of its own the guest is entered again.
    private func rest(_ core: Core) {
        while core.isResting && !isRunOver {
            if board.raisesInterrupt(core.number) || board.isStopped() || core.needsReset || ticks >= core.restEnd { core.isResting = false; return }
            guard ticks < endTicks else { return }      // the time it was given is over; it rests on in the next
            if cores.contains(where: { $0.isStarted && !$0.isResting }) {
                passTime()
                tellOthers(but: core)
                if board.raisesInterrupt(core.number) || ticks >= core.restEnd || ticks >= endTicks { continue }
                var wake = min(endTicks, core.restEnd)
                if core.number == 0 { wake = min(wake, ticks + Self.ticks(in: board.cyclesUntilEvent()) + 1) }  // the devices' lines are its
                condition.wait(until: Date(timeIntervalSinceNow: Double(wake - ticks) / Double(Arm64Processor.ticksPerSecond)))
                continue
            }
            if tellOthers(but: core) { continue }
            let next = min(endTicks, ticks + Self.ticks(in: board.cyclesUntilEvent()) + 1, cores.lazy.filter(\.isStarted).map(\.restEnd).min() ?? .max)
            guard next > ticks else { return }
            if board.waitForWork(Double(next - ticks) / Double(Arm64Processor.ticksPerSecond)) { passTime(); continue }
            ticks = next
            startClock()
            advanceDevices()
        }
    }

    // MARK: Reports

    private func state(_ core: Core) -> String {
        guard core.failure == nil else { return "not made" }
        return "pc \(String(register(core, HV_REG_PC), radix: 16)) lr \(String(register(core, general(30)), radix: 16)) state \(String(register(core, HV_REG_CPSR), radix: 16)) "
            + "syndrome \(String(core.exit.pointee.exception.syndrome, radix: 16)) at \(String(core.exit.pointee.exception.virtual_address, radix: 16)), "
            + "guest's last: elr \(String(systemRegister(core, HV_SYS_REG_ELR_EL1), radix: 16)) esr \(String(systemRegister(core, HV_SYS_REG_ESR_EL1), radix: 16)) far \(String(systemRegister(core, HV_SYS_REG_FAR_EL1), radix: 16))"
            + (cores.count > 1 ? ", processor \(core.number) of \(cores.count)" : "")
    }
}

/// Fetches the processors out of the guest again and again while they run, so that the devices
/// and whoever waits for the end of `run` do not depend on the guest.
private final class Interrupter {
    private static let period = UInt64(Arm64Processor.ticksPerSecond / 1000)
    private let condition = NSCondition()
    private var processors: [hv_vcpu_t] = [], isAtWork = false, isLeaving = false

    init() {
        let thread = Thread { [condition] in
            HostThread.goFirst()
            while true {
                condition.lock()
                while !self.isAtWork && !self.isLeaving { condition.wait() }
                let isLeaving = self.isLeaving
                condition.unlock()
                if isLeaving { return }
                mach_wait_until(mach_absolute_time() + Self.period)
                condition.withLock { if self.isAtWork { hv_vcpus_exit(&self.processors, UInt32(self.processors.count)) } }
            }
        }
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    func start(_ processors: [hv_vcpu_t]) { condition.withLock { self.processors = processors; isAtWork = true; condition.signal() } }
    func stop() { condition.withLock { isAtWork = false } }
    func leave() { condition.withLock { isAtWork = false; isLeaving = true; condition.signal() } }
}
#endif
