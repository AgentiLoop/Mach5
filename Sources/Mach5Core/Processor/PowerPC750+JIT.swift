import Foundation
import Darwin

// A block compiler for the interpreter in PowerPC750.swift: straight-line runs of guest
// instructions are turned into AArch64 code that works directly on the register block
// (`PowerPC750.state`), so a guest `add` costs a few host instructions instead of a trip
// through fetch, decode and dispatch.
//
// The compiled code is held to exactly what the interpreter does, instruction for
// instruction, so that a boot retires the same instructions and draws the same picture
// either way (that comparison is the test of it):
//
// - A block is the instructions at consecutive addresses in one page (at most 32), up to
//   and including the first branch that is taken: a conditional branch that falls through
//   lets the block go on. It is found by the host address of its first instruction together
//   with the guest address it runs at (the ROM and shared pages are mapped at more than one,
//   and a block has its own address compiled in), and its words are compared with memory
//   every time before it runs, so code the guest rewrote is simply compiled again. A store
//   into the block that is running ends it at once.
// - A block runs only when the interpreter would have run it without interruption: no
//   interrupt deliverable now and the decrementer not about to cross zero with interrupts
//   on. When the machine's slice has room for only part of it, a second
//   version of the block is used that counts and stops after exactly that many.
// - Guest time is added once, after the block, for the instructions it completed. Anything
//   that could observe time from inside (a device access, mftb) first brings time up to the
//   instruction that is asking.
// - Loads and stores go through helpers that use the interpreter's own translation and bus
//   code. One that faults leaves the block with the pc at that instruction and nothing of
//   it done; the interpreter then runs it and takes the exception.
// - Every instruction can be part of a block. The commonest get their own code; other
//   register-only instructions are run by calling the interpreter's `execute` for that one
//   instruction; everything else (floating point, multiple and string moves, lwarx/stwcx.,
//   cache, segment, TLB and special registers, sc and rfi) is interpreted whole from inside
//   the block, exceptions included. Those that change the msr, address translation, the
//   decrementer or the pc end the block after them.

#if arch(arm64)

/// AArch64 machine code, a word at a time, with forward branches to labels.
struct ARM64Assembler {
    var code: [UInt32] = []
    private var labels: [Int] = []
    private var fixups: [(at: Int, label: Int, bits: Int)] = []

    // Condition codes.
    static let eq: UInt32 = 0, lo: UInt32 = 3, hi: UInt32 = 8, lt: UInt32 = 11, gt: UInt32 = 12

    private(set) var callsHelper = false
    private var forwardedStore: (register: UInt32, offset: Int)?

    mutating func label() -> Int { labels.append(-1); return labels.count - 1 }
    mutating func bind(_ label: Int) { forwardedStore = nil; labels[label] = code.count }
    mutating func emit(_ word: UInt32) { forwardedStore = nil; code.append(word) }

    mutating func movImm(_ rd: UInt32, _ value: UInt32) {
        emit(0x5280_0000 | (value & 0xFFFF) << 5 | rd)
        if value >> 16 != 0 { emit(0x72A0_0000 | (value >> 16) << 5 | rd) }
    }
    mutating func ldr(_ rt: UInt32, _ base: UInt32, _ offset: Int) {
        // Write-through reuse: memory stays current for every exit and helper.
        // Any intervening emitted instruction or branch target discards the value.
        if base == 19, rt != 31, let stored = forwardedStore, stored.offset == offset {
            movReg(rt, stored.register) // also clear the upper half, as ldr w does
            return
        }
        emit(0xB940_0000 | UInt32(offset / 4) << 10 | base << 5 | rt)
    }
    mutating func str(_ rt: UInt32, _ base: UInt32, _ offset: Int) {
        emit(0xB900_0000 | UInt32(offset / 4) << 10 | base << 5 | rt)
        if base == 19, rt != 19, rt != 31, offset >= 0, offset < 32 * 4, offset % 4 == 0 {
            forwardedStore = (rt, offset)
        }
    }
    mutating func ldrX(_ rt: UInt32, _ base: UInt32, _ offset: Int) { emit(0xF940_0000 | UInt32(offset / 8) << 10 | base << 5 | rt) }
    mutating func addReg(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32) { emit(0x0B00_0000 | rm << 16 | rn << 5 | rd) }
    mutating func cmpReg(_ rn: UInt32, _ rm: UInt32) { emit(0x6B00_0000 | rm << 16 | rn << 5 | 31) }
    mutating func addImm(_ rd: UInt32, _ rn: UInt32, _ imm: UInt32) { emit(0x1100_0000 | imm << 10 | rn << 5 | rd) }
    mutating func subImm(_ rd: UInt32, _ rn: UInt32, _ imm: UInt32) { emit(0x5100_0000 | imm << 10 | rn << 5 | rd) }
    mutating func cmpImm(_ rn: UInt32, _ imm: UInt32) { emit(0x7100_0000 | imm << 10 | rn << 5 | 31) }
    mutating func andReg(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32) { emit(0x0A00_0000 | rm << 16 | rn << 5 | rd) }
    mutating func bicReg(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32) { emit(0x0A20_0000 | rm << 16 | rn << 5 | rd) }
    mutating func orrReg(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32) { emit(0x2A00_0000 | rm << 16 | rn << 5 | rd) }
    mutating func eorReg(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32) { emit(0x4A00_0000 | rm << 16 | rn << 5 | rd) }
    mutating func orrLsl(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32, _ shift: UInt32) { emit(0x2A00_0000 | rm << 16 | shift << 10 | rn << 5 | rd) }
    mutating func orrLsr(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32, _ shift: UInt32) { emit(0x2A40_0000 | rm << 16 | shift << 10 | rn << 5 | rd) }
    mutating func movReg(_ rd: UInt32, _ rm: UInt32) { emit(0x2A00_03E0 | rm << 16 | rd) }
    mutating func movX(_ rd: UInt32, _ rm: UInt32) { emit(0xAA00_03E0 | rm << 16 | rd) }
    mutating func rorImm(_ rd: UInt32, _ rn: UInt32, _ amount: UInt32) { emit(0x1380_0000 | rn << 16 | amount << 10 | rn << 5 | rd) }
    mutating func lslImm(_ rd: UInt32, _ rn: UInt32, _ shift: UInt32) { emit(0x5300_0000 | ((32 - shift) & 31) << 16 | (31 - shift) << 10 | rn << 5 | rd) }
    mutating func lsrImm(_ rd: UInt32, _ rn: UInt32, _ shift: UInt32) { emit(0x5300_0000 | shift << 16 | 31 << 10 | rn << 5 | rd) }
    mutating func sxth(_ rd: UInt32, _ rn: UInt32) { emit(0x1300_3C00 | rn << 5 | rd) }
    mutating func csel(_ rd: UInt32, _ rn: UInt32, _ rm: UInt32, _ condition: UInt32) { emit(0x1A80_0000 | rm << 16 | condition << 12 | rn << 5 | rd) }
    mutating func blr(_ rn: UInt32) { callsHelper = true; emit(0xD63F_0000 | rn << 5) }

