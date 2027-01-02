import XCTest
@testable import Mach5Core

/// The Editor and Settings, by the mouse and the keyboard.
final class EditorTests: DesktopTestCase {
    private let commandN: UInt32 = 0x11, commandS: UInt32 = 0x16, commandZ: UInt32 = 0x1D, commandY: UInt32 = 0x1C, commandA: UInt32 = 0x04
    private let commandX: UInt32 = 0x1B, commandC: UInt32 = 0x06, commandV: UInt32 = 0x19, commandF: UInt32 = 0x09, commandW: UInt32 = 0x1A

    /// The desktop with `text` in the file note, open in the Editor.
    private func computerEditing(_ text: String) throws -> Mach5Computer {
        let computer = try clearedComputer("echo '\(text)' > note; chmod 666 note")
        try doubleClick(icon(try place(of: "note", computer)), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["note"])
        return computer
    }

    private func press(_ usage: UInt32, modifiers: UInt32, times: Int = 1, _ computer: Mach5Computer) throws {
        for _ in 0..<times {
            computer.input.key(usage: usage, down: true, modifiers: modifiers)
            computer.input.key(usage: usage, down: false, modifiers: modifiers)
            try computer.run(Mach5Computer.coreFrequency / 50)
        }
        try computer.run(Mach5Computer.coreFrequency / 3)
    }

    /// Clicks a button of the open question, counted from the right.
    private func answer(_ fromRight: Int, _ computer: Mach5Computer) throws {
        let question = try window("Editor", computer)
        try click((question.right - 18 - 50 - 110 * fromRight, question.bottom - 29), computer)
    }

    private func restart(_ computer: Mach5Computer) throws {
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
    }

