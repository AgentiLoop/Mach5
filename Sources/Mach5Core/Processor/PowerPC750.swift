import Foundation

/// Architectural interrupt raised while executing one instruction.
/// Reference: MPC750UM ch. 4 (exceptions) and MPCFPE32B ch. 6.
enum PPCInterrupt: Error {
    case dsi(dar: UInt32, dsisr: UInt32)
    case isi(UInt32)
    case alignment(dar: UInt32, dsisr: UInt32)
    case program(UInt32)          // SRR1 bits: 0x100000 FP, 0x80000 illegal, 0x40000 privileged, 0x20000 trap
    case fpUnavailable
    case systemCall
}

/// Original, instruction-at-a-time 32-bit PowerPC 750 interpreter.
/// Reference: Motorola MPCFPE32B (Programming Environments) ch. 2–8 and MPC750UM ch. 2–5.
public final class PowerPC750 {
    // MSR bits (MPCFPE32B Table 2-15).
    public static let msrPOW: UInt32 = 0x0004_0000, msrILE: UInt32 = 0x0001_0000
    public static let msrEE: UInt32 = 0x8000, msrPR: UInt32 = 0x4000, msrFP: UInt32 = 0x2000
    public static let msrME: UInt32 = 0x1000, msrIP: UInt32 = 0x40, msrIR: UInt32 = 0x20
    public static let msrDR: UInt32 = 0x10, msrRI: UInt32 = 0x2, msrLE: UInt32 = 0x1

    /// The registers compiled code works on, in one raw block it reaches through a single
    /// base register (PowerPC750+JIT.swift): the 32 general registers, then pc, cr, xer, lr
    /// and ctr, then the addresses of the helpers compiled code calls.
    let state: UnsafeMutablePointer<UInt32>
    static let stateWords = 56
    static let pcSlot = 32, crSlot = 33, xerSlot = 34, lrSlot = 35, ctrSlot = 36
    public let gpr: RegisterFile<UInt32>
    public let fpr = RegisterFile<UInt64>(count: 32)
    public var pc: UInt32 {
        @inline(__always) get { state[Self.pcSlot] }
        @inline(__always) set { state[Self.pcSlot] = newValue }
    }
    public var cr: UInt32 {
        @inline(__always) get { state[Self.crSlot] }
        @inline(__always) set { state[Self.crSlot] = newValue }
    }
    public var xer: UInt32 {
        @inline(__always) get { state[Self.xerSlot] }
        @inline(__always) set { state[Self.xerSlot] = newValue }
    }
    public var lr: UInt32 {
        @inline(__always) get { state[Self.lrSlot] }
        @inline(__always) set { state[Self.lrSlot] = newValue }
    }
    public var ctr: UInt32 {
        @inline(__always) get { state[Self.ctrSlot] }
        @inline(__always) set { state[Self.ctrSlot] = newValue }
    }
    public var fpscr: UInt32 = 0
    public var msr: UInt32 = 0x40 {
        didSet {
            // TLB entries are tagged with PR and only consulted while translation is on, so a
            // mode switch (every exception entry and rfi) keeps them; only the fetch page,
            // which caches the effective-to-host mapping of the current mode, is dropped.
            if (oldValue ^ msr) & (Self.msrPR | Self.msrIR | Self.msrDR) != 0 { fetchPage = 1; fetchBase = nil }
            if msr & Self.msrPOW != 0 && oldValue & Self.msrPOW == 0 { dozeCount &+= 1 }
        }
    }
    /// Times the guest has set MSR[POW] to stop the processor until the next interrupt
    /// (MPCFPE32B 2.3.1). A guest that does this while idle is telling the host it may rest.
    public private(set) var dozeCount: UInt64 = 0
    public var timeBase: UInt64 = 0
    public var decrementer: UInt32 = 0xFFFF_FFFF
    public internal(set) var retired: UInt64 = 0
    /// Actual step calls, including interrupt/exception entry; never includes idle advances.
    public private(set) var attemptedSteps: UInt64 = 0
    /// One modeled cycle per attempted step plus idle cycles, reset with the CPU timing epoch.
    /// Checked addition deliberately traps on exhaustion rather than silently wrapping time.
    public private(set) var elapsedCycles: UInt64 = 0
    /// Modelled core cycles per guest second when `usesCoreClock` is set: exactly twenty
    /// cycles to one time-base tick, with no remainder.
    public static let coreCyclesPerSecond: UInt64 = 334_100_000
    public static let cyclesPerTimeBaseTick: UInt64 = 20
    /// Staged CPU-only clock; Machine retains legacy timing until host throughput allows it.
    public let usesCoreClock: Bool
    private var cyclePhase: UInt64 = 0 // cycles towards the next time-base tick, < 20
    public internal(set) var lastInstruction: UInt32 = 0
    public let bus: MemoryBus

