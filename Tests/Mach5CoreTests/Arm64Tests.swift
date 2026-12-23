#if arch(arm64)
import XCTest
@testable import Mach5Core

/// X51 on the Arm64 Mach5. macOS lets only a program signed for it have a virtual machine, which
/// the one that runs the tests is not: here `Mach5 run` is started in a signed copy.
final class Arm64Tests: XCTestCase {
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private static let build = project.appendingPathComponent("X51/Build/Arm64")
    private var folder: URL!

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        guard FileManager.default.fileExists(atPath: Self.build.appendingPathComponent("X51.img").path) else { throw EmulationError.configuration("Run ./build.sh before the tests") }
        try FileManager.default.copyItem(at: Self.build.appendingPathComponent("X51.img"), to: disk)
        let built = Bundle(for: Self.self).bundleURL.deletingLastPathComponent().appendingPathComponent("Mach5")
        try FileManager.default.copyItem(at: built, to: program)
        XCTAssertEqual(try start("/usr/bin/codesign", ["--force", "--sign", "-", "--entitlements", Self.project.appendingPathComponent("Mach5.entitlements").path, program.path]).status, 0)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder) }

    private var disk: URL { folder.appendingPathComponent("X51.img") }
    private var program: URL { folder.appendingPathComponent("Mach5") }

    private func start(_ path: String, _ arguments: [String]) throws -> (status: Int32, output: String) {
        let process = Process(), output = Pipe()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.standardOutput = output; process.standardError = output
        try process.run()
        let limit = DispatchWorkItem { process.terminate() }
        DispatchQueue.global().asyncAfter(deadline: .now() + 120, execute: limit)
        let data = output.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        limit.cancel()
        return (process.terminationStatus, String(decoding: data, as: UTF8.self))
    }

    /// What the console said while `typed` was carried out.
    private func run(_ typed: String, seconds: Double = 60, _ more: [String] = []) throws -> String {
        let rom = Self.build.appendingPathComponent("BootROM.bin").path
        let result = try start(program.path, ["run", "--rom", rom, "--disk", disk.path, "--seconds", "\(seconds)", "--type", typed] + more)
        XCTAssertEqual(result.status, 0, result.output)
        XCTAssertFalse(result.output.contains("panic"), result.output)
        return result.output
    }

    func testTheSystemChecksItself() throws {
        let output = try run("sh /System/Tests/system.sh; shutdown\\n")
        XCTAssertTrue(output.contains("Mach5 Arm64"), output)
        XCTAssertTrue(output.contains(" passed, 0 failed"), output)
        let result = try VolumeImage(mounting: FileVolumeMedium(url: disk)).verify()
        XCTAssertEqual([result.damagedBlocks, result.wrongLinkCounts, result.badDirectoryEntries], [0, 0, 0])
    }

    func testWhatIsWrittenIsThereAfterRestarting() throws {
        let output = try run("echo kept words > /Home/note; shutdown -r\\n", seconds: 3)
        XCTAssertEqual(output.components(separatedBy: "Mach5 Arm64").count, 3, "started twice: \(output)")
        XCTAssertTrue(try run("echo [$(cat /Home/note)]; shutdown\\n").contains("[kept words]"))
    }

    func testTimePassesAsOnTheClock() throws {
        let output = try run("a=$(date +%s); sleep 3; b=$(date +%s); echo slept; shutdown\\n", seconds: 10)
        XCTAssertTrue(output.contains("slept"), output)
        let seconds = output.components(separatedBy: "\n").last { $0.contains("guest seconds") }?.split(separator: " ").first.flatMap { Double($0) }
        XCTAssertEqual(try XCTUnwrap(seconds), 3.2, accuracy: 0.4)
    }

    func testTheBootROMSaysWhichProcessorItIsFor() throws {
        func rom(_ url: URL) throws -> [UInt8] { [UInt8](try Data(contentsOf: url)) }
        XCTAssertEqual(Mach5Computer.processorKind(for: try rom(Self.build.appendingPathComponent("BootROM.bin"))), .arm64)
        XCTAssertEqual(Mach5Computer.processorKind(for: try rom(Self.build.deletingLastPathComponent().appendingPathComponent("BootROM.bin"))), .powerPC)
    }
}
#endif
