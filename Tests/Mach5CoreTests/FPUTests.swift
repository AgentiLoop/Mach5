import XCTest
@testable import Mach5Core

/// Floating-point results that depend on FPSCR[RN], on single rounding, on NaN operand
/// order and on the stfs conversion. Expected values were produced by QEMU's PowerPC 750
/// model running the same instructions (see Tools/ppc-oracle); they are not measurements
/// of a physical 750.
final class FPUTests: XCTestCase {
    /// Executes one instruction with f1, f2, f4 = a, b, c and returns f3 and the CPU.
    private func run(_ instruction: UInt32, _ a: UInt64, _ b: UInt64 = 0, _ c: UInt64 = 0, rounding: UInt32 = 0) throws -> (UInt64, PowerPC750) {
        let bus = try MemoryBus(ramSize: 0x20000, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        let cpu = PowerPC750(bus: bus)
        cpu.msr = PowerPC750.msrFP
        cpu.pc = 0x1000
        cpu.gpr[3] = 0x2000
        cpu.fpscr = rounding
        cpu.fpr[1] = a; cpu.fpr[2] = b; cpu.fpr[4] = c
        try bus.write(0x1000, value: instruction)
        try cpu.step()
        XCTAssertEqual(cpu.pc, 0x1004)
        return (cpu.fpr[3], cpu)
    }

    func testRoundingModeSelectsSignOfExactZeroDifference() throws {
        let one: UInt64 = 0x3FF0_0000_0000_0000
        XCTAssertEqual(try run(0xFC61_0828, one, rounding: 0).0, 0)                       // fsub f3,f1,f1
        XCTAssertEqual(try run(0xFC61_0828, one, rounding: 3).0, 0x8000_0000_0000_0000)  // toward -infinity
        XCTAssertEqual(try run(0xEC61_0828, one, rounding: 3).0, 0x8000_0000_0000_0000)  // fsubs
    }

    func testSinglePrecisionAddRoundsUpward() throws {
        // fadds f3,f1,f2: the exact sum lies between two singles.
        let a: UInt64 = 0x3E11_2A3C_DAEB_22A5, b: UInt64 = 0x41CF_1DA2_E9A1_02F0
        XCTAssertEqual(try run(0xEC61_102A, a, b, rounding: 2).0, 0x41CF_1DA3_0000_0000)
        XCTAssertEqual(try run(0xEC61_102A, a, b, rounding: 1).0, 0x41CF_1DA2_E000_0000)
        let (_, cpu) = try run(0xEC61_102A, a, b, rounding: 2)
        XCTAssertEqual(cpu.fpscr & 0x8202_0000, 0x8202_0000, "inexact must set FX, XX and FI")
    }

    func testNegatedMultiplyAddRoundsBeforeNegating() throws {
        // fnmadds f3,f1,f4,f2 overflowing toward -infinity: +FLT_MAX is formed first, then negated.
        XCTAssertEqual(try run(0xEC61_113E, 0x41E0_005F_C000_0000, 0x6985_2D6D_A349_55EA, 0xC107_EDFA_2992_91FF, rounding: 3).0,
                       0xC7EF_FFFF_E000_0000)
    }

    func testMultiplySubtractReturnsNaNOperandUnchanged() throws {
        // fmsub f3,f1,f4,f2 with a quiet NaN in frB: the NaN keeps its sign.
        XCTAssertEqual(try run(0xFC61_1138, 0xC9D5_F75F_C217_BAE9, 0x7FF8_0000_0000_0000, 0x37A0_1280_0000_0000).0, 0x7FF8_0000_0000_0000)
        // frA takes priority over frB.
        XCTAssertEqual(try run(0xFC61_113A, 0xFFF8_0000_0000_0001, 0x7FF8_0000_0000_0000, 0x3FF0_0000_0000_0000).0, 0xFFF8_0000_0000_0001)
    }

    func testStoreSingleTruncates() throws {
        // stfs f1,0(r3) of 2147483647.0, which is not a single: bits are moved, not rounded.
        let (_, cpu) = try run(0xD023_0000, 0x41DF_FFFF_FFC0_0000)
        XCTAssertEqual(try cpu.bus.read(0x2000), 0x4EFF_FFFF)
    }
}