    // Supervisor SPRs.
    public var dsisr: UInt32 = 0, dar: UInt32 = 0
    public var sdr1: UInt32 = 0 { didSet { flushTLB() } }
    public var srr0: UInt32 = 0, srr1: UInt32 = 0
    public var sprg = [UInt32](repeating: 0, count: 4)
    public var ear: UInt32 = 0
    public var hid0: UInt32 = 0, iabr: UInt32 = 0, dabr: UInt32 = 0
    /// HID1[0:3], PLL_CFG: the bus-to-core clock configuration. Read-only to the guest
    /// (MPC750UM Table 2-6), because on the real part it reflects how the PLL pins were
    /// strapped. 0xB selects 5:1.
    public var pllConfiguration: UInt32 = 0xB
    /// HID1 as the guest sees it: PLL_CFG in the top four bits, the rest plain storage.
    public var hid1: UInt32 {
        get { (pllConfiguration & 0xF) << 28 | hid1Storage & ~0xF000_0000 }
        set { hid1Storage = newValue & ~0xF000_0000 }
    }
    private var hid1Storage: UInt32 = 0
    public var l2cr: UInt32 = 0, ictc: UInt32 = 0
    public var thrm = [UInt32](repeating: 0, count: 3)
    public var performance = [UInt32](repeating: 0, count: 8) // MMCR0, MMCR1, PMC1–4, SIA, SDA (stored)
    public var ibat = [UInt32](repeating: 0, count: 8) { didSet { flushTLB() } }
    public var dbat = [UInt32](repeating: 0, count: 8) { didSet { flushTLB() } }
    public var segments = [UInt32](repeating: 0, count: 16) { didSet { flushTLB() } }
    public var pvr: UInt32 = 0x0008_0202 // MPC750 (selected model; not a measured part)

    deinit {
        state.deallocate(); fpr.deallocate()
        iTag.deallocate(); iPhys.deallocate(); rTag.deallocate(); rPhys.deallocate()
        wTag.deallocate(); wPhys.deallocate()
    }

    /// External interrupt input (driven by the machine's interrupt controller).
    public var externalInterrupt = false
    public internal(set) var decrementerPending = false
    /// Instructions per time-base tick. Mach5Computer sets it from its own clock ratio.
    public var timeBaseDivider: UInt32 = 2
    private var tbPhase: UInt32 = 0
    /// Count of exceptions taken, by vector offset (diagnostics only).
    public internal(set) var exceptionCounts: [UInt32: Int] = [:]
    public internal(set) var illegalOpcodes: [UInt32: Int] = [:]
    /// Called as an exception is about to be delivered, with the pre-exception state still in
    /// place: vector offset, return PC, SRR1 status bits (diagnostics only).
    public var exceptionHook: ((UInt32, UInt32, UInt32) -> Void)?
    /// When set, illegal/unimplemented instructions stop instead of raising a program exception.
    public var stopOnIllegal = false
    /// A host call at one guest address: reaching `hostCallAddress` runs `hostCall` on the
    /// host and returns to the link register. Tests use it as a probe. The default address is
    /// 1, never word-aligned, so no pc the interpreter accepts can equal it. Compiled blocks
    /// stop before this address.
    public var hostCallAddress: UInt32 = 1
    public var hostCall: ((PowerPC750) -> Void)?
    var reservation: UInt32? = nil
    var reservationGeneration: UInt64 = 0

    // Software TLB: direct-mapped, tag = page | PR<<20 | valid<<21 | epoch<<22. Emptying it
    // moves the epoch on, so that no older tag matches; the tags themselves are only cleared
    // when the ten epoch bits come round again.
    var tlbEpoch: UInt32 = 0x20_0000
    static let tlbSize = 1024
    let iTag = RegisterFile<UInt32>(count: tlbSize), iPhys = RegisterFile<UInt32>(count: tlbSize)
    let rTag = RegisterFile<UInt32>(count: tlbSize), rPhys = RegisterFile<UInt32>(count: tlbSize)
    let wTag = RegisterFile<UInt32>(count: tlbSize), wPhys = RegisterFile<UInt32>(count: tlbSize)

    static let carry: UInt32 = 0x2000_0000
    static let overflow: UInt32 = 0x4000_0000
    static let summaryOverflow: UInt32 = 0x8000_0000


    /// Hard reset: registers return to their power-on values and execution restarts at the
    /// 0xFFF00100 vector. `retired` and the diagnostic counters keep counting.
    public func reset() {
        gpr.clear()
        fpr.clear()
        pc = 0xFFF0_0100
        cr = 0; xer = 0; lr = 0; ctr = 0; fpscr = 0
        msr = Self.msrIP
        timeBase = 0; decrementer = 0xFFFF_FFFF; tbPhase = 0
        elapsedCycles = 0; cyclePhase = 0
        dsisr = 0; dar = 0; sdr1 = 0; srr0 = 0; srr1 = 0
        sprg = [0, 0, 0, 0]; ear = 0
        hid0 = 0; hid1 = 0; iabr = 0; dabr = 0; l2cr = 0; ictc = 0 // PLL_CFG is strapping, not state
        thrm = [0, 0, 0]
        performance = [UInt32](repeating: 0, count: 8)
        ibat = [UInt32](repeating: 0, count: 8)
        dbat = [UInt32](repeating: 0, count: 8)
        segments = [UInt32](repeating: 0, count: 16)
        externalInterrupt = false; decrementerPending = false
        reservation = nil
        bus.clearReservation()
        flushTLB()
    }

    public init(bus: MemoryBus, usesCoreClock: Bool = false) {
        self.bus = bus
        self.usesCoreClock = usesCoreClock
        state = .allocate(capacity: Self.stateWords)
        state.initialize(repeating: 0, count: Self.stateWords)
        gpr = RegisterFile(storage: state, count: 32)
        state[Self.pcSlot] = 0xFFF0_0100
    }