    /// From a text to what it was: File > Older Versions, and the Editor follows when one is brought back.
    func testATextsOlderVersionsAreAMenuAway() throws {
        let computer = try computerEditing("before")
        try press(commandA, modifiers: 8, computer)
        try computer.typeOnKeyboard("after")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[after]")
        try click(item(1, of: try menu("Editor", computer)), computer)
        try click(item(5, of: try menu("File", computer)), computer)
        let versions = try window("note, versions", computer)
        try click(versions.handle, computer)
        try press(0x50, modifiers: 0, computer)
        try click((versions.x + 612, versions.y + 32 + 31), computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[before]")
        try computer.run(Mach5Computer.coreFrequency)
        try click(try window("note", computer).handle, computer)
        try press(0x51, modifiers: 8, computer)
        try computer.typeOnKeyboard("more")
        try press(commandS, modifiers: 8, computer)
        XCTAssertTrue(try contents("/Home/note", computer).contains("before"), "the Editor still had the other text")
        XCTAssertEqual(try output(of: "versions /Home/note", computer).split(separator: "\n").filter { $0.contains("bytes") }.count, 3)
    }

    /// A title is whole as long as there is room for it, and then ends in three dots.
    func testALongTitleIsOnlyCutWhereThereIsNoRoom() throws {
        let name = "half filled black hills behind the tall dark hall at half"
        let computer = try clearedComputer("echo text > '\(name)'; chmod 666 '\(name)'")
        _ = try output(of: "open '/Home/\(name)'", computer)
        try computer.run(Mach5Computer.coreFrequency)
        let window = try window(name, computer)
        /// The columns with ink in the title, in all its rows and in the upper ones, where dots have none.
        func ink() -> (all: [Int], upper: [Int]) {
            let row = computer.display.width, pixels = picture(computer)
            func columns(_ rows: Range<Int>) -> [Int] {
                (30..<window.width - 30).filter { x in rows.contains { y in (1...3).allSatisfy { pixels[((window.y + y) * row + window.x + x) * 4 + $0] > 235 } } }
            }
            return (columns(6..<26), columns(6..<16))
        }
        let whole = ink()
        XCTAssertGreaterThan(try XCTUnwrap(whole.upper.last), try XCTUnwrap(whole.all.last) - 4, "the title is cut though there is room")
        try drag((window.right - 6, window.bottom - 6), (window.x + 300, window.bottom - 6), computer)
        let narrow = try self.window(name, computer)
        XCTAssertLessThan(narrow.width, window.width) // as narrow as the Editor goes
        let row = computer.display.width, pixels = picture(computer)
        func isInk(_ x: Int, _ y: Int) -> Bool { (1...3).allSatisfy { pixels[((narrow.y + y) * row + narrow.x + x) * 4 + $0] > 200 } }
        let columns = (34..<narrow.width - 28).filter { x in (6..<26).contains { isInk(x, $0) } }
        let last = try XCTUnwrap(columns.last), end = columns.filter { $0 > last - 9 }
        XCTAssertLessThan(last, narrow.width - 34, "the title runs into the button")
        XCTAssertGreaterThan(last, narrow.width - 60, "there was room for more")
        XCTAssertFalse(end.contains { x in (6..<16).contains { isInk(x, $0) } }, "no dots")
        XCTAssertGreaterThan(zip(end, end.dropFirst()).filter { $1 - $0 > 1 }.count, 0, "no dots")
    }

    func testTextIsChangedUndoneAndSaved() throws {
        let computer = try computerEditing("one\ntwo\nthree")
        let place = try place(of: "note", computer)
        try computer.typeOnKeyboard("zero\n")
        XCTAssertEqual(try windows(computer).map(\.title), ["note (edited)"])
        XCTAssertEqual(try contents("/Home/note", computer), "[one\ntwo\nthree]")
        try press(0x51, modifiers: 0, computer)             // down, to two
        try press(0x4F, modifiers: 1, times: 3, computer)   // shift and right: selects it
        try computer.typeOnKeyboard("2 and a half")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[zero\none\n2 and a half\nthree]")
        XCTAssertEqual(try windows(computer).map(\.title), ["note"])
        // Typing is undone in one step, and done again.
        try press(commandZ, modifiers: 8, computer)
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[zero\none\ntwo\nthree]")
        try press(commandY, modifiers: 8, computer)
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[zero\none\n2 and a half\nthree]")
        let after = try self.place(of: "note", computer)
        XCTAssertEqual([after.x, after.y], [place.x, place.y], "saving moved the icon")
        XCTAssertTrue(try output(of: "stat /Home/note", computer).contains("666"), "saving changed the permissions")
        XCTAssertTrue(try output(of: "verify", computer).contains("0 damaged blocks, 0 wrong name counts, 0 bad"))
    }

    func testLongTextWrapsAndStaysWhole() throws {
        // Changes at random places, by position, against the same changes made here.
        let computer = try computerEditing("start")
        var expected = Array("start\n"), state: UInt32 = 7
        func random(_ limit: Int) -> Int { state = state &* 1_664_525 &+ 1_013_904_223; return Int(state >> 8) % limit }
        for round in 0..<14 {
            let position = random(expected.count + 1)
            try press(0x52, modifiers: 8, computer)                 // to the start
            try press(0x4F, modifiers: 0, times: position, computer)
            if round % 4 == 3 {
                let count = min(random(60), position)
                try press(0x2A, modifiers: 0, times: count, computer)
                expected.removeSubrange(position - count..<position)
            } else {
                let words = (0..<random(14) + 1).map { _ in String(repeating: "abcdefg".randomLetter(random(7)), count: random(11) + 1) }.joined(separator: random(5) == 0 ? "\n" : " ")
                try computer.typeOnKeyboard(words)
                expected.insert(contentsOf: words, at: position)
            }
        }
        // Down through the lines as they are shown and up again leads back to the start.
        try press(0x52, modifiers: 8, computer)
        try press(0x51, modifiers: 0, times: 60, computer)
        try computer.typeOnKeyboard("END")
        try press(0x52, modifiers: 0, times: 60, computer)
        try computer.typeOnKeyboard("START")
        try press(commandS, modifiers: 8, computer)
        let text = try contents("/Home/note", computer)
        XCTAssertEqual(text, "[START" + String(expected) + "END]")
    }

    func testCopyingGoesFromDocumentToDocumentAndToTheTerminal() throws {
        let computer = try computerEditing("echo pasted here > /Home/result")
        try press(commandA, modifiers: 8, computer)
        try press(commandC, modifiers: 8, computer)
        try press(commandN, modifiers: 8, computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["note", "Untitled"])
        try press(commandV, modifiers: 8, computer)
        try press(commandV, modifiers: 8, computer)
        try press(commandS, modifiers: 8, computer)
        // It has no name yet: /Home/Untitled.txt is offered.
        for _ in 0..<12 { try press(0x2A, modifiers: 0, computer) }
        try computer.typeOnKeyboard("twice\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try contents("/Home/twice", computer), "[echo pasted here > /Home/result\necho pasted here > /Home/result]")
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["note", "twice"])
        try press(commandA, modifiers: 8, computer)
        try press(commandX, modifiers: 8, computer)
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/twice", computer), "[]")
        try click(Self.dockSlots[6], computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        try press(commandV, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/result", computer), "[pasted here]")
    }

    func testFindingAndSelectingWithTheMouse() throws {
        let computer = try computerEditing("alpha beta\ngamma Beta delta")
        try press(commandF, modifiers: 8, computer)
        try computer.typeOnKeyboard("beta\n\n")      // found while typing, the next, and round to the first
        try computer.typeOnKeyboard("\n")            // the second again
        try press(0x29, modifiers: 0, computer)
        try computer.typeOnKeyboard("found")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[alpha beta\ngamma found delta]")
        // A double click takes a word: the first letters are 12 from the left, 8 from the top.
        let note = try window("note", computer)
        try doubleClick((note.x + 12 + 9 * 8, note.y + 32 + 8 + 9), computer)
        try computer.typeOnKeyboard("B")
        // Dragging selects from letter to letter: "gamma" in the second line.
        try computer.dragPointer(from: (note.x + 13, note.y + 32 + 8 + 27), to: (note.x + 13 + 9 * 5, note.y + 32 + 8 + 27))
        try computer.typeOnKeyboard("G")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[alpha B\nG found delta]")
    }

    /// In the text and in the line of what is looked for, one click puts the caret there.
    func testOneClickMovesTheCaret() throws {
        let computer = try computerEditing("1234 beta\ngamma delta 12X34")
        let note = try window("note", computer)
        try click((note.x + 12 + 9 * 5, note.y + 32 + 8 + 27), computer)
        try computer.typeOnKeyboard("X")
        try press(commandF, modifiers: 8, computer)
        try computer.typeOnKeyboard("1234")
        try click((note.x + 54 + 9 + 16, note.y + 32 + 20), computer)      // after "12"
        try computer.typeOnKeyboard("X\n")
        try press(0x29, modifiers: 0, computer)
        try computer.typeOnKeyboard("found")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[1234 beta\ngammaX delta found]")
    }

    func testClosingAsksAndAChangedFileIsNotWrittenOver() throws {
        let computer = try computerEditing("first")
        // Changed by someone else while nobody has typed: the Editor follows.
        _ = try output(of: "echo second > /Home/note", computer)
        try computer.run(Mach5Computer.coreFrequency)
        try computer.typeOnKeyboard("the ")
        _ = try output(of: "echo third one > /Home/note", computer)
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[third one]")
        try answer(0, computer) // Cancel
        XCTAssertEqual(try contents("/Home/note", computer), "[third one]")
        try press(commandS, modifiers: 8, computer)
        let question = try XCTUnwrap(windows(computer).first(where: \.isFocused)), room = roomBesideLabel(from: question.right - 18 - 2 * 136 - 10, to: question.right - 18 - 136 - 10, middle: question.bottom - 29, computer)
        XCTAssertGreaterThanOrEqual(min(room.left, room.right), 10, "Save Anyway: \(room)")
        try answer(1, computer) // Save Anyway
        XCTAssertEqual(try contents("/Home/note", computer), "[the second]")
        // Closing: Cancel, then Discard.
        try computer.typeOnKeyboard("not kept")
        try press(commandW, modifiers: 8, computer)
        try answer(0, computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["note (edited)"])
        try press(commandW, modifiers: 8, computer)
        try answer(1, computer)
        XCTAssertEqual(try windows(computer).map(\.title), [])
        XCTAssertEqual(try contents("/Home/note", computer), "[the second]")
        XCTAssertFalse(try output(of: "ls /Home/.desktop/Drafts; echo", computer).split(separator: "\n").dropFirst().contains { Int($0) != nil }, "a draft was left behind")
    }

    func testWhatWasNotSavedIsBackAfterThePowerWasCut() throws {
        let computer = try computerEditing("saved")
        try computer.typeOnKeyboard("unsaved and ")
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        computer.reset()        // no warning at all
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try contents("/Home/note", computer), "[saved]")
        try click(Self.dockSlots[2], computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "note (edited)")
        try press(commandS, modifiers: 8, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[unsaved and saved]")
    }

    func testAFileThatMayNotBeChangedIsSavedElsewhere() throws {
        let computer = try clearedComputer("echo locked > note; chmod 644 note")
        try doubleClick(icon((20, 500)), computer) // the first icon: it could not be given a place of its own
        if try windows(computer).map(\.title) != ["note"] { _ = try output(of: "open /Home/note", computer); try computer.run(Mach5Computer.coreFrequency) }
        try computer.typeOnKeyboard("un")
        try press(commandS, modifiers: 8, computer)
        try answer(0, computer)
        XCTAssertEqual(try contents("/Home/note", computer), "[locked]")
        XCTAssertTrue(try windows(computer).contains { $0.title == "note (edited)" })
    }

    // Settings

    private func openSettings(_ computer: Mach5Computer) throws -> ListedWindow {
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        return try window("Settings", computer)
    }

    func testSettingsTakeEffectAtOnceAndStay() throws {
        let computer = try startedComputer()
        let settings = try openSettings(computer)
        func press(_ x: Int, _ y: Int) throws { try click((settings.x + x, settings.y + 32 + y), computer) }
        func corner() -> [UInt8] { part(picture(computer), x: 1240, y: 300, width: 20, height: 20) }
        let harbour = corner()
        try press(20 + 271 * 2 + 70, 120) // Moss
        let moss = corner()
        XCTAssertNotEqual(moss, harbour)

        try showPage(.windows, of: settings, computer)
        try press(190 + 49, 74)         // windows never snap
        try move("Monitor", toX: 9, y: 300, computer)
        XCTAssertEqual(try window("Monitor", computer).x, 9)
        try click(window("Settings", computer).handle, computer)
        try press(190 + 208 + 49, 74)   // from far away
        try move("Monitor", toX: 25, y: 300, computer)
        XCTAssertEqual(try window("Monitor", computer).x, 0)

        // Large text: the same 80 columns no longer fit, and the shell is told.
        let terminal = try window("Terminal", computer)
        try click(window("Settings", computer).handle, computer)
        try press(40, 236)              // nothing glides
        try showPage(.look, of: settings, computer)
        try press(40, 312)
        // Programs in rows of three: Arcade, Browser, Clock; Dcast, Editor, Game Changer; Monitor, Settings, StrataSphere; Terminal, VCS. Without Clock and Monitor, with the Editor.
        try showPage(.startup, of: settings, computer)
        for program in [2, 4, 6] { try click(gridPlace(program, of: settings), computer) }
        try press(40, 294)              // and not the windows of the last time
        XCTAssertEqual(terminal.width, try window("Terminal", computer).width)

        try restart(computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Untitled", "Terminal"])
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        XCTAssertEqual(corner(), moss)
        let set = try output(of: "attr /Home/.desktop/System", computer)
        for line in ["backdrop: 2", "snapReach: 32", "hasLargeText: 1", "hasMovement: 0", "startPrograms: Editor Terminal"] { XCTAssertTrue(set.contains(line), set) }
        // With things standing still, a window that closes is gone in the next frame, and all still works.
        try computer.typeOnKeyboard("exit\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try windows(computer).map(\.title), ["Untitled"])
    }

    func testOnlyThePageInSightTakesClicksAndKeysTurnIt() throws {
        let computer = try startedComputer()
        let settings = try openSettings(computer)
        func page() -> [UInt8] { part(picture(computer), x: settings.x + 4, y: settings.y + 32, width: settings.width - 8, height: settings.height - 40) }
        computer.input.movePointer(x: settings.x + 200, y: settings.y + 10)
        try computer.run(Mach5Computer.coreFrequency / 5)
        let look = page()
        try press(0x4F, modifiers: 0, times: 4, computer)   // to About, where there is nothing to click
        let about = page()
        XCTAssertNotEqual(about, look)
        for (x, y) in [(600, 120), (40, 312), (239, 74), (343, 154), (40, 236), (40, 126), (311, 126)] { try click((settings.x + x, settings.y + 32 + y), computer) }
        XCTAssertFalse(try output(of: "attr /Home/.desktop/System 2>&1", computer).contains(": 1\n"), "a control out of sight was used")
        XCTAssertEqual([computer.display.width, computer.display.height], [1280, 800])
        try press(0x50, modifiers: 0, times: 6, computer)   // back, and no further than the first
        computer.input.movePointer(x: settings.x + 200, y: settings.y + 10)
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertEqual(page(), look)
    }

    func testTheDockCanStayInTheOrderOfNames() throws {
        let computer = try startedComputer()
        let settings = try openSettings(computer)
        try showPage(.windows, of: settings, computer)
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer)
        try click(window("Terminal", computer).handle, computer)
        for _ in 0..<8 { try computer.typeOnKeyboard("true\n"); try computer.run(Mach5Computer.coreFrequency * 2) }
        XCTAssertEqual(try dockOrder([1, 3, 4, 5, 6], computer), ["Clock", "Home", "Monitor", "Settings", "Terminal"])
    }

    func testTheDockCanBeArrangedByHand() throws {
        let computer = try startedComputer()
        let settings = try openSettings(computer)
        try showPage(.windows, of: settings, computer)
        /// Where the programs that run stand, Files being at 0.
        func title(at place: Int) throws -> String? {
            try click((165 + place * 72, 745), computer)
            return try self.title(inFront: computer)
        }
        /// Other windows may cover Settings, so it comes from its place in the dock.
        func choose(_ order: Int, settingsAt place: Int) throws {
            XCTAssertEqual(try title(at: place), "Settings")
            try click((settings.x + 190 + order * 104 + 49, settings.y + 32 + 154), computer)
            try computer.run(Mach5Computer.coreFrequency)
        }
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer)    // a known order to begin with
        try choose(2, settingsAt: 9)
        XCTAssertEqual(try title(at: 11), "Terminal")
        // Terminal to the place after Files, which stays where it is even when something is dragged over it.
        try drag((165 + 11 * 72, 745), (165 + 72, 745), computer)
        XCTAssertEqual(try title(at: 0), "Home")
        XCTAssertEqual(try title(at: 1), "Terminal")
        XCTAssertEqual(try title(at: 4), "Clock")
        try drag((165 + 4 * 72, 745), (120, 600), computer)
        XCTAssertEqual(try title(at: 1), "Clock")
        XCTAssertEqual(try title(at: 2), "Terminal")
        XCTAssertEqual(try title(at: 0), "Home")
        // Files itself is not to be moved.
        try drag((165, 745), (165 + 3 * 72, 745), computer)
        XCTAssertEqual(try title(at: 0), "Home")
        // Use changes nothing.
        try click(window("Monitor", computer).handle, computer)
        for _ in 0..<8 { try computer.typeOnKeyboard(" "); try computer.run(Mach5Computer.coreFrequency * 2) }
        XCTAssertEqual(try title(at: 1), "Clock")
        // Another order and back: it is as it was arranged.
        try choose(1, settingsAt: 10)
        XCTAssertEqual(try title(at: 11), "Terminal")
        try choose(2, settingsAt: 9)
        XCTAssertEqual(try title(at: 1), "Clock")
        XCTAssertEqual(try title(at: 2), "Terminal")

        try computer.run(Mach5Computer.coreFrequency)
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try title(at: 1), "Clock")
        XCTAssertEqual(try title(at: 2), "Terminal")
    }
}

private extension String {
    func randomLetter(_ index: Int) -> Character { self[self.index(startIndex, offsetBy: index)] }
}
