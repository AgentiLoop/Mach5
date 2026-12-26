import XCTest
@testable import Mach5Core

final class VaultTests: XCTestCase {
    func testAsyncReadKeepsItsDestinationAndCompletesOnTheCaller() throws {
        let bus = try MemoryBus(ramSize: 0x20000, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        let storage = VaultStorage(bus: bus)
        let image = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: image) }
        try Data(repeating: 0x5A, count: VaultStorage.blockSize).write(to: image)
        try storage.attach(image: image)
        let done = DispatchSemaphore(value: 0)
        storage.onDone = { done.signal() }
        storage.writeRegister(0x10, 1)
        storage.writeRegister(0x14, 4096)
        storage.writeRegister(0x20, 1)
        storage.writeRegister(0x18, 1)
        storage.advance(Mach5Computer.coreFrequency)
        storage.writeRegister(0x14, UInt32.max)
        storage.writeRegister(0x10, UInt32.max)
        XCTAssertEqual(done.wait(timeout: .now() + 5), .success)
        XCTAssertEqual(try bus.read(4096), 0)
        XCTAssertFalse(storage.raisesInterrupt)
        storage.advance(0)
        XCTAssertEqual(try bus.read(4096), 0x5A5A5A5A)
        XCTAssertEqual(storage.blocksRead, 1)
        XCTAssertTrue(storage.raisesInterrupt)
        XCTAssertFalse(storage.isWorking)
        try storage.detach()
    }

    func testResetAndDetachDiscardPendingReads() throws {
        let bus = try MemoryBus(ramSize: 0x20000, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        let storage = VaultStorage(bus: bus)
        let image = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: image) }
        try Data(repeating: 0x7B, count: VaultStorage.blockSize).write(to: image)
        try storage.attach(image: image)
        storage.onDone = {}
        for detaches in [false, true] {
            storage.writeRegister(0x10, 1)
            storage.writeRegister(0x14, 4096)
            storage.writeRegister(0x18, 1)
            storage.advance(Mach5Computer.coreFrequency)
            if detaches { try storage.detach() } else { storage.reset() }
            storage.advance(Mach5Computer.coreFrequency)
            XCTAssertFalse(storage.isWorking)
            XCTAssertEqual(try bus.read(4096), 0)
            XCTAssertEqual(storage.blocksRead, 0)
            XCTAssertEqual(storage.readRegister(0x1C), detaches ? VaultStorage.Status.failed : 0)
        }
    }
}
