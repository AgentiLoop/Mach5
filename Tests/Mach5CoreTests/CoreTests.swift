import XCTest
@testable import Mach5Core

final class CoreTests: XCTestCase {
    private func cpu(_ words: [UInt32]) throws -> PowerPC750 {
        let bus = try MemoryBus(ramSize: 0x20000, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        for (index, word) in words.enumerated() { try bus.write(UInt32(index * 4), value: word) }
        let cpu = PowerPC750(bus: bus)
        cpu.pc = 0
        return cpu
    }
    private func d(_ op: UInt32, _ rt: UInt32, _ ra: UInt32, _ immediate: UInt16) -> UInt32 {
        op << 26 | rt << 21 | ra << 16 | UInt32(immediate)
    }
    private func x(_ xo: UInt32, _ rt: UInt32, _ ra: UInt32, _ rb: UInt32, rc: Bool = false) -> UInt32 {
        31 << 26 | rt << 21 | ra << 16 | rb << 11 | xo << 1 | (rc ? 1 : 0)
    }
    private func spr(_ xo: UInt32, _ register: UInt32, _ number: UInt32) -> UInt32 {
        x(xo, register, number & 31, number >> 5)
    }

    func testResetVectorAndROMProtection() throws {
        let bus = try MemoryBus(ramSize: 64, rom: [UInt8](repeating: 0xA5, count: MemoryBus.romSize))
        let core = PowerPC750(bus: bus)
        XCTAssertEqual(core.pc, 0xFFF00100)
        XCTAssertEqual(core.msr, 0x40)
        XCTAssertEqual(try bus.read(.max, width: 1), 0xA5)
        XCTAssertEqual(try bus.read(0xFFFF_FFFC), 0xA5A5A5A5)
        try bus.write(MemoryBus.romBase, value: 0) // ROM ignores processor writes
        XCTAssertEqual(try bus.read(MemoryBus.romBase), 0xA5A5A5A5)
        XCTAssertEqual(bus.romWrites, 1)
        XCTAssertThrowsError(try bus.read(.max, width: 2))
        XCTAssertThrowsError(try bus.read(63, width: 2))
        XCTAssertThrowsError(try bus.read(0, width: 8))
        XCTAssertThrowsError(try MemoryBus(rom: []))
    }

    func testBigEndianMemory() throws {
        let core = try cpu([])
        try core.bus.write(128, value: 0x12345678)
        XCTAssertEqual(try core.bus.read(128, width: 1), 0x12)
        XCTAssertEqual(try core.bus.read(129, width: 2), 0x3456)
        try core.bus.write(129, width: 1, value: 0xAB)
        XCTAssertEqual(try core.bus.read(128), 0x12AB5678)
        XCTAssertThrowsError(try core.bus.read(0x80000000))
    }

    func testImmediateSignExtensionAndRAZero() throws {
        let core = try cpu([d(14, 3, 0, 0xFFFF), d(15, 4, 0, 0x8000), d(14, 5, 3, 1)])
        core.gpr[0] = 100
        for _ in 0..<3 { try core.step() }
        XCTAssertEqual(core.gpr[3], .max)
        XCTAssertEqual(core.gpr[4], 0x80000000)
        XCTAssertEqual(core.gpr[5], 0)
    }

    func testCarryOverflowAndStickySO() throws {
        let core = try cpu([x(778, 5, 3, 4, rc: true), x(778, 6, 0, 0, rc: true)])
        core.gpr[3] = 0x7FFFFFFF; core.gpr[4] = 1
        try core.step()
        XCTAssertEqual(core.gpr[5], 0x80000000)
        XCTAssertEqual(core.xer & 0xE0000000, 0xC0000000)
        XCTAssertEqual(core.cr >> 28, 9)
        try core.step()
        XCTAssertEqual(core.xer & 0xE0000000, 0x80000000)
        XCTAssertEqual(core.cr >> 28, 3)
    }

    func testAddCarryAndSubtractBorrow() throws {
        let core = try cpu([x(10, 5, 3, 4), x(138, 6, 0, 0), x(8, 7, 4, 0)])
        core.gpr[3] = .max; core.gpr[4] = 1
        try core.step()
        XCTAssertEqual(core.gpr[5], 0)
        XCTAssertNotEqual(core.xer & 0x20000000, 0)
        try core.step()
        XCTAssertEqual(core.gpr[6], 1)
        try core.step()
        XCTAssertEqual(core.gpr[7], .max)
        XCTAssertEqual(core.xer & 0x20000000, 0)
    }

    func testConditionalBranchUsesBIAndLinkOnNotTaken() throws {
        let core = try cpu([0x41820008, 0x40820009, 0x60000000]) // beq +8; bnel +8
        core.cr = 0x20000000
        try core.step()
        XCTAssertEqual(core.pc, 8)
        core.pc = 4
        try core.step()
        XCTAssertEqual(core.pc, 8)
        XCTAssertEqual(core.lr, 8)
    }

    func testCTRLoopAndLinkRegisterBranch() throws {
        let core = try cpu([0x42000000, 0x4E800021]) // bdnz .; blrl
        core.ctr = 2
        try core.step()
        XCTAssertEqual(core.pc, 0)
        try core.step()
        XCTAssertEqual(core.pc, 4)
        core.lr = 128
        try core.step()
        XCTAssertEqual(core.pc, 128)
        XCTAssertEqual(core.lr, 8)
    }

    func testRotateWrapMask() throws {
        let word: UInt32 = 21 << 26 | 3 << 21 | 4 << 16 | 8 << 11 | 24 << 6 | 7 << 1
        let core = try cpu([word])
        core.gpr[3] = 0x12345678
        try core.step()
        XCTAssertEqual(core.gpr[4], 0x34000012)
    }

    func testSignedShiftAndCarry() throws {
        let core = try cpu([x(824, 3, 4, 1, rc: true), x(792, 3, 5, 6)])
        core.gpr[3] = 0x80000001; core.gpr[6] = 32
        try core.step()
        XCTAssertEqual(core.gpr[4], 0xC0000000)
        XCTAssertNotEqual(core.xer & 0x20000000, 0)
        try core.step()
        XCTAssertEqual(core.gpr[5], .max)
    }

    func testSignedAndUnsignedHighMultiply() throws {
        let core = try cpu([x(75, 5, 3, 4), x(11, 6, 3, 4)])
        core.gpr[3] = .max; core.gpr[4] = 2
        try core.step(); try core.step()
        XCTAssertEqual(core.gpr[5], .max)
        XCTAssertEqual(core.gpr[6], 1)
    }

    func testLoadsStoresUpdatesAndSignExtension() throws {
        let core = try cpu([d(37, 3, 4, 4), d(32, 5, 4, 0), d(42, 6, 4, 0), d(35, 7, 4, 1)])
        core.gpr[3] = 0xFEDCBA98; core.gpr[4] = 128
        for _ in 0..<4 { try core.step() }
        XCTAssertEqual(core.gpr[5], 0xFEDCBA98)
        XCTAssertEqual(core.gpr[6], 0xFFFFFEDC)
        XCTAssertEqual(core.gpr[7], 0xDC)
        XCTAssertEqual(core.gpr[4], 133)
    }

    func testInvalidUpdateRaisesProgramAndMisalignedLoadCompletes() throws {
        let core = try cpu([d(33, 3, 3, 0), d(32, 4, 0, 1)])
        try core.step() // lwzu r3,0(r3): invalid form → program exception (MSR[IP]=1 vectors at 0xFFF0_0700)
        XCTAssertEqual(core.pc, 0xFFF00700)
        XCTAssertEqual(core.srr0, 0)
        XCTAssertEqual(core.srr1 & 0x80000, 0x80000)
        XCTAssertEqual(core.retired, 0)
        core.pc = 4; core.msr = 0x40
        try core.step() // lwz r4,1(0): the 750 handles misaligned big-endian word loads in hardware
        XCTAssertEqual(core.gpr[4], (d(33, 3, 3, 0) << 8) | (d(32, 4, 0, 1) >> 24))
        XCTAssertEqual(core.pc, 8)
    }

    func testByteReversedAccess() throws {
        let core = try cpu([x(662, 3, 0, 4), x(534, 5, 0, 4), x(790, 6, 0, 4)])
        core.gpr[3] = 0x12345678; core.gpr[4] = 128
        for _ in 0..<3 { try core.step() }
        XCTAssertEqual(try core.bus.read(128), 0x78563412)
        XCTAssertEqual(core.gpr[5], 0x12345678)
        XCTAssertEqual(core.gpr[6], 0x5678)
    }

    func testReservationsSucceedAndInterveningWriteInvalidates() throws {
        let core = try cpu([x(20, 3, 0, 4), x(150, 5, 0, 4, rc: true)])
        core.gpr[4] = 128; core.gpr[5] = 99
        try core.step(); try core.step()
        XCTAssertEqual(try core.bus.read(128), 99)
        XCTAssertEqual(core.cr >> 28, 2)
        core.pc = 0
        try core.step()
        try core.bus.write(132, value: 1)
        core.gpr[5] = 100
        try core.step()
        XCTAssertEqual(core.cr >> 28, 0)
        XCTAssertEqual(try core.bus.read(128), 99)
    }

    func testSPREncodingAndReadOnlyPVR() throws {
        let core = try cpu([spr(467, 3, 273), spr(339, 4, 273), spr(339, 5, 287), spr(467, 3, 287)])
        core.gpr[3] = 0xDEADBEEF
        for _ in 0..<3 { try core.step() }
        XCTAssertEqual(core.gpr[4], 0xDEADBEEF)
        XCTAssertEqual(core.gpr[5], 0x00080202)
        try core.step() // mtspr PVR is illegal → program exception, PVR unchanged
        XCTAssertEqual(core.pc, 0xFFF00700)
        XCTAssertEqual(core.srr0, 12)
        XCTAssertEqual(core.pvr, 0x00080202)
    }

    func testInstructionBATNonIdentityTranslation() throws {
        let core = try cpu([spr(467, 3, 528), spr(467, 4, 529), d(14, 5, 0, 42)])
        core.gpr[3] = 0x80000002; core.gpr[4] = 2
        try core.step(); try core.step()
        core.msr |= 0x20; core.pc = 0x80000008
        try core.step()
        XCTAssertEqual(core.gpr[5], 42)
        XCTAssertEqual(core.pc, 0x8000000C)
    }

    func testDataBATProtectionAndMiss() throws {
        let core = try cpu([spr(467, 3, 536), spr(467, 4, 537), d(32, 6, 5, 0), d(36, 6, 5, 0)])
        core.gpr[3] = 0x80000002; core.gpr[4] = 1; core.gpr[5] = 0x80000080
        try core.bus.write(128, value: 123)
        try core.step(); try core.step()
        core.msr |= 0x10
        try core.step()
        XCTAssertEqual(core.gpr[6], 123)
        try core.step() // store through a read-only BAT → DSI (protection, store)
        XCTAssertEqual(core.pc, 0xFFF00300)
        XCTAssertEqual(core.dar, 0x80000080)
        XCTAssertEqual(core.dsisr, 0x0A000000)
        XCTAssertEqual(try core.bus.read(128), 123)
        core.msr = 0x50; core.pc = 8; core.gpr[5] = 0x90000080
        try core.step() // no BAT and no PTE → DSI (page fault)
        XCTAssertEqual(core.pc, 0xFFF00300)
        XCTAssertEqual(core.dsisr, 0x40000000)
    }

    func testUnknownOpcodeRaisesProgramExceptionOrStopsWhenRequested() throws {
        let core = try cpu([0])
        try core.step()
        XCTAssertEqual(core.pc, 0xFFF00700)
        XCTAssertEqual(core.srr0, 0)
        XCTAssertEqual(core.srr1 & 0x80000, 0x80000)
        XCTAssertEqual(core.retired, 0)
        let strict = try cpu([0])
        strict.stopOnIllegal = true
        XCTAssertThrowsError(try strict.step())
        XCTAssertEqual(strict.pc, 0)
    }

    func testSeededAddAndRotateVectors() throws {
        let core = try cpu([x(10, 5, 3, 4)])
        var seed: UInt64 = 12345
        for _ in 0..<1000 {
            seed = seed &* 6364136223846793005 &+ 1
            let left = UInt32(truncatingIfNeeded: seed >> 16)
            seed = seed &* 6364136223846793005 &+ 1
            let right = UInt32(truncatingIfNeeded: seed >> 16)
            core.pc = 0; core.gpr[3] = left; core.gpr[4] = right
            try core.step()
            let sum = UInt64(left) + UInt64(right)
            XCTAssertEqual(core.gpr[5], UInt32(truncatingIfNeeded: sum))
            XCTAssertEqual(core.xer & 0x20000000 != 0, sum > UInt64(UInt32.max))
        }
        for begin in 0..<32 {
            for end in 0..<32 {
                let word = UInt32(21 << 26 | 3 << 21 | 4 << 16 | begin << 6 | end << 1)
                try core.bus.write(0, value: word)
                core.pc = 0; core.gpr[3] = .max
                try core.step()
                var expected: UInt32 = 0
                for bit in 0..<32 where begin <= end ? (bit >= begin && bit <= end) : (bit >= begin || bit <= end) {
                    expected |= UInt32(1) << (31 - bit)
                }
                XCTAssertEqual(core.gpr[4], expected)
            }
        }
    }

    /// The bus knows its devices and they know the bus: a computer nobody has any more must not leave them to keep one another,
    /// with all of its memory.
    func testAComputerNobodyHasGivesItsMemoryBack() throws {
        weak var bus: MemoryBus?, display: PrismDisplay?, storage: VaultStorage?
        do {
            let computer = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
            computer.compilesBlocks = true
            (bus, display, storage) = (computer.bus, computer.display, computer.storage)
        }
        XCTAssertNil(bus)
        XCTAssertNil(display)
        XCTAssertNil(storage)
    }
}
