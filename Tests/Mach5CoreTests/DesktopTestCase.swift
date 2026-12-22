import XCTest
@testable import Mach5Core

/// X51's desktop used as a person would: by the display, the keyboard and the mouse. The
/// `windows` command, run on the serial console, tells where the windows are.
class DesktopTestCase: XCTestCase {
    struct ListedWindow: Equatable {
        var isFocused: Bool, number: Int, group: Int, x: Int, y: Int, width: Int, height: Int, title: String
        var right: Int { x + width }
        var bottom: Int { y + height }
        /// A place on the title button.
        var handle: (x: Int, y: Int) { (x + width / 2, y + 16) }
    }

    var disk: URL?

    override func tearDown() { if let disk { try? FileManager.default.removeItem(at: disk) } }

    func startedComputer() throws -> Mach5Computer {
        let build = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("X51/Build")
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: build.appendingPathComponent("X51.img"), to: copy)
        disk = copy
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: build.appendingPathComponent("BootROM.bin"))))
        try computer.storage.attach(image: copy)
        computer.compilesBlocks = true
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor", "Terminal"])
        return computer
    }

    /// What a command prints on the serial console.
    func output(of command: String, _ computer: Mach5Computer) throws -> String {
        let start = computer.console.transcript.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<500 {
            try computer.run(Mach5Computer.coreFrequency / 100)
            let text = String(decoding: computer.console.transcript[start...], as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
        }
        XCTFail("\(command) did not finish:\n\(computer.console.transcriptText.suffix(2000))")
        return ""
    }

    func windows(_ computer: Mach5Computer, menus: Bool = false) throws -> [ListedWindow] {
        try output(of: menus ? "windows -m" : "windows", computer).split(separator: "\n").compactMap { line in
            let fields = line.dropFirst().split(separator: " ", maxSplits: 4).map(String.init)
            let numbers = fields.prefix(4).flatMap { $0.split(whereSeparator: { ",x".contains($0) }) }.compactMap { Int($0) }
            guard numbers.count == 6, fields.count == 5 else { return nil }
            return ListedWindow(isFocused: line.hasPrefix("*"), number: numbers[0], group: numbers[1], x: numbers[2], y: numbers[3], width: numbers[4], height: numbers[5], title: fields[4].trimmingCharacters(in: .whitespaces))
        }
    }

    func window(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer).first { $0.title == title }, "there is no window \(title)")
    }

    func menu(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer, menus: true).first { $0.title == title }, "there is no menu \(title)")
    }

    func menuTitles(_ computer: Mach5Computer) throws -> Set<String> { Set(try windows(computer, menus: true).map(\.title)) }

    /// The middle of a menu's item, counted from 0.
    func item(_ row: Int, of menu: ListedWindow) -> (x: Int, y: Int) { (menu.x + 40, menu.y + 26 + row * 24 + 12) }

    func click(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try computer.click(x: place.x, y: place.y)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    /// Drags a window by its title so that its corner comes to (x, y), or where that snaps to.
    func move(_ title: String, toX x: Int, y: Int, button: UInt32 = 0, _ computer: Mach5Computer) throws {
        let window = try window(title, computer), handle = window.handle
        try computer.dragPointer(from: handle, to: (handle.x + x - window.x, handle.y + y - window.y), button: button)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    func picture(_ computer: Mach5Computer) -> [UInt8] {
        var pixels = [UInt8](repeating: 0, count: computer.display.width * computer.display.height * 4)
        computer.display.copyPicture(into: &pixels)
        return pixels
    }

    func part(_ picture: [UInt8], x: Int, y: Int, width: Int, height: Int) -> [UInt8] {
        (y..<y + height).flatMap { row in picture[(row * 1280 + x) * 4 ..< (row * 1280 + x + width) * 4] }
    }

    // The dock: Clock, Files, Monitor and Terminal in the order of use, then the power switch.

    static let dockSlots = [489, 561, 633, 705, 791].map { (x: $0, y: 745) }

    func title(inFront computer: Mach5Computer) throws -> String? { try windows(computer).first(where: \.isFocused)?.title }

    /// The windows the dock's places lead to, found by clicking each; every program must be
    /// running. Files answers with the folder Home.
    func dockOrder(_ computer: Mach5Computer) throws -> [String] {
        try Self.dockSlots.prefix(4).map { slot in
            try click(slot, computer)
            return try XCTUnwrap(try title(inFront: computer))
        }
    }
}
