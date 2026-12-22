import XCTest
@testable import Mach5Core

/// Files on the desktop and in folder windows, by the mouse and the keyboard.
final class FilesTests: DesktopTestCase {
    /// A desktop with only its icons, after `command` has made some files.
    private func clearedComputer(_ command: String = "true") throws -> Mach5Computer {
        let computer = try startedComputer()
        for title in ["Monitor", "Clock", "Terminal"] {
            let window = try window(title, computer)
            try click((window.x + 18, window.y + 16), computer)
        }
        // The console is not the desktop's user; what it makes has to be opened up.
        _ = try output(of: "cd /Home; \(command)", computer)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        return computer
    }

    private func place(of name: String, _ computer: Mach5Computer) throws -> (x: Int, y: Int) {
        let numbers = try output(of: "attr /Home/\(name) position", computer).split(separator: "\n").last.map { $0.split(separator: " ").compactMap { Int($0) } } ?? []
        guard numbers.count == 2 else { throw EmulationError.configuration("\(name) has no place on the desktop") }
        return (numbers[0], numbers[1])
    }

    /// The middle of the picture of an icon whose tile is at `place`.
    private func icon(_ place: (x: Int, y: Int)) -> (x: Int, y: Int) { (place.x + 48, place.y + 32) }

    /// The middle of icon number `index` in a folder window.
    private func icon(_ index: Int, in window: ListedWindow) -> (x: Int, y: Int) {
        let columns = (window.width - 28) / 96
        return (window.x + 10 + index % columns * 96 + 48, window.y + 32 + 38 + 10 + index / columns * 100 + 32)
    }

