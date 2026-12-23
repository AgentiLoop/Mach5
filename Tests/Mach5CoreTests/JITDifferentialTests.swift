import XCTest
@testable import Mach5Core

/// Compiled blocks against the interpreter. The block compiler (PowerPC750+JIT.swift) is
/// only allowed to be faster: two machines are given the same program, one interprets it
/// and one compiles it, and after every stretch of instructions everything the guest could
/// observe must be the same in both — registers, the pc, guest time, the counters and
/// memory. The stretches have random lengths so that slices end in the middle of blocks.
final class JITDifferentialTests: XCTestCase {
    private struct Random {
        var state: UInt64
        mutating func next() -> UInt64 {
            state &+= 0x9E37_79B9_7F4A_7C15
            var z = state
            z = (z ^ (z >> 30)) &* 0xBF58_476D_1CE4_E5B9
            z = (z ^ (z >> 27)) &* 0x94D0_49BB_1331_11EB
            return z ^ (z >> 31)
        }
        mutating func below(_ n: Int) -> Int { Int(next() % UInt64(n)) }
        mutating func word() -> UInt32 { UInt32(truncatingIfNeeded: next()) }
        /// A register the program may write: not the two data pointers or the index.
        mutating func target() -> UInt32 { UInt32(4 + below(24)) }
        mutating func any() -> UInt32 { UInt32(below(28)) }
    }

    /// Near the end of a page, so that every program runs on into the next one.
    private static let programAt: UInt32 = 0x2E00
    private static let ramSize = 1 << 20

    private func d(_ op: UInt32, _ rd: UInt32, _ ra: UInt32, _ imm: Int) -> UInt32 {
        op << 26 | rd << 21 | ra << 16 | UInt32(truncatingIfNeeded: imm) & 0xFFFF
    }
    private func x(_ rd: UInt32, _ ra: UInt32, _ rb: UInt32, _ xo: UInt32, rc: UInt32 = 0) -> UInt32 {
        31 << 26 | rd << 21 | ra << 16 | rb << 11 | xo << 1 | rc
    }
    private func spr(_ xo: UInt32, _ register: UInt32, _ number: UInt32) -> UInt32 {
        31 << 26 | register << 21 | (number & 31) << 16 | (number >> 5) << 11 | xo << 1
    }

