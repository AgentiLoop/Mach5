import XCTest
@testable import Mach5Core

final class CrossPageStoreTests: XCTestCase {
    func testStoresMatchBigEndianBytesAcrossPageBoundary() throws {
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        machine.cpu.msr = 0
        for width in [2, 4] {
            for offset in 1..<width {
                let address = UInt32(0x2000 - offset)
                try machine.cpu.store(address, width, 0x1234_5678)
                for byte in 0..<width {
                    XCTAssertEqual(try machine.bus.read(address + UInt32(byte), width: 1),
                                   (0x1234_5678 >> UInt32((width - byte - 1) * 8)) & 0xFF)
                }
            }
        }
    }

    func testSecondPageFaultLeavesFirstPageUnchanged() throws {
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        // Only the first 128 KiB is mapped; the next page has no page-table entry.
        machine.cpu.dbat = [0x0000_0002, 0x0000_0002] + [UInt32](repeating: 0, count: 6)
        machine.cpu.msr = PowerPC750.msrDR
        for width in [2, 4] {
            for offset in 1..<width {
                let address = UInt32(0x20000 - offset)
                for byte in 0..<width { try machine.bus.write(address + UInt32(byte), width: 1, value: 0xA5) }
                let generation = machine.bus.writeGeneration
                XCTAssertThrowsError(try machine.cpu.store(address, width, 0x1234_5678))
                XCTAssertEqual(machine.bus.writeGeneration, generation)
                for byte in 0..<width {
                    XCTAssertEqual(try machine.bus.read(address + UInt32(byte), width: 1), 0xA5)
                }
            }
        }
    }

    func testPrintCrossPageStoreCost() throws {
        #if DEBUG
        throw XCTSkip("Release-only throughput measurement")
        #else
        let machine = try Mach5Computer(rom: [UInt8](repeating: 0, count: MemoryBus.romSize), ramSize: 1 << 20, videoMemorySize: 0)
        machine.cpu.msr = 0
        var samples: [Double] = []
        for _ in 0..<7 {
            let start = ProcessInfo.processInfo.systemUptime
            for value in 0..<1_000_000 {
                try machine.cpu.store(0x1FFF, 4, UInt32(value))
            }
            samples.append(ProcessInfo.processInfo.systemUptime - start)
        }
        XCTAssertEqual(try machine.cpu.load(0x1FFF, 4), 999_999)
        print("CROSS-PAGE STORE: median \(samples.sorted()[3] * 1000) ms per million; samples \(samples)")
        #endif
    }
}
