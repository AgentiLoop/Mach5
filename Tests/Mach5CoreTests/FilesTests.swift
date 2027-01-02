import XCTest
@testable import Mach5Core

/// Files on the desktop and in folder windows, by the mouse and the keyboard.
final class FilesTests: DesktopTestCase {
    func testIconsStayWhereTheyArePut() throws {
        let computer = try clearedComputer()
        let start = try place(of: "Welcome.txt", computer)
        XCTAssertEqual([start.x, start.y], [20, 508])     // after the folders Arcade, Dcast and VCS
        try drag(icon(start), (596, 332), computer)
        let moved = try place(of: "Welcome.txt", computer)
        XCTAssertEqual([moved.x, moved.y], [500, 300])
        // The picture is there, and not where it was.
        computer.input.movePointer(x: 900, y: 60)
        try computer.run(Mach5Computer.coreFrequency / 5)
        let empty = part(picture(computer), x: 740, y: 300, width: 192, height: 60)
        XCTAssertGreaterThan(Set(part(picture(computer), x: 500, y: 300, width: 192, height: 60)).count, Set(empty).count + 30)
        XCTAssertLessThan(Set(part(picture(computer), x: 20, y: 528, width: 192, height: 60)).count, Set(empty).count + 10)

        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try windows(computer).map(\.title), [], "closed windows came back")
        try doubleClick((596, 332), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Welcome.txt"])
    }

    /// Linked icons move together, whichever is dragged; a click on a link undoes it, and putting them together makes it again.
    func testLinkedIconsMoveTogetherUntilTheirLinkIsClicked() throws {
        let computer = try clearedComputer("echo a > a; echo b > b; mkdir Box; chmod 666 a b; chmod 777 Box")
        func places(_ names: [String] = ["a", "b", "Welcome.txt"]) throws -> [[Int]] { try names.map { let p = try place(of: $0, computer); return [p.x, p.y] } }
        try drag(icon(try place(of: "a", computer)), (596, 332), computer)
        // Near its right side, and near the place under that one.
        try drag(icon(try place(of: "b", computer)), (596 + 192 + 13, 332 - 11), computer)
        XCTAssertEqual(try places(["b"]), [[692, 300]])
        try drag(icon(try place(of: "Welcome.txt", computer)), (596 + 192 - 9, 332 + 100 + 14), computer)
        XCTAssertEqual(try places(["Welcome.txt"]), [[692, 400]])
        // The links are in the middle of the sides: light, and as far to each end.
        computer.input.movePointer(x: 1000, y: 700)
        try computer.run(Mach5Computer.coreFrequency / 2)
        func isLink(_ x: Int, _ y: Int) -> Bool { let color = part(picture(computer), x: x, y: y, width: 1, height: 1); return color[3] > 150 && color[1] > 90 && color[1] < 200 }
        XCTAssertEqual((300..<400).filter { isLink(691, $0) && isLink(692, $0) }, Array(337..<363))
        XCTAssertEqual((692..<884).filter { isLink($0, 399) && isLink($0, 400) }, Array(775..<801))
        XCTAssertEqual((680..<704).filter { isLink($0, 350) }, Array(688..<696))
        // Any of them takes all along.
        try drag(icon((692, 400)), icon((592, 300)), computer)
        XCTAssertEqual(try places(), [[400, 200], [592, 200], [592, 300]])
        // Dragging a link does nothing, a click undoes it: a is by itself, and nothing has moved.
        try drag((592, 250), (500, 500), computer)
        XCTAssertEqual(try places(), [[400, 200], [592, 200], [592, 300]])
        try drag(icon((400, 200)), icon((300, 200)), computer)
        XCTAssertEqual(try places(), [[300, 200], [492, 200], [492, 300]], "the link is still there")
        try click((492, 250), computer)
        XCTAssertEqual(try places(), [[300, 200], [492, 200], [492, 300]])
        XCTAssertFalse(isLink(492, 250))
        XCTAssertTrue(try output(of: "attr /Home/b unlinked", computer).contains("1"))
        try drag(icon((492, 200)), icon((692, 260)), computer)
        XCTAssertEqual(try places(), [[300, 200], [692, 260], [692, 360]])
        // Together again they are linked again.
        try drag(icon((300, 200)), icon((496, 264)), computer)
        XCTAssertEqual(try places(["a"]), [[500, 260]])
        try drag(icon((500, 260)), icon((400, 200)), computer)
        XCTAssertEqual(try places(), [[400, 200], [592, 200], [592, 300]])
        // One of them alone, let go on top of another, finds room beside it; into a folder all of a group go.
        try click((688, 300), computer)
        try drag(icon((592, 300)), icon((400, 205)), computer)
        let displaced = try place(of: "Welcome.txt", computer)
        XCTAssertTrue(abs(displaced.x - 400) >= 192 || abs(displaced.y - 200) >= 100, "\(displaced)")
        try drag(icon((400, 200)), icon(try place(of: "Box", computer)), computer)
        XCTAssertEqual(try contents("/Home/Box/a", computer) + contents("/Home/Box/b", computer), "[a][b]")
    }