    private func drag(_ start: (x: Int, y: Int), _ end: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try computer.dragPointer(from: start, to: end)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    private func doubleClick(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        for _ in 0..<2 {
            computer.input.movePointer(x: place.x, y: place.y)
            computer.input.button(0, down: true)
            try computer.run(Mach5Computer.coreFrequency / 50)
            computer.input.button(0, down: false)
            try computer.run(Mach5Computer.coreFrequency / 50)
        }
        try computer.run(Mach5Computer.coreFrequency)
    }

    private func press(_ usage: UInt32, command: Bool = false, _ computer: Mach5Computer) throws {
        computer.input.key(usage: usage, down: true, modifiers: command ? 8 : 0)
        computer.input.key(usage: usage, down: false, modifiers: command ? 8 : 0)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    private func contents(_ path: String, _ computer: Mach5Computer) throws -> String {
        try output(of: "echo \"[$(cat \(path) 2>&1)]\"", computer).split(separator: "\n").dropFirst().joined(separator: "\n")
    }

    func testIconsStayWhereTheyArePut() throws {
        let computer = try clearedComputer()
        let start = try place(of: "Welcome.txt", computer)
        XCTAssertEqual([start.x, start.y], [20, 160])
        try drag(icon(start), (548, 332), computer)
        let moved = try place(of: "Welcome.txt", computer)
        XCTAssertEqual([moved.x, moved.y], [500, 300])
        // The picture is there, and not where it was.
        computer.input.movePointer(x: 900, y: 60)
        try computer.run(Mach5Computer.coreFrequency / 5)
        let empty = part(picture(computer), x: 340, y: 300, width: 96, height: 60)
        XCTAssertGreaterThan(Set(part(picture(computer), x: 500, y: 300, width: 96, height: 60)).count, Set(empty).count + 30)
        XCTAssertLessThan(Set(part(picture(computer), x: 20, y: 180, width: 96, height: 60)).count, Set(empty).count + 10)

        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        for title in ["Monitor", "Clock", "Terminal"] { let window = try window(title, computer); try click((window.x + 18, window.y + 16), computer) }
        try doubleClick((548, 332), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Welcome.txt"])
    }

    func testIconsSnapTogetherAndMoveByTheirClasp() throws {
        let computer = try clearedComputer("echo a > a; echo b > b; chmod 666 a b")
        let a = try place(of: "a", computer), b = try place(of: "b", computer)
        try drag(icon(a), (548, 332), computer)
        // Near its right side, and near the place under that one.
        try drag(icon(b), (548 + 96 + 13, 332 - 11), computer)
        let beside = try place(of: "b", computer)
        XCTAssertEqual([beside.x, beside.y], [596, 300])
        try drag(icon(try place(of: "Welcome.txt", computer)), (548 + 96 - 9, 332 + 100 + 14), computer)
        let below = try place(of: "Welcome.txt", computer)
        XCTAssertEqual([below.x, below.y], [596, 400])
        // The clasp between the first two takes all three along.
        try drag((596, 332), (496, 232), computer)
        XCTAssertEqual(try ["a", "b", "Welcome.txt"].map { let p = try place(of: $0, computer); return [p.x, p.y] }, [[400, 200], [496, 200], [496, 300]])
        // One by itself comes away; let go on top of another it finds room beside it.
        try drag(icon((496, 200)), icon((400, 205)), computer)
        let displaced = try place(of: "b", computer)
        XCTAssertTrue(abs(displaced.x - 400) >= 96 || abs(displaced.y - 200) >= 100, "\(displaced)")
        XCTAssertEqual(try contents("/Home/a", computer) + contents("/Home/b", computer), "[a][b]")
    }

    func testFilesGoIntoFoldersAndTheWastebasketAndBack() throws {
        let computer = try clearedComputer("mkdir Box; chmod 777 Box; echo one > one; echo old > Box/two; echo new > two; chmod 666 one two Box/two")
        let box = try place(of: "Box", computer)
        try drag(icon(try place(of: "one", computer)), icon(box), computer)
        XCTAssertEqual(try contents("/Home/Box/one", computer), "[one]")
        XCTAssertTrue(try contents("/Home/one", computer).contains("No such file"))

        // A name that is taken: nothing happens before the question is answered.
        try drag(icon(try place(of: "two", computer)), icon(box), computer)
        var question = try window("Files", computer)
        XCTAssertEqual(try contents("/Home/two", computer) + contents("/Home/Box/two", computer), "[new][old]")
        try click((question.right - 18 - 220 + 50 + 10, question.y + 32 + 87), computer) // Keep Both
        XCTAssertEqual(try contents("/Home/Box/two", computer) + contents("'/Home/Box/two 2'", computer), "[old][new]")

        // A folder window, and something out of it into the wastebasket at the bottom right.
        try doubleClick(icon(box), computer)
        let folder = try window("Box", computer)
        try drag(icon(1, in: folder), (1168 + 48, 684 + 32), computer)
        XCTAssertEqual(try contents("/Home/.Wastebasket/two", computer), "[old]")
        try doubleClick((1168 + 48, 684 + 32), computer)
        let basket = try window("Wastebasket", computer)
        try click(icon(0, in: basket), computer)
        let main = try menu("Files", computer)
        try click(item(1, of: main), computer)
        try click(item(7, of: try menu("File", computer)), computer) // Put Back
        XCTAssertEqual(try contents("/Home/Box/two", computer), "[old]")

        // Emptying asks first.
        try click(folder.handle, computer)
        try drag(icon(1, in: folder), (1168 + 48, 684 + 32), computer)
        try click(item(1, of: main), computer)
        try click(item(8, of: try menu("File", computer)), computer)
        question = try window("Files", computer)
        XCTAssertEqual(try contents("/Home/.Wastebasket/two", computer), "[old]")
        try click((question.right - 18 - 220 + 50 + 10, question.y + 32 + 87), computer) // Remove
        XCTAssertFalse(try output(of: "ls /Home/.Wastebasket", computer).contains("two"))
        XCTAssertEqual(try contents("/Home/Box/one", computer), "[one]")
        XCTAssertTrue(try output(of: "verify", computer).contains("0 damaged blocks, 0 wrong name counts, 0 bad"))
    }

    func testAFolderCanBeSeenAsItWasAndAFileBroughtBack() throws {
        let computer = try clearedComputer("mkdir Work; echo first > Work/plan; echo gone > Work/lost; chmod 777 Work; chmod 666 Work/*; layer keep morning; echo second > Work/plan; rm Work/lost")
        try doubleClick(icon(try place(of: "Work", computer)), computer)
        let now = try window("Work", computer)
        // The strip at the bottom: the layer at its left end, now at its right.
        try click((now.x + 22, now.bottom - 33), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Work, morning"])
        let past = try window("Work, morning", computer)
        // lost, then plan. One that is gone comes back by itself ...
        try drag(icon(0, in: past), (1000, 200), computer)
        XCTAssertEqual(try contents("/Home/lost", computer), "[gone]")
        // ... and an older version once it is said what to do with today's.
        try click(icon(1, in: past), computer)
        try press(0x05, command: true, computer) // b
        let question = try window("Files", computer)
        XCTAssertEqual(try contents("/Home/Work/plan", computer), "[second]")
        try click((question.right - 18 - 330 + 50 + 10, question.y + 32 + 87), computer) // Replace
        XCTAssertEqual(try contents("/Home/Work/plan", computer), "[first]")
        XCTAssertEqual(try contents("/Home/.Wastebasket/plan", computer), "[second]")
        XCTAssertEqual(try contents("/Layers/morning/Home/Work/plan", computer), "[first]")
        // Nothing can be put into the past.
        try click((past.x + 100, past.y + 60), computer)
        try drag(icon(try place(of: "Welcome.txt", computer)), (past.x + 250, past.y + 250), computer)
        XCTAssertFalse(try output(of: "ls /Home/Work /Layers/morning/Home/Work", computer).contains("Welcome"))
        XCTAssertTrue(try output(of: "ls /Home", computer).contains("Welcome.txt"))
        // Command with the right arrow goes forward in time.
        try click((try window("Files", computer).right - 68, try window("Files", computer).y + 32 + 87), computer)
        try click(past.handle, computer)
        try press(0x4F, command: true, computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Work"])
    }

    func testANewFolderIsNamedAndKeysChoose() throws {
        let computer = try clearedComputer()
        try click((900, 300), computer)
        try press(0x09, command: true, computer) // f
        try computer.typeOnKeyboard(" Two")
        try press(0x28, computer)
        XCTAssertTrue(try output(of: "ls -l /Home", computer).contains("New Folder Two"))
        try computer.typeOnKeyboard("ww") // the wastebasket is first
        try press(0x08, command: true, computer) // e
        for _ in 0..<11 { computer.input.key(usage: 0x2A, down: true, modifiers: 0); try computer.run(Mach5Computer.coreFrequency / 50) }
        try computer.typeOnKeyboard("hello\n")
        XCTAssertTrue(try contents("/Home/hello", computer).hasPrefix("[Welcome"))
        // Command and L keeps a layer.
        try press(0x0F, command: true, computer)
        XCTAssertEqual(try output(of: "layer", computer).split(separator: "\n").filter { $0.contains("generation") }.count, 1)
    }

    func testAFileLetGoOverTheTerminalIsTyped() throws {
        let computer = try clearedComputer("mv Welcome.txt 'it is.txt'")
        try click(Self.dockSlots[3], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let terminal = try window("Terminal", computer)
        try move("Terminal", toX: 200, y: 150, computer)
        try computer.typeOnKeyboard("cp ")
        try drag(icon(try place(of: "'it is.txt'", computer)), (terminal.x + 300, terminal.y + 300), computer)
        try computer.typeOnKeyboard("copied\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try contents("/Home/copied", computer).hasPrefix("[Welcome"))
    }

    func testTheDesktopComesBackIfItsProgramEnds() throws {
        let computer = try clearedComputer()
        try computer.run(Mach5Computer.coreFrequency * 2)
        let line = try output(of: "ps | grep Files", computer).split(separator: "\n").first { $0.contains("asleep") }
        _ = try output(of: "kill -9 \(try XCTUnwrap(line?.split(separator: " ").first))", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        try doubleClick(icon((20, 160)), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Welcome.txt"])
    }
}
