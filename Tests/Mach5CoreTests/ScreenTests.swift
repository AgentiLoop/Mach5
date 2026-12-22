import XCTest
@testable import Mach5Core

/// X51's screen used as a person would: by the display, the keyboard and the mouse alone.
final class ScreenTests: XCTestCase {
    private var disk: URL?

    override func tearDown() { if let disk { try? FileManager.default.removeItem(at: disk) } }

    private func startedComputer() throws -> Mach5Computer {
        let build = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("X51/Build")
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: build.appendingPathComponent("X51.img"), to: copy)
        disk = copy
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: build.appendingPathComponent("BootROM.bin"))))
        try computer.storage.attach(image: copy)
        computer.compilesBlocks = true
        try computer.run(Mach5Computer.coreFrequency)
        return computer
    }

    private func picture(_ computer: Mach5Computer) -> [UInt8] {
        var pixels = [UInt8](repeating: 0, count: computer.display.width * computer.display.height * 4)
        computer.display.copyPicture(into: &pixels)
        return pixels
    }

    /// The part of the picture `width` × `height` at (x, y).
    private func part(_ picture: [UInt8], x: Int, y: Int, width: Int, height: Int) -> [UInt8] {
        (y..<y + height).flatMap { row in picture[(row * 1280 + x) * 4 ..< (row * 1280 + x + width) * 4] }
    }

    func testKeysReachTheShellInTheWindow() throws {
        let computer = try startedComputer()
        let before = picture(computer)
        XCTAssertGreaterThan(Set(before).count, 50, "the display is blank")
        try computer.typeOnKeyboard("echo \"Typed: ~!@#$%^&*()_+{}|:<>?[];',./-=\" > keys; cat keys\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertNotEqual(picture(computer), before)
        computer.console.type("echo [$(cat /Home/keys)]; stat /Home/keys\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertTrue(computer.console.transcriptText.contains("[Typed: ~!@#$%^&*()_+{}|:<>?[];',./-=]"), computer.console.transcriptText)
        XCTAssertTrue(computer.console.transcriptText.contains("user 100"), "the window's shell is not the desktop user's")
    }

    func testTheMouseMovesThePointerAndTheWindow() throws {
        let computer = try startedComputer()
        computer.input.movePointer(x: 20, y: 20)
        try computer.run(Mach5Computer.coreFrequency / 20)
        let before = picture(computer)
        computer.input.movePointer(x: 60, y: 30)
        try computer.run(Mach5Computer.coreFrequency / 20)
        let moved = picture(computer)
        XCTAssertNotEqual(part(moved, x: 20, y: 20, width: 12, height: 12), part(before, x: 20, y: 20, width: 12, height: 12))
        XCTAssertNotEqual(part(moved, x: 60, y: 30, width: 12, height: 12), part(before, x: 60, y: 30, width: 12, height: 12))

        // Everything in the window goes with its title, and only then.
        let text = part(moved, x: 300, y: 150, width: 200, height: 60)
        try computer.dragPointer(from: (640, 400), to: (700, 430))
        XCTAssertEqual(part(picture(computer), x: 300, y: 150, width: 200, height: 60), text)
        try computer.dragPointer(from: (640, 105), to: (560, 155))
        XCTAssertEqual(part(picture(computer), x: 220, y: 200, width: 200, height: 60), text)
    }

    func testTheWheelShowsWhatHasScrolledAway() throws {
        let computer = try startedComputer()
        computer.input.movePointer(x: 5, y: 5)
        try computer.typeOnKeyboard("seq 300\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        // Rows of text, away from the caret at the bottom.
        func text() -> [UInt8] { part(picture(computer), x: 210, y: 160, width: 300, height: 400) }
        let atEnd = text()
        computer.input.scroll(lines: -40)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertNotEqual(text(), atEnd)
        computer.input.scroll(lines: 40)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(text(), atEnd)
    }

    func testTheShellComesBackAfterExit() throws {
        let computer = try startedComputer()
        try computer.typeOnKeyboard("exit\n")
        try computer.run(Mach5Computer.coreFrequency)
        try computer.typeOnKeyboard("echo again > keys\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        computer.console.type("echo [$(cat /Home/keys)]\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertTrue(computer.console.transcriptText.contains("[again]"), computer.console.transcriptText)
    }
}