    /// In a square of four each link is undone by itself, moves with the others, and is still undone after a restart.
    func testAnUndoneLinkStaysSo() throws {
        let names = ["a", "b", "c", "d"], square = [[500, 300], [692, 300], [500, 400], [692, 400]]
        let computer = try clearedComputer("for n in a b c d; do echo $n > $n; chmod 666 $n; done; attr a position '500 300'; attr b position '692 300'; attr c position '500 400'; attr d position '692 400'")
        for (name, wanted) in zip(names, square) { try drag(icon(try place(of: name, computer)), icon((wanted[0], wanted[1])), computer) }
        func places() throws -> [[Int]] { try names.map { let p = try place(of: $0, computer); return [p.x, p.y] } }
        XCTAssertEqual(try places(), square)
        try click((692, 350), computer)             // a and b, still held by the two below
        try drag(icon((500, 300)), icon((400, 200)), computer)
        XCTAssertEqual(try places(), square.map { [$0[0] - 100, $0[1] - 100] })
        XCTAssertTrue(try output(of: "attr b unlinked", computer).contains("1"), "it was linked again by moving the group")
        try click((592, 350), computer)             // c and d: two pairs now
        try drag(icon((400, 200)), icon((300, 200)), computer)
        XCTAssertEqual(try places(), [[300, 200], [592, 200], [300, 300], [592, 300]])
        try click((396, 300), computer)             // a and c
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        try drag(icon((300, 200)), icon((300, 60)), computer)
        XCTAssertEqual(try places()[1...], [[592, 200], [300, 300], [592, 300]])
        XCTAssertNotEqual(try places()[0], [300, 200])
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

        // A folder window, and something out of it into the basket at the end of the dock for files.
        try doubleClick(icon(box), computer)
        let folder = try window("Box", computer)
        try drag(icon(1, in: folder), Self.basket, computer)
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[old]")
        try click(Self.basket, computer)
        let basket = try window("Basket", computer)
        try click(icon(0, in: basket), computer)
        let main = try menu("Files", computer)
        try click(item(1, of: main), computer)
        try click(item(7, of: try menu("File", computer)), computer) // Put Back
        XCTAssertEqual(try contents("/Home/Box/two", computer), "[old]")

        // Emptying asks first.
        try click(folder.handle, computer)
        try drag(icon(1, in: folder), Self.basket, computer)
        try click(item(1, of: main), computer)
        try click(item(8, of: try menu("File", computer)), computer)
        question = try window("Files", computer)
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[old]")
        try click((question.right - 18 - 220 + 50 + 10, question.y + 32 + 87), computer) // Remove
        XCTAssertFalse(try output(of: "ls /Home/.Basket", computer).contains("two"))
        XCTAssertEqual(try contents("/Home/Box/one", computer), "[one]")
        XCTAssertTrue(try output(of: "verify", computer).contains("0 damaged blocks, 0 wrong name counts, 0 bad"))
    }

    /// Where number `index` of the dock for files is when it is at the bottom, where it is at first; the basket is the last of `count`.
    private func docked(_ index: Int, of count: Int) -> (x: Int, y: Int) { (1280 - 4 - 52 - (count - 1 - index) * 104, 800 - 52) }
    private func dockedPaths(_ computer: Mach5Computer) throws -> [String] {
        try output(of: "attr /Home/.desktop/FileDock", computer).split(separator: "\n").filter { $0.contains(": /") }.map { String($0.split(separator: " ", maxSplits: 1)[1]) }
    }
    private func isOnDesktop(_ place: (x: Int, y: Int), _ computer: Mach5Computer) -> Bool {
        let icon = part(picture(computer), x: place.x + 76, y: place.y + 12, width: 40, height: 40)
        return Set(stride(from: 0, to: icon.count, by: 4).map { Array(icon[$0..<$0 + 4]) }).count > 60
    }

