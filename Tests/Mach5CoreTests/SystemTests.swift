import XCTest
@testable import Mach5Core

/// X51 on the Mach5: what `./build.sh` made is started and used. Every test works on its own
/// copy of the volume.
final class SystemTests: XCTestCase {
    private var diskCopies: [URL] = []

    private static let buildFolder = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
        .deletingLastPathComponent().appendingPathComponent("X51/Build")

    override func tearDown() { for copy in diskCopies { try? FileManager.default.removeItem(at: copy) } }

    private func copyOfDisk(_ original: URL = buildFolder.appendingPathComponent("X51.img")) throws -> URL {
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: original, to: copy)
        diskCopies.append(copy)
        return copy
    }

    private func computer(disk: URL, compiled: Bool = true) throws -> Mach5Computer {
        let rom = Self.buildFolder.appendingPathComponent("BootROM.bin")
        guard FileManager.default.fileExists(atPath: rom.path) else { throw EmulationError.configuration("Run ./build.sh before the tests: there is no \(rom.path)") }
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)))
        try computer.storage.attach(image: disk)
        computer.compilesBlocks = compiled
        return computer
    }

    /// Runs until `text` has been printed `count` times, for at most `seconds` of guest time.
    private func run(_ computer: Mach5Computer, until text: String, seconds: Double = 30, line: UInt = #line) throws {
        for _ in 0..<Int(seconds * 100) {
            try computer.run(Mach5Computer.coreFrequency / 100)
            if computer.console.transcriptText.contains(text) || computer.isPoweredOff { break }
        }
        XCTAssertTrue(computer.console.transcriptText.contains(text), "never printed \"\(text)\":\n\(computer.console.transcriptText.suffix(3000))", line: line)
        XCTAssertFalse(computer.console.transcriptText.contains("panic"), computer.console.transcriptText, line: line)
    }

    private func assertSound(_ disk: URL, _ message: String = "", line: UInt = #line) throws {
        let result = try VolumeImage(mounting: FileVolumeMedium(url: disk)).verify()
        XCTAssertEqual([result.damagedBlocks, result.wrongLinkCounts, result.badDirectoryEntries], [0, 0, 0], message, line: line)
    }

    func testTheSystemChecksItself() throws {
        for compiled in [true, false] {
            let disk = try copyOfDisk(), computer = try computer(disk: disk, compiled: compiled)
            computer.console.type("sh /System/Tests/system.sh; shutdown\n")
            try run(computer, until: " failed\n")
            XCTAssertTrue(computer.console.transcriptText.contains(" passed, 0 failed"), computer.console.transcriptText)
            try run(computer, until: " failed\n", seconds: 2)
            XCTAssertTrue(computer.isPoweredOff)
            try assertSound(disk)
        }
    }

    func testWhatIsWrittenIsThereAfterRestarting() throws {
        let disk = try copyOfDisk(), computer = try computer(disk: disk)
        try run(computer, until: "# ")
        computer.console.type("echo kept words > /Home/note; attr /Home/note place here; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        XCTAssertEqual(computer.restartCount, 1)
        for _ in 0..<100 { try computer.run(Mach5Computer.coreFrequency / 100) }
        computer.console.type("echo [$(cat /Home/note)] [$(attr /Home/note place)]\n")
        try run(computer, until: "[kept words] [here]")
    }

    /// The machine is stopped dead while programs are busy with files. The volume is sound
    /// every time, and X51 starts from it.
    func testPowerCutsWhileFilesAreChanging() throws {
        let disk = try copyOfDisk()
        for cut in 0..<8 {
            let computer = try computer(disk: disk)
            try run(computer, until: "# ")
            computer.console.type("cd /Home; while true; do cp -r /System/Programs work; mv work work\(cut); rm -r work\(cut); sync; done\n")
            try computer.run(Mach5Computer.coreFrequency / 1000 * (150 + cut * 137))
            XCTAssertGreaterThan(computer.storage.blocksWritten, 0)
            try assertSound(disk, "cut \(cut)")
        }
    }
}