    /// A random program of about `length` instructions: every kind the compiler has its
    /// own code for, the register-only ones it hands to the interpreter one at a time, some
    /// it refuses, branches both ways, stores into the code that is running and writes to
    /// the decrementer. r1 and r2 point at data and r3 is a small index.
    private func program(_ random: inout Random, length: Int) -> [UInt32] {
        var code: [UInt32] = []
        func here() -> Int { Int(Self.programAt) + code.count * 4 }
        while code.count < length {
            let base = UInt32(1 + random.below(2)), t = random.target(), s = random.any()
            switch random.below(48) {
            case 0: code.append(d(14, t, random.below(3) == 0 ? 0 : random.any(), random.below(65536)))          // addi, li
            case 1: code.append(d(15, t, random.below(3) == 0 ? 0 : random.any(), random.below(65536)))          // addis, lis
            case 2: code.append(d(UInt32(24 + random.below(4)), s, t, random.below(65536)))                      // ori, oris, xori, xoris
            case 3: code.append(d(UInt32(28 + random.below(2)), s, t, random.below(65536)))                      // andi., andis.
            case 4, 5: // rlwinm, rlwimi, rlwnm, with and without Rc
                let op: UInt32 = [20, 21, 21, 23][random.below(4)]
                code.append(op << 26 | s << 21 | t << 16 | UInt32(random.below(32)) << 11
                            | UInt32(random.below(32)) << 6 | UInt32(random.below(32)) << 1 | UInt32(random.below(4) == 0 ? 1 : 0))
            case 6: code.append(d(UInt32(10 + random.below(2)), UInt32(random.below(8)) << 2, s, random.below(65536)))  // cmpli, cmpi
            case 7: code.append(x(UInt32(random.below(8)) << 2, s, random.any(), random.below(2) == 0 ? 0 : 32))         // cmp, cmpl
            case 8, 9, 10: // lwz, lbz, lhz, lha
                code.append(d([32, 34, 40, 42][random.below(4)], t, base, random.below(0x1000) - 0x800))
            case 11: // their update forms, the pointer moving a little
                code.append(d([33, 35, 41, 43][random.below(4)], t, base, random.below(128) - 64))
            case 12, 13, 14: code.append(d([36, 38, 44][random.below(3)], s, base, random.below(0x1000) - 0x800))  // stw, stb, sth
            case 15: code.append(d([37, 39, 45][random.below(3)], s, base, random.below(128) - 64))                 // stwu, stbu, sthu
            case 16, 17: code.append(x(t, base, 3, [23, 87, 279, 343, 534][random.below(5)]))                        // lwzx, lbzx, lhzx, lhax, lwbrx
            case 18: code.append(x(s, base, 3, [151, 215, 407][random.below(3)]))                                    // stwx, stbx, sthx
            case 19: code.append(x(t, base, 3, [55, 119, 311, 375][random.below(4)]))                                // lwzux and the others
            case 20: code.append(x(s, base, 3, [183, 247, 439][random.below(3)]))                                    // stwux and the others
            case 21, 22: // add, addc, adde, subf, subfc, subfe, mullw, divw, divwu, neg, addze, with OE and Rc
                let xo: UInt32 = [266, 10, 138, 40, 8, 136, 235, 491, 459, 104, 202][random.below(11)]
                code.append(x(t, s, random.any(), xo | (random.below(4) == 0 ? 512 : 0), rc: UInt32(random.below(3) == 0 ? 1 : 0)))
            case 23, 24: // and, or, xor, nand, nor, andc, slw, srw, sraw, srawi, extsh, extsb, cntlzw
                let xo: UInt32 = [28, 444, 316, 476, 124, 60, 24, 536, 792, 824, 922, 954, 26][random.below(13)]
                code.append(x(s, t, random.any(), xo, rc: UInt32(random.below(3) == 0 ? 1 : 0)))
            case 25: code.append(x(t, 0, 0, 19))                                                     // mfcr
            case 26: code.append(31 << 26 | s << 21 | UInt32(random.below(256)) << 12 | 144 << 1)   // mtcrf
            case 27: // cr logic
                code.append(19 << 26 | UInt32(random.below(32)) << 21 | UInt32(random.below(32)) << 16
                            | UInt32(random.below(32)) << 11 | [33, 129, 193, 225, 257, 289, 417, 449][random.below(8)] << 1)
            case 28: code.append(spr(339, t, [1, 8, 9][random.below(3)]))  // mfxer, mflr, mfctr
            case 29: code.append(spr(467, s, [1, 8, 9][random.below(3)]))  // mtxer, mtlr, mtctr
            case 30: code.append(spr(371, t, random.below(4) == 0 ? 269 : 268)) // mftb, mftbu
            case 31: code.append(31 << 26 | UInt32(random.below(8)) << 23 | 512 << 1) // mcrxr
            case 32, 33: // a conditional branch over the next instruction, counting or not
                code.append(16 << 26 | [12, 4, 20, 16, 18, 8, 0, 10][random.below(8)] << 21 | UInt32(random.below(32)) << 16 | 8)
            case 34: code.append(18 << 26 | 8 | UInt32(random.below(2)))   // b or bl over the next instruction
            case 35: // blr, conditional or not, over one instruction
                code += [18 << 26 | 4 | 1, spr(339, 28, 8), d(14, 28, 28, 20), spr(467, 28, 8),
                         19 << 26 | [20, 12, 4, 16][random.below(4)] << 21 | UInt32(random.below(32)) << 16 | 16 << 1 | UInt32(random.below(2))]
            case 36: // bctr the same way
                let landing = here() + 5 * 4
                code += [d(15, 28, 0, landing >> 16), d(24, 28, 28, landing & 0xFFFF), spr(467, 28, 9),
                         19 << 26 | [20, 12, 4][random.below(3)] << 21 | UInt32(random.below(32)) << 16 | 528 << 1, d(14, 29, 29, 1)]
            case 37: // a store into the block that is running: the second instruction after it
                let replacement = d(14, 29, 29, 7)
                code += [d(15, 30, 0, Int(replacement >> 16)), d(24, 30, 30, Int(replacement & 0xFFFF)),
                         d(36, 30, 0, here() + 4 * 4), d(14, 29, 29, 1), d(14, 29, 29, 1)]
            case 38: // a decrementer about to run out, with interrupts on
                code += [d(14, 31, 0, 1 + random.below(40)), spr(467, 31, 22)]
            case 39: code.append(19 << 26 | 150 << 1) // isync
            // Instructions interpreted whole from inside a block (the handlers below skip
            // the ones that fault, so that every kind of exception is met mid-block).
            case 40: // lfs, lfsu, lfd, lfdu, stfs, stfsu, stfd, stfdu
                let op = UInt32(48 + random.below(8))
                code.append(d(op, UInt32(random.below(32)), base, op & 1 != 0 ? random.below(128) - 64 : random.below(0x1000) - 0x800))
            case 41: // fadd, fsub, fmul, fdiv, fmadd, fcmpu, fctiwz, frsp, fmr, fneg, mffs, fadds, fmuls
                let (a, b, c) = (UInt32(random.below(32)), UInt32(random.below(32)), UInt32(random.below(32)))
                let rc = UInt32(random.below(4) == 0 ? 1 : 0)
                let forms: [UInt32] = [
                    63 << 26 | a << 21 | b << 16 | c << 11 | 21 << 1, 63 << 26 | a << 21 | b << 16 | c << 11 | 20 << 1,
                    63 << 26 | a << 21 | b << 16 | c << 6 | 25 << 1, 63 << 26 | a << 21 | b << 16 | c << 11 | 18 << 1,
                    63 << 26 | a << 21 | b << 16 | c << 11 | b << 6 | 29 << 1, 63 << 26 | UInt32(random.below(8)) << 23 | b << 16 | c << 11,
                    63 << 26 | a << 21 | c << 11 | 15 << 1, 63 << 26 | a << 21 | c << 11 | 12 << 1,
                    63 << 26 | a << 21 | c << 11 | 72 << 1, 63 << 26 | a << 21 | c << 11 | 40 << 1, 63 << 26 | a << 21 | 583 << 1,
                    59 << 26 | a << 21 | b << 16 | c << 11 | 21 << 1, 59 << 26 | a << 21 | b << 16 | c << 6 | 25 << 1]
                code.append(forms[random.below(forms.count)] | rc)
            case 42: // lmw, stmw, sometimes misaligned
                let offset = random.below(64) * 4 - 128 + (random.below(8) == 0 ? 2 : 0)
                code.append(d(random.below(2) == 0 ? 46 : 47, UInt32(20 + random.below(12)), base, offset))
            case 43: // lwarx then stwcx., or stwcx. alone
                if random.below(2) == 0 { code.append(x(t, base, 3, 20)) }
                code.append(x(s, base, 3, 150, rc: 1))
            case 44: // sc, an unconditional trap, an illegal word, lswi/stswi
                code.append([17 << 26 | 2, x(31, 0, 0, 4), 0, x(24, base, 5, 597), x(24, base, 7, 725)][random.below(5)])
            case 45: // mfmsr, then flip FP or EE and mtmsr
                code += [x(30, 0, 0, 83), d(26, 30, 30, random.below(2) == 0 ? 0x2000 : 0x8000), x(30, 0, 0, 146)]
            case 46: // dcbz, dcbf, dcbst, icbi, dcbt
                code.append(x(0, base, 3, [1014, 86, 54, 982, 278][random.below(5)]))
            default: // mfsprg/mtsprg, mfsr, mfdec
                code.append([spr(339, t, 272 + UInt32(random.below(4))), spr(467, s, 272 + UInt32(random.below(4))),
                             x(t, UInt32(random.below(16)), 0, 595), spr(339, t, 22)][random.below(4)])
            }
        }
        code += [UInt32](repeating: 0x6000_0000, count: 4) // nops for a last branch to land on
        code.append(0x4800_0000)                           // and then: b .
        return code
    }