    func testTheDocksAreAtTheTopRightAndTheBottomRight() throws {
        let computer = try startedComputer(docks: nil)
        XCTAssertEqual(try dockedPaths(computer), [])
        computer.input.movePointer(x: 640, y: 20)
        try computer.run(Mach5Computer.coreFrequency / 2)
        // Files is the first, at the top of the right edge; the basket is in the corner under the last of the programs.
        let programs = DockPlace(edge: 2, files: 0)
        XCTAssertEqual(programs.start, 8)
        XCTAssertLessThanOrEqual(programs.start + programs.length, 800 - 104)
        try click(programs.icon(0), computer)
        XCTAssertEqual(try title(inFront: computer), "Home")
        try click(docked(0, of: 1), computer)
        XCTAssertEqual(try title(inFront: computer), "Basket")
        // Once more, and the window there is comes forward.
        try click(window("Terminal", computer).handle, computer)
        try click(docked(0, of: 1), computer)
        XCTAssertEqual(try title(inFront: computer), "Basket")
        XCTAssertEqual(try windows(computer).filter { $0.title == "Basket" }.count, 1)
        // Beside the shelf the pointer goes through.
        try click((900, 790), computer)
        XCTAssertNotEqual(try title(inFront: computer), "Basket")
        XCTAssertFalse(try windows(computer).contains { $0.isFocused }, "the desktop has the keys now")
    }