    mutating func b(_ label: Int) { fixups.append((code.count, label, 26)); emit(0x1400_0000) }
    mutating func bCond(_ condition: UInt32, _ label: Int) { fixups.append((code.count, label, 19)); emit(0x5400_0000 | condition) }
    mutating func cbz(_ rt: UInt32, _ label: Int) { fixups.append((code.count, label, 19)); emit(0x3400_0000 | rt) }
    mutating func cbnz(_ rt: UInt32, _ label: Int) { fixups.append((code.count, label, 19)); emit(0x3500_0000 | rt) }
    /// Tests bit `bit` (0...63) of register `rt`.
    mutating func tbz(_ rt: UInt32, _ bit: UInt32, _ label: Int) { fixups.append((code.count, label, 14)); emit(0x3600_0000 | (bit >> 5) << 31 | (bit & 31) << 19 | rt) }
    mutating func tbnz(_ rt: UInt32, _ bit: UInt32, _ label: Int) { fixups.append((code.count, label, 14)); emit(0x3700_0000 | (bit >> 5) << 31 | (bit & 31) << 19 | rt) }

    /// Fill in the branches once every label is bound.
    mutating func resolve() {
        for fixup in fixups {
            let distance = UInt32(truncatingIfNeeded: labels[fixup.label] - fixup.at)
            switch fixup.bits {
            case 26: code[fixup.at] |= distance & 0x03FF_FFFF
            case 19: code[fixup.at] |= (distance & 0x7FFFF) << 5
            default: code[fixup.at] |= (distance & 0x3FFF) << 5
            }
        }
    }
}

// Entry points compiled code calls (C calling convention). Each gets the processor back
// from the pointer the block was called with. The processor is alive for as long as its
// code runs, so it is used without counting the reference: a retain and a release around
// every load and store were a quarter of the time compiled code took.
@inline(__always)
private func processor<Result>(_ raw: UnsafeMutableRawPointer, _ body: (PowerPC750) -> Result) -> Result {
    Unmanaged<PowerPC750>.fromOpaque(raw)._withUnsafeGuaranteedRef(body)
}
private let jitLoadEntry: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32) -> UInt64 = { raw, ea, info in
    processor(raw) { cpu in
        switch info & 7 {
        case 4: return cpu.jitLoad(ea, info, width: 4)
        case 2: return cpu.jitLoad(ea, info, width: 2)
        default: return cpu.jitLoad(ea, info, width: 1)
        }
    }
}
private let jitStoreEntry: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32, UInt32) -> UInt32 = { raw, ea, value, info in
    processor(raw) { cpu in
        switch info & 7 {
        case 4: return cpu.jitStore(ea, value, info, width: 4)
        case 2: return cpu.jitStore(ea, value, info, width: 2)
        default: return cpu.jitStore(ea, value, info, width: 1)
        }
    }
}
private let jitExecuteEntry: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32) -> Void = { raw, instruction, pc in
    processor(raw) { cpu in
        cpu.pc = pc
        try? cpu.execute(instruction) // only instructions that cannot throw are compiled this way
    }
}
private let jitTimeBaseEntry: @convention(c) (UnsafeMutableRawPointer, UInt32) -> UInt32 = { raw, index in
    // Bit 16 of `index` asks for the upper half (mftbu).
    processor(raw) { cpu in
        cpu.jitSync(Int(index & 0xFFFF) + 1)
        return UInt32(truncatingIfNeeded: index & 0x1_0000 != 0 ? cpu.timeBase >> 32 : cpu.timeBase)
    }
}
private let jitInterpretEntry: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32, UInt32) -> UInt32 = { raw, instruction, pc, index in
    processor(raw) { $0.jitInterpret(instruction, at: pc, index: Int(index)) }
}

extension PowerPC750 {
    /// Turn the block compiler on. False (and nothing changes) when the host gives no
    /// memory that can be both written and executed.
    @discardableResult
    public func enableJIT() -> Bool {
        if jit != nil { return true }
        guard let engine = JITEngine() else { return false }
        engine.ramBase = UInt(bitPattern: bus.ramPointer)
        engine.ramSize = UInt(bus.ramSize)
        engine.pageVersions = bus.pageVersions
        let helpers = UnsafeMutableRawPointer(state + JITEngine.helperSlot)
        helpers.storeBytes(of: unsafeBitCast(jitLoadEntry, to: UInt.self), toByteOffset: 0, as: UInt.self)
        helpers.storeBytes(of: unsafeBitCast(jitStoreEntry, to: UInt.self), toByteOffset: 8, as: UInt.self)

        helpers.storeBytes(of: unsafeBitCast(jitInterpretEntry, to: UInt.self), toByteOffset: JITEngine.interpretHelper - JITEngine.loadHelper, as: UInt.self)
        helpers.storeBytes(of: unsafeBitCast(jitExecuteEntry, to: UInt.self), toByteOffset: 16, as: UInt.self)
        helpers.storeBytes(of: unsafeBitCast(jitTimeBaseEntry, to: UInt.self), toByteOffset: 24, as: UInt.self)
        jit = engine
        jitReference = Unmanaged.passUnretained(engine)
        return true
    }

    public func disableJIT() { jitReference = nil; jit = nil }

    /// Blocks compiled, blocks run and instructions completed by compiled code so far.
    /// JIT compile reasons (diagnostic text), empty when the JIT is off.
    public var jitCompileReport: String {
        guard let j = jit else { return "" }
        return "unwritten-page runs \(j.unwrittenRuns), empty \(j.missEmpty), collision \(j.missCollision), first word changed \(j.missChanged), rewritten \(j.missRewritten), counted \(j.countedCompiles), resets \(j.resets)"
    }
    public var jitCounts: (compiled: Int, runs: UInt64, instructions: UInt64) {
        jit.map { ($0.compiled, $0.runs, $0.instructions) } ?? (0, 0, 0)
    }

    /// Run the compiled block at the pc, if there is one that may run now, for at most
    /// `limit` instructions. The result is how many instructions it completed; 0 means
    /// nothing was done and the caller interprets one instruction instead — unless
    /// `jitFault` is set, which the caller throws.
    @inline(__always)
    func runCompiled(limit: Int) -> Int {
        guard let jitReference, let host = codeAtPC() else { return 0 }
        let pc = self.pc
        return jitReference._withUnsafeGuaranteedRef { $0.run(self, host: host, pc: pc, limit: limit) }
    }

    /// Guest time is brought up to the first `count` instructions of the running block.
    @inline(__always)
    func jitSync(_ count: Int) {
        if count > jitSynced { skipTime(count - jitSynced); jitSynced = count }
    }

    /// A load for compiled code: the value, or bit 32 set if the interpreter must run the
    /// instruction (it faults, or cannot be done here). `info` is the width and, above bit
    /// 8, the instruction's index in its block.
    @inline(__always) func jitLoad(_ ea: UInt32, _ info: UInt32, width: Int) -> UInt64 {
        let index = Int(info >> 8)
        do {
            if width == 1 || (ea & 0xFFF) <= UInt32(0x1000 - width) {
                let physical = try translate(ea, kind: .read)
                if Int(physical) + width <= bus.ramSize {
                    return UInt64(MemoryBus.load(bus.ramPointer + Int(physical), width))
                } else if physical >= MemoryBus.romBase && UInt64(physical) + UInt64(width) <= 0x1_0000_0000 {
                    return UInt64(MemoryBus.load(bus.romPointer + Int(physical - MemoryBus.romBase), width))
                }
            } else {
                // Across a page boundary: let either page fault before time is touched.
                for byte in 0..<width { _ = try translate(ea &+ UInt32(byte), kind: .read) }
            }
            jitSync(index + 1) // a device may read the time
            return UInt64(try load(ea, width))
        } catch {
            if !(error is PPCInterrupt) { jitFault = error }
            return 1 << 32
        }
    }