    // MARK: - Compiled code (PowerPC750+JIT.swift)

    /// The block compiler, once `enableJIT()` has made one; nil runs everything interpreted.
    var jit: JITEngine?
    /// The same compiler for the instruction loop, which uses it without counting the
    /// reference (`jit` keeps it alive).
    var jitReference: Unmanaged<JITEngine>?
    /// While a compiled block runs: how many of its instructions' cycles have already been
    /// added to guest time (a device access brings time up to date first), and the host
    /// memory its code was compiled from (a store into it ends the block).
    var jitSynced = 0
    /// An emulator-level stop (an unmapped device, say) met by compiled code. `Machine.run`
    /// throws it where the interpreter would have.
    var jitFault: Error?
    var jitCodeLow: UnsafeMutablePointer<UInt8>? = nil, jitCodeHigh: UnsafeMutablePointer<UInt8>? = nil
    /// The write counter of the running block's RAM page (nil: the block is not in RAM), so
    /// an instruction handed to the interpreter that rewrote it ends the block.
    var jitCodeVersion: UnsafeMutablePointer<UInt32>? = nil
    /// Set when an instruction handed to the interpreter from compiled code raised an
    /// exception, which was then delivered: the block's run counts that attempt.
    var jitDelivered = false

    /// Host memory of the instruction at the pc, found as the interpreter's fetch would find
    /// it but without running anything: nil when the pc is not word-aligned, the code is
    /// not in plain memory, the fetch would fault (the interpreter takes that) or an
    /// interrupt is about to be taken instead (then nothing is fetched at all, so nothing
    /// is looked up here either: the page table's referenced bits stay as they would be).
    @inline(__always)
    func codeAtPC() -> UnsafeMutablePointer<UInt8>? {
        let pc = self.pc
        guard pc & 3 == 0 else { return nil }
        if pc & ~0xFFF != fetchPage || fetchBase == nil {
            if msr & Self.msrEE != 0 && (externalInterrupt || decrementerPending) { return nil }
            guard let physical = try? translate(pc, kind: .fetch),
                  let pointer = bus.memoryPointer(physical & ~0xFFF, 0x1000) else { return nil }
            fetchPage = pc & ~0xFFF
            fetchBase = pointer
        }
        return fetchBase.map { $0 + Int(pc & 0xFFF) }
    }

    /// `count` instructions were completed by compiled code: what `step` counts for each.
    @inline(__always) func countCompiled(_ count: Int, attempted: Int) {
        attemptedSteps += UInt64(attempted)
        retired &+= UInt64(count)
    }

    var fetchPage: UInt32 = 1 // never page-aligned: invalid
    var fetchBase: UnsafeMutablePointer<UInt8>? = nil

    func flushTLB() {
        fetchPage = 1; fetchBase = nil
        tlbEpoch &+= 0x40_0000
        if tlbEpoch >> 22 == 0 { iTag.clear(); rTag.clear(); wTag.clear() }
    }

    /// Executes one instruction or takes one pending interrupt.
    /// Guest-visible exceptions are delivered architecturally; only emulator
    /// limitations (unmapped hardware, unimplemented features) throw.
    @inline(__always) @discardableResult
    public func step() throws -> UInt32 {
        attemptedSteps += 1
        advanceTime()
        if msr & Self.msrEE != 0 {
            if externalInterrupt { deliver(0x500, srr1Bits: 0, returnPC: pc); return 0 }
            if decrementerPending { decrementerPending = false; deliver(0x900, srr1Bits: 0, returnPC: pc); return 0 }
        }
        guard msr & Self.msrLE == 0 else { throw stop(0, "Little-endian mode is not implemented") }
        if pc == hostCallAddress, let call = hostCall {
            // The call takes the place of one instruction and returns where a blr would.
            call(self)
            pc = lr
            retired &+= 1
            return 0
        }
        let start = pc
        do {
            let instruction = try fetch(pc)
            lastInstruction = instruction
            try execute(instruction)
            retired &+= 1
            return instruction
        } catch let interrupt as PPCInterrupt {
            try take(interrupt, at: start)
            return lastInstruction
        }
    }

    /// What follows when `lastInstruction`, at `start`, raised `interrupt`: the exception is
    /// delivered (or, if asked, an illegal instruction stops the emulator). Compiled code
    /// that hands an instruction to the interpreter does the same.
    func take(_ interrupt: PPCInterrupt, at start: UInt32) throws {
        switch interrupt {
        case .dsi(let address, let status): dar = address; dsisr = status; deliver(0x300, srr1Bits: 0, returnPC: start)
        case .isi(let bits): deliver(0x400, srr1Bits: bits, returnPC: start)
        case .alignment(let address, let status): dar = address; dsisr = status; deliver(0x600, srr1Bits: 0, returnPC: start)
        case .program(let bits):
            if bits & 0x80000 != 0 { illegalOpcodes[lastInstruction, default: 0] += 1 }
            if stopOnIllegal && bits & 0x80000 != 0 { pc = start; throw stop(lastInstruction, "Illegal instruction") }
            deliver(0x700, srr1Bits: bits, returnPC: start)
        case .fpUnavailable: deliver(0x800, srr1Bits: 0, returnPC: start)
        case .systemCall: retired &+= 1; deliver(0xC00, srr1Bits: 0, returnPC: start &+ 4)
        }
    }

