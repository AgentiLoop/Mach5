import XCTest

/// The Dreamcast's processor, X51/SH4, on this Mac: what the manual says, and thousands of random programs as QEMU does them.
final class SH4Tests: XCTestCase {
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private var folder = URL(fileURLWithPath: "/")

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("SH4Tests-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder) }

    private func start(_ words: [String]) throws -> (status: Int32, output: String) {
        let process = Process(), pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        process.environment = ProcessInfo.processInfo.environment.merging(["PATH": "/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin"]) { $1 }
        process.arguments = words
        process.standardOutput = pipe
        process.standardError = pipe
        try process.run()
        let output = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        return (process.terminationStatus, output)
    }
    private func make(_ name: String) throws -> String {
        let program = folder.appendingPathComponent(name).path, processor = Self.project.appendingPathComponent("X51/SH4").path
        let made = try start(["clang", "-std=c11", "-O2", "-fsanitize=undefined", "-I" + processor, "-o", program, Self.project.appendingPathComponent("Tests/SH4/\(name).c").path, processor + "/SH4.c"])
        XCTAssertEqual(made.status, 0, made.output)
        return program
    }

    func testItDoesWhatTheManualSays() throws {
        XCTAssertEqual(try start([try make("cases")]).output, "sh4 done\n")
    }

    func testRandomProgramsDoTheSameAsInQEMU() throws {
        guard try start(["qemu-system-sh4", "--version"]).status == 0 else { throw XCTSkip("brew install qemu") }
        _ = try make("run")
        let result = try start(["python3", Self.project.appendingPathComponent("Tests/SH4/programs.py").path, folder.path, "\(Int.random(in: 1...1_000_000))", "6"])
        XCTAssertEqual(result.status, 0, result.output)
    }
}