    /// A store for compiled code: 0 done, 1 the interpreter must run the instruction, 2 done
    /// and the block must end here (it wrote into its own code, or it was not worth
    /// deciding whether it had).
    @inline(__always) func jitStore(_ ea: UInt32, _ value: UInt32, _ info: UInt32, width: Int) -> UInt32 {
        let index = Int(info >> 8)
        do {
            if width == 1 || (ea & 0xFFF) <= UInt32(0x1000 - width) {
                let physical = try translate(ea, kind: .write)
                if Int(physical) + width <= bus.ramSize {
                    try bus.write(physical, width: width, value: width == 4 ? value : value & ((1 << UInt32(width * 8)) - 1))
                    let host = bus.ramPointer + Int(physical)
                    if let low = jitCodeLow, let high = jitCodeHigh, host + width > low, host < high { return 2 }
                    return 0
                }
                jitSync(index + 1) // a device may read the time
                try store(ea, width, value)
                return 0
            }
            for byte in 0..<width { _ = try translate(ea &+ UInt32(byte), kind: .write) }
            jitSync(index + 1)
            try store(ea, width, value)
            return 2
        } catch {
            if !(error is PPCInterrupt) { jitFault = error }
            return 1
        }
    }

    /// An instruction compiled code hands to the interpreter whole, with everything `step`
    /// would do around it: floating point, the string and multiple-word moves, the
    /// reservation pair, cache and supervisor instructions, and the invalid forms. Guest
    /// time is brought up to it first (it may reach a device or read the decrementer).
    /// 0: done, the block goes on. 1: it raised an exception, now delivered (the pc is the
    /// handler's), or met a stop (`jitFault`; the pc is its own): the block ends before it.
    /// 2: done, but it wrote into the running block's page, so the block ends after it.
    func jitInterpret(_ instruction: UInt32, at start: UInt32, index: Int) -> UInt32 {
        pc = start
        lastInstruction = instruction
        jitSync(index + 1)
        let version = jitCodeVersion?.pointee
        do {
            try execute(instruction)
        } catch let interrupt as PPCInterrupt {
            do { try take(interrupt, at: start); jitDelivered = true } catch { jitFault = error }
            return 1
        } catch {
            pc = start
            jitFault = error
            return 1
        }
        return jitCodeVersion?.pointee == version ? 0 : 2
    }
}

/// The compiled blocks of one processor and the memory they live in.
final class JITEngine {
    static let slotBits: UInt = 20, slots = 1 << 20, maxBlock = 32
    /// Offsets into `PowerPC750.state`, in bytes, as compiled code addresses them.
    static let pcOffset = PowerPC750.pcSlot * 4, crOffset = PowerPC750.crSlot * 4, xerOffset = PowerPC750.xerSlot * 4
    static let lrOffset = PowerPC750.lrSlot * 4, ctrOffset = PowerPC750.ctrSlot * 4
    /// Word index of the four helper addresses (load, store, execute, time base).
    static let helperSlot = 40
    static let loadHelper = helperSlot * 4, storeHelper = loadHelper + 8, executeHelper = loadHelper + 16, timeBaseHelper = loadHelper + 24
    /// The helper that interprets one instruction whole (`jitInterpret`), at word 52.
    static let interpretHelper = loadHelper + 48

    // One slot per block, found by the host address of its first instruction and the guest
    // address it runs at: those two, the first word it was compiled from, how many
    // instructions it covers (0: nothing here can be compiled), where its code is — the
    // words it was compiled from lie just before it — and where the version that counts
    // is, once one was needed.
    // They are kept together so that finding a block touches one place in memory.
    private struct Slot {
        var key: UInt = 0, code: UInt = 0, counted: UInt = 0
        var pc: UInt32 = 0, first: UInt32 = 0
        /// RAM blocks: their page's write counter when their words last matched memory.
        var version: UInt32 = 0
        var count: UInt8 = 0
    }
    private let table: UnsafeMutablePointer<Slot>
    private let buffer: UnsafeMutableRawPointer
    private let capacity = 256 << 20   // reserved; pages are only touched as code is installed
    private var used = 0
    private(set) var compiled = 0, resets = 0
    /// Guest RAM as the bus holds it and its per-page write counters (MemoryBus.pageVersions).
    var ramBase: UInt = 0, ramSize: UInt = 0
    var pageVersions: UnsafeMutablePointer<UInt32>?
    /// Block runs that skipped comparing their words because their page was not written.
    private(set) var unwrittenRuns: UInt64 = 0
    private(set) var runs: UInt64 = 0, instructions: UInt64 = 0
    /// Why blocks were compiled (diagnostic): empty slot, another block in the slot, first
    /// word changed, later words changed, and slice-limited (counted) variants.
    private(set) var missEmpty: UInt64 = 0, missCollision: UInt64 = 0, missChanged: UInt64 = 0
    private(set) var missRewritten: UInt64 = 0, countedCompiles: UInt64 = 0

    init?() {
        guard let memory = mmap(nil, capacity, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0),
              memory != MAP_FAILED else { return nil }
        buffer = memory
        // Zeroed by the system and not touched until used.
        guard let slots = calloc(Self.slots, MemoryLayout<Slot>.stride) else { munmap(memory, capacity); return nil }
        table = slots.bindMemory(to: Slot.self, capacity: Self.slots)
    }

    deinit {
        munmap(buffer, capacity)
        free(table)
    }

    @inline(__always) private static func word(_ host: UnsafeMutablePointer<UInt8>, _ index: Int) -> UInt32 {
        UInt32(bigEndian: UnsafeRawPointer(host + index * 4).loadUnaligned(as: UInt32.self))
    }