    @inline(__always) private func advanceTime() {
        elapsedCycles += 1
        if usesCoreClock {
            cyclePhase += 1
            if cyclePhase == Self.cyclesPerTimeBaseTick {
                cyclePhase = 0
                advanceTimers(1)
            }
            return
        }
        tbPhase &+= 1
        guard tbPhase >= timeBaseDivider else { return }
        tbPhase = 0
        timeBase &+= 1
        let before = decrementer
        decrementer &-= 1
        if before & 0x8000_0000 == 0 && decrementer & 0x8000_0000 != 0 { decrementerPending = true }
    }

    /// Let `count` cycles of guest time pass without executing anything: the time base and
    /// the decrementer advance as they would have (MPCFPE32B 2.2.1 — they count time, not
    /// work). The live window uses this while the guest is only polling, so that running
    /// fewer instructions does not slow the guest's clock. `retired` is not touched: skipped
    /// time is elapsed time, not completed work.
    public func skipTime(_ count: Int) {
        guard count > 0 else { return }
        if usesCoreClock {
            let cycles = UInt64(count)
            elapsedCycles += cycles
            let total = cyclePhase + cycles
            cyclePhase = total % Self.cyclesPerTimeBaseTick
            advanceTimers(total / Self.cyclesPerTimeBaseTick)
            return
        }
        elapsedCycles += UInt64(count)
        let phase = UInt64(tbPhase) + UInt64(count), divider = UInt64(timeBaseDivider)
        // Compiled blocks call this after every few instructions: most calls owe no tick.
        if phase < divider { tbPhase = UInt32(phase); return }
        // Usually exactly one tick is owed; a 64-bit divide costs more than the rest.
        let ticks = phase < divider &<< 1 ? 1 : phase / divider
        tbPhase = UInt32(phase &- ticks &* divider)
        timeBase &+= ticks
        let before = decrementer, after = before &- UInt32(truncatingIfNeeded: ticks)
        if before & 0x8000_0000 == 0 && (ticks > UInt64(before) || after & 0x8000_0000 != 0) { decrementerPending = true }
        decrementer = after
    }

    private func advanceTimers(_ ticks: UInt64) {
        timeBase &+= ticks
        // First 0 -> FFFFFFFF crossing is D+1 ticks away, including negative starts.
        // Comparing full ticks detects crossings hidden by one or more complete wraps.
        if ticks > UInt64(decrementer) { decrementerPending = true }
        decrementer &-= UInt32(truncatingIfNeeded: ticks)
    }

    /// MPCFPE32B section 6.4: save state, enter supervisor real mode at the vector.
    func deliver(_ offset: UInt32, srr1Bits: UInt32, returnPC: UInt32) {
        exceptionHook?(offset, returnPC, srr1Bits)
        exceptionCounts[offset, default: 0] += 1
        srr0 = returnPC
        srr1 = (msr & 0x87C0_FF73) | srr1Bits
        let keep = msr & (Self.msrME | Self.msrIP)
        msr = keep | (msr & Self.msrILE != 0 ? Self.msrLE : 0)
        pc = (msr & Self.msrIP != 0 ? 0xFFF0_0000 : 0) | offset
        reservation = nil
        bus.clearReservation()
    }

    // MARK: - Decode and execute

