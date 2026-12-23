#if arch(arm64)
import XCTest
@testable import Mach5Core

/// X51 on a Raspberry Pi. QEMU has no Pi 5, but a Pi 4 with the same kinds of devices at other
/// places, and that one starts here from a card as ./card.sh makes it (X51/Kernel/RaspberryPi).
final class RaspberryPiTests: XCTestCase {
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private static let qemu = "/opt/homebrew/bin/qemu-system-aarch64"
    private var folder: URL!
    private var card: URL { folder.appendingPathComponent("Card.img") }

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("Pi-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder) }

    @discardableResult
    private func start(_ path: String, _ arguments: [String], typing: String? = nil, seconds: Double = 60) throws -> String {
        let process = Process(), output = Pipe(), input = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.standardOutput = output; process.standardError = output; process.standardInput = input
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        let limit = Date(timeIntervalSinceNow: seconds)
        var isTyped = false
        while process.isRunning && Date() < limit {
            usleep(20_000)
            if let typing, !isTyped, lock.withLock({ text }).hasSuffix("# ") { input.fileHandleForWriting.write(Data(typing.utf8)); isTyped = true }
        }
        XCTAssertFalse(process.isRunning, "\(path) did not end:\n\(lock.withLock { text })")
        process.terminate()
        process.waitUntilExit()
        usleep(50_000)
        output.fileHandleForReading.readabilityHandler = nil
        XCTAssertEqual(process.terminationStatus, 0, lock.withLock { text })
        return lock.withLock { text }
    }

    private func use(_ typed: String) throws -> String {
        let kernel = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4/Kernel.img").path
        let text = try start(Self.qemu, ["-M", "raspi4b", "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", kernel, "-drive", "file=\(card.path),if=sd,format=raw"], typing: typed)
        XCTAssertFalse(text.contains("panic"), text)
        return text
    }

    func testX51StartsFromItsCardAndChecksItself() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        try FileManager.default.copyItem(at: Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4/Card.img"), to: card)
        let first = try use("uname -a; sh /System/Tests/system.sh; echo kept > /Home/note; shutdown\n")
        XCTAssertTrue(first.contains("Raspberry Pi 4"), first)
        XCTAssertTrue(first.contains(" passed, 0 failed"), first)
        // More than 2 GB: such a card counts in sectors.
        let file = try FileHandle(forWritingTo: card)
        try file.truncate(atOffset: 4 << 30)
        try file.close()
        XCTAssertTrue(try use("echo [$(cat /Home/note)]; shutdown\n").contains("[kept]"))

        let volume = folder.appendingPathComponent("volume.img"), whole = try Data(contentsOf: card, options: .alwaysMapped)
        let begin = CardImage.volumeStart * 512
        try whole[begin..<begin + 256 << 20].write(to: volume)
        let result = try VolumeImage(mounting: FileVolumeMedium(url: volume)).verify()
        XCTAssertEqual([result.damagedBlocks, result.wrongLinkCounts, result.badDirectoryEntries], [0, 0, 0])
    }

    /// macOS's own check of the partition the firmware reads.
    func testTheFirmwaresPartitionIsSound() throws {
        let volume = folder.appendingPathComponent("volume.img"), partition = folder.appendingPathComponent("firmware.img")
        try Data(count: 8 * 4096).write(to: volume)
        let kernel = Data((0..<100_000).map { UInt8(truncatingIfNeeded: $0 * 7) })
        try CardImage.create(at: card, files: [("config.txt", Data("kernel=x51pi5.img\n".utf8)), ("empty.txt", Data()), ("x51pi5.img", kernel)], volume: volume)
        let whole = try Data(contentsOf: card), begin = CardImage.firmwareStart * 512
        XCTAssertEqual(whole.count.nonzeroBitCount, 1)
        try whole[begin..<begin + CardImage.firmwareSectors * 512].write(to: partition)
        XCTAssertTrue(try start("/sbin/fsck_msdos", ["-n", partition.path]).contains("3 files"))
        XCTAssertNotNil(whole.range(of: kernel))
        XCTAssertThrowsError(try CardImage.create(at: card, files: [("a_long_name.img", Data())], volume: volume))
    }
}
#endif
