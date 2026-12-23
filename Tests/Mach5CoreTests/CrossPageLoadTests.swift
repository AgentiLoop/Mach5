import XCTest
@testable import Mach5Core

final class CrossPageLoadTests: XCTestCase {
    func testBigEndianLoadsAcrossPageBoundary() throws {
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        machine.cpu.msr = 0
        for width in [2, 4] {
            for offset in 1..<width {
                let address = UInt32(0x2000 - offset)
                var expected: UInt32 = 0
                for byte in 0..<width {
                    let value = UInt32(0x81 + byte)
                    try machine.bus.write(address + UInt32(byte), width: 1, value: value)
                    expected = expected << 8 | value
                }
                XCTAssertEqual(try machine.cpu.load(address, width), expected)
            }
        }
    }

    func testSecondPageFaultReportsFirstUnmappedByte() throws {
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        machine.cpu.dbat = [0x0000_0002, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
        machine.cpu.msr = PowerPC750.msrDR
        for width in [2, 4] {
            for offset in 1..<width {
                XCTAssertThrowsError(try machine.cpu.load(UInt32(0x20000 - offset), width)) { error in
                    guard case PPCInterrupt.dsi(let address, let status) = error else {
                        return XCTFail("Unexpected error: \(error)")
                    }
                    XCTAssertEqual(address, 0x20000)
                    XCTAssertEqual(status, 0x4000_0000)
                }
            }
        }
    }

    func testPrintCrossPageLoadCost() throws {
        #if DEBUG
        throw XCTSkip("Release-only throughput measurement")
        #else
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        machine.cpu.msr = 0
        try machine.cpu.store(0x1FFF, 4, 0x1234_5678)
        var samples: [Double] = []
        for _ in 0..<7 {
            var sum: UInt64 = 0
            let start = ProcessInfo.processInfo.systemUptime
            for _ in 0..<1_000_000 { sum &+= UInt64(try machine.cpu.load(0x1FFF, 4)) }
            samples.append(ProcessInfo.processInfo.systemUptime - start)
            XCTAssertEqual(sum, 0x1234_5678 * 1_000_000)
        }
        print("CROSS-PAGE LOAD: median \(samples.sorted()[3] * 1000) ms per million; samples \(samples)")
        #endif
    }
}