    func testFilesAndFoldersStandInTheDock() throws {
        let computer = try clearedComputer("mkdir Box Tools; chmod 777 Box Tools; echo one > one; echo two > two; echo three > three; chmod 666 one two three; mkdir -p /Temporary/Far; chmod 777 /Temporary/Far", docks: nil)
        let box = try place(of: "Box", computer), tools = try place(of: "Tools", computer)
        XCTAssertTrue(isOnDesktop(box, computer))
        // Something put into the dock is no longer on the desktop, and has not been moved.
        try drag(icon(box), (docked(0, of: 1).x - 48, 748), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/Box"])
        XCTAssertFalse(isOnDesktop(box, computer))
        XCTAssertTrue(try output(of: "ls /Home", computer).contains("Box"))
        try drag(icon(tools), (docked(1, of: 2).x - 48, 748), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/Box", "/Home/Tools"])
        // Into the folder in the middle of its place, and into the basket.
        try drag(icon(try place(of: "one", computer)), docked(0, of: 3), computer)
        XCTAssertEqual(try contents("/Home/Box/one", computer), "[one]")
        try drag(icon(try place(of: "two", computer)), docked(2, of: 3), computer)
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[two]")
        // A file between them; then it goes to the left end.
        try drag(icon(try place(of: "three", computer)), (docked(1, of: 3).x - 48, 748), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/Box", "/Home/three", "/Home/Tools"])
        try drag(docked(1, of: 4), (docked(0, of: 4).x - 48, 748), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three", "/Home/Box", "/Home/Tools"])
        // One click opens, and what was renamed is still there.
        _ = try output(of: "mv /Home/Box /Home/Chest", computer)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three", "/Home/Chest", "/Home/Tools"])
        try click(docked(1, of: 4), computer)
        let chest = try window("Chest", computer)
        // What is dragged to the desktop is there again, where it was let go.
        try click((chest.x + 18, chest.y + 16), computer)
        try drag(docked(1, of: 4), icon((500, 300)), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three", "/Home/Tools"])
        let back = try place(of: "Chest", computer)
        XCTAssertEqual([back.x, back.y], [500, 290], "the pointer has the middle of its icon")
        XCTAssertTrue(isOnDesktop(back, computer))
        // The other button: the second row takes it out, and it goes back to its old place.
        try computer.dragPointer(from: docked(1, of: 3), to: docked(1, of: 3), button: 1)
        try computer.run(Mach5Computer.coreFrequency / 2)
        try click((docked(1, of: 3).x, 800 - 104 - 8 - 14), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three"])
        XCTAssertTrue(isOnDesktop(tools, computer))
        // A folder from elsewhere: dragged out of the dock it stays where it is.
        _ = try output(of: "attr /Home/.desktop/FileDock 2 /Temporary/Far; attr /Home/.desktop/FileDock count 2; sync", computer)
        let count = computer.restartCount
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three", "/Temporary/Far"])
        try drag(docked(1, of: 3), (800, 300), computer)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/three"])
        XCTAssertTrue(try output(of: "ls /Temporary", computer).contains("Far"))
        XCTAssertFalse(try output(of: "ls /Home", computer).contains("Far"))
        // What is gone is gone from the dock as well.
        _ = try output(of: "rm /Home/three", computer)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(try dockedPaths(computer), [])
    }

    /// Before there was the dock the basket stood on the desktop; what was linked to it there comes into the dock.
    func testWhatWasLinkedToTheBasketComesIntoTheDock() throws {
        let computer = try startedComputer(docks: nil)
        _ = try output(of: "cd /Home; mkdir A B C; chmod 777 A B C; attr C position '880 684'; attr B position '688 684'; attr A position '200 600'; rm .desktop/FileDock; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(try dockedPaths(computer), ["/Home/B", "/Home/C"])
    }

    func testSettingsMovesTheDockForFiles() throws {
        let computer = try clearedComputer(docks: nil)
        try click(DockPlace(edge: 2, files: 0).icon(0), computer)      // so that there is a program in front
        _ = try output(of: "attr /Home/.desktop/System dockOrder 1", computer)
        try click(DockPlace(edge: 2, files: 0).icon(9), computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.windows, of: settings, computer)
        for (edge, basket) in [(1, (x: 52, y: 744)), (3, (x: 1224, y: 52)), (2, (x: 1228, y: 744)), (0, (x: 1224, y: 748))] {
            try click(settings.handle, computer)
            let now = try window("Settings", computer)
            try click((now.x + 190 + edge * 98 + 46, now.y + 32 + 332), computer)
            try computer.run(Mach5Computer.coreFrequency * 3 / 2)
            XCTAssertTrue(try output(of: "attr /Home/.desktop/System fileDockEdge", computer).contains("\(edge)"))
            try click(basket, computer)
            XCTAssertEqual(try title(inFront: computer), "Basket", "edge \(edge)")
        }
    }

    /// It stands at every edge, also at the one the programs have, hides with them, and each leaves the other's part free.
    func testTheDockForFilesStandsAtAnyEdge() throws {
        let computer = try startedComputer(docks: nil)
        func restart(_ programs: Int, _ files: Int, hides: Int = 0) throws {
            let count = computer.restartCount
            _ = try output(of: "attr /Home/.desktop/System dockEdge \(programs); attr /Home/.desktop/System fileDockEdge \(files); attr /Home/.desktop/System dockHides \(hides); attr /Home/.desktop/System dockOrder 1; attr /Home/.desktop/System remembersDesktop 0", computer)
            computer.console.type("sync; shutdown -r\n")
            for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        let baskets = [(1228 - 4, 748), (52, 744), (1228, 744), (1224, 52)]
        for programs in 0..<4 { for files in 0..<4 {
            try restart(programs, files)
            try click(baskets[files], computer)
            XCTAssertEqual(try title(inFront: computer), "Basket", "programs at \(programs), files at \(files)")
            if programs == files || (programs, files) == (0, 2) || (programs, files) == (2, 0) {
                try click(DockPlace(edge: programs, files: files).icon(3), computer)
                XCTAssertEqual(try title(inFront: computer), "Clock", "programs at \(programs), files at \(files)")
            }
        } }
        // Both under the lower edge: each comes from its own part of that.
        try restart(0, 0, hides: 1)
        func colors() -> Int { let tile = part(picture(computer), x: 1200, y: 700, width: 50, height: 60); return Set(stride(from: 0, to: tile.count, by: 4).map { Array(tile[$0..<$0 + 4]) }).count }
        func basketIsShown() -> Bool { colors() > 300 }
        func point(_ x: Int, _ y: Int) throws { computer.input.movePointer(x: x, y: y); try computer.run(Mach5Computer.coreFrequency * 3 / 2) }
        try point(640, 300)
        XCTAssertFalse(basketIsShown())
        try point(640, 799)
        XCTAssertFalse(basketIsShown())
        try point(1270, 799)
        XCTAssertTrue(basketIsShown())
        try point(640, 300)
        XCTAssertFalse(basketIsShown())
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
        _ = try output(of: "cd /Home; mkdir .Wastebasket; echo old > .Wastebasket/kept; rm -r .Basket; echo mine > Basket; chmod 777 .Wastebasket; chmod 666 Basket; attr Basket position '300 600'; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(try contents("/Home/.Basket/kept", computer), "[old]")
        XCTAssertFalse(try output(of: "ls -a /Home", computer).contains("Wastebasket"))

        /// Light pixels of the file's name, under the windows, and how many rows have any.
        func name() -> (pixels: Int, rows: Int) {
            let corner = part(picture(computer), x: 300 + 62, y: 600 + 60, width: 68, height: 40)
            let rows = (0..<40).map { row in (0..<68).filter { corner[(row * 68 + $0) * 4 + 1] > 190 }.count }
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
            try click((settings.x + 190 + (size + 1) * 98 + 46, settings.y + 32 + 352), computer)
            rows.append(name().rows)
        }
        XCTAssertEqual(rows, rows.sorted())
        XCTAssertGreaterThan(rows[2], rows[0])
        XCTAssertLessThan(rows[2], 19, "the name takes two lines")
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("iconTextSize: 2"))
        // And it is no more than a file.
        try click((1200, 500), computer)
        try computer.typeOnKeyboard("b")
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

    /// A name that is being typed stays open for a click in it, which puts the caret there; one beside it takes the name.
    func testAClickMovesTheCaretInAName() throws {
        let computer = try clearedComputer("echo it > middle; chmod 666 middle")
        let tile = try place(of: "middle", computer)
        try click(icon(tile), computer)
        try press(0x08, command: true, computer) // e
        try click((tile.x + 9, tile.y + 76), computer)
        try computer.typeOnKeyboard("A")
        try click((tile.x + 150, tile.y + 76), computer)
        try computer.typeOnKeyboard("Z")
        try click((900, 300), computer)
        XCTAssertEqual(try contents("/Home/AmiddleZ", computer), "[it]")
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
        try doubleClick(icon((20, 500)), computer)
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

    private func keepPicture(_ name: String, _ computer: Mach5Computer) throws {
        guard let folder = ProcessInfo.processInfo.environment["MACH5_PICTURES"] else { return }
        try Data(picture(computer)).write(to: URL(fileURLWithPath: folder).appendingPathComponent(name + ".raw"))
    }

    /// Light pixels, those of text, in a part of the screen.
    private func ink(_ computer: Mach5Computer, x: Int, y: Int, width: Int, height: Int) -> Int {
        let pixels = part(picture(computer), x: x, y: y, width: width, height: height)
        return stride(from: 0, to: pixels.count, by: 4).filter { pixels[$0 + 1] > 190 }.count
    }

    private static let longNames = ["80524c11-92ee-42b6-a0a2-5fb9eaad2b67.txt", "MacXT-0.1.21-universal-with-everything.dmg"]

    /// Under an icon a name has up to three lines; the middle of a longer one is left out, not its end.
    func testLongNamesHaveThreeLines() throws {
        let longest = "The-longest-name-of-all-goes-on-and-on-until-there-is-no-room-left-for-it-under-any-icon-at-all.txt"
        let computer = try clearedComputer((Self.longNames + [longest]).map { "echo x > \($0); chmod 666 \($0)" }.joined(separator: "; "))
        try keepPicture("names-widest", computer)
        /// Which of the first four lines under an icon have text, in letters of the small size.
        func lines(_ place: (x: Int, y: Int), width: Int) -> [Bool] { (0..<4).map { ink(computer, x: place.x, y: place.y + 60 + $0 * 14, width: width, height: 14) > 15 } }
        let first = try place(of: Self.longNames[0], computer), last = try place(of: longest, computer)
        XCTAssertEqual([first.x, first.y], [20, 616])
        XCTAssertEqual(lines(first, width: 192), [true, true, false, false])
        XCTAssertEqual(lines(last, width: 192), [true, true, true, false])
        // The one with three lines is higher by one, and joined to what is below it by that height.
        try drag(icon(last), (596, 232), computer)
        try drag(icon(first), (596 + 6, 232 + 114 + 9), computer)
        let above = try place(of: longest, computer), below = try place(of: Self.longNames[0], computer)
        XCTAssertEqual([below.x, below.y - above.y], [above.x, 114])
        // Beside the short name of an icon nothing is taken hold of.
        let welcome = try place(of: "Welcome.txt", computer)
        try click((welcome.x + 12, welcome.y + 66), computer)
        try press(0x2A, command: true, computer)
        XCTAssertTrue(try output(of: "ls /Home", computer).contains("Welcome.txt"))

        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try click((settings.x + 190 + 46, settings.y + 32 + 386), computer)     // Narrow
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("iconNameWidth: 0"))
        try click((settings.x + 18, settings.y + 16), computer)
        try keepPicture("names-narrow", computer)
        XCTAssertEqual(lines(above, width: 96).prefix(3), [true, true, true])
        XCTAssertEqual(try place(of: longest, computer).y, above.y)
    }

    /// The same folder as a list: whole names, sizes and times, in the order the head is clicked for.
    /// Where the grid's columns and rows begin on a screen of 1280 x 800 with the dock for files at the bottom: the first at the edge, the last over the basket.
    private func grid(_ tile: Int) -> (columns: [Int], rows: [Int]) {
        func places(_ end: Int) -> [Int] { (0...end / tile).map { $0 * end / (end / tile) } }
        return (places(1280 - 4 - tile), places(800 - tile))
    }

    /// Tiles are as large as those of the dock for files, and nothing stands between two or under a dock.
    func testTilesStandInAGridLikeTheDocks() throws {
        let computer = try clearedComputer("for n in a b c d; do echo $n > $n; chmod 666 $n; done; attr a position '300 310'; attr b position '492 310'; attr c position '700 500'; attr d position '20 600'", docks: nil)
        for (name, wanted) in [("a", (300, 310)), ("b", (492, 310)), ("c", (700, 500))] { try drag(icon(try place(of: name, computer)), icon(wanted), computer) }
        let names = ["a", "b", "c", "d", "Welcome.txt"]
        func places() throws -> [[Int]] { try names.map { let p = try place(of: $0, computer); return [p.x, p.y] } }
        func middle(_ place: [Int], _ tile: Int = 104) -> (x: Int, y: Int) { (place[0] + tile / 2, place[1] + 38) }
        func assertInGrid(_ tile: Int, line: UInt = #line) throws {
            let all = try places()
            for (name, place) in zip(names, all) {
                XCTAssertTrue(grid(tile).columns.contains(place[0]) && grid(tile).rows.contains(place[1]), "\(name) at \(place)", line: line)
                XCTAssertLessThanOrEqual(place[0] + tile, 1280 - (tile - 48) * 84 / 56, "\(name) is under the dock for programs", line: line)
            }
            XCTAssertEqual(Set(all).count, all.count, "two in one tile", line: line)
        }
        func set(_ name: String, _ value: Int) throws {        // by Settings, which has one of them
            _ = try output(of: "attr /Home/.desktop/System \(name) \(value)", computer)
        }
        func restart() throws {
            let count = computer.restartCount
            computer.console.type("sync; shutdown -r\n")
            for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        try set("dockOrder", 1)
        try click(DockPlace(edge: 2, files: 0).icon(9), computer)
        try computer.run(Mach5Computer.coreFrequency)
        if try !windows(computer).contains(where: { $0.title == "Settings" }) { try restart(); try click(DockPlace(edge: 2, files: 0).icon(9), computer); try computer.run(Mach5Computer.coreFrequency) }
        let settings = try window("Settings", computer)
        try showPage(.look, of: settings, computer)
        try click((settings.x + 190 + 3 * 98 + 46, settings.y + 32 + 386), computer)     // Tile
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("iconNameWidth: 3"))
        try click((settings.x + 18, settings.y + 16), computer)
        try assertInGrid(104)
        /// The numbers of its column and row.
        func tile(_ place: [Int], _ size: Int = 104) throws -> [Int] { [try XCTUnwrap(grid(size).columns.firstIndex(of: place[0])), try XCTUnwrap(grid(size).rows.firstIndex(of: place[1]))] }
        var now = try places()
        XCTAssertEqual([try tile(now[1])[0] - tile(now[0])[0], now[1][1] - now[0][1]], [1, 0], "what was linked is apart")
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Files", computer).contains("grid: 104"))
        // Let go anywhere, it goes to the nearest tile, and what is linked goes along.
        try drag(middle(now[0]), (middle(now[0]).x + 130, middle(now[0]).y + 90), computer)
        XCTAssertEqual(try places()[0...1].map { try tile($0) }, try now[0...1].map { try tile($0).map { $0 + 1 } })
        try assertInGrid(104)
        // Over the dock for programs it stops beside it, and above that for files it is in the next row.
        now = try places()
        try drag(middle(now[2]), (1172 - 30, 640), computer)
        XCTAssertEqual(try places()[2], [1065, 580])
        try assertInGrid(104)
        // All the way to the left, both that are linked, and back from there; and to the top.
        // The folders there are from the start stand at the left: what is let go on one of them goes into it.
        now = try places()
        let taken = try ["Arcade", "Dcast", "VCS"].map { try place(of: $0, computer).y } + now[3...].map { $0[1] }
        let row = try XCTUnwrap(grid(104).rows.last { $0 > 200 && !taken.contains($0) }, "\(taken)")
        try drag(middle(now[0]), (20, row + 38), computer)
        XCTAssertEqual(try places()[0...1], [[0, row], [grid(104).columns[1], row]])
        now = try places()
        try drag(middle(now[3]), (700, 12), computer)
        XCTAssertEqual(try places()[3][1], 0)
        try assertInGrid(104)
        // The same after a restart, and with a larger dock: all have its size.
        now = try places()
        try restart()
        XCTAssertEqual(try places(), now)
        computer.input.movePointer(x: 640, y: 20)
        try keepPicture("tiles", computer)
        try set("dockIconSize", 48)
        try restart()
        try assertInGrid(96)
        now = try places()
        XCTAssertEqual([try tile(now[1], 96)[0] - tile(now[0], 96)[0], now[1][1] - now[0][1]], [1, 0], "what was linked is apart")
    }

    /// Where the dock for programs ends the grid goes on to the edge of the screen: a tile over the basket is as good as any other.
    func testATileStandsBetweenTheDocksAtTheEdge() throws {
        let computer = try clearedComputer("echo a > a; chmod 666 a", docks: nil)
        func set(_ name: String, _ value: Int) throws { _ = try output(of: "attr /Home/.desktop/System \(name) \(value)", computer) }
        func restart() throws {
            let count = computer.restartCount
            computer.console.type("sync; shutdown -r\n")
            for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        try set("iconNameWidth", 3)
        try set("dockIconSize", 32)         // tiles of 80; the dock for programs ends far above the basket
        try restart()
        let end = try XCTUnwrap(Int(try output(of: "attr /Home/.desktop/System dockEnd", computer).split(separator: "\n").last ?? ""))
        XCTAssertLessThan(end, 640)
        let start = try place(of: "a", computer)
        try drag((start.x + 40, start.y + 28), (1236, 660), computer)
        var now = try place(of: "a", computer)
        XCTAssertEqual([now.x, now.y], [1280 - 4 - 80, 800 - 2 * 80])
        try restart()
        now = try place(of: "a", computer)
        XCTAssertEqual([now.x, now.y], [1196, 640])
        // Where the dock is it still goes beside that.
        try drag((1236, 668), (1200, 300), computer)
        now = try place(of: "a", computer)
        XCTAssertEqual(now.x, 1110)
    }

    /// A tile of the desktop is exactly above, or beside, the one of the dock for files in its column or row, whatever the size.
    func testTheDockForFilesIsInLineWithTheGrid() throws {
        let computer = try startedComputer(docks: nil), names = ["A", "B", "C", "D", "E"]
        func restart() throws {
            let count = computer.restartCount
            computer.console.type("sync; shutdown -r\n")
            for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        /// From where to where a folder's blue goes in that tile, across or down, from the tile's corner.
        func blue(_ x: Int, _ y: Int, _ tile: Int, isAcross: Bool) -> [Int] {
            let pixels = part(picture(computer), x: x, y: y, width: tile, height: tile)
            let places = (0..<tile * tile).filter { let red = Int(pixels[$0 * 4 + 1]), green = Int(pixels[$0 * 4 + 2]), blue = Int(pixels[$0 * 4 + 3]); return blue > red + 50 && green > red + 30 && blue > 140 }
                .map { isAcross ? $0 % tile : $0 / tile }
            return [places.min() ?? -1, places.max() ?? -1]
        }
        func places(_ end: Int, _ tile: Int) -> [Int] { (0...end / tile).map { $0 * end / (end / tile) } }
        _ = try output(of: "cd /Home; mkdir F \(names.joined(separator: " ")); chmod 777 F \(names.joined(separator: " ")); attr .desktop/System iconNameWidth 3; attr .desktop/System startPrograms Clock; attr .desktop/System remembersDesktop 0", computer)
        for (index, name) in names.enumerated() { _ = try output(of: "attr /Home/.desktop/FileDock \(index + 1) /Home/\(name)", computer) }
        _ = try output(of: "attr /Home/.desktop/FileDock count 5", computer)
        for (programs, files, size) in [(2, 0, 56), (2, 0, 40), (1, 2, 56)] {
            let tile = size + 48, isAcross = files == 0
            let columns = places(1280 - tile - (isAcross ? 4 : 0), tile), rows = places(800 - tile - (isAcross ? 0 : 4), tile)
            _ = try output(of: "cd /Home/.desktop; attr System dockEdge \(programs); attr System fileDockEdge \(files); attr System dockIconSize \(size)", computer)
            try restart()               // tiles get their new size
            let line = isAcross ? columns : rows, first = line.count - 6
            for index in [0, 3] {       // next to the first in the dock, and to a later one
                let x = isAcross ? columns[first + index] : columns[columns.count - 2], y = isAcross ? rows[rows.count - 2] : rows[first + index]
                _ = try output(of: "attr /Home/F position '\(x) \(y)'", computer)
                try restart()
                let now = try place(of: "F", computer)
                XCTAssertEqual([now.x, now.y], [x, y])
                computer.input.movePointer(x: 640, y: 20)
                try computer.run(Mach5Computer.coreFrequency / 2)
                let above = blue(x, y, tile, isAcross: isAcross), docked = blue(isAcross ? x : 1280 - tile, isAcross ? 800 - tile : y, tile, isAcross: isAcross)
                XCTAssertGreaterThan(above[1] - above[0], size / 3, "no folder there")
                // Their middles: the soft edge looks a little different on the shelf.
                XCTAssertEqual(above[0] + above[1], docked[0] + docked[1], "\(above), \(docked): edge \(files), size \(size), number \(index)")
            }
            // The pointer finds what it is over there.
            try click(isAcross ? (columns[first + 3] + 8, 800 - 30) : (1280 - 30, rows[first + 3] + 8), computer)
            XCTAssertEqual(try title(inFront: computer), "D")
        }
    }

    func testAFolderAsAList() throws {
        let computer = try clearedComputer("mkdir Work; cd Work; mkdir Box; echo 1 > a; echo 12345678 > b; echo 123 > \(Self.longNames[0]); cd ..; chmod -R 777 Work; chmod 777 Work Work/*")
        try doubleClick(icon(try place(of: "Work", computer)), computer)
        try move("Work", toX: 180, y: 100, computer)
        let folder = try window("Work", computer)
        try click((folder.x + 60 + 28 + 13, folder.y + 32 + 19), computer)
        try computer.dragPointer(from: (folder.right - 5, folder.bottom - 5), to: (folder.right + 140, folder.bottom - 5))
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Files", computer).contains("shape: 1"))
        try keepPicture("list", computer)
        func row(_ index: Int) -> (x: Int, y: Int) { (folder.x + 60, folder.y + 32 + 38 + 22 + 4 + index * 22 + 10) }
        // Box, the long name, a, b. By size, the largest first: Box, b, the long name, a.
        let columns = try window("Work", computer).right - 14
        try click((columns - 90, folder.y + 32 + 38 + 10), computer)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Files", computer).contains("sort: 2 1"))
        try keepPicture("list-size", computer)
        try click(row(1), computer)
        try press(0x08, command: true, computer) // e
        try computer.typeOnKeyboard("ig\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try contents("/Home/Work/big", computer), "[12345678]")
        // A row dropped on the row of a folder goes into it, and one on the desktop stands there.
        try drag(row(3), row(0), computer)
        XCTAssertEqual(try contents("/Home/Work/Box/a", computer), "[1]")
        try drag(row(1), (1000, 300), computer)
        XCTAssertEqual(try contents("/Home/big", computer), "[12345678]")
        let dropped = try place(of: "big", computer)
        XCTAssertEqual([dropped.x, dropped.y], [904, 258])
        // The next window is a list too. Command with 1 makes icons of it.
        try doubleClick(row(0), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Box"])
        try press(0x1E, command: true, computer)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Files", computer).contains("shape: 0"))
    }

    /// Folders beside each other: a click opens one in the next column, and those above stay in sight.
    func testAFolderAsColumns() throws {
        let computer = try clearedComputer("mkdir -p Work/Box/Deep; echo 1 > Work/Box/one; echo 2 > Work/two; echo 3 > \"Work/Box/\(Self.longNames[0])\"; chmod 777 Work Work/Box Work/Box/Deep; chmod 666 Work/two Work/Box/one Work/Box/8*")
        try doubleClick(icon(try place(of: "Work", computer)), computer)
        try move("Work", toX: 300, y: 100, computer)
        try press(0x20, command: true, computer)
        var folder = try window("Work", computer)
        try computer.dragPointer(from: (folder.right - 5, folder.bottom - 5), to: (folder.right + 480, folder.bottom + 60))
        try computer.run(Mach5Computer.coreFrequency / 2)
        folder = try window("Work", computer)
        let top = folder.y + 32 + 38 + 4 + 10
        // The volume, Home, and Work, each 130 wide or more: Work's Box is first in the third.
        func columnOf(_ index: Int) -> Int { folder.x + index * 130 + 60 }
        try keepPicture("columns", computer)
        try click((columnOf(2), top), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Box"])
        try keepPicture("columns-box", computer)
        // From the column in sight, one, below Deep and the long name, into the folder Work a column before it.
        try drag((columnOf(3), top + 2 * 22), (columnOf(2), top + 5 * 22), computer)
        XCTAssertEqual(try contents("/Home/Work/one", computer), "[1]")
        // The arrows go in and out: Deep, and back to Work, where Box is chosen.
        try press(0x4F, computer)
        try press(0x4F, computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Deep"])
        try press(0x50, computer)
        try press(0x50, computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Work"])
        try press(0x08, command: true, computer) // e
        try computer.typeOnKeyboard("es\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try output(of: "ls /Home/Work", computer).contains("Boxes"))
        // A file pressed in a column above is chosen there.
        try click((columnOf(2), top), computer)
        try click((columnOf(2), top + 2 * 22), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Work"])
        try press(0x2A, command: true, computer)
        XCTAssertEqual(try contents("/Home/.Basket/two", computer), "[2]")
    }
}
