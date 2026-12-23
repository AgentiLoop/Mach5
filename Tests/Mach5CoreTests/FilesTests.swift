import XCTest
@testable import Mach5Core

/// Files on the desktop and in folder windows, by the mouse and the keyboard.
final class FilesTests: DesktopTestCase {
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
        XCTAssertEqual(try windows(computer).map(\.title), [], "closed windows came back")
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

    func testFilesGoIntoFoldersAndTheBasketAndBack() throws {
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

        // A folder window, and something out of it into the basket at the bottom right.
        try doubleClick(icon(box), computer)
        let folder = try window("Box", computer)
        try drag(icon(1, in: folder), (1168 + 48, 684 + 32), computer)
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[old]")
        try doubleClick((1168 + 48, 684 + 32), computer)
        let basket = try window("Basket", computer)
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
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[old]")
        try click((question.right - 18 - 220 + 50 + 10, question.y + 32 + 87), computer) // Remove
        XCTAssertFalse(try output(of: "ls /Home/.Basket", computer).contains("two"))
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
        XCTAssertEqual(try contents("/Home/.Basket/plan", computer), "[second]")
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

    /// The names under icons in three sizes; a basket from before keeps what is in it; a file may be called Basket.
    func testNamesUnderIconsHaveThreeSizesAndTheBasketItsNewName() throws {
        let computer = try startedComputer()
        _ = try output(of: "cd /Home; mkdir .Wastebasket; echo old > .Wastebasket/kept; rm -r .Basket; echo mine > Basket; chmod 777 .Wastebasket; chmod 666 Basket; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(try contents("/Home/.Basket/kept", computer), "[old]")
        XCTAssertFalse(try output(of: "ls -a /Home", computer).contains("Wastebasket"))

        /// Light pixels of the basket's name, in its corner, and how many rows have any.
        func name() -> (pixels: Int, rows: Int) {
            let corner = part(picture(computer), x: 1280 - 112, y: 800 - 116 + 60, width: 96, height: 40)
            let rows = (0..<40).map { row in (0..<96).filter { corner[(row * 96 + $0) * 4 + 1] > 190 }.count }
            return (rows.reduce(0, +), rows.filter { $0 > 0 }.count)
        }
        let small = name()
        XCTAssertGreaterThan(small.pixels, 20)
        XCTAssertLessThan(small.rows, 16, "the name takes two lines")
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        var rows = [small.rows]
        for size in 1...2 {
            try click((settings.x + 190 + size * 104 + 49, settings.y + 32 + 352), computer)
            rows.append(name().rows)
        }
        XCTAssertEqual(rows, rows.sorted())
        XCTAssertGreaterThan(rows[2], rows[0])
        XCTAssertLessThan(rows[2], 19, "the name takes two lines")
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("iconTextSize: 2"))
        // The file of that name is there beside it: the second with a b.
        try click((1200, 500), computer)
        try computer.typeOnKeyboard("bb")
        try press(0x08, command: true, computer) // e
        try computer.typeOnKeyboard("2\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try contents("/Home/Basket2", computer), "[mine]")
    }

    func testANewFolderIsNamedAndKeysChoose() throws {
        let computer = try clearedComputer()
        try click((900, 300), computer)
        try press(0x09, command: true, computer) // f
        try computer.typeOnKeyboard(" Two")
        try press(0x28, computer)
        XCTAssertTrue(try output(of: "ls -l /Home", computer).contains("New Folder Two"))
        try computer.typeOnKeyboard("w")
        try press(0x08, command: true, computer) // e
        for _ in 0..<11 { computer.input.key(usage: 0x2A, down: true, modifiers: 0); try computer.run(Mach5Computer.coreFrequency / 50) }
        try computer.typeOnKeyboard("hello\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try contents("/Home/hello", computer).hasPrefix("[Welcome"))
        // Command and L keeps a layer.
        try press(0x0F, command: true, computer)
        XCTAssertEqual(try output(of: "layer", computer).split(separator: "\n").filter { $0.contains("generation") }.count, 1)
    }

    func testAFileLetGoOverTheTerminalIsTyped() throws {
        let computer = try clearedComputer("mv Welcome.txt 'it is.txt'")
        try click(Self.dockSlots[6], computer)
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

    /// A file's older versions in a window of their own: back in time by key and pointer, and one brought back.
    func testAFilesOlderVersionsAreSeenAndBroughtBack() throws {
        let computer = try clearedComputer("mkdir Work; chmod 777 Work; cd Work; echo first > plan; chmod 666 plan; sleep 1.1; echo second > plan; sleep 1.1; echo third > plan; echo gone > lost; rm lost")
        try doubleClick(icon(try place(of: "Work", computer)), computer)
        let folder = try window("Work", computer)
        try click(icon(0, in: folder), computer)
        try press(0x17, command: true, computer) // t
        let versions = try window("plan, versions", computer)
        let now = part(picture(computer), x: versions.x + 10, y: versions.y + 32 + 66, width: 100, height: 20)
        if let path = ProcessInfo.processInfo.environment["MACH5_SCREENSHOT"] { try press(0x50, computer); try Data(picture(computer)).write(to: URL(fileURLWithPath: path)); try press(0x4F, computer) }
        // Now needs no bringing back.
        let button = (versions.x + 612, versions.y + 32 + 31)
        try click(button, computer)
        XCTAssertEqual(try contents("/Home/Work/plan", computer), "[third]")
        // The left end of the strip is the first there was.
        try click((versions.x + 22, versions.bottom - 33), computer)
        XCTAssertNotEqual(part(picture(computer), x: versions.x + 10, y: versions.y + 32 + 66, width: 100, height: 20), now)
        try click(button, computer)
        XCTAssertEqual(try contents("/Home/Work/plan", computer), "[first]")
        // What was there until then is a version too: one step back from now.
        try press(0x50, computer)
        try press(0x05, command: true, computer) // b
        XCTAssertEqual(try contents("/Home/Work/plan", computer), "[third]")
        XCTAssertEqual(try output(of: "versions /Home/Work/plan", computer).split(separator: "\n").filter { $0.contains("bytes") }.count, 4)

        // A file that is gone, by way of its folder's versions.
        try press(0x1A, command: true, computer) // w
        try click(folder.handle, computer)
        try click((folder.right - 40, folder.y + 32 + 38 + 200), computer)
        try press(0x17, command: true, computer)
        let shelf = try XCTUnwrap(try windows(computer).first(where: \.isFocused))
        try doubleClick(icon(0, in: shelf), computer)
        let lost = try window("lost, versions", computer)
        try click((lost.x + 612, lost.y + 32 + 31), computer)
        XCTAssertEqual(try contents("/Home/Work/lost", computer), "[gone]")
        XCTAssertTrue(try output(of: "verify", computer).contains("0 damaged blocks, 0 wrong name counts, 0 bad"))
    }

    /// Adding to a file keeps what it was, unless it changed only just before.
    func testAddingToAFileKeepsWhatItWas() throws {
        var later: UInt32 = 0
        let computer = try startedComputer { $0.keystone.wallClockSeconds = { Keystone.localSeconds() + later } }
        _ = try output(of: "cd /Home; echo one > log; echo two >> log", computer)
        XCTAssertTrue(try output(of: "versions log", computer).contains("no older versions"))
        later = 61
        _ = try output(of: "echo three >> log", computer)
        XCTAssertEqual(try contents("/Home/log", computer), "[one\ntwo\nthree]")
        XCTAssertTrue(try output(of: "echo [$(versions show log)]", computer).contains("[one two]"))
    }
}
