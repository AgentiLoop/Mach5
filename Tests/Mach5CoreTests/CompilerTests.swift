#if arch(arm64)
import XCTest
@testable import Mach5Core

/// cc, X51's C compiler: the program of this Mac, X51/Build/Arm64/cc, and the same as one of X51,
/// where it runs on the Arm64 Mach5.
final class CompilerTests: XCTestCase {
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private static let build = project.appendingPathComponent("X51/Build/Arm64")
    private var folder: URL!

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("cc-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder) }

    @discardableResult
    private func start(_ path: String, _ arguments: [String], in directory: URL? = nil) throws -> (status: Int32, output: String) {
        let process = Process(), output = Pipe()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.currentDirectoryURL = directory ?? folder
        process.standardOutput = output; process.standardError = output
        try process.run()
        let limit = DispatchWorkItem { process.terminate() }
        DispatchQueue.global().asyncAfter(deadline: .now() + 120, execute: limit)
        let data = output.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        limit.cancel()
        return (process.terminationStatus, String(decoding: data, as: UTF8.self).replacingOccurrences(of: "\r", with: ""))
    }

    private var compiler: String { Self.build.appendingPathComponent("cc").path }

    /// What X51's console said while `typed` was carried out, on a volume with these files in /Home.
    private func runX51(_ typed: String, files: [URL] = [], seconds: Double = 60) throws -> String {
        let program = folder.appendingPathComponent("Mach5"), root = folder.appendingPathComponent("Root"), disk = folder.appendingPathComponent("X51.img")
        if !FileManager.default.fileExists(atPath: program.path) {
            try FileManager.default.copyItem(at: Bundle(for: Self.self).bundleURL.deletingLastPathComponent().appendingPathComponent("Mach5"), to: program)
            XCTAssertEqual(try start("/usr/bin/codesign", ["--force", "--sign", "-", "--entitlements", Self.project.appendingPathComponent("Mach5.entitlements").path, program.path]).status, 0)
        }
        try? FileManager.default.removeItem(at: root)
        try FileManager.default.copyItem(at: Self.build.appendingPathComponent("Root"), to: root)
        for file in files { try FileManager.default.copyItem(at: file, to: root.appendingPathComponent("Home/\(file.lastPathComponent)")) }
        XCTAssertEqual(try start(program.path, ["create-volume", "--from", root.path, "--image", disk.path]).status, 0)
        let result = try start(program.path, ["run", "--rom", Self.build.appendingPathComponent("BootROM.bin").path, "--disk", disk.path, "--seconds", "\(seconds)", "--type", typed + "\\n"])
        XCTAssertEqual(result.status, 0, result.output)
        XCTAssertFalse(result.output.contains("panic"), result.output)
        return result.output
    }

    /// Hundreds of small results of the language, the same as clang's.
    func testTheLanguageIsUnderstoodAsByClang() throws {
        let made = try start("/usr/bin/make", ["-C", Self.project.appendingPathComponent("X51").path, "PROCESSOR=Arm64", "Build/Arm64/Tests/language-clang", "Build/Arm64/Tests/language-cc"])
        XCTAssertEqual(made.status, 0, made.output)
        let tests = Self.build.appendingPathComponent("Tests")
        let output = try runX51("cd /Home; ./language-clang > a; echo clang $?; ./language-cc > b; echo cc $?; cmp a b && echo they are alike; wc -l < a; shutdown",
                                files: ["language-clang", "language-cc"].map { tests.appendingPathComponent($0) })
        XCTAssertTrue(output.contains("\nclang 0\n") && output.contains("\ncc 0\n") && output.contains("\nthey are alike\n"), output)
    }

    /// In X51 cc makes itself out of its sources, and what comes out does the same again; and it makes
    /// the program that cc on this Mac makes.
    func testItCompilesItselfInX51() throws {
        let sources = Self.project.appendingPathComponent("X51/Compiler"), names = ["Generate", "Main", "Objects", "Parser", "Tokens"].map { $0 + ".c" }
        let made = try start(compiler, ["-o", folder.appendingPathComponent("mac").path] + names, in: sources)
        XCTAssertEqual(made.status, 0, made.output)
        XCTAssertEqual(made.output, "")
        let output = try runX51("cd /System/Sources/Compiler; cc -o /Home/first *.c; /Home/first -o /Home/second *.c; cmp /Home/first /Home/second && echo it is itself; cmp /Home/first /Home/mac && echo as on the Mac; shutdown",
                                files: [folder.appendingPathComponent("mac")])
        XCTAssertTrue(output.contains("\nit is itself\n"), output)
        XCTAssertTrue(output.contains("\nas on the Mac\n"), output)
    }

    /// All of X51's programs compile without a word, and X51 checks itself with those.
    func testX51RunsOnWhatItMakes() throws {
        let output = try runX51("mkdir /tmp/new; cd /tmp/new; for f in /System/Sources/Programs/*.c; do cc $f; done; cp * /System/Programs/; cmp ls /System/Programs/ls && echo in place; sh /System/Tests/system.sh; shutdown")
        XCTAssertTrue(output.contains("\nin place\n"), output)
        XCTAssertTrue(output.contains(" passed, 0 failed"), output)
        XCTAssertFalse(output.contains("warning:"), output)
    }

    func testTheExamplesAreMadeAndRunInX51() throws {
        let output = try runX51("cd /Home; cp /System/Examples/* .; cc hello.c && ./hello Ada; cc -c hello.c && cc -o other hello.o && ./other; cc Bounce.c; ./Bounce & sleep 2; windows; shutdown")
        XCTAssertTrue(output.contains("\nHello, Ada!\n") && output.contains("\nHello, world!\n"), output)
        XCTAssertTrue(output.contains("320x252   Bounce") || output.contains("   Bounce\n"), output)
    }

    func testMistakesAreSaidWithTheirPlace() throws {
        let mistakes: [(source: String, message: String)] = [
            ("int main(void) {\n    return total;\n}\n", "try.c:2: total is not declared"),
            ("int main(void) {\n    int x = 1\n    return x;\n}\n", "try.c:3: ; should be here"),
            ("#include <stdio.h>\nint main(void) { char *text = 5; return 0; }\n", "try.c:2: int does not fit into char * without a cast"),
            ("#include <string.h>\nint main(void) { return strlen(); }\n", "try.c:2: there are fewer arguments than the function takes"),
            ("struct Point { int x; };\nint main(void) { struct Point p; return p.y; }\n", "try.c:2: struct Point has no member y"),
            ("int main(void) { const int x = 1; x = 2; return x; }\n", "try.c:1: this is const and cannot be changed"),
            ("#include \"nothing.h\"\n", "try.c:1: there is no file nothing.h"),
            ("#if 1\nint main(void) { return 0; }\n", "try.c:1: the #endif for this is missing"),
            ("void missing(void);\nint main(void) { missing(); return 0; }\n", "cc: missing is used in try.c but defined nowhere"),
            ("int main(void) { goto away; }\n", "try.c:1: there is no label away"),
            ("int main(void) { switch (1) { case 1: case 1: return 0; } }\n", "try.c:1: this case is there already")
        ]
        for (source, message) in mistakes {
            try source.write(to: folder.appendingPathComponent("try.c"), atomically: true, encoding: .utf8)
            let result = try start(compiler, ["try.c"])
            XCTAssertEqual(result.status, 1, source)
            XCTAssertEqual(result.output, message + "\n")
            XCTAssertFalse(FileManager.default.fileExists(atPath: folder.appendingPathComponent("try").path))
        }
    }
}
#endif
