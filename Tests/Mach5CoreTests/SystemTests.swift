import XCTest
@testable import Mach5Core

/// X51 on the Mach5: what `./build.sh` made is started and used. Every test works on its own
/// copy of the volume.
final class SystemTests: XCTestCase {
    private var diskCopies: [URL] = []

    private static let buildFolder = DesktopTestCase.buildFolder

    override func tearDown() { for copy in diskCopies { try? FileManager.default.removeItem(at: copy) } }

    private func copyOfDisk(_ original: URL = buildFolder.appendingPathComponent("X51.img")) throws -> URL {
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: original, to: copy)
        diskCopies.append(copy)
        return copy
    }

    private func computer(disk: URL, compiled: Bool = true, processorCount: Int = DesktopTestCase.processorCount) throws -> Mach5Computer {
        let rom = Self.buildFolder.appendingPathComponent("BootROM.bin")
        guard FileManager.default.fileExists(atPath: rom.path) else { throw EmulationError.configuration("Run ./build.sh before the tests: there is no \(rom.path)") }
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)), processorCount: processorCount)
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

    /// Every test makes computers: what one of them had must not stay until all tests are over.
    func testAComputerNobodyUsesGivesItsMemoryBack() throws {
        weak var bus: MemoryBus?
        try autoreleasepool {
            let computer = try computer(disk: try copyOfDisk())
            bus = computer.bus
            try run(computer, until: "# ")
        }
        for _ in 0..<200 where bus != nil { usleep(10_000) }    // an Arm64 processor's thread has it until it has ended
        XCTAssertNil(bus)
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

    /// An Arm64 Mach5 with two or four processors: X51 uses them all, passes its own checks on them, and has
    /// them all again after a restart.
    func testTheArm64Mach5HasSeveralProcessors() throws {
        try XCTSkipUnless(Self.buildFolder.lastPathComponent == "Arm64", "needs a virtual machine: Tests/arm64.sh")
        for count in [2, 4] {
            let disk = try copyOfDisk(), computer = try computer(disk: disk, processorCount: count)
            defer { computer.discardProcessor() }
            XCTAssertEqual(computer.processorCount, count)
            try run(computer, until: "# ")
            computer.console.type("echo [$(processors)]; sh /System/Tests/system.sh; shutdown -r\n")
            try run(computer, until: "[\(count)]")
            try run(computer, until: " failed\n")
            XCTAssertTrue(computer.console.transcriptText.contains(" passed, 0 failed"), computer.console.transcriptText)
            for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
            XCTAssertEqual(computer.restartCount, 1)
            for _ in 0..<100 { try computer.run(Mach5Computer.coreFrequency / 100) }
            computer.console.type("echo again [$(processors)]; shutdown\n")
            try run(computer, until: "again [\(count)]")
            for _ in 0..<300 where !computer.isPoweredOff { try computer.run(Mach5Computer.coreFrequency / 100) }
            XCTAssertTrue(computer.isPoweredOff)
            try assertSound(disk)
        }
    }

    func testAnEmptyLineStandsBetweenCommands() throws {
        let computer = try computer(disk: try copyOfDisk())
        try run(computer, until: "# ")
        /// What the shell writes from the typed line's end to its next prompt's.
        func answer(to line: String) throws -> String {
            let start = computer.console.transcript.count
            computer.console.type(line + "\n")
            for _ in 0..<50 { try computer.run(Mach5Computer.coreFrequency / 100) }
            return String(decoding: computer.console.transcript[start...], as: UTF8.self)
        }
        let prompt = String(try answer(to: "").dropFirst())
        XCTAssertTrue(prompt.hasSuffix("# ") && !prompt.contains("\n"), "an empty command leaves a gap: \(prompt)")
        XCTAssertEqual(try answer(to: "echo one"), "echo one\none\n\n" + prompt)
        XCTAssertEqual(try answer(to: "true"), "true\n\n" + prompt)
        XCTAssertFalse(try answer(to: "clear").hasSuffix("\n" + prompt), "the cleared screen starts with a gap")
    }

    /// The drive answers at another moment every time; no answer may be missed.
    func testStartingAtManyDifferentMoments() throws {
        for delay in 0..<60 {
            let computer = try computer(disk: try copyOfDisk())
            computer.console.type(String(repeating: "true;", count: delay % 12) + "sleep 0.\(100 + delay * 7); cat /System/Programs/sh | wc -c; ls /System/Programs | wc -l; echo rea''dy\n")
            try run(computer, until: "ready\n", seconds: 4)
        }
    }

    /// The machine is stopped dead while programs are busy with files. The volume is sound
    /// every time, and X51 starts from it.
    func testPowerCutsWhileFilesAreChanging() throws {
        let disk = try copyOfDisk()
        for cut in 0..<8 {
            let computer = try computer(disk: disk)
            try run(computer, until: "# ")
            computer.console.type("cd /Home; while true; do cp -r /System/Programs work; mv work work\(cut); rm -r work\(cut); sync; done\n")
            try computer.run(Mach5Computer.coreFrequency / 1000 * (400 + cut * 137))
            XCTAssertGreaterThan(computer.storage.blocksWritten, 0)
            try computer.storage.detach()
            try assertSound(disk, "cut \(cut)")
        }
    }

    func testANewSystemLeavesTheOwnersFilesAlone() throws {
        let disk = try copyOfDisk(), system = try copyOfDisk()
        func change(_ url: URL, _ body: (VolumeImage) throws -> Void) throws { try body(VolumeImage(mounting: FileVolumeMedium(url: url))) }
        try change(disk) { volume in
            let home = try volume.node(at: "Home"), note = try volume.create("note", in: home, kind: VolumeImage.kindFile, permissions: 0o644, owner: 100)
            try volume.write(Array("mine".utf8), to: note)
            try volume.setAttribute("position", of: note, to: [1, 2])
            try volume.createLayer("before")
            _ = try volume.create("Leftover", in: volume.node(at: "Apps"), kind: VolumeImage.kindFile, permissions: 0o755)
        }
        XCTAssertFalse(try SystemVolume.update(disk, from: system), "the same build was copied again")
        try change(system) { volume in
            try volume.setAttribute(SystemVolume.buildAttribute, of: volume.node(at: "System"), to: Array("newer".utf8))
            try volume.write(Array("addition".utf8), to: volume.create("Added", in: volume.node(at: "System"), kind: VolumeImage.kindFile, permissions: 0o644))
        }
        XCTAssertTrue(try SystemVolume.update(disk, from: system))
        try change(disk) { volume in
            let note = try volume.node(at: "Home/note")
            XCTAssertEqual(try volume.contents(of: note), Array("mine".utf8))
            XCTAssertEqual(try volume.attribute("position", of: note), [1, 2])
            XCTAssertEqual(try volume.information(of: note).owner, 100)
            XCTAssertEqual(try volume.contents(of: volume.node(at: "System/Added")), Array("addition".utf8))
            XCTAssertThrowsError(try volume.node(at: "Apps/Leftover"))
            XCTAssertEqual(volume.layers().map(\.name), ["before"])
        }
        try assertSound(disk)
        let computer = try computer(disk: disk)
        computer.console.type("cat /Home/note\n")
        try run(computer, until: "mine")
    }
}
