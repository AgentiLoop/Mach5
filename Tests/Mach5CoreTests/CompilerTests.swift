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
    private func runX51(_ typed: String, files: [URL] = [], seconds: Double = 60, processorCount: Int = 1) throws -> String {
        let program = folder.appendingPathComponent("Mach5"), root = folder.appendingPathComponent("Root"), disk = folder.appendingPathComponent("X51.img")
        if !FileManager.default.fileExists(atPath: program.path) {
            try FileManager.default.copyItem(at: Bundle(for: Self.self).bundleURL.deletingLastPathComponent().appendingPathComponent("Mach5"), to: program)
            XCTAssertEqual(try start("/usr/bin/codesign", ["--force", "--sign", "-", "--entitlements", Self.project.appendingPathComponent("Mach5.entitlements").path, program.path]).status, 0)
        }
        try? FileManager.default.removeItem(at: root)
        try FileManager.default.copyItem(at: Self.build.appendingPathComponent("Root"), to: root)
        for file in files { try FileManager.default.copyItem(at: file, to: root.appendingPathComponent("Home/\(file.lastPathComponent)")) }
        XCTAssertEqual(try start(program.path, ["create-volume", "--from", root.path, "--image", disk.path]).status, 0)
        let result = try start(program.path, ["run", "--rom", Self.build.appendingPathComponent("BootROM.bin").path, "--disk", disk.path, "--seconds", "\(seconds)", "--type", typed + "\\n",
                                              "--processors", "\(processorCount)"])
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

    /// OpenGL ES for programs, compiled in X51, with Facet and without. ANGLE has nothing to say against the same program (Tests/angle.sh).
    func testProgramsDrawInSpace() throws {
        let output = try runX51("cd /Home; cp /System/Examples/Cube.c .; cc Cube.c && ./Cube & sleep 3; windows; shutdown")
        XCTAssertTrue(output.contains("   Cube\n"), output)
        XCTAssertFalse(output.contains("warning"), output)
        try saysTheSameWithoutFacet("space")
    }
    /// The same of compute shaders.
    func testProgramsCalculateInSpace() throws { try saysTheSameWithoutFacet("compute") }

    /// The Dreamcast's processor, made by X51's own compiler.
    func testTheSH4IsTheSameInX51() throws {
        let folder = Self.project.appendingPathComponent("X51/SH4")
        let output = try runX51("cd /Home; cc cases.c SH4.c && ./cases; shutdown", files: [Self.project.appendingPathComponent("Tests/SH4/cases.c")] + ["SH4.c", "SH4.h", "Floats.h"].map { folder.appendingPathComponent($0) })
        XCTAssertFalse(output.contains("DIFF"), output)
        XCTAssertTrue(output.contains("\nsh4 done\n"), output)
    }

    /// Facet3D, which has no OpenGL in it and needs a GPU; without one it says so.
    func testProgramsDrawWithFacet3D() throws {
        let output = try runX51("cd /Home; cc facet3d.c && ./facet3d; echo with $?; export X51_NO_FACET=1; ./facet3d; echo without $?; shutdown", files: [Self.project.appendingPathComponent("Tests/Compiler/facet3d.c")])
        XCTAssertFalse(output.contains("DIFF") || output.contains("warning"), output)
        XCTAssertTrue(output.contains("\nfacet3d done\nwith 0\n"), output)
        XCTAssertTrue(output.contains("\nthere is no GPU here\nfacet3d done\nwithout 0\n"), output)
        XCTAssertTrue(output.contains(" 0 commands not done"), output)
    }

    /// Desktop OpenGL: what Apple's draws (Tests/opengl.sh).
    func testProgramsUseDesktopOpenGL() throws {
        let tests = Self.project.appendingPathComponent("Tests")
        let output = try runX51("cd /Home; for how in with without; do ./desktop 2> $how; echo $how $?; export X51_NO_FACET=1; done; cat with without; shutdown", files: [try made("desktop")], seconds: 100)
        let parts = output.components(separatedBy: "desktop done\n")
        guard parts.count >= 3 else { return XCTFail(output) }
        XCTAssertTrue(output.contains("X51, Facet, 2.1 (X51)\nX51, on the processor, 2.1 (X51)\n"), output)
        XCTAssertTrue(output.contains(" 0 commands not done"), output)
        for (name, part) in zip(["Facet", "processor"], parts) {
            let file = folder.appendingPathComponent(name)
            try (part + "desktop done\n").write(to: file, atomically: true, encoding: .utf8)
            let compared = try start(tests.appendingPathComponent("opengl.sh").path, ["compare", file.path])
            XCTAssertEqual(compared.output, "", name)
            XCTAssertEqual(compared.status, 0)
        }
    }
    /// The Arm64 Mach5 with two and with four processors: processes and threads work at the same time on all of them,
    /// and make of it what one makes.
    func testSeveralProcessorsWorkAtOnceOnTheMach5() throws {
        let programs = try ["processors", "threads", "together"].map(made)
        for count in [2, 4] {
            let output = try runX51("cd /Home; ./processors && ./processors; ./threads && ./threads; export X51_NO_FACET=1; ./together; verify; shutdown", files: programs, seconds: 120, processorCount: count)
            XCTAssertEqual(output.components(separatedBy: "\n\(count) processors\n").count, 5, output)
            XCTAssertEqual(output.components(separatedBy: "\nall right\n").count, 5, output)
            XCTAssertTrue(output.contains(RaspberryPiTests.drawnTogether) && output.contains(RaspberryPiTests.calculatedTogether), output)
            XCTAssertTrue(output.contains("0 damaged blocks, 0 wrong name counts, 0 bad directory entries"), output)
        }
    }

    /// Programs and pictures get all of it, whichever comes first.
    func testAllMemoryIsForProgramsAndPictures() throws {
        let output = try runX51("cd /Home; ./memory; verify; shutdown", files: [try made("memory")], seconds: 120, processorCount: 4)
        XCTAssertTrue(output.contains("\n4096 MB of memory for all\n") && output.contains("\nall right\n"), output)
        XCTAssertTrue(output.contains("0 damaged blocks, 0 wrong name counts, 0 bad directory entries"), output)
    }

    /// Threads take turns there; on several processors they are in RaspberryPiTests and above.
    func testThreadsWorkOnOneProcessor() throws {
        let output = try runX51("cd /Home; ./threads; ./drawing; export X51_NO_FACET=1; ./together; shutdown", files: [try made("threads"), try made("drawing"), try made("together")], seconds: 60)
        XCTAssertEqual(output.components(separatedBy: "\nall right\n").count, 3, output)
        XCTAssertTrue(output.contains("\n1 processors\n"), output)
        for line in RaspberryPiTests.drawnByLists { XCTAssertTrue(output.contains(line), output) }
        XCTAssertTrue(output.contains(RaspberryPiTests.drawnTogether) && output.contains(RaspberryPiTests.calculatedTogether), output)
    }

    /// A page of ct.gokart.games with its menu's leavings had no room for the city, with 2 GB free.
    func testLargeThingsFindRoomWhenTheHeapIsFullOfGaps() throws {
        let output = try runX51("cd /Home; ./large; shutdown", files: [try made("large")], seconds: 60)
        XCTAssertTrue(output.contains("\nall right\n"), output)
    }

    /// One of Tests/Compiler, by the cc of this Mac.
    private func made(_ name: String) throws -> URL {
        let program = folder.appendingPathComponent(name), result = try start(compiler, ["-o", program.path, Self.project.appendingPathComponent("Tests/Compiler/\(name).c").path])
        XCTAssertEqual(result.output, "")
        return program
    }

    private func saysTheSameWithoutFacet(_ name: String) throws {
        let source = Self.project.appendingPathComponent("Tests/Compiler/\(name).c")
        let output = try runX51("cd /Home; cc \(name).c && ./\(name); echo with $?; export X51_NO_FACET=1; ./\(name); echo without $?; shutdown", files: [source])
        XCTAssertFalse(output.contains("DIFF") || output.contains("warning"), output)
        XCTAssertTrue(output.contains("\nX51, Facet\n\(name) done\nwith 0\n"), output)
        XCTAssertTrue(output.contains("\nX51, on the processor\n\(name) done\nwithout 0\n"), output)
        XCTAssertTrue(output.contains(" 0 commands not done"), output)
    }

    /// A driver made in X51 is the one this Mac makes. The kernel takes it in, its device is used, and
    /// all of it goes again.
    func testADriverIsMadeLoadedAndRemovedInX51() throws {
        let made = try start(compiler, ["-driver", "-o", folder.appendingPathComponent("mac.driver").path, Self.project.appendingPathComponent("X51/Files/System/Examples/note.c").path])
        XCTAssertEqual(made.status, 0, made.output)
        let output = try runX51("cd /Home; cc -driver /System/Examples/note.c; cmp note.driver mac.driver && echo as on the Mac; driver load note.driver; echo keep this > /dev/note; cat /dev/note; "
            + "driver load note.driver; (sleep 1) < /dev/note & sleep 0.1; driver remove note; wait; driver remove note && echo removed; cat /dev/note; driver load Welcome.txt; "
            + "driver load /System/Drivers/light.driver; driver; verify; shutdown", files: [folder.appendingPathComponent("mac.driver")])
        for line in ["as on the Mac", "keep this", "driver: note.driver: Already exists", "driver: note: In use", "removed", "/dev/note: No such file or directory",
                     "driver: Welcome.txt: Not a program X51 can run", "driver: /System/Drivers/light.driver: Not supported", "0 damaged blocks, 0 wrong name counts, 0 bad directory entries"] {
            XCTAssertTrue(output.contains("\n\(line)\n"), "\(line):\n\(output)")
        }
        XCTAssertFalse(output.contains("DEVICES"), "a driver is still there: \(output)")
    }

    /// The owner's drivers are loaded at the start; one that stops X51 then is left out the next time.
    func testADriverThatStopsX51IsLeftOutTheNextTime() throws {
        try "#include \"Driver.h\"\nint startDriver(void) { *(volatile uint32_t *)deviceMemory(0x900000000) = 1; return 0; }\n".write(to: folder.appendingPathComponent("bad.c"), atomically: true, encoding: .utf8)
        XCTAssertEqual(try start(compiler, ["-driver", "bad.c"]).output, "")
        XCTAssertEqual(try start(compiler, ["-driver", Self.project.appendingPathComponent("X51/Files/System/Examples/note.c").path]).output, "")
        _ = try runX51("mkdir /Home/Drivers; mv /Home/*.driver /Home/Drivers; shutdown", files: ["bad.driver", "note.driver"].map { folder.appendingPathComponent($0) })
        func startAgain(_ typed: String, seconds: Int) throws -> String {
            try start(folder.appendingPathComponent("Mach5").path, ["run", "--rom", Self.build.appendingPathComponent("BootROM.bin").path, "--disk", folder.appendingPathComponent("X51.img").path, "--seconds", "\(seconds)", "--type", typed + "\\n"]).output
        }
        let stopped = try startAgain("", seconds: 2)
        XCTAssertTrue(stopped.contains("The driver bad did this") && stopped.contains("panic"), stopped)
        let again = try startAgain("sleep 1; echo works > /dev/note; cat /dev/note; shutdown", seconds: 20)
        XCTAssertTrue(again.contains("bad.driver is left out") && again.contains("\nworks\n"), again)
        XCTAssertFalse(again.contains("panic"), again)
    }

    func testMistakesInDriversAreSaid() throws {
        let mistakes: [(source: String, message: String)] = [
            ("#include \"Driver.h\"\nint stopDriver(void) { return 0; }\n", "cc: a driver needs a function startDriver"),
            ("#include \"Driver.h\"\nstatic double half = 0.5;\nint startDriver(void) {\n    return half * 4 > 1;\n}\n", "try.c:4: a driver cannot use floating point"),
            ("#include \"Driver.h\"\nint puts(const char *text);\nint startDriver(void) { return puts(\"x\"); }\n", "cc: puts is used in try.c but defined nowhere")
        ]
        for (source, message) in mistakes {
            try source.write(to: folder.appendingPathComponent("try.c"), atomically: true, encoding: .utf8)
            let result = try start(compiler, ["-driver", "try.c"])
            XCTAssertEqual(result.status, 1, source)
            XCTAssertEqual(result.output, message + "\n")
        }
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