    func execute(_ i: UInt32) throws {
        let op = i >> 26
        let d = Int((i >> 21) & 31), a = Int((i >> 16) & 31), b = Int((i >> 11) & 31)
        let uimm = i & 0xFFFF
        let simm = UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(uimm))))
        let base = a == 0 ? 0 : gpr[a]
        var next = pc &+ 4

        switch op {
        case 3: if trapCondition(UInt32(d), gpr[a], simm) { throw PPCInterrupt.program(0x20000) }
        case 7: gpr[d] = gpr[a] &* simm
        case 8: gpr[d] = add(~gpr[a], simm, carryIn: 1, setCarry: true)
        case 10: compare(gpr[a], uimm, field: d >> 2, signed: false)
        case 11: compare(gpr[a], simm, field: d >> 2, signed: true)
        case 12: gpr[d] = add(gpr[a], simm, setCarry: true)
        case 13: gpr[d] = add(gpr[a], simm, setCarry: true); record(gpr[d])
        case 14: gpr[d] = base &+ simm
        case 15: gpr[d] = base &+ (uimm << 16)
        case 16:
            let taken = branchCondition(bo: d, bi: a)
            if i & 1 != 0 { lr = next }
            if taken {
                let displacement = UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(uimm & 0xFFFC))))
                next = i & 2 == 0 ? pc &+ displacement : displacement
            }
        case 17:
            guard i & 2 != 0 else { throw PPCInterrupt.program(0x80000) }
            throw PPCInterrupt.systemCall
        case 18:
            let displacement = UInt32(bitPattern: Int32(bitPattern: (i & 0x03FF_FFFC) << 6) >> 6)
            if i & 1 != 0 { lr = next }
            next = i & 2 == 0 ? pc &+ displacement : displacement
        case 19: try group19(i, next: &next)
        case 20, 21, 23:
            let shift = op == 23 ? Int(gpr[b] & 31) : b
            let mask = Self.mask(begin: Int((i >> 6) & 31), end: Int((i >> 1) & 31))
            let rotated = Self.rotate(gpr[d], by: shift)
            gpr[a] = op == 20 ? (gpr[a] & ~mask) | (rotated & mask) : rotated & mask
            if i & 1 != 0 { record(gpr[a]) }
        case 24: gpr[a] = gpr[d] | uimm
        case 25: gpr[a] = gpr[d] | (uimm << 16)
        case 26: gpr[a] = gpr[d] ^ uimm
        case 27: gpr[a] = gpr[d] ^ (uimm << 16)
        case 28: gpr[a] = gpr[d] & uimm; record(gpr[a])
        case 29: gpr[a] = gpr[d] & (uimm << 16); record(gpr[a])
        case 31: try group31(i)
        case 32, 33: // lwz, lwzu
            let ea = base &+ simm
            if op == 33 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            gpr[d] = try load(ea, 4); if op == 33 { gpr[a] = ea }
        case 34, 35:
            let ea = base &+ simm
            if op == 35 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            gpr[d] = try load(ea, 1); if op == 35 { gpr[a] = ea }
        case 36, 37:
            let ea = base &+ simm
            if op == 37 && a == 0 { throw PPCInterrupt.program(0x80000) }
            try store(ea, 4, gpr[d]); if op == 37 { gpr[a] = ea }
        case 38, 39:
            let ea = base &+ simm
            if op == 39 && a == 0 { throw PPCInterrupt.program(0x80000) }
            try store(ea, 1, gpr[d]); if op == 39 { gpr[a] = ea }
        case 40, 41, 42, 43:
            let ea = base &+ simm
            if op & 1 != 0 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            let value = try load(ea, 2)
            gpr[d] = op >= 42 ? UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(value)))) : value
            if op & 1 != 0 { gpr[a] = ea }
        case 44, 45:
            let ea = base &+ simm
            if op == 45 && a == 0 { throw PPCInterrupt.program(0x80000) }
            try store(ea, 2, gpr[d]); if op == 45 { gpr[a] = ea }
        case 46, 47:
            let ea = base &+ simm
            if ea & 3 != 0 { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
            if op == 46 && a >= d && a != 0 { throw PPCInterrupt.program(0x80000) }
            for r in d..<32 {
                let address = ea &+ UInt32((r - d) * 4)
                if op == 46 { gpr[r] = try load(address, 4) } else { try store(address, 4, gpr[r]) }
            }
        case 48...55: try floatingLoadStore(i, op: op, d: d, a: a, ea: base &+ simm)
        case 59: try floatingSingle(i)
        case 63: try floatingDouble(i)
        default: throw PPCInterrupt.program(0x80000)
        }
        pc = next
    }

    private func group19(_ i: UInt32, next: inout UInt32) throws {
        let xo = (i >> 1) & 1023
        let d = Int((i >> 21) & 31), a = Int((i >> 16) & 31), b = Int((i >> 11) & 31)
        switch xo {
        case 0: setField(d >> 2, (cr >> (28 - (a >> 2) * 4)) & 15)
        case 16, 528:
            if xo == 528 && d & 4 == 0 { throw PPCInterrupt.program(0x80000) }
            let target = (xo == 16 ? lr : ctr) & ~3
            let taken = branchCondition(bo: d, bi: a)
            if i & 1 != 0 { lr = next }
            if taken { next = target }
        case 50:
            try supervisor()
            msr = (msr & ~0x87C0_FF73) | (srr1 & 0x87C0_FF73)
            next = srr0 & ~3
            reservation = nil
            bus.clearReservation()
        case 150: break
        case 33, 129, 193, 225, 257, 289, 417, 449:
            let left = crBit(a), right = crBit(b)
            let result: Bool
            switch xo {
            case 33: result = !(left || right)
            case 129: result = left && !right
            case 193: result = left != right
            case 225: result = !(left && right)
            case 257: result = left && right
            case 289: result = left == right
            case 417: result = left || !right
            default: result = left || right
            }
            let bit = UInt32(1) << (31 - d)
            cr = result ? cr | bit : cr & ~bit
        default: throw PPCInterrupt.program(0x80000)
        }
    }

    private func group31(_ i: UInt32) throws {
        let d = Int((i >> 21) & 31), a = Int((i >> 16) & 31), b = Int((i >> 11) & 31)
        let xo = Int((i >> 1) & 1023)
        let x = gpr[a], y = gpr[b], s = gpr[d]
        let ea = (a == 0 ? 0 : x) &+ y
        let rc = i & 1 != 0
        switch xo & 511 {
        case 8, 10, 40, 104, 136, 138, 200, 202, 232, 234, 235, 266, 459, 491:
            let oe = xo & 512 != 0
            let carryIn: UInt32 = xer & Self.carry == 0 ? 0 : 1
            let result: UInt32
            switch xo & 511 {
            case 8: result = add(~x, y, carryIn: 1, setCarry: true, setOverflow: oe)
            case 10: result = add(x, y, setCarry: true, setOverflow: oe)
            case 40: result = add(~x, y, carryIn: 1, setOverflow: oe)
            case 104: result = add(~x, 0, carryIn: 1, setOverflow: oe)
            case 136: result = add(~x, y, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 138: result = add(x, y, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 200: result = add(~x, 0, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 202: result = add(x, 0, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 232: result = add(~x, .max, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 234: result = add(x, .max, carryIn: carryIn, setCarry: true, setOverflow: oe)
            case 235:
                let product = Int64(Int32(bitPattern: x)) * Int64(Int32(bitPattern: y))
                result = UInt32(truncatingIfNeeded: product)
                if oe { setOverflow(product < Int64(Int32.min) || product > Int64(Int32.max)) }
            case 266: result = add(x, y, setOverflow: oe)
            case 459:
                // Division by zero leaves an undefined result; 0 is this model's choice.
                result = y == 0 ? 0 : x / y
                if oe { setOverflow(y == 0) }
            default:
                let invalid = y == 0 || (x == 0x8000_0000 && y == 0xFFFF_FFFF)
                result = invalid ? (Int32(bitPattern: x) < 0 && y == 0 ? 0xFFFF_FFFF : 0)
                                 : UInt32(bitPattern: Int32(bitPattern: x) / Int32(bitPattern: y))
                if oe { setOverflow(invalid) }
            }
            gpr[d] = result
            if rc { record(result) }
            return
        default: break
        }
        switch xo {
        case 0, 32: compare(x, y, field: d >> 2, signed: xo == 0)
        case 4: if trapCondition(UInt32(d), x, y) { throw PPCInterrupt.program(0x20000) }
        case 11, 75:
            if xo == 11 { gpr[d] = UInt32((UInt64(x) * UInt64(y)) >> 32) }
            else { gpr[d] = UInt32(truncatingIfNeeded: (Int64(Int32(bitPattern: x)) * Int64(Int32(bitPattern: y))) >> 32) }
            if rc { record(gpr[d]) }
        case 19: gpr[d] = cr
        case 20:
            if ea & 3 != 0 { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
            let physical = try translate(ea, kind: .read)
            gpr[d] = try bus.read(physical)
            reservation = physical
            reservationGeneration = bus.reserve(physical)
        case 150:
            if ea & 3 != 0 { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
            let physical = try translate(ea, kind: .write)
            let success = reservation == physical && reservationGeneration == bus.reservationGeneration
            if success { try bus.write(physical, value: s) }
            reservation = nil
            bus.clearReservation()
            setField(0, (success ? 2 : 0) | ((xer >> 31) & 1))
        case 23, 55: // lwzx, lwzux
            if xo == 55 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            gpr[d] = try load(ea, 4); if xo == 55 { gpr[a] = ea }
        case 87, 119:
            if xo == 119 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            gpr[d] = try load(ea, 1); if xo == 119 { gpr[a] = ea }
        case 279, 311, 343, 375:
            if xo & 32 != 0 && (a == 0 || a == d) { throw PPCInterrupt.program(0x80000) }
            let value = try load(ea, 2)
            gpr[d] = xo >= 343 ? UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(value)))) : value
            if xo & 32 != 0 { gpr[a] = ea }
        case 151, 183, 215, 247, 407, 439:
            if xo & 32 != 0 && a == 0 { throw PPCInterrupt.program(0x80000) }
            let width = xo == 151 || xo == 183 ? 4 : (xo == 215 || xo == 247 ? 1 : 2)
            try store(ea, width, s); if xo & 32 != 0 { gpr[a] = ea }
        case 24, 26, 28, 60, 124, 284, 316, 412, 444, 476, 536, 792, 824, 922, 954:
            var result: UInt32
            let shift = Int(y & 63)
            switch xo {
            case 24: result = shift >= 32 ? 0 : s << shift
            case 26: result = UInt32(s.leadingZeroBitCount)
            case 28: result = s & y
            case 60: result = s & ~y
            case 124: result = ~(s | y)
            case 284: result = ~(s ^ y)
            case 316: result = s ^ y
            case 412: result = s | ~y
            case 444: result = s | y
            case 476: result = ~(s & y)
            case 536: result = shift >= 32 ? 0 : s >> shift
            case 792, 824:
                let count = xo == 824 ? b : shift
                result = UInt32(bitPattern: Int32(bitPattern: s) >> min(count, 31))
                let lost = count >= 32 ? s != 0 : (count > 0 && s & ((UInt32(1) << count) - 1) != 0)
                setCarry(s & 0x8000_0000 != 0 && lost)
            case 922: result = UInt32(bitPattern: Int32(Int16(truncatingIfNeeded: s)))
            default: result = UInt32(bitPattern: Int32(Int8(truncatingIfNeeded: s)))
            }
            gpr[a] = result
            if rc { record(result) }
        case 83: try supervisor(); gpr[d] = msr
        case 144:
            let fields = (i >> 12) & 255
            for field in 0..<8 where fields & (UInt32(0x80) >> field) != 0 {
                setField(field, (s >> (28 - field * 4)) & 15)
            }
        case 146: try supervisor(); msr = s
        // Rewriting a segment register with the value it holds (every kernel entry/exit)
        // keeps the TLB.
        case 210: try supervisor(); if segments[a & 15] != s { segments[a & 15] = s }
        case 242: try supervisor(); if segments[Int(y >> 28)] != s { segments[Int(y >> 28)] = s }
        case 595: try supervisor(); gpr[d] = segments[a & 15]
        case 659: try supervisor(); gpr[d] = segments[Int(y >> 28)]
        case 339, 371:
            let number = Int((i >> 16) & 31) | Int((i >> 11) & 31) << 5
            gpr[d] = try readSPR(number, timeBaseForm: xo == 371)
        case 467:
            let number = Int((i >> 16) & 31) | Int((i >> 11) & 31) << 5
            try writeSPR(number, value: s)
        case 512:
            setField(d >> 2, xer >> 28)
            xer &= 0x0FFF_FFFF
        case 534, 790:
            let width = xo == 534 ? 4 : 2
            let value = try load(ea, width)
            gpr[d] = width == 4 ? value.byteSwapped : UInt32(UInt16(truncatingIfNeeded: value).byteSwapped)
        case 662, 918:
            let width = xo == 662 ? 4 : 2
            let value = width == 4 ? s.byteSwapped : UInt32(UInt16(truncatingIfNeeded: s).byteSwapped)
            try store(ea, width, value)
        case 533, 597: // lswx, lswi
            var count = xo == 597 ? (b == 0 ? 32 : b) : Int(xer & 0x7F)
            var address = xo == 597 ? (a == 0 ? 0 : x) : ea
            var register = d, lane = 0
            while count > 0 {
                if lane == 0 { gpr[register] = 0 }
                gpr[register] |= try load(address, 1) << UInt32(24 - lane * 8)
                lane += 1; address &+= 1; count -= 1
                if lane == 4 { lane = 0; register = (register + 1) & 31 }
            }
        case 661, 725: // stswx, stswi
            var count = xo == 725 ? (b == 0 ? 32 : b) : Int(xer & 0x7F)
            var address = xo == 725 ? (a == 0 ? 0 : x) : ea
            var register = d, lane = 0
            while count > 0 {
                try store(address, 1, gpr[register] >> UInt32(24 - lane * 8))
                lane += 1; address &+= 1; count -= 1
                if lane == 4 { lane = 0; register = (register + 1) & 31 }
            }
        case 598, 854, 566: break // sync, eieio, tlbsync: accesses are synchronous.
        case 54, 86, 246, 278, 982: // dcbst, dcbf, dcbtst, dcbt, icbi: no caches modeled
            if xo == 54 || xo == 86 || xo == 982 { _ = try? translate(ea, kind: .read) }
        case 470: try supervisor() // dcbi
        case 306, 370: try supervisor(); flushTLB() // tlbie, tlbia
        case 310, 438: // eciwx, ecowx
            guard ear & 0x8000_0000 != 0 else { throw PPCInterrupt.dsi(dar: ea, dsisr: 0x0010_0000) }
            throw stop(i, "External control (eciwx/ecowx) not implemented")
        case 535, 567, 599, 631, 663, 695, 727, 759, 983:
            try floatingIndexed(i, xo: xo, d: d, a: a, ea: ea)
        case 1014: // dcbz
            guard hid0 & 0x4000 != 0 else { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
            let line = ea & ~UInt32(31)
            let start = try translate(line, kind: .write)
            // dcbz allocates a zeroed cache line without a device write. With no
            // data cache modeled, materialize RAM zeros only; sending them to MMIO
            // injects an extra payload into a device register.
            if UInt64(start) + 32 <= UInt64(bus.ramSize) {
                bus.zeroLine(start)
            }
        default: throw PPCInterrupt.program(0x80000)
        }
    }

    // MARK: - Special-purpose registers (MPC750UM Table 2-1)

    private func readSPR(_ number: Int, timeBaseForm: Bool) throws -> UInt32 {
        if timeBaseForm {
            switch number {
            case 268: return UInt32(truncatingIfNeeded: timeBase)
            case 269: return UInt32(timeBase >> 32)
            default: throw PPCInterrupt.program(0x80000)
            }
        }
        switch number {
        case 1: return xer
        case 8: return lr
        case 9: return ctr
        case 936: return performance[0] // user-readable performance monitor copies
        case 940: return performance[1]
        case 937: return performance[2]
        case 938: return performance[3]
        case 941: return performance[4]
        case 942: return performance[5]
        case 939: return performance[6]
        case 943: return performance[7]
        default: break
        }
        try supervisor()
        switch number {
        case 18: return dsisr
        case 19: return dar
        case 22: return decrementer
        case 25: return sdr1
        case 26: return srr0
        case 27: return srr1
        case 272...275: return sprg[number - 272]
        case 282: return ear
        case 287: return pvr
        case 528...535: return ibat[number - 528]
        case 536...543: return dbat[number - 536]
        case 952: return performance[0]
        case 956: return performance[1]
        case 953: return performance[2]
        case 954: return performance[3]
        case 957: return performance[4]
        case 958: return performance[5]
        case 955: return performance[6]
        case 959: return performance[7]
        case 1008: return hid0
        case 1009: return hid1
        case 1010: return iabr
        case 1013: return dabr
        case 1017: return l2cr
        case 1019: return ictc
        case 1020...1022: return thrm[number - 1020]
        default: throw PPCInterrupt.program(0x80000)
        }
    }

    private func writeSPR(_ number: Int, value: UInt32) throws {
        switch number {
        case 1: xer = value & 0xE000_007F; return
        case 8: lr = value; return
        case 9: ctr = value; return
        default: break
        }
        try supervisor()
        switch number {
        case 18: dsisr = value
        case 19: dar = value
        case 22:
            if decrementer & 0x8000_0000 == 0 && value & 0x8000_0000 != 0 { decrementerPending = true }
            decrementer = value
        case 25: if sdr1 != value { sdr1 = value }
        case 26: srr0 = value
        case 27: srr1 = value
        case 272...275: sprg[number - 272] = value
        case 282: ear = value
        case 284: timeBase = (timeBase & 0xFFFF_FFFF_0000_0000) | UInt64(value)
        case 285: timeBase = (timeBase & 0xFFFF_FFFF) | UInt64(value) << 32
        case 528...535: if ibat[number - 528] != value { ibat[number - 528] = value }
        case 536...543: if dbat[number - 536] != value { dbat[number - 536] = value }
        case 952: performance[0] = value
        case 956: performance[1] = value
        case 953: performance[2] = value
        case 954: performance[3] = value
        case 957: performance[4] = value
        case 958: performance[5] = value
        case 955: performance[6] = value
        case 959: performance[7] = value
        case 1008: hid0 = value & ~0x0000_0C00 // ICFI/DCFI flash invalidates complete immediately.
        case 1009: hid1 = value
        case 1010: iabr = value
        case 1013: dabr = value
        case 1017: l2cr = value & ~0x0000_0001 // L2I completes at once: L2IP (bit 31) always reads 0.
        case 1019: ictc = value
        case 1020...1022: thrm[number - 1020] = value
        default: throw PPCInterrupt.program(0x80000)
        }
    }

    func supervisor() throws {
        if msr & Self.msrPR != 0 { throw PPCInterrupt.program(0x40000) }
    }

    // MARK: - Helpers

    func alignmentDSISR(_ i: UInt32) -> UInt32 {
        var value: UInt32
        if i >> 26 == 31 {
            value = ((i >> 1) & 3) << 15 | ((i >> 6) & 1) << 14 | ((i >> 7) & 0xF) << 10
        } else {
            value = ((i >> 26) & 1) << 14 | ((i >> 27) & 0xF) << 10
        }
        value |= ((i >> 21) & 31) << 5 | ((i >> 16) & 31)
        return value
    }

    @inline(__always) func branchCondition(bo: Int, bi: Int) -> Bool {
        if bo & 4 == 0 { ctr &-= 1 }
        let countOK = bo & 4 != 0 || ((ctr != 0) != (bo & 2 != 0))
        let conditionOK = bo & 16 != 0 || (crBit(bi) == (bo & 8 != 0))
        return countOK && conditionOK
    }

    func crBit(_ bit: Int) -> Bool { cr & (UInt32(1) << (31 - bit)) != 0 }
    func setField(_ field: Int, _ value: UInt32) {
        let shift = 28 - field * 4
        cr = (cr & ~(UInt32(15) << shift)) | ((value & 15) << shift)
    }
    func compare(_ left: UInt32, _ right: UInt32, field: Int, signed: Bool) {
        let less = signed ? Int32(bitPattern: left) < Int32(bitPattern: right) : left < right
        setField(field, (left == right ? 2 : (less ? 8 : 4)) | (xer >> 31))
    }
    func record(_ value: UInt32) { compare(value, 0, field: 0, signed: true) }
    func setCarry(_ value: Bool) { xer = value ? xer | Self.carry : xer & ~Self.carry }
    func setOverflow(_ value: Bool) {
        xer = value ? xer | Self.overflow | Self.summaryOverflow : xer & ~Self.overflow
    }
    func add(_ x: UInt32, _ y: UInt32, carryIn: UInt32 = 0,
             setCarry: Bool = false, setOverflow: Bool = false) -> UInt32 {
        let sum = UInt64(x) + UInt64(y) + UInt64(carryIn)
        let result = UInt32(truncatingIfNeeded: sum)
        if setCarry { self.setCarry(sum > UInt64(UInt32.max)) }
        if setOverflow {
            let signedSum = Int64(Int32(bitPattern: x)) + Int64(Int32(bitPattern: y)) + Int64(carryIn)
            self.setOverflow(signedSum < Int64(Int32.min) || signedSum > Int64(Int32.max))
        }
        return result
    }
    func trapCondition(_ options: UInt32, _ x: UInt32, _ y: UInt32) -> Bool {
        (options & 16 != 0 && Int32(bitPattern: x) < Int32(bitPattern: y)) ||
        (options & 8 != 0 && Int32(bitPattern: x) > Int32(bitPattern: y)) ||
        (options & 4 != 0 && x == y) || (options & 2 != 0 && x < y) || (options & 1 != 0 && x > y)
    }
    func stop(_ instruction: UInt32, _ reason: String) -> EmulationError {
        .unsupported(pc: pc, instruction: instruction, reason: reason)
    }
    static func rotate(_ value: UInt32, by shift: Int) -> UInt32 {
        shift == 0 ? value : (value << shift) | (value >> (32 - shift))
    }
    static func mask(begin: Int, end: Int) -> UInt32 {
        let left = UInt32.max >> begin, right = UInt32.max << (31 - end)
        return begin <= end ? left & right : left | right
    }
}