    func run(_ cpu: PowerPC750, host: UnsafeMutablePointer<UInt8>, pc: UInt32, limit: Int) -> Int {
        // Use the counted entry to stop before a host call, including in blocks cached
        // before the callback was installed or moved. The interpreter performs the call.
        var limit = limit
        if cpu.hostCall != nil {
            let distance = cpu.hostCallAddress &- pc
            if distance & 3 == 0 {
                guard distance != 0 else { return 0 }
                limit = min(limit, Int(distance / 4))
            }
        }
        // What `step` checks before every instruction, checked once for the block.
        let msr = cpu.msr
        if msr & PowerPC750.msrEE != 0 {
            if cpu.externalInterrupt || cpu.decrementerPending || cpu.decrementer < UInt32(Self.maxBlock) { return 0 }
        }
        if msr & PowerPC750.msrLE != 0 { return 0 }
        let key = UInt(bitPattern: host)
        let hash = (key >> 2) &* 0x9E37_79B9_7F4A_7C15 ^ UInt(pc >> 12) &* 0xC2B2_AE3D_27D4_EB4F
        // Two-way sets: the most recently used block of a set sits in its first slot.
        let found = table + (Int(hash >> (64 - Self.slotBits)) & ~1)
        // A RAM block whose page was not written since its words last matched is unchanged:
        // neither its first word nor the rest need reading again.
        let ramOffset = key &- ramBase
        let page = ramOffset < ramSize ? pageVersions.map { $0 + Int(ramOffset >> 12) } : nil
        let fresh = page != nil && found.pointee.key == key && found.pointee.pc == pc && found.pointee.version == page!.pointee
        let first = fresh ? found.pointee.first : Self.word(host, 0)
        if !fresh && (found.pointee.key != key || found.pointee.pc != pc || found.pointee.first != first) {
            let other = found + 1
            if other.pointee.key == key && other.pointee.pc == pc && other.pointee.first == first {
                swap(&found.pointee, &other.pointee)
            } else {
                if found.pointee.key == 0 { missEmpty &+= 1 }
                else if found.pointee.key != key || found.pointee.pc != pc { missCollision &+= 1 }
                else { missChanged &+= 1 }
                other.pointee = found.pointee
                compile(found, host: host, pc: pc)
            }
        }
        let count = Int(found.pointee.count)
        guard count > 0 else { return 0 }
        guard let stored = UnsafeRawPointer(bitPattern: found.pointee.code - UInt(count * 4)) else { return 0 }
        // The first word was checked above; one-word blocks need no second comparison.
        let unchanged: Bool
        if let page, page.pointee == found.pointee.version { unchanged = true; unwrittenRuns &+= 1 }
        else if count == 1 { unchanged = true }
        else if count == 2 {
            unchanged = stored.loadUnaligned(fromByteOffset: 4, as: UInt32.self)
                == UnsafeRawPointer(host).loadUnaligned(fromByteOffset: 4, as: UInt32.self)
        } else {
            // Inline 8-byte compares (blocks are at most 64 bytes): cheaper than a memcmp call
            // made for every block run. The first word was checked above.
            let guest = UnsafeRawPointer(host), bytes = count * 4
            var offset = 4, same = true
            while offset + 8 <= bytes {
                if stored.loadUnaligned(fromByteOffset: offset, as: UInt64.self)
                    != guest.loadUnaligned(fromByteOffset: offset, as: UInt64.self) { same = false; break }
                offset += 8
            }
            if same && offset < bytes {
                same = stored.loadUnaligned(fromByteOffset: offset, as: UInt32.self)
                    == guest.loadUnaligned(fromByteOffset: offset, as: UInt32.self)
            }
            unchanged = same
        }
        if !unchanged {
            missRewritten &+= 1
            found.pointee.key = 0
            return 0 // rewritten: compile again next time
        }
        if let page { found.pointee.version = page.pointee }
        var entry = found.pointee.code
        if count > limit {
            // The slice ends inside the block: the version that stops after `limit`.
            if found.pointee.counted == 0 {
                countedCompiles &+= 1
                let code = assemble(host: host, pc: pc, most: count, counting: true).code
                let installed = install(code, words: [])
                // Making room may have forgotten every block, this one among them.
                guard found.pointee.key == key else { return 0 }
                found.pointee.counted = installed
            }
            entry = found.pointee.counted
        }
        cpu.jitSynced = 0
        cpu.jitCodeLow = host
        cpu.jitCodeHigh = host + count * 4
        cpu.jitCodeVersion = page
        let block = unsafeBitCast(entry, to: (@convention(c) (UnsafeMutablePointer<UInt32>, UnsafeMutableRawPointer, UInt32) -> UInt32).self)
        let done = Int(block(cpu.state, Unmanaged.passUnretained(cpu).toOpaque(), UInt32(limit)))
        if done > cpu.jitSynced { cpu.skipTime(done - cpu.jitSynced) }
        // A stop was met in instruction `done`: the interpreter would have counted the
        // attempt and its cycle (which the device access already brought time up to). So
        // it would for an exception raised there, which the block has delivered already:
        // that attempt is part of what was done.
        let delivered = cpu.jitDelivered
        cpu.jitDelivered = false
        cpu.countCompiled(done, attempted: cpu.jitFault == nil && !delivered ? done : done + 1)
        runs &+= 1
        instructions &+= UInt64(done)
        return delivered ? done + 1 : done
    }

    // MARK: - Compiling

    private struct Stub {
        let label: Int
        let index: Int, pc: UInt32
        /// A store's stub: the register `ea` is written back to when the store was done
        /// and the block has to end after it (-1: no update), or nil for a load's stub.
        let update: Int?
        /// An interpreted instruction's stub: the helper has put the pc in place already.
        var interpreted = false
    }

    private func compile(_ slot: UnsafeMutablePointer<Slot>, host: UnsafeMutablePointer<UInt8>, pc: UInt32) {
        let most = min(Self.maxBlock, (0x1000 - Int(pc & 0xFFF)) / 4)
        let block = assemble(host: host, pc: pc, most: most, counting: false)
        let code = block.words.isEmpty ? 0 : install(block.code, words: block.words)
        // The words were just read, so the page counter as it stands vouches for them.
        let ramOffset = UInt(bitPattern: host) &- ramBase
        let version = ramOffset < ramSize ? pageVersions?[Int(ramOffset >> 12)] ?? 0 : 0
        slot.pointee = Slot(key: UInt(bitPattern: host), code: code, counted: 0, pc: pc, first: Self.word(host, 0),
                            version: version, count: UInt8(block.words.count))
        if code != 0 { compiled += 1 }
    }

