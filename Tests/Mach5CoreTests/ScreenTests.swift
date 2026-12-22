import XCTest
@testable import Mach5Core

/// X51's desktop used as a person would: by the display, the keyboard and the mouse. The
/// `windows` command, run on the serial console, tells where the windows are.
final class ScreenTests: XCTestCase {
    private struct ListedWindow: Equatable {
        var isFocused: Bool, number: Int, group: Int, x: Int, y: Int, width: Int, height: Int, title: String
        var right: Int { x + width }
        var bottom: Int { y + height }
        /// A place on the title button.
        var handle: (x: Int, y: Int) { (x + width / 2, y + 16) }
    }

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
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Apps", "Clock", "Monitor", "Terminal"])
        return computer
    }

    /// What a command prints on the serial console.
    private func output(of command: String, _ computer: Mach5Computer) throws -> String {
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

    private func windows(_ computer: Mach5Computer, menus: Bool = false) throws -> [ListedWindow] {
        try output(of: menus ? "windows -m" : "windows", computer).split(separator: "\n").compactMap { line in
            let fields = line.dropFirst().split(whereSeparator: { " ,x".contains($0) }).map(String.init)
            let numbers = fields.prefix(6).compactMap(Int.init)
            guard numbers.count == 6, fields.count >= 7 else { return nil }
            return ListedWindow(isFocused: line.hasPrefix("*"), number: numbers[0], group: numbers[1], x: numbers[2], y: numbers[3], width: numbers[4], height: numbers[5], title: fields[6...].joined(separator: " "))
        }
    }

    private func window(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer).first { $0.title == title }, "there is no window \(title)")
    }

    private func menu(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer, menus: true).first { $0.title == title }, "there is no menu \(title)")
    }

    private func menuTitles(_ computer: Mach5Computer) throws -> Set<String> { Set(try windows(computer, menus: true).map(\.title)) }

    /// The middle of a menu's item, counted from 0.
    private func item(_ row: Int, of menu: ListedWindow) -> (x: Int, y: Int) { (menu.x + 40, menu.y + 26 + row * 24 + 12) }

    private func click(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try computer.click(x: place.x, y: place.y)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    /// Drags a window by its title so that its corner comes to (x, y), or where that snaps to.
    private func move(_ title: String, toX x: Int, y: Int, button: UInt32 = 0, _ computer: Mach5Computer) throws {
        let window = try window(title, computer), handle = window.handle
        try computer.dragPointer(from: handle, to: (handle.x + x - window.x, handle.y + y - window.y), button: button)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    private func picture(_ computer: Mach5Computer) -> [UInt8] {
        var pixels = [UInt8](repeating: 0, count: computer.display.width * computer.display.height * 4)
        computer.display.copyPicture(into: &pixels)
        return pixels
    }

    private func part(_ picture: [UInt8], x: Int, y: Int, width: Int, height: Int) -> [UInt8] {
        (y..<y + height).flatMap { row in picture[(row * 1280 + x) * 4 ..< (row * 1280 + x + width) * 4] }
    }

    func testKeysReachTheShellInTheWindow() throws {
        let computer = try startedComputer()
        XCTAssertGreaterThan(Set(picture(computer)).count, 50, "the display is blank")
        XCTAssertTrue(try window("Terminal", computer).isFocused)
        try computer.typeOnKeyboard("echo \"Typed: ~!@#$%^&*()_+{}|:<>?[];',./-=\" > keys\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertTrue(try output(of: "cat /Home/keys", computer).contains("Typed: ~!@#$%^&*()_+{}|:<>?[];',./-="))
        XCTAssertTrue(try output(of: "stat /Home/keys", computer).contains("user 100"), "the window's shell is not the desktop user's")
    }

    func testAWindowMovesWithItsPictureByItsTitleAlone() throws {
        let computer = try startedComputer()
        let before = try window("Terminal", computer)
        // Rows of the shell's window, away from the caret.
        func text(_ window: ListedWindow) -> [UInt8] { part(picture(computer), x: window.x + 8, y: window.y + 80, width: 300, height: 200) }
        try computer.typeOnKeyboard("ls /System/Programs; ls -l /\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        let shown = text(before)
        try computer.dragPointer(from: (before.x + 200, before.y + 200), to: (before.x + 320, before.y + 260))
        XCTAssertEqual(try window("Terminal", computer), before)
        try move("Terminal", toX: before.x + 57, y: before.y + 83, computer)
        let after = try window("Terminal", computer)
        XCTAssertEqual([after.x, after.y], [before.x + 57, before.y + 83])
        XCTAssertEqual(text(after), shown)
    }

    func testWindowsSnapToEveryEdgeOfTheScreen() throws {
        let computer = try startedComputer()
        do {
            let title = "Monitor"
            let size = try window(title, computer)
            for (x, y, wantedX, wantedY) in [(9, 300, 0, 300), (300, 11, 300, 0), (1280 - size.width - 8, 380, 1280 - size.width, 380),
                                             (500, 800 - size.height + 10, 500, 800 - size.height), (-7, 800 - size.height - 6, 0, 800 - size.height)] {
                // Alone on the screen's edges: the others are out of the way or far from these places.
                for other in ["Clock", "Terminal"] where try windows(computer).contains(where: { $0.title == other }) {
                    try computer.click(x: try window(other, computer).x + 18, y: try window(other, computer).y + 16)
                    try computer.run(Mach5Computer.coreFrequency / 2)
                }
                try move(title, toX: x, y: y, computer)
                let moved = try window(title, computer)
                XCTAssertEqual([moved.x, moved.y], [wantedX, wantedY], "moved to \(x), \(y)")
            }
        }
    }

    func testWindowsSnapTogetherMoveTogetherAndPart() throws {
        let computer = try startedComputer()
        try computer.click(x: try window("Monitor", computer).x + 18, y: try window("Monitor", computer).y + 16)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Monitor" }, "the close button did not close")
        try move("Terminal", toX: 290, y: 150, computer)
        let terminal = try window("Terminal", computer)
        let size = try window("Clock", computer)

        // On each side in turn, near but not exactly in place; tops or left edges fall in line.
        for (x, y, wantedX, wantedY) in [(terminal.right + 9, terminal.y - 8, terminal.right, terminal.y), (terminal.x - size.width - 10 , terminal.y + 7, terminal.x - size.width, terminal.y),
                                         (terminal.x + 6, terminal.bottom - 9, terminal.x, terminal.bottom), (terminal.x + 100, terminal.bottom + 12, terminal.x + 100, terminal.bottom)] {
            try move("Clock", toX: x, y: y, button: 1, computer)
            let clock = try window("Clock", computer)
            XCTAssertEqual([clock.x, clock.y], [wantedX, wantedY], "moved to \(x), \(y)")
            XCTAssertEqual(clock.group, terminal.number < clock.number ? terminal.number : clock.number)
            XCTAssertEqual(try window("Terminal", computer).group, clock.group)
        }

        // Either takes the other along.
        try move("Terminal", toX: 360, y: 61, computer)
        XCTAssertEqual(try window("Terminal", computer).x, 360)
        XCTAssertEqual(try window("Clock", computer).x, 460)
        XCTAssertEqual(try window("Clock", computer).y, try window("Terminal", computer).bottom)
        try move("Clock", toX: 470, y: try window("Clock", computer).y + 30, computer)
        XCTAssertEqual(try window("Terminal", computer).x, 370)

        // The rings at the end of the title part them.
        let joined = try window("Clock", computer)
        try computer.click(x: joined.right - 19, y: joined.y + 16)
        try computer.run(Mach5Computer.coreFrequency / 2)
        let parted = try window("Clock", computer)
        XCTAssertNotEqual(parted.group, try window("Terminal", computer).group)
        XCTAssertGreaterThan(parted.y, joined.y)
        try move("Clock", toX: 40, y: 500, computer)
        XCTAssertEqual(try window("Terminal", computer).x, 370)
    }

    func testAWindowIsResizedByItsCorner() throws {
        let computer = try startedComputer()
        let before = try window("Terminal", computer)
        try computer.dragPointer(from: (before.right - 6, before.bottom - 6), to: (before.right - 126, before.bottom + 74))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let after = try window("Terminal", computer)
        XCTAssertEqual([after.x, after.y, after.width, after.height], [before.x, before.y, before.width - 120, before.height + 80])
        try computer.typeOnKeyboard("echo resized > size\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertTrue(try output(of: "cat /Home/size", computer).contains("resized\n"))
        // Far too small: the program decides how small it can be.
        try computer.dragPointer(from: (after.right - 6, after.bottom - 6), to: (after.x + 20, after.y + 40))
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertGreaterThan(try window("Terminal", computer).width, 180)
    }

    func testProgramsStartFromTheLauncherAndEndWithTheirWindows() throws {
        let computer = try startedComputer()
        let launcher = try window("Apps", computer)
        // Clock, Monitor, Terminal: the third button.
        try computer.click(x: launcher.x + 60, y: launcher.y + 32 + 8 + 2 * 42 + 17)
        try computer.run(Mach5Computer.coreFrequency)
        let opened = try windows(computer).filter { $0.title == "Terminal" }
        XCTAssertEqual(opened.count, 2)
        XCTAssertEqual(opened.filter(\.isFocused).count, 1)
        try computer.typeOnKeyboard("exit\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 1)

        // A program that is killed takes its window with it, and the desktop goes on.
        let monitor = try output(of: "ps | grep Monitor", computer).split(separator: "\n").first { $0.contains("asleep") }
        let process = try XCTUnwrap(monitor?.split(separator: " ").first)
        _ = try output(of: "kill -9 \(process)", computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Apps", "Clock", "Terminal"])
    }

    func testTheWheelShowsWhatHasScrolledAway() throws {
        let computer = try startedComputer()
        let terminal = try window("Terminal", computer)
        computer.input.movePointer(x: terminal.x + 400, y: terminal.y + 60)
        try computer.typeOnKeyboard("seq 300\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        // Rows of text, away from the caret at the bottom.
        func text() -> [UInt8] { part(picture(computer), x: terminal.x + 8, y: terminal.y + 40, width: 300, height: 350) }
        let atEnd = text()
        computer.input.scroll(lines: -40)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertNotEqual(text(), atEnd)
        computer.input.scroll(lines: 40)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(text(), atEnd)
    }

    // Terminal's main menu: Info, Shell (New Terminal, Interrupt, Close), View (Clear, Large Text), Quit.

    func testMenusOpenAndTheirItemsWork() throws {
        let computer = try startedComputer()
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        let main = try menu("Terminal", computer)
        try click(item(1, of: main), computer)
        let shell = try menu("Shell", computer)
        XCTAssertEqual([shell.x, shell.y], [main.right, main.y + 24])
        XCTAssertTrue(try window("Terminal", computer).isFocused, "a menu took the keys away")
        // Another menu takes its place; the same item again closes it.
        try click(item(2, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "View"])
        try click(item(2, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        // Press, through to an item of the next menu, and let go.
        try computer.dragPointer(from: item(1, of: main), to: item(0, of: shell))
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 2)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        // An open menu goes away when something else is clicked.
        try click(item(1, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "Shell"])
        try click((640, 790), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        try click(item(0, of: main), computer)
        try click(item(0, of: menu("Info", computer)), computer)
        XCTAssertTrue(try window("About Terminal", computer).isFocused)
    }

    func testKeysWithCommandPerformMenuItems() throws {
        let computer = try startedComputer()
        func press(_ usage: UInt32) throws {
            computer.input.key(usage: usage, down: true, modifiers: 8)
            computer.input.key(usage: usage, down: false, modifiers: 8)
            try computer.run(Mach5Computer.coreFrequency)
        }
        try press(0x11) // n
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 2)
        try press(0x1A) // w
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 1)
        try press(0x1D) // z: no item, and no letter for the shell either
        try computer.typeOnKeyboard("echo fine > keys\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertTrue(try output(of: "cat /Home/keys", computer).contains("fine\n"))
    }

    func testATornOffMenuStaysAndComesBack() throws {
        let computer = try startedComputer()
        let main = try menu("Terminal", computer)
        try click(item(1, of: main), computer)
        let attached = try menu("Shell", computer)
        // Pressing its title without moving leaves it hanging.
        try click((attached.x + 30, attached.y + 13), computer)
        try click(item(1, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])

        try click(item(1, of: main), computer)
        try computer.dragPointer(from: (attached.x + 30, attached.y + 13), to: (430, 653))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let torn = try menu("Shell", computer)
        XCTAssertEqual([torn.x, torn.y], [400, 640])
        // It stays while the main menu shows others, and its items work without closing it.
        try click(item(2, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "Shell", "View"])
        try click(item(0, of: torn), computer)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 2)
        // The new Terminal remembers where the menu was put. Menus belong to the program in front.
        XCTAssertEqual(try windows(computer, menus: true).filter { $0.title == "Shell" }.map { [$0.x, $0.y] }, [[400, 640]])
        try click(window("Clock", computer).handle, computer)
        XCTAssertEqual(try menuTitles(computer), ["Clock"])
        try click((800, 530), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "Shell"])
        // Its dot puts it away for good.
        try click((torn.right - 15, torn.y + 13), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        XCTAssertFalse(try output(of: "attr /Home/.desktop/Terminal", computer).contains("menu.Shell"))
    }

    func testTheMainMenuGoesWhereItIsPutForEveryProgram() throws {
        let computer = try startedComputer()
        let main = try menu("Terminal", computer)
        try click(item(1, of: main), computer)
        try computer.dragPointer(from: (main.x + 30, main.y + 13), to: (80, 613))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let moved = try menu("Terminal", computer), shell = try menu("Shell", computer)
        XCTAssertEqual([moved.x, moved.y], [50, 600])
        XCTAssertEqual([shell.x, shell.y], [moved.right, moved.y + 24], "the open menu was left behind")
        try click(window("Clock", computer).handle, computer)
        let other = try menu("Clock", computer)
        XCTAssertEqual([other.x, other.y], [50, 600])
        XCTAssertTrue(try output(of: "attr /Home/.desktop/windowserver mainMenu", computer).contains("50 600"))
    }
}
