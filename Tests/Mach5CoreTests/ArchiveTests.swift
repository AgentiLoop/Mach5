import XCTest
import Archive
@testable import Mach5Core

/// X51's .zip archives: the code on this Mac, against the Mac's own programs, and zip, unzip, Files and Arcade in X51.
final class ArchiveTests: DesktopTestCase {
    private var folder: URL!
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("archive-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder); super.tearDown() }

    @discardableResult
    private func start(_ path: String, _ arguments: [String]) throws -> (status: Int32, output: String) {
        let process = Process(), output = Pipe()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.currentDirectoryURL = folder
        process.standardOutput = output; process.standardError = output
        try process.run()
        let data = output.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        return (process.terminationStatus, String(decoding: data, as: UTF8.self))
    }

    private var number: UInt32 = 2463534242
    private func random(_ limit: Int) -> Int { number ^= number << 13; number ^= number >> 17; number ^= number << 5; return Int(number) % limit }

    /// Bytes of six sorts: any at all, three, one, few that are common, and copies of what came before, near and far.
    private func sample(_ kind: Int, _ count: Int) -> [UInt8] {
        var bytes: [UInt8] = []
        while bytes.count < count {
            switch kind {
            case 0: bytes.append(UInt8(random(256)))
            case 1: bytes.append(UInt8(random(3)))
            case 2: bytes.append(0)
            case 3: bytes.append(UInt8((random(65536) | 65536).trailingZeroBitCount))
            default:
                let distance = 1 + random(kind == 4 ? 40000 : 20), length = 1 + random(400)
                for _ in 0..<length { bytes.append(distance > bytes.count || random(20) == 0 ? UInt8(random(64)) : bytes[bytes.count - distance]) }
            }
        }
        return Array(bytes.prefix(count))
    }

    private struct Made { var name: String, bytes: [UInt8], mode: UInt32 = 0o100644 }

    /// An archive with these, whatever their names are, as X51's zip makes it.
    private func make(_ files: [Made], effort: Int32 = 6) throws -> [UInt8] {
        let url = folder.appendingPathComponent("made-\(UUID().uuidString).zip"), descriptor = open(url.path, O_RDWR | O_CREAT | O_TRUNC, 0o644)
        defer { close(descriptor); try? FileManager.default.removeItem(at: url) }
        var archive = NewArchive()
        beginArchive(&archive, descriptor)
        for file in files {
            let source = folder.appendingPathComponent("source")
            try Data(file.bytes).write(to: source)
            let input = open(source.path, O_RDONLY)
            let problem = file.name.withCString { name in
                var about = ArchiveEntry()
                about.name = UnsafeMutablePointer(mutating: name)
                about.mode = file.mode
                about.moment = archiveMoment(1_790_000_000)
                return file.mode & 0o170000 == 0o100000 ? addToArchive(&archive, &about, input, effort) : addSmallToArchive(&archive, &about, file.bytes, UInt32(file.bytes.count))
            }
            close(input)
            try? FileManager.default.removeItem(at: source)
            XCTAssertEqual(problem, 0)
        }
        XCTAssertEqual(finishArchive(&archive), 0)
        forgetNewArchive(&archive)
        return [UInt8](try Data(contentsOf: url))
    }

    /// What is in an archive, and what was wrong with each file, or the first number for the archive itself.
    private func read(_ bytes: [UInt8]) -> (problem: Int32, files: [(name: String, problem: Int32, bytes: [UInt8])]) {
        var archive = Archive(), files: [(String, Int32, [UInt8])] = []
        return bytes.withUnsafeBufferPointer { buffer in
            let problem = openArchiveInMemory(&archive, buffer.baseAddress, buffer.count)
            for index in 0..<Int(archive.entryCount) {
                var entry = archive.entries[index]
                guard entry.size < 20_000_000 else { files.append((String(cString: entry.name), -1, [])); continue }
                var taken = [UInt8](repeating: 0, count: Int(entry.size) + 1)
                let wrong = takeIntoMemory(&archive, &entry, &taken)
                files.append((String(cString: entry.name), wrong, Array(taken.dropLast())))
            }
            closeArchive(&archive)
            return (problem, files)
        }
    }

    func testWhatIsPackedComesOutTheSame() throws {
        for effort in Int32(0)...9 {
            let files = (0..<24).map { Made(name: "\($0)", bytes: sample($0 % 6, $0 < 6 ? $0 : random($0 < 18 ? 3000 : 300_000))) }
            let made = try make(files, effort: effort), found = read(made)
            XCTAssertEqual(found.problem, 0)
            XCTAssertEqual(found.files.map(\.problem), files.map { _ in 0 }, "effort \(effort)")
            for (file, back) in zip(files, found.files) { XCTAssertTrue(file.bytes == back.bytes, "\(file.name), effort \(effort)") }
            // Never larger than as it is, but for the heads.
            XCTAssertLessThan(made.count, files.reduce(0) { $0 + $1.bytes.count } + files.count * 100 + 100)
        }
    }

    func testTheMacsProgramsUnderstandIt() throws {
        let text = [UInt8](try Data(contentsOf: Self.project.appendingPathComponent("README.md")))
        for effort: Int32 in [0, 1, 6, 9] {
            let files = [Made(name: "read me", bytes: text), Made(name: "folder é/", bytes: [], mode: 0o040755), Made(name: "folder é/any", bytes: sample(0, 100_000)), Made(name: "folder é/empty", bytes: []),
                         Made(name: "folder é/far", bytes: sample(4, 400_000)), Made(name: "link", bytes: Array("read me".utf8), mode: 0o120777)]
            let archive = folder.appendingPathComponent("x51.zip"), out = folder.appendingPathComponent("out")
            try Data(make(files, effort: effort)).write(to: archive)
            let tested = try start("/usr/bin/unzip", ["-t", archive.path])
            XCTAssertEqual(tested.status, 0, tested.output)
            try? FileManager.default.removeItem(at: out)
            let expanded = try start("/usr/bin/ditto", ["-x", "-k", archive.path, out.path])
            XCTAssertEqual(expanded.status, 0, expanded.output)
            for file in files where !file.name.hasSuffix("/") && file.name != "link" { XCTAssertTrue([UInt8](try Data(contentsOf: out.appendingPathComponent(file.name))) == file.bytes, file.name) }
            XCTAssertEqual(try FileManager.default.destinationOfSymbolicLink(atPath: out.appendingPathComponent("link").path), "read me")
        }
        // As small as the Mac's own makes it.
        try Data(text).write(to: folder.appendingPathComponent("read me"))
        try start("/usr/bin/zip", ["-q", "-9", "mac.zip", "read me"])
        XCTAssertLessThan(try make([Made(name: "read me", bytes: text)], effort: 9).count, try Data(contentsOf: folder.appendingPathComponent("mac.zip")).count + 200)
    }

    func testArchivesOfTheMacsProgramsAreRead() throws {
        let tree = folder.appendingPathComponent("tree/inner"), contents = (0..<6).map { sample($0, 50_000) }
        try FileManager.default.createDirectory(at: tree, withIntermediateDirectories: true)
        for (index, bytes) in contents.enumerated() { try Data(bytes).write(to: tree.appendingPathComponent("\(index)")) }
        try start("/usr/bin/ditto", ["-c", "-k", "--keepParent", "tree", "ditto.zip"])
        for level in ["-0", "-1", "-6", "-9"] { try start("/usr/bin/zip", ["-q", "-r", level, "zip\(level).zip", "tree"]) }
        try Data("#!/bin/sh\n".utf8 + Data(contentsOf: folder.appendingPathComponent("zip-6.zip"))).write(to: folder.appendingPathComponent("before.zip"))
        for name in ["ditto", "zip-0", "zip-1", "zip-6", "zip-9", "before"] {
            let found = read([UInt8](try Data(contentsOf: folder.appendingPathComponent(name + ".zip"))))
            XCTAssertEqual(found.problem, 0, name)
            for (index, bytes) in contents.enumerated() {
                let file = try XCTUnwrap(found.files.first { $0.name == "tree/inner/\(index)" }, name)
                XCTAssertEqual(file.problem, 0, name)
                XCTAssertTrue(file.bytes == bytes, "\(name), \(index)")
            }
        }
        try start("/usr/bin/zip", ["-q", "-r", "-P", "word", "secret.zip", "tree/inner/0"])
        XCTAssertEqual(read([UInt8](try Data(contentsOf: folder.appendingPathComponent("secret.zip")))).files.map(\.problem), [Int32(ArchiveNeedsPassword.rawValue)])
    }

    /// Of a damaged archive every file is either right or said to be wrong.
    func testDamageIsAlwaysNoticed() throws {
        let files = (0..<6).map { Made(name: "file \($0)", bytes: sample($0, 400 + random(4000))) }, whole = try make(files)
        var refused = 0
        for _ in 0..<3000 {
            var bytes = random(4) == 0 ? Array(whole.prefix(random(whole.count) + 1)) : whole
            for _ in 0..<1 + random(5) { bytes[random(3) == 0 ? max(0, bytes.count - 1 - random(500)) : random(bytes.count)] = UInt8(random(256)) }
            let found = read(bytes)
            if found.problem != 0 || found.files.contains(where: { $0.problem != 0 }) { refused += 1 }
            for file in found.files where file.problem == 0 { XCTAssertTrue(files.contains { $0.bytes == file.bytes } || file.bytes.isEmpty, "\(file.name) is wrong and nobody noticed") }
        }
        XCTAssertGreaterThan(refused, 2000)
    }

    /// X51 with these files in /Home, which belong to the desktop's user.
    private func computer(with files: [(name: String, bytes: [UInt8])], arcade: Bool = false) throws -> Mach5Computer {
        let home = folder.appendingPathComponent("Home")
        for file in files {
            let url = home.appendingPathComponent(file.name)
            try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data(file.bytes).write(to: url)
        }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        return try startedComputer(build: folder)
    }

    /// Names that lead out of the folder, and links that would.
    func testNothingIsPutOutsideOfTheFolder() throws {
        let evil = Array("evil".utf8), good = Array("good\n".utf8)
        let hostile = try make([Made(name: "../up", bytes: evil), Made(name: "/Home/root", bytes: evil), Made(name: "a/../../aside", bytes: evil), Made(name: "way", bytes: Array("/Home/target".utf8), mode: 0o120777),
                                Made(name: "way/through", bytes: evil), Made(name: "fine", bytes: good), Made(name: "./also//fine", bytes: good), Made(name: "suid", bytes: good, mode: 0o104755)])
        let through = try make([Made(name: "way/through", bytes: evil)]), over = try make([Made(name: "way", bytes: evil)])
        let computer = try computer(with: [("hostile.zip", hostile), ("through.zip", through), ("over.zip", over), ("target/kept", good)])
        let said = try output(of: "cd /Home; unzip -d box hostile.zip 2>&1; echo result $?", computer)
        for name in ["../up", "/Home/root", "a/../../aside"] { XCTAssertTrue(said.contains("unzip: \(name): that is no name in this folder"), said) }
        XCTAssertTrue(said.contains("result 1"), said)
        XCTAssertTrue(try output(of: "cat box/fine box/also/fine", computer).contains("good\ngood\n"))
        XCTAssertTrue(try output(of: "ls -l box/suid", computer).contains("-rwxr-xr-x"))
        // A link that is there already is not gone through either, and -o puts a file in its place, not in what it leads to.
        _ = try output(of: "rm -r box/way; ln -s /Home/target box/way", computer)
        XCTAssertTrue(try output(of: "unzip -o -d box through.zip 2>&1", computer).contains("it is a link, which nothing is put through"))
        _ = try output(of: "rm box/way; ln -s /Home/target/kept box/way; unzip -o -d box over.zip", computer)
        XCTAssertTrue(try output(of: "cat box/way target/kept", computer).contains("evilgood\n"))
        XCTAssertFalse(try output(of: "find /Home | grep -v box", computer).contains("through\n"))
        for name in ["up", "root", "aside", "target/through"] { XCTAssertTrue(try output(of: "ls /Home/\(name) 2>&1; ls /\(name) 2>&1", computer).components(separatedBy: "No such file").count == 3, name) }
        // All or nothing beside it.
        XCTAssertTrue(try output(of: "unzip -b hostile.zip 2>/dev/null; echo result $?; ls -a", computer).contains("result 1"))
        XCTAssertFalse(try output(of: "ls -a /Home", computer).contains("unfinished"))
    }

    func testFilesCompressesAndExpands() throws {
        let numbers = Array((0..<5000).map(String.init).joined(separator: "\n").utf8)
        let computer = try computer(with: [("Box/numbers", numbers), ("Box/deep/word", Array("word\n".utf8)), ("bad.zip", Array("no archive".utf8))])
        for title in ["Monitor", "Clock", "Terminal"] { let window = try window(title, computer); try click((window.x + 18, window.y + 16), computer) }
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        try click(icon(try place(of: "Box", computer)), computer)
        try press(0x0E, command: true, computer)        // K
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertTrue(try output(of: "unzip -t /Home/Box.zip", computer).contains("4 of 4 are right"))
        XCTAssertTrue(try output(of: "ls -l /Home/Box.zip", computer).contains(" 100 "), "it is not the desktop user's")
        // Opened it comes out beside it, under a name that is free, and nothing asks.
        try doubleClick(icon(try place(of: "Box.zip", computer)), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertTrue(try output(of: "cmp '/Home/Box/numbers' '/Home/Box 2/numbers' && cat '/Home/Box 2/deep/word'", computer).contains("\nword\n"))
        XCTAssertEqual(try windows(computer), [])
        // By the menu it is the same, with the one that is chosen.
        try click(icon(try place(of: "Box.zip", computer)), computer)
        try click(item(1, of: try menu("Files", computer)), computer)
        try click(item(11, of: try menu("File", computer)), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertTrue(try output(of: "cat '/Home/Box 3/deep/word'", computer).contains("\nword\n"))
        // One that is none says so and leaves nothing.
        try doubleClick(icon(try place(of: "bad.zip", computer)), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try windows(computer).count, 1)
        XCTAssertFalse(try output(of: "ls -a /Home", computer).contains("unfinished"))
    }

    /// A folder with chips becomes an archive in Arcade, and one is taken apart there.
    func testArcadeCompressesAndExpands() throws {
        let chip = Array("nobody's chip".utf8), archive = try make([Made(name: "Second/chip", bytes: chip)])
        let computer = try computer(with: [("Arcade/First/chip", chip), ("Arcade/zz.zip", archive)])
        try click(Self.dockSlots[8], computer)
        try computer.run(Mach5Computer.coreFrequency)
        func choose(_ letter: UInt32, _ row: Int) throws {
            try press(letter, computer)
            try click(item(1, of: try menu("Arcade", computer)), computer)
            try click(item(row, of: try menu("Game", computer)), computer)
            try computer.run(Mach5Computer.coreFrequency * 3)
            XCTAssertEqual(try title(inFront: computer), "Arcade")
        }
        try choose(0x09, 7)         // F, Compress Folder
        XCTAssertTrue(try output(of: "unzip -t /Home/Arcade/First.zip", computer).contains("2 of 2 are right"))
        try choose(0x1D, 6)         // Z, Expand Zip
        XCTAssertTrue(try output(of: "cat /Home/Arcade/Second/chip", computer).contains("nobody's chip"))
        let tree = try output(of: "/Apps/Arcade -t", computer)
        XCTAssertTrue(tree.contains("[First.zip]"), tree)
    }
}