    /// Code for the block at `host`, of `most` instructions at most, and the words it was
    /// made from (none: the first instruction is not one that is compiled). `counting`
    /// makes the version that takes a limit and stops after that many instructions.
    private func assemble(host: UnsafeMutablePointer<UInt8>, pc: UInt32, most: Int, counting: Bool) -> (code: [UInt32], words: [UInt32]) {
        var a = ARM64Assembler()
        var stubs: [Stub] = []
        var words: [UInt32] = []
        var limits: [(label: Int, index: Int, pc: UInt32)] = []
        let leave = a.label()
        // Emit the body first so only blocks that call helpers need a stack frame.
        var address = pc, ended = false
        while words.count < most && !ended {
            let instruction = Self.word(host, words.count)
            if counting && !words.isEmpty {
                limits.append((a.label(), words.count, address))
                a.cmpImm(22, UInt32(words.count))
                a.bCond(ARM64Assembler.eq, limits[limits.count - 1].label)
            }
            if !counting && (instruction >> 26 == 14 || instruction >> 26 == 15) {
                let destination = Int((instruction >> 21) & 31)
                let source = Int((instruction >> 16) & 31)
                var end = words.count, constant: UInt32 = 0
                while end < most {
                    let candidate = Self.word(host, end)
                    let op = candidate >> 26
                    guard (op == 14 || op == 15), Int((candidate >> 21) & 31) == destination else { break }
                    if end != words.count && (destination == 0 || Int((candidate >> 16) & 31) != destination) { break }
                    let immediate = candidate & 0xFFFF
                    constant &+= op == 15 ? immediate << 16 : UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(immediate))))
                    end += 1
                }
                if end > words.count + 1 {
                    // No flags, faults or intermediate exits: materialize only the final value.
                    if source == 0 { a.movImm(8, constant) }
                    else { a.ldr(8, 19, source * 4); add(&a, 8, constant) }
                    a.str(8, 19, destination * 4)
                    while words.count < end {
                        words.append(Self.word(host, words.count))
                        address &+= 4
                    }
                    continue
                }
            }
            guard let goesOn = emit(instruction, index: words.count, pc: address, &a, &stubs, leave) else { break }
            words.append(instruction)
            address &+= 4
            ended = !goesOn
        }
        guard !words.isEmpty else { return ([], []) }
        if !ended { leaveBlock(&a, count: words.count, pc: address, leave) }
        for limit in limits {
            a.bind(limit.label)
            leaveBlock(&a, count: limit.index, pc: limit.pc, leave)
        }
        for stub in stubs {
            a.bind(stub.label)
            if stub.interpreted {
                // The helper said 1 (ended before it) or 2 (done: end after it).
                a.cmpImm(0, 2)
                a.movImm(0, UInt32(stub.index))
                a.movImm(8, UInt32(stub.index + 1))
                a.csel(0, 8, 0, ARM64Assembler.eq)
                a.b(leave)
            } else if let update = stub.update {
                // The store helper said 1 (not done: interpret it) or 2 (done: end here).
                let done = a.label()
                a.cmpImm(0, 1)
                a.bCond(1, done) // ne
                leaveBlock(&a, count: stub.index, pc: stub.pc, leave)
                a.bind(done)
                if update >= 0 { a.str(21, 19, update * 4) }
                leaveBlock(&a, count: stub.index + 1, pc: stub.pc &+ 4, leave)
            } else {
                leaveBlock(&a, count: stub.index, pc: stub.pc, leave)
            }
        }
        a.bind(leave)
        var entry = ARM64Assembler()
        // x19 = register block, x20 = processor, x21 = effective address, w22 = limit.
        if a.callsHelper {
            entry.emit(0xA9BF_7BFD) // stp x29, x30, [sp, #-16]!
            entry.emit(0xA9BF_53F3) // stp x19, x20, [sp, #-16]!
            entry.emit(0xA9BF_5BF5) // stp x21, x22, [sp, #-16]!
            entry.movX(20, 1)
            a.emit(0xA8C1_5BF5) // ldp x21, x22, [sp], #16
            a.emit(0xA8C1_53F3) // ldp x19, x20, [sp], #16
            a.emit(0xA8C1_7BFD) // ldp x29, x30, [sp], #16
        } else {
            // Leaf bodies reserve x14/x15 to preserve the caller's registers without memory.
            entry.movX(14, 19)
            a.movX(19, 14)
            if counting { entry.movX(15, 22); a.movX(22, 15) }
        }
        entry.movX(19, 0)
        if counting { entry.movReg(22, 2) }
        a.emit(0xD65F_03C0) // ret
        a.resolve()
        return (entry.code + a.code, words)
    }

    /// Put `words` and then `code` into executable memory; the result is where the code is.
    private func install(_ code: [UInt32], words: [UInt32]) -> UInt {
        let bytes = (words.count + code.count) * 4
        if used + bytes > capacity {
            // Full: forget every block and start again.
            memset(table, 0, Self.slots * MemoryLayout<Slot>.stride)
            used = 0
            resets += 1
        }
        let target = buffer + used
        pthread_jit_write_protect_np(0)
        // Keep the validation copy in guest byte order for a bulk byte comparison.
        for (index, word) in words.enumerated() {
            target.storeBytes(of: word.bigEndian, toByteOffset: index * 4, as: UInt32.self)
        }
        code.withUnsafeBytes { bytes in
            guard let base = bytes.baseAddress else { return }
            (target + words.count * 4).copyMemory(from: base, byteCount: bytes.count)
        }
        pthread_jit_write_protect_np(1)
        sys_icache_invalidate(target, bytes)
        used += bytes
        return UInt(bitPattern: target) + UInt(words.count * 4)
    }

    /// Set the pc, report `count` instructions completed and return.
    private func leaveBlock(_ a: inout ARM64Assembler, count: Int, pc: UInt32, _ leave: Int) {
        a.movImm(8, pc)
        a.str(8, 19, Self.pcOffset)
        a.movImm(0, UInt32(count))
        a.b(leave)
    }

    /// Instructions with no effect beyond registers, cr and xer and no way to raise an
    /// exception: these may be run by calling the interpreter's `execute` from a block.
    private static func registerOnly(_ i: UInt32) -> Bool {
        let xo = (i >> 1) & 1023
        switch i >> 26 {
        case 7, 8, 10, 11, 12, 13, 14, 15, 20, 21, 23, 24, 25, 26, 27, 28, 29: return true
        case 19: return [0, 33, 129, 193, 225, 257, 289, 417, 449].contains(xo)
        case 31:
            switch xo & 511 {
            case 8, 10, 40, 104, 136, 138, 200, 202, 232, 234, 235, 266, 459, 491: return true
            default: break
            }
            switch xo {
            case 0, 32, 11, 75, 19, 144, 24, 26, 28, 60, 124, 284, 316, 412, 444, 476, 536, 792, 824, 922, 954, 512: return true
            case 339, 467: return [1, 8, 9].contains(((i >> 16) & 31) | ((i >> 11) & 31) << 5)
            default: return false
            }
        default: return false
        }
    }

    /// w`register` += a constant.
    private func add(_ a: inout ARM64Assembler, _ register: UInt32, _ constant: UInt32) {
        let signed = Int32(bitPattern: constant)
        if signed == 0 { return }
        if signed > 0 && signed < 4096 { a.addImm(register, register, constant) }
        else if signed < 0 && signed > -4096 { a.subImm(register, register, UInt32(-signed)) }
        else { a.movImm(9, constant); a.addReg(register, register, 9) }
    }

    /// The cr field for a comparison whose flags are set: less 8, greater 4, equal 2, with
    /// xer's summary overflow bit beside them.
    private func setField(_ a: inout ARM64Assembler, _ field: Int, signed: Bool) {
        let shift = UInt32(28 - field * 4)
        a.movImm(10, 2); a.movImm(11, 4); a.movImm(12, 8)
        a.csel(10, 11, 10, signed ? ARM64Assembler.gt : ARM64Assembler.hi)
        a.csel(10, 12, 10, signed ? ARM64Assembler.lt : ARM64Assembler.lo)
        a.ldr(11, 19, Self.xerOffset)
        a.orrLsr(10, 10, 11, 31)
        a.ldr(11, 19, Self.crOffset)
        a.emit(0x3300_0D4B | ((32 - shift) & 31) << 16) // bfm w11, w10, #(-shift mod 32), #3
        a.str(11, 19, Self.crOffset)
    }

    /// A load of `width` bytes at the address in w21 into register `d`.
    private func load(_ a: inout ARM64Assembler, _ stubs: inout [Stub], index: Int, pc: UInt32,
                      width: UInt32, signed: Bool, d: Int, update: Int?, reversed: Bool = false) {
        let stub = Stub(label: a.label(), index: index, pc: pc, update: nil)
        stubs.append(stub)
        a.movX(0, 20)
        a.movReg(1, 21)
        a.movImm(2, width | UInt32(index) << 8)
        a.ldrX(16, 19, Self.loadHelper)
        a.blr(16)
        a.tbnz(0, 32, stub.label)
        if signed { a.sxth(0, 0) }
        if reversed {
            a.emit(0x5AC0_0800) // rev w0, w0
            if width == 2 { a.lsrImm(0, 0, 16) }
        }
        a.str(0, 19, d * 4)
        if let update { a.str(21, 19, update * 4) }
    }

    /// A store of the low `width` bytes of register `s` at the address in w21.
    private func store(_ a: inout ARM64Assembler, _ stubs: inout [Stub], index: Int, pc: UInt32,
                       width: UInt32, s: Int, update: Int?, reversed: Bool = false) {
        let stub = Stub(label: a.label(), index: index, pc: pc, update: update ?? -1)
        stubs.append(stub)
        a.movX(0, 20)
        a.movReg(1, 21)
        a.ldr(2, 19, s * 4)
        if reversed {
            a.emit(0x5AC0_0842) // rev w2, w2
            if width == 2 { a.lsrImm(2, 2, 16) }
        }
        a.movImm(3, width | UInt32(index) << 8)
        a.ldrX(16, 19, Self.storeHelper)
        a.blr(16)
        a.cbnz(0, stub.label)
        if let update { a.str(21, 19, update * 4) }
    }

    /// The condition of a conditional branch, as `PowerPC750.branchCondition` decides it:
    /// falls through when the branch is taken, goes to `notTaken` otherwise.
    private func condition(_ a: inout ARM64Assembler, bo: Int, bi: Int, _ notTaken: Int) {
        if bo & 4 == 0 {
            a.ldr(8, 19, Self.ctrOffset)
            a.subImm(8, 8, 1)
            a.str(8, 19, Self.ctrOffset)
            if bo & 2 != 0 { a.cbnz(8, notTaken) } else { a.cbz(8, notTaken) }
        }
        if bo & 16 == 0 {
            a.ldr(9, 19, Self.crOffset)
            if bo & 8 != 0 { a.tbz(9, UInt32(31 - bi), notTaken) } else { a.tbnz(9, UInt32(31 - bi), notTaken) }
        }
    }

    /// Code for one instruction. True: the block goes on; false: this ended it (a branch);
    /// nil: it is not compiled, and the block ends before it.
    private func emit(_ i: UInt32, index: Int, pc: UInt32, _ a: inout ARM64Assembler,
                      _ stubs: inout [Stub], _ leave: Int) -> Bool? {
        let op = i >> 26
        let d = Int((i >> 21) & 31), ra = Int((i >> 16) & 31), rb = Int((i >> 11) & 31)
        let uimm = i & 0xFFFF
        let simm = UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(uimm))))
        let xo = (i >> 1) & 1023
        let next = pc &+ 4

        switch op {
        case 14, 15: // addi, addis
            let constant = op == 14 ? simm : uimm << 16
            if ra == 0 { a.movImm(8, constant) } else { a.ldr(8, 19, ra * 4); add(&a, 8, constant) }
            a.str(8, 19, d * 4)
            return true
        case 24, 25, 26, 27: // ori, oris, xori, xoris
            let constant = op & 1 == 0 ? uimm : uimm << 16
            a.ldr(8, 19, d * 4)
            if constant != 0 {
                a.movImm(9, constant)
                if op < 26 { a.orrReg(8, 8, 9) } else { a.eorReg(8, 8, 9) }
            }
            a.str(8, 19, ra * 4)
            return true
        case 7: // mulli
            a.ldr(8, 19, ra * 4)
            a.movImm(9, simm)
            a.emit(0x1B09_7D08) // mul w8, w8, w9
            a.str(8, 19, d * 4)
            return true
        case 8, 12, 13: // subfic, addic, addic.
            a.ldr(8, 19, ra * 4)
            a.movImm(9, simm)
            if op == 8 { a.emit(0x6B08_0128) } // subs w8, w9, w8
            else { a.emit(0x2B09_0108) } // adds w8, w8, w9
            a.ldr(10, 19, Self.xerOffset)
            a.movImm(11, PowerPC750.carry)
            a.bicReg(10, 10, 11)
            a.csel(11, 11, 31, 2) // cs
            a.orrReg(10, 10, 11)
            a.str(10, 19, Self.xerOffset)
            a.str(8, 19, d * 4)
            if op == 13 { a.cmpImm(8, 0); setField(&a, 0, signed: true) }
            return true
        case 28, 29: // andi., andis.
            a.ldr(8, 19, d * 4)
            a.movImm(9, op == 28 ? uimm : uimm << 16)
            a.andReg(8, 8, 9)
            a.str(8, 19, ra * 4)
            a.cmpImm(8, 0)
            setField(&a, 0, signed: true)
            return true
        case 20, 21, 23: // rlwimi, rlwinm, rlwnm, including Rc
            let shift = UInt32(rb)
            let begin = (i >> 6) & 31, end = (i >> 1) & 31
            let length = ((end &- begin) & 31) + 1
            a.ldr(8, 19, d * 4)
            if op == 23 {
                a.ldr(9, 19, rb * 4)
                a.emit(0x4B09_03E9) // neg w9, w9
                a.emit(0x1AC9_2D08) // ror w8, w8, w9
            } else if shift != 0 { a.rorImm(8, 8, 32 - shift) }
            if op == 20 {
                let mask = PowerPC750.mask(begin: Int(begin), end: Int(end))
                a.movImm(9, mask)
                a.andReg(8, 8, 9)
                a.ldr(10, 19, ra * 4)
                a.bicReg(10, 10, 9)
                a.orrReg(8, 8, 10)
            } else if length < 32 {
                // A rotated run of ones is directly encodable as a logical immediate.
                a.emit(0x1200_0108 | ((end + 1) & 31) << 16 | (length - 1) << 10) // and w8, w8, #mask
            }
            a.str(8, 19, ra * 4)
            if i & 1 != 0 {
                a.cmpImm(8, 0)
                setField(&a, 0, signed: true)
            }
            return true
        case 10, 11: // cmpli, cmpi
            a.ldr(8, 19, ra * 4)
            a.movImm(9, op == 10 ? uimm : simm)
            a.cmpReg(8, 9)
            setField(&a, d >> 2, signed: op == 11)
            return true
        case 32, 33, 34, 35, 40, 41, 42, 43: // lwz, lbz, lhz, lha and their update forms
            let update = op & 1 != 0
            if update && (ra == 0 || ra == d) { return nil }
            if ra == 0 { a.movImm(21, simm) } else { a.ldr(21, 19, ra * 4); add(&a, 21, simm) }
            load(&a, &stubs, index: index, pc: pc, width: op < 34 ? 4 : op < 36 ? 1 : 2, signed: op >= 42,
                 d: d, update: update ? ra : nil)
            return true
        case 36, 37, 38, 39, 44, 45: // stw, stb, sth and their update forms
            let update = op & 1 != 0
            if update && ra == 0 { return nil }
            if ra == 0 { a.movImm(21, simm) } else { a.ldr(21, 19, ra * 4); add(&a, 21, simm) }
            store(&a, &stubs, index: index, pc: pc, width: op < 38 ? 4 : op < 40 ? 1 : 2, s: d, update: update ? ra : nil)
            return true
        case 18: // b
            let displacement = UInt32(bitPattern: Int32(bitPattern: (i & 0x03FF_FFFC) << 6) >> 6)
            if i & 1 != 0 { a.movImm(8, next); a.str(8, 19, Self.lrOffset) }
            leaveBlock(&a, count: index + 1, pc: i & 2 == 0 ? pc &+ displacement : displacement, leave)
            return false
        case 16: // bc
            let notTaken = a.label()
            if i & 1 != 0 { a.movImm(8, next); a.str(8, 19, Self.lrOffset) }
            condition(&a, bo: d, bi: ra, notTaken)
            let displacement = UInt32(bitPattern: Int32(Int16(bitPattern: UInt16(uimm & 0xFFFC))))
            leaveBlock(&a, count: index + 1, pc: i & 2 == 0 ? pc &+ displacement : displacement, leave)
            // Not taken: the block goes on with the next instruction (a superblock), so a
            // run of short conditional skips costs one block lookup instead of several.
            a.bind(notTaken)
            return true
        case 19:
            switch xo {
            case 0: // mcrf
                a.ldr(8, 19, Self.crOffset)
                a.lsrImm(9, 8, UInt32(28 - (ra >> 2) * 4))
                let shift = UInt32(28 - (d >> 2) * 4)
                a.emit(0x3300_0D28 | ((32 - shift) & 31) << 16) // bfm w8, w9, #(-shift mod 32), #3
                a.str(8, 19, Self.crOffset)
                return true
            case 33, 129, 193, 225, 257, 289, 417, 449: // CR logical operations
                a.ldr(8, 19, Self.crOffset)
                a.lsrImm(9, 8, UInt32(31 - ra))
                a.lsrImm(10, 8, UInt32(31 - rb))
                switch xo {
                case 33, 449: a.orrReg(9, 9, 10)
                case 129: a.bicReg(9, 9, 10)
                case 193, 289: a.eorReg(9, 9, 10)
                case 225, 257: a.andReg(9, 9, 10)
                default:
                    a.movImm(11, .max)
                    a.eorReg(10, 10, 11)
                    a.orrReg(9, 9, 10)
                }
                if xo == 33 || xo == 225 || xo == 289 {
                    a.movImm(10, 1)
                    a.eorReg(9, 9, 10)
                }
                a.emit(0x3300_0128 | (UInt32(d + 1) & 31) << 16) // bfm w8, w9, #(-(31-d) mod 32), #0
                a.str(8, 19, Self.crOffset)
                return true
            case 16, 528: // bclr, bcctr
                if xo == 528 && d & 4 == 0 { return nil }
                let notTaken = a.label()
                a.ldr(13, 19, xo == 16 ? Self.lrOffset : Self.ctrOffset)
                a.lsrImm(13, 13, 2)
                a.lslImm(13, 13, 2)
                if i & 1 != 0 { a.movImm(8, next); a.str(8, 19, Self.lrOffset) }
                condition(&a, bo: d, bi: ra, notTaken)
                a.str(13, 19, Self.pcOffset)
                a.movImm(0, UInt32(index + 1))
                a.b(leave)
                a.bind(notTaken)
                return true
            case 150: return true // isync
            default: break
            }
        case 31:
            let spr = ((i >> 16) & 31) | ((i >> 11) & 31) << 5
            switch xo {
            case 467 where spr == 1 || spr == 8 || spr == 9: // mtxer, mtlr, mtctr
                a.ldr(8, 19, d * 4)
                if spr == 1 { a.movImm(9, 0xE000_007F); a.andReg(8, 8, 9) }
                a.str(8, 19, spr == 1 ? Self.xerOffset : spr == 8 ? Self.lrOffset : Self.ctrOffset)
                return true
            case 339 where spr == 1 || spr == 8 || spr == 9: // mfxer, mflr, mfctr
                a.ldr(8, 19, spr == 1 ? Self.xerOffset : spr == 8 ? Self.lrOffset : Self.ctrOffset)
                a.str(8, 19, d * 4)
                return true
            case 512: // mcrxr
                a.ldr(8, 19, Self.xerOffset)
                a.lsrImm(9, 8, 28)
                a.movImm(10, 0x0FFF_FFFF)
                a.andReg(8, 8, 10)
                a.str(8, 19, Self.xerOffset)
                let shift = UInt32(28 - (d >> 2) * 4)
                a.ldr(8, 19, Self.crOffset)
                a.movImm(10, ~(UInt32(15) << shift))
                a.andReg(8, 8, 10)
                a.orrLsl(8, 8, 9, shift)
                a.str(8, 19, Self.crOffset)
                return true
            case 371 where spr == 268 || spr == 269: // mftb, mftbu
                a.movX(0, 20)
                a.movImm(1, UInt32(index) | (spr == 269 ? 0x1_0000 : 0))
                a.ldrX(16, 19, Self.timeBaseHelper)
                a.blr(16)
                a.str(0, 19, d * 4)
                return true
            case 28, 60, 124, 284, 316, 412, 444, 476: // logical register operations
                a.ldr(8, 19, d * 4)
                a.ldr(9, 19, rb * 4)
                switch xo {
                case 28, 476: a.andReg(8, 8, 9)
                case 60: a.bicReg(8, 8, 9)
                case 124, 444: a.orrReg(8, 8, 9)
                case 284: a.emit(0x4A29_0108) // eon w8, w8, w9
                case 316: a.eorReg(8, 8, 9)
                default: a.emit(0x2A29_0108) // orn w8, w8, w9 (orc)
                }
                if xo == 124 || xo == 476 {
                    a.movImm(10, .max)
                    a.eorReg(8, 8, 10)
                }
                a.str(8, 19, ra * 4)
                if i & 1 != 0 {
                    a.cmpImm(8, 0)
                    setField(&a, 0, signed: true)
                }
                return true
            case 8, 10, 40, 104, 136, 138, 200, 202, 232, 234, 266,
                 520, 522, 552, 616, 648, 650, 712, 714, 744, 746, 778:
                // The subtract family is ~a + b + carry, just as in the interpreter.
                let kind = xo & 511
                let subtract = [8, 40, 104, 136, 200, 232].contains(kind)
                let carryIn = [136, 138, 200, 202, 232, 234].contains(kind)
                let carryOut = ![40, 104, 266].contains(kind)
                let overflow = xo & 512 != 0
                a.ldr(8, 19, ra * 4)
                if subtract && !carryIn {
                    // SUBS computes b - a directly, including carry/no-borrow and overflow.
                    if kind == 104 { a.emit(0x6B08_03E8) } // negs w8, w8
                    else { a.ldr(9, 19, rb * 4); a.emit(0x6B08_0128) } // subs w8, w9, w8
                } else {
                    if subtract { a.movImm(10, .max); a.eorReg(8, 8, 10) }
                    if kind == 200 || kind == 202 { a.movImm(9, 0) }
                    else if kind == 232 || kind == 234 { a.movImm(9, .max) }
                    else { a.ldr(9, 19, rb * 4) }
                    if carryIn {
                        a.ldr(10, 19, Self.xerOffset)
                        a.lsrImm(10, 10, 29)
                        a.movImm(11, 1)
                        a.andReg(10, 10, 11)
                        a.cmpImm(10, 1) // host carry = guest XER[CA]
                        a.emit(0x3A09_0108) // adcs w8, w8, w9
                    } else { a.emit(0x2B09_0108) } // adds w8, w8, w9
                }
                if carryOut || overflow {
                    a.ldr(12, 19, Self.xerOffset)
                    var cleared: UInt32 = 0
                    if carryOut {
                        cleared |= PowerPC750.carry
                        a.movImm(10, PowerPC750.carry)
                        a.csel(10, 10, 31, 2) // cs
                    }
                    if overflow {
                        cleared |= PowerPC750.overflow
                        a.movImm(11, PowerPC750.overflow | PowerPC750.summaryOverflow)
                        a.csel(11, 11, 31, 6) // vs; SO stays sticky
                    }
                    a.movImm(13, ~cleared)
                    a.andReg(12, 12, 13)
                    if carryOut { a.orrReg(12, 12, 10) }
                    if overflow { a.orrReg(12, 12, 11) }
                    a.str(12, 19, Self.xerOffset)
                }
                a.str(8, 19, d * 4)
                if i & 1 != 0 { a.cmpImm(8, 0); setField(&a, 0, signed: true) }
                return true
            case 235, 459, 491, 747, 971, 1003, 11, 75: // multiply/divide, including OE and Rc
                let kind = xo & 511
                a.ldr(8, 19, ra * 4)
                a.ldr(9, 19, rb * 4)
                switch kind {
                case 235:
                    a.emit(0x9B29_7D08) // smull x8, w8, w9
                    if xo & 512 != 0 {
                        a.emit(0x9340_7D0A) // sxtw x10, w8
                        a.emit(0xEB0A_011F) // cmp x8, x10; unequal means overflow
                    }
                case 459, 491:
                    let zero = a.label(), finished = a.label()
                    a.movImm(10, 0) // invalid division flag
                    a.cbz(9, zero)
                    if kind == 491 {
                        let divide = a.label()
                        a.movImm(11, 0x8000_0000)
                        a.cmpReg(8, 11)
                        a.bCond(1, divide)
                        a.movImm(11, .max)
                        a.cmpReg(9, 11)
                        a.bCond(1, divide)
                        a.movImm(8, 0) // this model's INT_MIN / -1 result
                        a.movImm(10, 1)
                        a.b(finished)
                        a.bind(divide)
                        a.emit(0x1AC9_0D08) // sdiv w8, w8, w9
                    } else { a.emit(0x1AC9_0908) } // udiv w8, w8, w9
                    a.b(finished)
                    a.bind(zero)
                    if kind == 491 { a.emit(0x131F_7D08) } // asr w8, w8, #31
                    else { a.movImm(8, 0) }
                    a.movImm(10, 1)
                    a.bind(finished)
                    a.cmpImm(10, 0)
                default:
                    a.emit(xo == 11 ? 0x9BA9_7D08 : 0x9B29_7D08) // umull/smull x8, w8, w9
                    a.emit(0xD360_FD08) // lsr x8, x8, #32
                }
                if xo & 512 != 0 {
                    a.ldr(12, 19, Self.xerOffset)
                    a.movImm(11, PowerPC750.overflow | PowerPC750.summaryOverflow)
                    a.csel(11, 11, 31, 1) // ne; SO stays sticky
                    a.movImm(10, ~PowerPC750.overflow)
                    a.andReg(12, 12, 10)
                    a.orrReg(12, 12, 11)
                    a.str(12, 19, Self.xerOffset)
                }
                a.str(8, 19, d * 4)
                if i & 1 != 0 { a.cmpImm(8, 0); setField(&a, 0, signed: true) }
                return true
            case 24, 26, 536, 792, 824, 922, 954:
                a.ldr(8, 19, d * 4)
                switch xo {
                case 26: a.emit(0x5AC0_1108) // clz w8, w8
                case 922: a.sxth(8, 8)
                case 954: a.emit(0x1300_1D08) // sxtb w8, w8
                default:
                    if xo == 824 { a.movImm(9, UInt32(rb)) }
                    else {
                        a.ldr(9, 19, rb * 4)
                        a.movImm(10, 63)
                        a.andReg(9, 9, 10)
                    }
                    if xo == 24 || xo == 536 {
                        a.emit(xo == 24 ? 0x1AC9_2108 : 0x1AC9_2508) // lsl/lsr w8, w8, w9
                        a.cmpImm(9, 32)
                        a.csel(8, 8, 31, ARM64Assembler.lo)
                    } else {
                        // Clamp arithmetic shifts to 31; CA records negative discarded bits.
                        a.movImm(10, 31)
                        a.cmpImm(9, 32)
                        a.csel(10, 9, 10, ARM64Assembler.lo)
                        a.emit(0x1ACA_290B) // asr w11, w8, w10
                        a.movImm(12, .max)
                        a.emit(0x1AC9_218A) // lsl w10, w12, w9
                        a.eorReg(10, 10, 12)
                        a.csel(10, 10, 12, ARM64Assembler.lo)
                        a.andReg(10, 8, 10)
                        a.cmpImm(10, 0)
                        a.lsrImm(8, 8, 31)
                        a.lslImm(8, 8, 29)
                        a.csel(8, 31, 8, ARM64Assembler.eq)
                        a.ldr(12, 19, Self.xerOffset)
                        a.movImm(10, ~PowerPC750.carry)
                        a.andReg(12, 12, 10)
                        a.orrReg(12, 12, 8)
                        a.str(12, 19, Self.xerOffset)
                        a.movReg(8, 11)
                    }
                }
                a.str(8, 19, ra * 4)
                if i & 1 != 0 { a.cmpImm(8, 0); setField(&a, 0, signed: true) }
                return true
            case 19: // mfcr
                a.ldr(8, 19, Self.crOffset)
                a.str(8, 19, d * 4)
                return true
            case 144: // mtcrf
                var mask: UInt32 = 0
                for field in 0..<8 where (i >> 12) & (UInt32(0x80) >> field) != 0 {
                    mask |= UInt32(15) << (28 - field * 4)
                }
                a.ldr(8, 19, d * 4)
                a.movImm(9, mask)
                a.andReg(8, 8, 9)
                a.ldr(10, 19, Self.crOffset)
                a.bicReg(10, 10, 9)
                a.orrReg(8, 8, 10)
                a.str(8, 19, Self.crOffset)
                return true
            case 0, 32: // cmp, cmpl
                a.ldr(8, 19, ra * 4)
                a.ldr(9, 19, rb * 4)
                a.cmpReg(8, 9)
                setField(&a, d >> 2, signed: xo == 0)
                return true
            case 598, 854, 246, 278: return true // sync, eieio, dcbtst, dcbt
            case 23, 55, 87, 119, 279, 311, 343, 375: // lwzx, lbzx, lhzx, lhax and their update forms
                let update = xo & 32 != 0
                if update && (ra == 0 || ra == d) { return nil }
                a.ldr(21, 19, rb * 4)
                if ra != 0 { a.ldr(8, 19, ra * 4); a.addReg(21, 21, 8) }
                load(&a, &stubs, index: index, pc: pc, width: xo < 64 ? 4 : xo < 128 ? 1 : 2, signed: xo >= 343,
                     d: d, update: update ? ra : nil)
                return true
            case 534, 790: // lwbrx, lhbrx
                a.ldr(21, 19, rb * 4)
                if ra != 0 { a.ldr(8, 19, ra * 4); a.addReg(21, 21, 8) }
                load(&a, &stubs, index: index, pc: pc, width: xo == 534 ? 4 : 2,
                     signed: false, d: d, update: nil, reversed: true)
                return true
            case 662, 918: // stwbrx, sthbrx
                a.ldr(21, 19, rb * 4)
                if ra != 0 { a.ldr(8, 19, ra * 4); a.addReg(21, 21, 8) }
                store(&a, &stubs, index: index, pc: pc, width: xo == 662 ? 4 : 2,
                      s: d, update: nil, reversed: true)
                return true
            case 151, 183, 215, 247, 407, 439: // stwx, stbx, sthx and their update forms
                let update = xo & 32 != 0
                if update && ra == 0 { return nil }
                a.ldr(21, 19, rb * 4)
                if ra != 0 { a.ldr(8, 19, ra * 4); a.addReg(21, 21, 8) }
                store(&a, &stubs, index: index, pc: pc, width: xo < 200 ? 4 : xo < 256 ? 1 : 2, s: d, update: update ? ra : nil)
                return true
            default: break
            }
        default: break
        }
        guard Self.registerOnly(i) else {
            // Everything else is interpreted from inside the block, one instruction at a time.
            var stub = Stub(label: a.label(), index: index, pc: pc, update: nil)
            stub.interpreted = true
            stubs.append(stub)
            a.movX(0, 20)
            a.movImm(1, i)
            a.movImm(2, pc)
            a.movImm(3, UInt32(index))
            a.ldrX(16, 19, Self.interpretHelper)
            a.blr(16)
            a.cbnz(0, stub.label)
            guard Self.changesFetching(i) else { return true }
            // Where the pc goes next, and whether interrupts may be taken, is decided anew:
            // the helper left the pc in place.
            a.movImm(0, UInt32(index + 1))
            a.b(leave)
            return false
        }
        a.movX(0, 20)
        a.movImm(1, i)
        a.movImm(2, pc)
        a.ldrX(16, 19, Self.executeHelper)
        a.blr(16)
        return true
    }

    /// Instructions after which a block may not go on: they change the msr, the address
    /// translation or the decrementer (any mtspr but the three compiled above), or the pc
    /// (sc, rfi).
    private static func changesFetching(_ i: UInt32) -> Bool {
        switch i >> 26 {
        case 17: return true
        case 19: return (i >> 1) & 1023 == 50
        case 31: return [146, 210, 242, 306, 370, 467].contains((i >> 1) & 1023)
        default: return false
        }
    }
}

#else

final class JITEngine {}

extension PowerPC750 {
    @discardableResult public func enableJIT() -> Bool { false }
    public func disableJIT() {}
    public var jitCounts: (compiled: Int, runs: UInt64, instructions: UInt64) { (0, 0, 0) }
    public var jitCompileReport: String { "" }
    @inline(__always) func runCompiled(limit: Int) -> Int { 0 }
}

#endif
