import Foundation
#if arch(arm64)
import Hypervisor

/// An Arm64 processor for the Mach5: one of this Mac's own, in a virtual machine of the
/// Hypervisor framework. What it runs is not translated; it comes out here only for the board's
/// registers, its timer, when it rests, and to let the devices go on.
///
/// Its clock stands still between two calls of `run`, and is put forward while it rests, so guest
/// time is as independent of the clock on the wall as the PowerPC's. A Mac program can have one
/// virtual machine at a time, and needs the entitlement com.apple.security.hypervisor.
final class Arm64Processor {
    /// The board around it. Called on the processor's thread, while the caller of `run` waits.
    struct Board {
        /// Lets that many cycles pass for the devices, and finds out which of them want something.
        var advance: (Int) -> Void
        var cyclesUntilEvent: () -> Int
        var raisesInterrupt: () -> Bool
        var isStopped: () -> Bool
        /// A device works for the guest on this Mac's time: waits for it, but not longer than so many seconds. False: none does.
        var waitForWork: (Double) -> Bool
        var setTimerIsDue: (Bool) -> Void
    }

    private let machine: Machine
    private let thread: Thread

    init(bus: MemoryBus, board: Board) throws {
        let machine = try Machine(bus: bus, board: board)
        self.machine = machine
        // A virtual processor belongs to the thread that made it.
        thread = Thread { machine.serve() }
        thread.stackSize = 8 << 20
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    deinit { machine.perform(.leave) }

    func run(_ cycles: Int) throws {
        machine.perform(.run(cycles))
        if let problem = machine.problem { machine.problem = nil; throw problem }
    }

    /// Time passes that the processor had no chance to use.
    func skipTime(_ cycles: Int) { machine.skip(cycles) }

    /// Back to the boot ROM; from within `run` too.
    func reset() { machine.needsReset = true }

    var summary: String { machine.summary }
    /// The clock the processor reads.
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

/// Everything the processor's thread works with.
private final class Machine {
    enum Request { case run(Int), leave }

    private let bus: MemoryBus
    private let board: Arm64Processor.Board
    private var request = Request.leave
    private let requested = DispatchSemaphore(value: 0), finished = DispatchSemaphore(value: 0)
    var problem: Error?
    var needsReset = true
    private(set) var summary = "not started"

    private var processor = hv_vcpu_t()
    private var exit: UnsafeMutablePointer<hv_vcpu_exit_t>!
    private let interrupter = Interrupter()

    /// The processor's clock while it stands still, and what this Mac's clock is ahead of it otherwise.
    private var ticks: UInt64 = 0, offset: UInt64 = 0
    /// How far the clock may go, and how far the devices have come.
    private var endTicks: UInt64 = 0, deviceCycles: UInt64 = 0
    /// The guest waits for an interrupt, and until when at most: then its timer is due. While it does, it is not entered at all.
    private var isResting = false, restEnd = UInt64.max

    init(bus: MemoryBus, board: Arm64Processor.Board) throws {
        self.bus = bus
        self.board = board
        try check(hv_vm_create(nil), "be made")
        do {
            let anything = hv_memory_flags_t(HV_MEMORY_READ | HV_MEMORY_WRITE | HV_MEMORY_EXEC)
            try check(hv_vm_map(bus.ramPointer, 0, bus.ramSize, anything), "have its memory")
            try check(hv_vm_map(bus.romPointer, UInt64(MemoryBus.romBase), MemoryBus.romSize, hv_memory_flags_t(HV_MEMORY_READ | HV_MEMORY_EXEC)), "have its boot ROM")
        } catch { hv_vm_destroy(); throw error }
    }

    func perform(_ request: Request) {
        self.request = request
        requested.signal()
        finished.wait()
    }

    func serve() {
        var failure: Error?
        do { try check(hv_vcpu_create(&processor, &exit, nil), "have a processor") } catch { failure = error }
        let exists = failure == nil
        while true {
            requested.wait()
            guard case .run(let cycles) = request else { break }
            if exists { do { try run(cycles) } catch { problem = error }; noteState() } else { problem = failure }
            finished.signal()
        }
        interrupter.leave()
        if exists { hv_vcpu_destroy(processor) }
        hv_vm_destroy()
        finished.signal()
    }

    // MARK: Time

    private static func ticks(in cycles: Int) -> UInt64 { UInt64(cycles) * UInt64(Arm64Processor.ticksPerSecond) / UInt64(Mach5Computer.coreFrequency) }
    /// The number of cycles that begin before `ticks`.
    private static func cycles(at ticks: UInt64) -> UInt64 {
        let rate = UInt64(Arm64Processor.ticksPerSecond), core = UInt64(Mach5Computer.coreFrequency)
        return ticks / rate * core + ticks % rate * core / rate
    }

    func skip(_ cycles: Int) { ticks += Self.ticks(in: cycles); endTicks += Self.ticks(in: cycles) }

    private func startClock() {
        offset = mach_absolute_time() &- ticks
        hv_vcpu_set_vtimer_offset(processor, offset)
    }

    /// Reads the clock and lets the devices catch up with it.
    private func passTime() {
        ticks = mach_absolute_time() &- offset
        advanceDevices()
    }

    private func advanceDevices() {
        let cycles = Self.cycles(at: ticks)
        board.advance(Int(cycles - deviceCycles))
        deviceCycles = cycles
    }

    // MARK: Running

    private func run(_ cycles: Int) throws {
        endTicks += Self.ticks(in: cycles)
        var isInterrupted = false
        defer { if isInterrupted { interrupter.stop() } }
        startClock()
        while ticks < endTicks && !board.isStopped() {
            if needsReset { try reset(); isResting = false }
            if isResting { rest(); if isResting { continue } }
            if !isInterrupted { isInterrupted = true; interrupter.start(processor) }
            hv_vcpu_set_pending_interrupt(processor, HV_INTERRUPT_TYPE_IRQ, board.raisesInterrupt())
            try check(hv_vcpu_run(processor), "go on")
            // The clock runs on while a register is seen to, as it does for a slow device.
            switch exit.pointee.reason {
            case HV_EXIT_REASON_EXCEPTION: try handleException(exit.pointee.exception)
            case HV_EXIT_REASON_VTIMER_ACTIVATED: board.setTimerIsDue(true)     // no more of these until timerWasSet
            case HV_EXIT_REASON_CANCELED: break
            default: throw EmulationError.configuration("The virtual machine stopped for no known reason: \(state)")
            }
            passTime()
        }
        // A machine switched off has used up its time.
        endTicks = max(ticks, board.isStopped() ? 0 : endTicks)
    }

    private func reset() throws {
        needsReset = false
        try check(hv_vcpu_set_reg(processor, HV_REG_PC, UInt64(MemoryBus.romBase)), "be reset")
        try check(hv_vcpu_set_reg(processor, HV_REG_CPSR, 0x3C5), "be reset")                   // exception level 1, its own stack, no interrupts
        try check(hv_vcpu_set_sys_reg(processor, HV_SYS_REG_SCTLR_EL1, 0x30D0_0800), "be reset") // translation and caches off
        try check(hv_vcpu_set_sys_reg(processor, HV_SYS_REG_CNTV_CTL_EL0, 0), "be reset")
        timerWasSet()
    }

    /// The guest has dealt with the timer.
    func timerWasSet() {
        board.setTimerIsDue(false)
        hv_vcpu_set_vtimer_mask(processor, false)
    }

    private func register(_ number: hv_reg_t) -> UInt64 {
        var value: UInt64 = 0
        hv_vcpu_get_reg(processor, number, &value)
        return value
    }
    private func general(_ number: UInt32) -> hv_reg_t { hv_reg_t(rawValue: HV_REG_X0.rawValue + number) }
    private func systemRegister(_ number: hv_sys_reg_t) -> UInt64 {
        var value: UInt64 = 0
        hv_vcpu_get_sys_reg(processor, number, &value)
        return value
    }

    private func handleException(_ exception: hv_vcpu_exit_exception_t) throws {
        switch exception.syndrome >> 26 & 63 {
        case 0x24: try accessBoard(exception)
        case 0x01: beginRest()
        default: throw EmulationError.configuration("The processor did something the Mach5 has no answer to: \(state)")
        }
        hv_vcpu_set_reg(processor, HV_REG_PC, register(HV_REG_PC) + 4)
    }

    private func accessBoard(_ exception: hv_vcpu_exit_exception_t) throws {
        let syndrome = exception.syndrome, width = 1 << Int(syndrome >> 22 & 3), number = UInt32(syndrome >> 16 & 31)
        let isWrite = syndrome >> 6 & 1 != 0, isDescribed = syndrome >> 24 & 1 != 0
        guard isDescribed, width <= 4, let address = UInt32(exactly: exception.physical_address) else {
            throw EmulationError.configuration("Nothing answers at \(String(exception.physical_address, radix: 16)): \(state)")
        }
        if isWrite {
            let value = number == 31 ? 0 : UInt32(truncatingIfNeeded: register(general(number)))
            if address == BoardAddress.signalRouter + SignalRouter.timerSetOffset { timerWasSet() }
            else { passTime(); try bus.write(address, width: width, value: value) }
        } else {
            passTime()
            let value = try bus.read(address, width: width)
            if number != 31 { hv_vcpu_set_reg(processor, general(number), UInt64(value)) }
        }
    }

    /// wfi. Its timer cannot change while the guest stands still.
    private func beginRest() {
        let control = systemRegister(HV_SYS_REG_CNTV_CTL_EL0)
        restEnd = control & 3 == 1 ? systemRegister(HV_SYS_REG_CNTV_CVAL_EL0) : .max
        isResting = true
        passTime()
        rest()
    }

    /// The clock goes straight from one thing that can happen to the next, and the devices with it, until one of them
    /// wants the processor. Only then, or for its own timer, the guest is entered again.
    private func rest() {
        while true {
            if board.raisesInterrupt() || board.isStopped() || needsReset || ticks >= restEnd { isResting = false; return }
            let next = min(endTicks, ticks + Self.ticks(in: board.cyclesUntilEvent()) + 1, restEnd)
            guard next > ticks else { return }      // the time it was given is over; it rests on in the next
            if board.waitForWork(Double(next - ticks) / Double(Arm64Processor.ticksPerSecond)) { passTime(); continue }
            ticks = next
            startClock()
            advanceDevices()
        }
    }

    // MARK: Reports

    private var state: String {
        "pc \(String(register(HV_REG_PC), radix: 16)) lr \(String(register(general(30)), radix: 16)) state \(String(register(HV_REG_CPSR), radix: 16)) "
            + "syndrome \(String(exit.pointee.exception.syndrome, radix: 16)) at \(String(exit.pointee.exception.virtual_address, radix: 16)), "
            + "guest's last: elr \(String(systemRegister(HV_SYS_REG_ELR_EL1), radix: 16)) esr \(String(systemRegister(HV_SYS_REG_ESR_EL1), radix: 16)) far \(String(systemRegister(HV_SYS_REG_FAR_EL1), radix: 16))"
    }
    private func noteState() { summary = state }
}

/// Fetches the processor out of the guest again and again while it runs, so that the devices
/// and whoever waits for the end of `run` do not depend on the guest.
private final class Interrupter {
    private static let period = UInt64(Arm64Processor.ticksPerSecond / 1000)
    private let condition = NSCondition()
    private var processor: hv_vcpu_t?, isLeaving = false

    init() {
        let thread = Thread { [condition] in
            while true {
                condition.lock()
                while self.processor == nil && !self.isLeaving { condition.wait() }
                let isLeaving = self.isLeaving
                condition.unlock()
                if isLeaving { return }
                mach_wait_until(mach_absolute_time() + Self.period)
                condition.withLock { if var processor = self.processor { hv_vcpus_exit(&processor, 1) } }
            }
        }
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    func start(_ processor: hv_vcpu_t) { condition.withLock { self.processor = processor; condition.signal() } }
    func stop() { condition.withLock { processor = nil } }
    func leave() { condition.withLock { processor = nil; isLeaving = true; condition.signal() } }
}
#endif
