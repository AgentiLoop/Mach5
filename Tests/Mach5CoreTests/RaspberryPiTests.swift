#if arch(arm64)
import XCTest
@testable import Mach5Core

/// X51 on a Raspberry Pi. QEMU has no Pi 5, but a Pi 4 with the same kinds of devices at other
/// places, and that one starts here from a card as ./card.sh makes it (X51/Kernel/RaspberryPi).
final class RaspberryPiTests: DesktopTestCase {
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private static let qemu = "/opt/homebrew/bin/qemu-system-aarch64"
    private var folder: URL!
    private var card: URL { folder.appendingPathComponent("Card.img") }

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("Pi-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder); super.tearDown() }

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

    /// The kernel draws there itself what Prism does on the Mach5: the desktop is the same, pixel by pixel.
    func testItsDesktopLooksLikeTheMach5s() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4"), screen = folder.appendingPathComponent("screen.ppm")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let mach5 = try startedComputer()
        try mach5.run(Mach5Computer.coreFrequency * 2)
        let wanted = picture(mach5)
        // The Terminal with the pointer in it, the menu, and the dock: nothing there changes with time.
        let places = [(x: 0, y: 0, width: 125, height: 122), (x: 140, y: 40, width: 740, height: 502), (x: 360, y: 700, width: 560, height: 100)]

        let process = Process(), monitor = Pipe()
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "null", "-monitor", "stdio", "-kernel", build.appendingPathComponent("Kernel.img").path, "-drive", "file=\(card.path),if=sd,format=raw"]
        process.standardInput = monitor; process.standardOutput = Pipe(); process.standardError = FileHandle.nullDevice
        try process.run()
        defer { process.terminate(); process.waitUntilExit() }
        var different = places.count
        for _ in 0..<60 where different > 0 {
            sleep(1)
            monitor.fileHandleForWriting.write(Data("screendump \(screen.path)\n".utf8))
            usleep(300_000)
            let head = Data("P6\n1280 800\n255\n".utf8)
            guard let shown = try? Data(contentsOf: screen), shown.starts(with: head), shown.count == head.count + 1280 * 800 * 3 else { continue }
            different = places.filter { place in
                (place.y..<place.y + place.height).contains { y in
                    (place.x..<place.x + place.width).contains { x in
                        (0..<3).contains { shown[head.count + (y * 1280 + x) * 3 + $0] != wanted[(y * 1280 + x) * 4 + 1 + $0] }
                    }
                }
            }.count
        }
        XCTAssertEqual(different, 0, "places that differ")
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