    private func machine(_ code: [UInt32], seed: UInt64, translated: Bool, compiled: Bool) throws -> Mach5Computer {
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: Self.ramSize, videoMemorySize: 0)
        var random = Random(state: seed ^ 0x5EED)
        for index in 0..<32 { machine.cpu.gpr[index] = random.word() }
        machine.cpu.gpr[1] = 0x40000; machine.cpu.gpr[2] = 0x48001; machine.cpu.gpr[3] = UInt32(random.below(200))
        machine.cpu.cr = random.word(); machine.cpu.xer = random.word() & 0xE000_007F
        machine.cpu.lr = random.word(); machine.cpu.ctr = UInt32(random.below(6))
        for offset in stride(from: 0x38000, to: 0x50000, by: 4) { try machine.bus.write(UInt32(offset), value: random.word()) }
        for (index, word) in code.enumerated() { try machine.bus.write(Self.programAt + UInt32(index * 4), value: word) }
        try machine.bus.write(0x900, value: 19 << 26 | 50 << 1) // the decrementer's handler: rfi
        try machine.bus.write(0xC00, value: 19 << 26 | 50 << 1) // sc's: rfi (to the next instruction)
        // DSI, alignment and program exceptions: skip the instruction (srr0 += 4), using r30.
        for vector: UInt32 in [0x300, 0x600, 0x700] {
            for (k, word) in ([spr(339, 30, 26), d(14, 30, 30, 4), spr(467, 30, 26), 19 << 26 | 50 << 1] as [UInt32]).enumerated() {
                try machine.bus.write(vector + UInt32(k * 4), value: word)
            }
        }
        // Floating point unavailable: turn it on (srr1 |= FP) and run the instruction again.
        for (k, word) in ([spr(339, 30, 27), d(24, 30, 30, 0x2000), spr(467, 30, 27), 19 << 26 | 50 << 1] as [UInt32]).enumerated() {
            try machine.bus.write(0x800 + UInt32(k * 4), value: word)
        }
        for index in 0..<32 { machine.cpu.fpr[index] = UInt64(random.word()) << 32 | UInt64(random.word()) }
        if translated {
            // One block translation over the first 256 MiB for code and for data.
            machine.cpu.ibat = [0x0000_1FFE, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
            machine.cpu.dbat = [0x0000_1FFE, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
        }
        machine.cpu.msr = PowerPC750.msrEE | (translated ? PowerPC750.msrIR | PowerPC750.msrDR : 0)
        machine.cpu.pc = Self.programAt
        machine.compilesBlocks = compiled
        return machine
    }
    func testMemoryWidthsWithNonIdentityTranslationAndSlices() throws {
        for op: UInt32 in [32, 33, 34, 35, 40, 41, 42, 43, 36, 37, 38, 39, 44, 45] {
            let code = [d(14, 20, 20, 1), d(op, 4, 1, 0), d(14, 21, 21, 1), UInt32(0x4800_0000)]
            let interpreted = try machine(code, seed: 42, translated: false, compiled: false)
            let compiled = try machine(code, seed: 42, translated: false, compiled: true)
            guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
            for address: UInt32 in [0x40000, 0x40001, 0x40FFE, 0x40FFF] {
                for count in [1, 2, 4, 2, 4] {
                    for machine in [interpreted, compiled] {
                        machine.cpu.dbat = [0x1000_001E, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
                        machine.cpu.msr = PowerPC750.msrDR
                        machine.cpu.gpr[1] = 0x1000_0000 + address
                        machine.cpu.gpr[4] = 0xA1B2_C3D4
                        machine.cpu.pc = Self.programAt
                        try machine.bus.write(address, value: 0x89AB_CDEF)
                        machine.bus.forgetWrittenPages()
                    }
                    let before = compiled.cpu.jitCounts.instructions
                    try interpreted.run(count)
                    try compiled.run(count)
                    XCTAssertEqual(differences(interpreted, compiled), [], "opcode \(op), address \(hex(address)), slice \(count)")
                    XCTAssertEqual(compiled.bus.writeGeneration, interpreted.bus.writeGeneration)
                    XCTAssertEqual(compiled.bus.writtenPages, interpreted.bus.writtenPages)
                    XCTAssertEqual(compiled.cpu.jitCounts.instructions, before + UInt64(count))
                }
            }
        }
    }

    func testMemoryWidthsRespectTranslatedProtectionAndMissingPages() throws {
        for op: UInt32 in [32, 34, 40, 42, 36, 38, 44] {
            for protection: UInt32 in [0, 1, 2] {
                for address: UInt32 in [0x1000_1000, 0x1001_FFFF, 0x1002_0000] {
                    let code = [d(14, 20, 20, 1), d(op, 4, 1, 0), d(14, 21, 21, 1)]
                    let interpreted = try machine(code, seed: 42, translated: false, compiled: false)
                    let compiled = try machine(code, seed: 42, translated: false, compiled: true)
                    guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                    for machine in [interpreted, compiled] {
                        machine.cpu.dbat = [0x1000_0002, 0x0004_0000 | protection] + [UInt32](repeating: 0, count: 6)
                        machine.cpu.msr = PowerPC750.msrDR
                        machine.cpu.gpr[1] = address
                        machine.cpu.gpr[4] = 0xA1B2_C3D4
                        machine.bus.forgetWrittenPages()
                        try machine.run(2)
                    }
                    XCTAssertEqual(differences(interpreted, compiled), [], "opcode \(op), protection \(protection), address \(hex(address))")
                    XCTAssertEqual(compiled.bus.writeGeneration, interpreted.bus.writeGeneration)
                    XCTAssertEqual(compiled.bus.writtenPages, interpreted.bus.writtenPages)
                    XCTAssertEqual(compiled.cpu.exceptionCounts, interpreted.cpu.exceptionCounts)
                }
            }
        }
    }



    func testByteReversedMemoryCompilesAcrossAliasesAndSlices() throws {
        for translated in [false, true] {
            let interpreted = try machine([0], seed: 42, translated: translated, compiled: false)
            let compiled = try machine([0], seed: 42, translated: translated, compiled: true)
            guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
            for xo: UInt32 in [534, 790, 662, 918] {
                for (r, ra, rb): (UInt32, UInt32, UInt32) in [
                    (4, 1, 2), (0, 1, 2), (1, 1, 2), (2, 1, 2),
                    (4, 0, 2), (4, 1, 1), (1, 1, 1), (0, 0, 0)
                ] {
                    let code = [d(14, 20, 20, 1), x(r, ra, rb, xo), d(14, 21, 21, 1), UInt32(0x4800_0000)]
                    for machine in [interpreted, compiled] {
                        for (index, word) in code.enumerated() {
                            try machine.bus.write(Self.programAt + UInt32(index * 4), value: word)
                        }
                    }
                    // Rewriting a cached block deliberately interprets one instruction.
                    // Start fresh for each opcode/operand combination, then exercise caching.
                    compiled.cpu.disableJIT()
                    guard compiled.cpu.enableJIT() else { return XCTFail("could not re-enable JIT") }
                    for address: UInt32 in [0x40000, 0x40001, 0x40FFE, 0x40FFF] {
                        for value: UInt32 in [0, 0xFFFF_FFFF, 0xA1B2_C3D4, 0x8000_0001] {
                            for count in [1, 2, 4, 2, 4] { // Partial, full, and cached entries.
                                for machine in [interpreted, compiled] {
                                    for index in 0..<32 { machine.cpu.gpr[index] = UInt32(index) }
                                    machine.cpu.gpr[0] = 0xDEAD_BEEF
                                    machine.cpu.gpr[Int(r)] = value
                                    if ra == rb && ra != 0 {
                                        machine.cpu.gpr[Int(ra)] = address / 2
                                    } else {
                                        if ra != 0 { machine.cpu.gpr[Int(ra)] = 16 }
                                        machine.cpu.gpr[Int(rb)] = ra == 0 ? address : address - 16
                                    }
                                    let ea = (ra == 0 ? 0 : machine.cpu.gpr[Int(ra)]) &+ machine.cpu.gpr[Int(rb)]
                                    try machine.bus.write(ea, value: 0x89AB_CDEF)
                                    machine.cpu.pc = Self.programAt
                                }
                                let source = interpreted.cpu.gpr[Int(r)]
                                let ea = (ra == 0 ? 0 : interpreted.cpu.gpr[Int(ra)]) &+ interpreted.cpu.gpr[Int(rb)]
                                let before = compiled.cpu.jitCounts.instructions
                                try interpreted.run(count)
                                try compiled.run(count)
                                XCTAssertEqual(compiled.cpu.jitCounts.instructions, before + UInt64(count), "XO \(xo) fell back")
                                XCTAssertEqual(differences(interpreted, compiled), [],
                                               "XO \(xo), r/ra/rb \(r)/\(ra)/\(rb), address \(hex(ea)), slice \(count)")
                                if count >= 2 {
                                    if xo == 534 || xo == 790 {
                                        XCTAssertEqual(compiled.cpu.gpr[Int(r)], xo == 534 ? 0xEFCD_AB89 : 0xAB89)
                                    } else {
                                        let expected = xo == 662 ? source.byteSwapped
                                            : UInt32(UInt16(truncatingIfNeeded: source).byteSwapped) << 16 | 0xCDEF
                                        XCTAssertEqual(try compiled.bus.read(ea), expected)
                                        XCTAssertEqual(compiled.cpu.gpr[Int(r)], source)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    func testByteReversedMemoryFaultsMatchTheInterpreter() throws {
        for translated in [false, true] {
            for xo: UInt32 in [534, 790, 662, 918] {
                for address: UInt32 in [0x7000_0000, 0x1FFFF] {
                    let code = [d(14, 20, 20, 1), x(4, 0, 2, xo), d(14, 21, 21, 1), UInt32(0x4800_0000)]
                    let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
                    let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
                    guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                    var errors: [String] = []
                    for machine in [interpreted, compiled] {
                        machine.cpu.gpr[2] = address
                        machine.cpu.gpr[4] = 0xA1B2_C3D4
                        if translated {
                            // Only the first 128 KiB is mapped: 0x1FFFF straddles a missing page.
                            machine.cpu.dbat = [0x0000_0002, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
                        }
                        do { try machine.run(2); errors.append("") }
                        catch { errors.append("\(error)") }
                    }
                    XCTAssertEqual(errors[0], errors[1])
                    XCTAssertEqual(differences(interpreted, compiled), [], "XO \(xo), address \(hex(address)), translated \(translated)")
                    XCTAssertEqual(compiled.cpu.exceptionCounts, interpreted.cpu.exceptionCounts)
                    if translated {
                        XCTAssertEqual(compiled.cpu.srr0, Self.programAt + 4)
                        XCTAssertEqual(compiled.cpu.pc, 0x300)
                    } else if address == 0x7000_0000 {
                        XCTAssertFalse(errors[0].isEmpty)
                        XCTAssertEqual(compiled.cpu.pc, Self.programAt + 4)
                    }
                }
            }
        }
    }

    func testByteReversedStoresInvalidateTheRunningBlock() throws {
        for translated in [false, true] {
            for xo: UInt32 in [662, 918] {
                for target in [1, 7, 15] {
                    let original = d(14, 5, 5, 1), replacement = d(14, 5, 5, 7)
                    let code = [x(4, 0, 2, xo)] + [UInt32](repeating: original, count: 15) + [0x4800_0000]
                    let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
                    let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
                    guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                    // Prime full and counted entries with a store outside the code, then patch
                    // a later instruction while each cached entry is running.
                    for count in [16, 1, 16, 8] {
                        for machine in [interpreted, compiled] {
                            try machine.bus.write(Self.programAt + UInt32(target * 4), value: original)
                            machine.cpu.pc = Self.programAt
                            machine.cpu.gpr[5] = 0
                            machine.cpu.gpr[2] = count == 16 && machine.cpu.retired == 0 || count == 1
                                ? 0x40000 : Self.programAt + UInt32(target * 4) + (xo == 918 ? 2 : 0)
                            machine.cpu.gpr[4] = xo == 662 ? replacement.byteSwapped : 0xDEAD_0700
                            try machine.run(count)
                        }
                        XCTAssertEqual(differences(interpreted, compiled), [], "XO \(xo), target \(target), slice \(count)")
                    }
                    XCTAssertEqual(try compiled.bus.read(Self.programAt + UInt32(target * 4)), replacement)
                    XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, 0)
                }
            }
        }
    }

    func testHostCallsBoundCachedBlocksAtEveryInstruction() throws {
        let code = [UInt32](repeating: d(14, 5, 5, 1), count: 16) + [0x4800_0000]
        for translated in [false, true] {
            let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
            let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
            guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
            // Cache both fused and counted entries before installing any callback.
            for count in [16, 1] {
                for machine in [interpreted, compiled] {
                    machine.cpu.pc = Self.programAt
                    try machine.run(count)
                }
            }
            for offset in 0...16 {
                for budget in [1, 7, 16, 17, 33, 65] {
                    var calls = [0, 0]
                    var observations = [[UInt64](), [UInt64]()]
                    let before = compiled.cpu.jitCounts.instructions
                    for (index, machine) in [interpreted, compiled].enumerated() {
                        machine.cpu.pc = Self.programAt
                        machine.cpu.lr = Self.programAt + 64
                        machine.cpu.hostCallAddress = Self.programAt + UInt32(offset * 4)
                        machine.cpu.hostCall = { cpu in
                            calls[index] += 1
                            observations[index] += [UInt64(cpu.pc), UInt64(cpu.gpr[5]), cpu.elapsedCycles,
                                                    cpu.timeBase, cpu.attemptedSteps, cpu.retired]
                            cpu.gpr[6] &+= 7
                        }
                        try machine.run(budget)
                        machine.cpu.hostCall = nil
                    }
                    XCTAssertEqual(calls[0], max(0, offset == 16 ? budget - offset : (budget > offset ? 1 : 0)))
                    XCTAssertEqual(calls[0], calls[1])
                    XCTAssertEqual(observations[0], observations[1])
                    XCTAssertEqual(differences(interpreted, compiled), [],
                                   "offset \(offset), budget \(budget), translated \(translated)")
                    if offset > 0 { XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, before) }
                }
            }
            // An unaligned callback cannot split aligned guest instructions.
            for machine in [interpreted, compiled] {
                machine.cpu.pc = Self.programAt
                machine.cpu.hostCallAddress = Self.programAt + 1
                machine.cpu.hostCall = { _ in XCTFail("unaligned callback reached") }
                try machine.run(17)
                machine.cpu.hostCall = nil
                machine.cpu.pc = Self.programAt
                try machine.run(17)
            }
            XCTAssertEqual(differences(interpreted, compiled), [])
        }
    }

    func testHostCallbackCanMoveAndRemoveItselfWithinOneRun() throws {
        let code = [UInt32](repeating: d(14, 5, 5, 1), count: 16) + [0x4800_0000]
        let interpreted = try machine(code, seed: 42, translated: true, compiled: false)
        let compiled = try machine(code, seed: 42, translated: true, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        var calls = [0, 0]
        for (index, machine) in [interpreted, compiled].enumerated() {
            machine.cpu.hostCallAddress = Self.programAt + 8
            machine.cpu.hostCall = { cpu in
                calls[index] += 1
                if calls[index] == 1 {
                    cpu.hostCallAddress = Self.programAt + 28
                    cpu.lr = Self.programAt + 12
                } else {
                    cpu.hostCall = nil
                    cpu.lr = Self.programAt + 32
                }
            }
            try machine.run(65)
        }
        XCTAssertEqual(calls, [2, 2])
        XCTAssertEqual(differences(interpreted, compiled), [])
        XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, 0)
    }

    func testHostCallbackAtUnmappedAddressDoesNotFetchCode() throws {
        let code = [d(14, 5, 5, 1), 0x4800_0000]
        let interpreted = try machine(code, seed: 42, translated: true, compiled: false)
        let compiled = try machine(code, seed: 42, translated: true, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        var calls = [0, 0]
        for (index, machine) in [interpreted, compiled].enumerated() {
            machine.cpu.pc = 0x7000_0000
            machine.cpu.hostCallAddress = machine.cpu.pc
            machine.cpu.lr = Self.programAt
            machine.cpu.hostCall = { cpu in calls[index] += 1; cpu.gpr[6] &+= 1 }
            try machine.run(8)
        }
        XCTAssertEqual(calls, [1, 1])
        XCTAssertEqual(differences(interpreted, compiled), [])
        XCTAssertEqual(compiled.cpu.exceptionCounts, interpreted.cpu.exceptionCounts)
        XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, 0)
    }

    /// Everything of the two machines that must agree, as the names of what does not.
    private func differences(_ a: Mach5Computer, _ b: Mach5Computer) -> [String] {
        var found: [String] = []
        let p = a.cpu, q = b.cpu
        func check<T: Equatable>(_ name: String, _ left: T, _ right: T) {
            if left != right { found.append("\(name) \(left) != \(right)") }
        }
        for index in 0..<32 { check("r\(index)", p.gpr[index], q.gpr[index]) }
        check("pc", p.pc, q.pc); check("cr", p.cr, q.cr); check("xer", p.xer, q.xer)
        check("lr", p.lr, q.lr); check("ctr", p.ctr, q.ctr); check("msr", p.msr, q.msr)
        for index in 0..<32 { check("f\(index)", p.fpr[index], q.fpr[index]) }
        check("fpscr", p.fpscr, q.fpscr); check("sprg", p.sprg, q.sprg); check("dar", p.dar, q.dar)
        check("exceptions", p.exceptionCounts, q.exceptionCounts)
        check("srr0", p.srr0, q.srr0); check("srr1", p.srr1, q.srr1)
        check("retired", p.retired, q.retired); check("attempted", p.attemptedSteps, q.attemptedSteps)
        check("cycles", p.elapsedCycles, q.elapsedCycles); check("time base", p.timeBase, q.timeBase)
        check("decrementer", p.decrementer, q.decrementer); check("decrementer pending", p.decrementerPending, q.decrementerPending)
        if memcmp(a.bus.ramPointer, b.bus.ramPointer, Self.ramSize) != 0 { found.append("memory") }
        return found
    }

    private func compare(seeds: Range<UInt64>, translated: Bool) throws {
        var compiledInstructions: UInt64 = 0, retired: UInt64 = 0
        for seed in seeds {
            var random = Random(state: seed)
            let code = program(&random, length: 300)
            let interpreted = try machine(code, seed: seed, translated: translated, compiled: false)
            let compiled = try machine(code, seed: seed, translated: translated, compiled: true)
            guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
            var remaining = code.count * 3, stretch = 0
            while remaining > 0 {
                let count = min(remaining, 1 + random.below(150))
                var stopped: [String] = []
                for machine in [interpreted, compiled] {
                    do { try machine.run(count) } catch { stopped.append("\(error)") }
                }
                if stopped.count == 1 || (stopped.count == 2 && stopped[0] != stopped[1]) {
                    return XCTFail("seed \(seed), stretch \(stretch): one stopped and the other did not, or differently: \(stopped)")
                }
                let found = differences(interpreted, compiled)
                if !found.isEmpty {
                    return XCTFail("seed \(seed), translated \(translated), stretch \(stretch) of \(count) instructions ending at pc \(hex(interpreted.cpu.pc)): " + found.prefix(8).joined(separator: "; "))
                }
                if !stopped.isEmpty { break }
                remaining -= count
                stretch += 1
            }
            compiledInstructions += compiled.cpu.jitCounts.instructions
            retired += compiled.cpu.retired
        }
        XCTAssertGreaterThan(compiledInstructions, retired / 2, "the compiler ran less than half of the instructions: nothing was tested")
    }

    func testNativeIntegerEdgesNeverCallTheInterpreterHelper() throws {
        #if arch(arm64)
        var instructions: [UInt32] = []
        let arithmetic: [UInt32] = [8, 10, 40, 104, 136, 138, 200, 202, 232, 234, 266, 235, 459, 491]
        for destination: UInt32 in [0, 4, 5, 6] { // distinct, r0, aliases left, aliases right
            for rc: UInt32 in [0, 1] {
                for xo in arithmetic {
                    instructions += [x(destination, 5, 6, xo, rc: rc), x(destination, 5, 6, xo | 512, rc: rc)]
                }
                for xo: UInt32 in [11, 75] { instructions.append(x(destination, 5, 6, xo, rc: rc)) }
                for xo: UInt32 in [28, 60, 124, 284, 316, 412, 444, 476] {
                    instructions.append(x(5, destination, 6, xo, rc: rc))
                    instructions.append(x(5, destination, 5, xo, rc: rc))
                }
                for xo: UInt32 in [24, 26, 536, 792, 922, 954] { instructions.append(x(5, destination, 6, xo, rc: rc)) }
                for shift: UInt32 in [0, 1, 15, 31] { instructions.append(x(5, destination, shift, 824, rc: rc)) }
                for op: UInt32 in [20, 21, 23] {
                    for mask: (UInt32, UInt32) in [(0, 31), (31, 0), (5, 20)] {
                        instructions.append(op << 26 | 5 << 21 | destination << 16 | 6 << 11 | mask.0 << 6 | mask.1 << 1 | rc)
                    }
                }
            }
            for immediate in [0, 1, 0x7FFF, 0x8000, 0xFFFF] {
                instructions += [d(7, destination, 5, immediate), d(28, 5, destination, immediate), d(29, 5, destination, immediate)]
                for op: UInt32 in [8, 12, 13] {
                    instructions += [d(op, destination, 5, immediate), d(op, destination, 0, immediate)]
                }
            }
            instructions += [x(destination, 0, 0, 19), spr(339, destination, 1), spr(467, destination, 1)]
        }
        for field: UInt32 in 0..<8 {
            instructions.append(x(field << 2, 0, 0, 512))
            instructions += [x(field << 2, 5, 6, 0), x(field << 2, 5, 6, 32)]
            for immediate in [0, 1, 0x7FFF, 0x8000, 0xFFFF] {
                instructions += [d(10, field << 2, 5, immediate), d(11, field << 2, 5, immediate)]
            }
        }
        for mask: UInt32 in [0, 1, 0x55, 0x80, 0xAA, 0xFF] {
            instructions.append(31 << 26 | 5 << 21 | mask << 12 | 144 << 1)
        }
        let interpreted = try machine([0], seed: 1, translated: false, compiled: false)
        let compiled = try machine([0], seed: 1, translated: false, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        // Keep fallback semantically correct, but count it independently of jitCounts:
        // that counter includes instructions executed by helpers inside a compiled block.
        let fallback: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32) -> Void = { raw, instruction, pc in
            let cpu = Unmanaged<PowerPC750>.fromOpaque(raw).takeUnretainedValue()
            cpu.state[48] &+= 1
            cpu.pc = pc
            try? cpu.execute(instruction)
        }
        UnsafeMutableRawPointer(compiled.cpu.state + JITEngine.helperSlot)
            .storeBytes(of: unsafeBitCast(fallback, to: UInt.self), toByteOffset: 16, as: UInt.self)
        let edges: [UInt32] = [0, 1, 31, 32, 63, 64, 0x7FFF, 0x8000, 46340, 46341,
                               0x7FFF_FFFF, 0x8000_0000, 0xFFFF_8000, 0xFFFF_FFFF]
        for instruction in instructions {
            for left in edges {
                for right in edges {
                    for flags: UInt32 in stride(from: 0, through: 7, by: 1).map({ $0 << 29 | 0x7F }) {
                        for machine in [interpreted, compiled] {
                            try machine.bus.write(Self.programAt, value: instruction)
                            for r in 0..<32 { machine.cpu.gpr[r] = UInt32(r) }
                            machine.cpu.gpr[5] = left; machine.cpu.gpr[6] = right
                            machine.cpu.cr = 0xA596_3C78; machine.cpu.xer = flags
                            machine.cpu.pc = Self.programAt
                        }
                        let before = compiled.cpu.jitCounts.instructions
                        try interpreted.run(1)
                        try compiled.run(1)
                        XCTAssertEqual(compiled.cpu.jitCounts.instructions, before + 1, "not compiled: \(hex(instruction))")
                        XCTAssertEqual(compiled.cpu.state[48], 0, "interpreter helper: \(hex(instruction))")
                        let p = interpreted.cpu, q = compiled.cpu
                        let same = (0..<32).allSatisfy { p.gpr[$0] == q.gpr[$0] }
                            && p.cr == q.cr && p.xer == q.xer && p.pc == q.pc
                            && p.elapsedCycles == q.elapsedCycles && p.timeBase == q.timeBase
                            && p.retired == q.retired && p.attemptedSteps == q.attemptedSteps
                        if !same {
                            return XCTFail("opcode \(hex(instruction)), left \(hex(left)), right \(hex(right)), XER \(hex(flags)): "
                                + differences(interpreted, compiled).joined(separator: "; "))
                        }
                    }
                }
            }
        }
        #else
        throw XCTSkip("no ARM64 compiler on this host")
        #endif
    }
    func testNativeCRMovesAndLogicAcrossEveryOperand() throws {
        #if arch(arm64)
        let interpreted = try machine([0, 0, 0x4800_0000], seed: 1, translated: false, compiled: false)
        let compiled = try machine([0, 0, 0x4800_0000], seed: 1, translated: false, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        let fallback: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32) -> Void = { raw, instruction, pc in
            let cpu = Unmanaged<PowerPC750>.fromOpaque(raw).takeUnretainedValue()
            cpu.state[48] &+= 1
            cpu.pc = pc
            try? cpu.execute(instruction)
        }
        UnsafeMutableRawPointer(compiled.cpu.state + JITEngine.helperSlot)
            .storeBytes(of: unsafeBitCast(fallback, to: UInt.self), toByteOffset: 16, as: UInt.self)
        // A branch after the two instructions keeps the blocks short: tens of thousands of
        // them are compiled, and a full code buffer would interpret one instead.
        func check(_ instruction: UInt32, values: [UInt32]) throws -> Bool {
            for machine in [interpreted, compiled] {
                try machine.bus.write(Self.programAt, value: instruction)
                try machine.bus.write(Self.programAt + 4, value: instruction)
            }
            for value in values {
                for count in [1, 2] { // counted slice and full block, including dependent aliases
                    for machine in [interpreted, compiled] {
                        machine.cpu.pc = Self.programAt
                        machine.cpu.cr = value
                        machine.cpu.xer = 0xE000_007F
                    }
                    let before = compiled.cpu.jitCounts.instructions
                    try interpreted.run(count)
                    try compiled.run(count)
                    let p = interpreted.cpu, q = compiled.cpu
                    let same = p.cr == q.cr && p.xer == q.xer && p.pc == q.pc
                        && p.retired == q.retired && p.attemptedSteps == q.attemptedSteps
                        && p.elapsedCycles == q.elapsedCycles && p.timeBase == q.timeBase
                        && (0..<32).allSatisfy { p.gpr[$0] == q.gpr[$0] }
                        && q.jitCounts.instructions == before + UInt64(count) && q.state[48] == 0
                    if !same {
                        XCTFail("CR opcode \(hex(instruction)), initial \(hex(value)), slice \(count): "
                            + differences(interpreted, compiled).joined(separator: "; "))
                        return false
                    }
                }
            }
            return true
        }
        for destination: UInt32 in 0..<8 {
            for source: UInt32 in 0..<8 {
                let instruction = UInt32(19 << 26) | destination << 23 | source << 18
                for field: UInt32 in 0..<16 {
                    let shift = 28 - source * 4, mask = UInt32(15) << shift
                    let values = [UInt32(0xA596_3C78), ~UInt32(0xA596_3C78)].map { ($0 & ~mask) | field << shift }
                    if try !check(instruction, values: values) { return }
                }
            }
        }
        for xo: UInt32 in [33, 129, 193, 225, 257, 289, 417, 449] {
            for destination: UInt32 in 0..<32 {
                for left: UInt32 in 0..<32 {
                    for right: UInt32 in 0..<32 {
                        let instruction = UInt32(19 << 26) | destination << 21 | left << 16 | right << 11 | xo << 1
                        let leftMask = UInt32(1) << (31 - left), rightMask = UInt32(1) << (31 - right)
                        let values: [UInt32] = (0..<4).map { bits in
                            var value: UInt32 = bits & 1 == 0 ? 0xA596_3C78 : ~0xA596_3C78
                            value = (value & ~leftMask) | (bits & 1 == 0 ? 0 : leftMask)
                            return (value & ~rightMask) | (bits & 2 == 0 ? 0 : rightMask)
                        }
                        if try !check(instruction, values: values) { return }
                    }
                }
            }
        }
        XCTAssertTrue(differences(interpreted, compiled).isEmpty)
        #else
        throw XCTSkip("no ARM64 compiler on this host")
        #endif
    }



    func testNativeRotateMasksAcrossEveryMaskAndShift() throws {
        #if arch(arm64)
        let interpreted = try machine([0, 0, 0], seed: 1, translated: false, compiled: false)
        let compiled = try machine([0, 0, 0], seed: 1, translated: false, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        let fallback: @convention(c) (UnsafeMutableRawPointer, UInt32, UInt32) -> Void = { raw, instruction, pc in
            let cpu = Unmanaged<PowerPC750>.fromOpaque(raw).takeUnretainedValue()
            cpu.state[48] &+= 1
            cpu.pc = pc
            try? cpu.execute(instruction)
        }
        let values: [UInt32] = [0, 0xFFFF_FFFF, 0x8000_0000, 0x1234_5678]
        for op: UInt32 in [20, 21, 23] {
            for begin: UInt32 in 0..<32 {
                // Bound generated code so cache exhaustion cannot force an interpreter step.
                compiled.cpu.disableJIT()
                guard compiled.cpu.enableJIT() else { return XCTFail("could not re-enable JIT") }
                UnsafeMutableRawPointer(compiled.cpu.state + JITEngine.helperSlot)
                    .storeBytes(of: unsafeBitCast(fallback, to: UInt.self), toByteOffset: 16, as: UInt.self)
                for end: UInt32 in 0..<32 {
                    for shift: UInt32 in 0..<32 {
                        // Distinct, r0, destination/source, destination/shift, source/shift, all aliased.
                        for (source, destination, shiftRegister): (UInt32, UInt32, UInt32) in [
                            (5, 4, 6), (5, 0, 6), (5, 5, 6), (5, 6, 6), (5, 4, 5), (5, 5, 5)
                        ] {
                            for rc: UInt32 in [0, 1] {
                                let rb = op == 23 ? shiftRegister : shift
                                let instruction = op << 26 | source << 21 | destination << 16
                                    | rb << 11 | begin << 6 | end << 1 | rc
                                for machine in [interpreted, compiled] {
                                    try machine.bus.write(Self.programAt, value: instruction)
                                    try machine.bus.write(Self.programAt + 4, value: instruction)
                                }
                                for (index, value) in values.enumerated() {
                                    for count in [1, 2] { // Partial budget and full block; second operation sees aliases.
                                        for machine in [interpreted, compiled] {
                                            for r in 0..<32 { machine.cpu.gpr[r] = UInt32(r) }
                                            machine.cpu.gpr[Int(destination)] = 0xA5A5_5A5A
                                            machine.cpu.gpr[Int(source)] = value
                                            if op == 23 {
                                                machine.cpu.gpr[Int(shiftRegister)] = (value & ~31) | shift
                                            }
                                            machine.cpu.cr = 0xA596_3C78
                                            machine.cpu.xer = index & 1 == 0 ? 0x6000_007F : 0xE000_007F
                                            machine.cpu.pc = Self.programAt
                                        }
                                        let before = compiled.cpu.jitCounts.instructions
                                        try interpreted.run(count)
                                        try compiled.run(count)
                                        let p = interpreted.cpu, q = compiled.cpu
                                        let same = (0..<32).allSatisfy { p.gpr[$0] == q.gpr[$0] }
                                            && p.cr == q.cr && p.xer == q.xer && p.pc == q.pc
                                            && p.retired == q.retired && p.attemptedSteps == q.attemptedSteps
                                            && p.elapsedCycles == q.elapsedCycles && p.timeBase == q.timeBase
                                            && q.jitCounts.instructions == before + UInt64(count) && q.state[48] == 0
                                        if !same {
                                            return XCTFail("rotate opcode \(hex(instruction)), shift \(shift), value \(hex(value)), slice \(count), compiled \(q.jitCounts.instructions - before), helpers \(q.state[48]): "
                                                + differences(interpreted, compiled).joined(separator: "; "))
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        XCTAssertEqual(differences(interpreted, compiled), [])
        #else
        throw XCTSkip("no ARM64 compiler on this host")
        #endif
    }

    func testRegisterForwardingEncodingAndInvalidation() throws {
        #if arch(arm64)
        for source: UInt32 in [0, 8, 21] {
            for destination: UInt32 in [0, 8, 21] {
                for offset in [0, 12, 124] {
                    var a = ARM64Assembler()
                    a.str(source, 19, offset)
                    a.ldr(destination, 19, offset)
                    // A W-register move is required even for a self-copy: the producer
                    // may have been a 64-bit multiply with nonzero upper bits.
                    XCTAssertEqual(a.code, [0xB900_0260 | UInt32(offset / 4) << 10 | source,
                                            0x2A00_03E0 | source << 16 | destination])
                    a.ldr(destination, 19, offset)
                    XCTAssertEqual(a.code.last, 0xB940_0260 | UInt32(offset / 4) << 10 | destination)
                }
            }
        }
        let barriers: [(inout ARM64Assembler) -> Void] = [
            { $0.movImm(8, 7) }, { $0.movX(19, 0) }, { $0.blr(16) },
            { $0.emit(0xD503_201F) }, { a in let target = a.label(); a.bind(target) },
            { a in let target = a.label(); a.b(target); a.bind(target); a.resolve() },
            { $0.str(9, 19, 16) }, { $0.ldrX(8, 19, 16) }
        ]
        for barrier in barriers {
            var a = ARM64Assembler()
            a.str(8, 19, 12)
            barrier(&a)
            a.ldr(8, 19, 12)
            XCTAssertEqual(a.code.last, 0xB940_0E68)
        }
        for (source, base, offset, destination, loadBase, loadOffset): (UInt32, UInt32, Int, UInt32, UInt32, Int) in [
            (8, 19, 128, 8, 19, 128), (19, 19, 12, 8, 19, 12),
            (31, 19, 12, 8, 19, 12), (8, 20, 12, 8, 20, 12),
            (8, 19, 12, 31, 19, 12), (8, 19, 12, 8, 20, 12),
            (8, 19, 12, 8, 19, 16)
        ] {
            var a = ARM64Assembler()
            a.str(source, base, offset)
            a.ldr(destination, loadBase, loadOffset)
            XCTAssertEqual(a.code.last, 0xB940_0000 | UInt32(loadOffset / 4) << 10 | loadBase << 5 | destination)
        }
        #else
        throw XCTSkip("no ARM64 compiler on this host")
        #endif
    }

    func testDependentRegistersAcrossHelpersAndSliceExits() throws {
        let code: [UInt32] = [
            d(15, 5, 0, 0x8000), d(14, 6, 0, -1), x(5, 5, 6, 235),
            d(24, 5, 7, 0), d(14, 7, 7, 1), x(7, 7, 6, 266),
            d(36, 7, 1, 0), d(32, 8, 1, 0), d(14, 8, 8, 1),
            spr(371, 9, 268), d(14, 9, 9, 1), d(33, 10, 1, 4),
            d(14, 11, 1, 0), d(12, 11, 11, -1), d(14, 11, 11, 1),
            0x4800_0000
        ]
        for translated in [false, true] {
            for firstSlice in 1...16 {
                let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
                let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
                guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                for count in [firstSlice, 16 - firstSlice, 17] where count > 0 {
                    try interpreted.run(count)
                    try compiled.run(count)
                    XCTAssertEqual(differences(interpreted, compiled), [], "slice \(firstSlice), translated \(translated)")
                }
                XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, 0)
            }
        }
    }

    func testFusedImmediateChainsPreserveEverySlice() throws {
        let programs: [[UInt32]] = [
            [UInt32](repeating: d(14, 5, 5, 1), count: 19),
            [d(15, 5, 0, 0xFFFF), d(14, 5, 5, -32768), d(15, 5, 5, 0x8000), d(14, 5, 5, 32767)],
            [d(14, 5, 6, -1), d(14, 5, 5, 1), d(15, 5, 5, 0x8000), d(15, 5, 5, 0x8000)],
            [d(14, 0, 5, 7), d(14, 0, 0, 3), d(15, 0, 0, 0x8000), d(14, 5, 0, -1), d(14, 5, 5, 1)],
            [d(14, 5, 5, 1), d(14, 5, 6, 2), d(14, 5, 5, 3), d(14, 6, 5, 4), d(14, 6, 6, 5)],
            [d(14, 5, 5, 1), d(14, 5, 5, 2), d(36, 5, 1, 0), d(32, 6, 1, 0),
             d(15, 6, 6, 0xFFFF), d(14, 6, 6, -1), d(12, 6, 6, 1), d(14, 6, 6, 2)]
        ]
        for translated in [false, true] {
            for (index, program) in programs.enumerated() {
                for firstSlice in 1...program.count {
                    let code = program + [0x4800_0000]
                    let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
                    let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
                    guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                    for count in [firstSlice, code.count - firstSlice] {
                        try interpreted.run(count)
                        try compiled.run(count)
                        XCTAssertEqual(differences(interpreted, compiled), [],
                                       "program \(index), slice \(firstSlice), translated \(translated)")
                    }
                    XCTAssertEqual(compiled.cpu.jitCounts.instructions, UInt64(code.count))
                }
            }
        }
    }


    func testCachedBlocksObserveEveryRewrittenByte() throws {
        for translated in [false, true] {
            for length in 1...16 {
                let original = d(14, 5, 5, 1)
                let code = [UInt32](repeating: original, count: length) + [0]
                let interpreted = try machine(code, seed: 42, translated: translated, compiled: false)
                let compiled = try machine(code, seed: 42, translated: translated, compiled: true)
                guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
                // Populate both full and counted entries before changing the guest bytes.
                for count in [length, 1] {
                    for machine in [interpreted, compiled] {
                        machine.cpu.pc = Self.programAt
                        try machine.run(count)
                    }
                }
                for index in 0..<length {
                    for byte in 0..<4 {
                        let replacement = original ^ (UInt32(1) << (byte * 8))
                        for count in [length, 1] {
                            for machine in [interpreted, compiled] {
                                try machine.bus.write(Self.programAt + UInt32(index * 4), value: replacement)
                                machine.cpu.pc = Self.programAt
                                try machine.run(count)
                            }
                            XCTAssertEqual(differences(interpreted, compiled), [],
                                           "length \(length), word \(index), byte \(byte), slice \(count), translated \(translated)")
                        }
                        // Restore and execute so the next mutation starts with cached original code.
                        for machine in [interpreted, compiled] {
                            try machine.bus.write(Self.programAt + UInt32(index * 4), value: original)
                            machine.cpu.pc = Self.programAt
                            try machine.run(length)
                        }
                        XCTAssertEqual(differences(interpreted, compiled), [])
                    }
                }
            }
        }
    }

    /// Compiled blocks skip comparing their words while their page's write counter holds
    /// still; DMA, direct firmware writes (with `touched`) and plain stores all move it, so
    /// rewritten code is always the code that runs.
    func testPageWriteCountersCatchEveryKindOfRewrite() throws {
        let original = d(14, 5, 5, 1), length = 12
        let code = [UInt32](repeating: original, count: length) + [0]
        let interpreted = try machine(code, seed: 7, translated: false, compiled: false)
        let compiled = try machine(code, seed: 7, translated: false, compiled: true)
        guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
        func run() throws {
            for machine in [interpreted, compiled] { machine.cpu.pc = Self.programAt; try machine.run(length) }
            XCTAssertEqual(differences(interpreted, compiled), [])
        }
        try run(); try run()
        XCTAssertFalse(compiled.cpu.jitCompileReport.hasPrefix("unwritten-page runs 0,"), compiled.cpu.jitCompileReport)
        let rewrites: [(Mach5Computer, Int, UInt32) throws -> Void] = [
            { m, i, w in m.bus.writeDMA(Self.programAt + UInt32(i * 4), bytes: ArraySlice((0..<4).map { UInt8(truncatingIfNeeded: w >> (24 - 8 * $0)) })) },
            { m, i, w in
                let p = m.bus.ramPointer + Int(Self.programAt) + i * 4
                for k in 0..<4 { p[k] = UInt8(truncatingIfNeeded: w >> (24 - 8 * k)) }
                m.bus.touched(Int(Self.programAt) + i * 4, 4) },
            { m, i, w in try m.bus.write(Self.programAt + UInt32(i * 4), value: w) },
        ]
        for (kind, rewrite) in rewrites.enumerated() {
            for index in [1, length / 2, length - 1] {
                let replacement = d(14, 5, 5, 3 + kind)
                for machine in [interpreted, compiled] { try rewrite(machine, index, replacement) }
                try run()
                for machine in [interpreted, compiled] { try rewrite(machine, index, original) }
                try run()
            }
        }
    }
    func testShortBlocksRevalidateAtPageEndsAndAfterLengthChanges() throws {
        for translated in [false, true] {
            let interpreted = try machine([0], seed: 42, translated: translated, compiled: false)
            let compiled = try machine([0], seed: 42, translated: translated, compiled: true)
            guard compiled.compilesBlocks else { throw XCTSkip("no block compiler on this host") }
            for address: UInt32 in [0x3FF8, 0x3FFC] {
                let add = d(14, 5, 5, 1)
                // First-word changes grow and shrink the block; second-word changes leave
                // its cached first word intact. The last address ends exactly at a page.
                let programs: [[UInt32]] = [
                    [0x4800_0000, 0x4800_0000],
                    [add, 0x4800_0000],
                    [add, d(14, 6, 6, 7)],
                    [add, d(14, 6, 6, -1)],
                    [0x4800_0000, d(14, 6, 6, -1)],
                    [add, 0x4800_0000]
                ]
                for (index, code) in programs.enumerated() {
                    for machine in [interpreted, compiled] {
                        for (offset, word) in code.enumerated() {
                            try machine.bus.write(address + UInt32(offset * 4), value: word)
                        }
                        try machine.bus.write(address + 8, value: 0)
                    }
                    for count in [1, 2, 1, 2] {
                        for machine in [interpreted, compiled] {
                            machine.cpu.pc = address
                            try machine.run(count)
                        }
                        XCTAssertEqual(differences(interpreted, compiled), [],
                                       "address \(hex(address)), program \(index), slice \(count), translated \(translated)")
                    }
                }
            }
            XCTAssertGreaterThan(compiled.cpu.jitCounts.instructions, 0)
        }
    }

    func testCompiledBlocksMatchTheInterpreterInRealMode() throws {
        try compare(seeds: 0..<400, translated: false)
    }

    func testCompiledBlocksMatchTheInterpreterWithTranslationOn() throws {
        try compare(seeds: 1000..<1400, translated: true)
    }

    /// A load from an address nothing answers at stops the emulator. Compiled or not, it
    /// stops at the same instruction with the same counts and the same guest time.
    func testAStopInsideABlockIsTheInterpretersStop() throws {
        let code: [UInt32] = [d(14, 5, 5, 1), d(14, 5, 5, 1), d(15, 6, 0, 0x7000), d(14, 5, 5, 1),
                              d(32, 7, 6, 0), d(14, 5, 5, 1), 0x4800_0000]
        var messages: [String] = []
        var machines: [Mach5Computer] = []
        for compiled in [false, true] {
            let machine = try machine(code, seed: 7, translated: false, compiled: compiled)
            if compiled && !machine.compilesBlocks { throw XCTSkip("no block compiler on this host") }
            XCTAssertThrowsError(try machine.run(64)) { messages.append("\($0)") }
            machines.append(machine)
        }
        XCTAssertEqual(messages[0], messages[1])
        XCTAssertEqual(differences(machines[0], machines[1]), [])
        XCTAssertEqual(machines[1].cpu.pc, Self.programAt + 16)
    }
}
