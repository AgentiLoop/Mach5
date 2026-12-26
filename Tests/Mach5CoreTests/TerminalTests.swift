import XCTest
@testable import Mach5Core

/// X51's Terminal as programs that use its whole screen see it. What it shows is read from the
/// text it keeps, which is that of the usual screen.
final class TerminalTests: DesktopTestCase {
    private func type(_ text: String, _ computer: Mach5Computer) throws {
        try computer.typeOnKeyboard(text)
        try computer.run(Mach5Computer.coreFrequency)
    }

    private func kept(_ computer: Mach5Computer) throws -> [String] {
        try computer.run(Mach5Computer.coreFrequency)
        return try output(of: "cat /Home/.desktop/Terminals/1", computer).components(separatedBy: "\n").dropFirst().map { $0 }
    }

    /// Has the Terminal print `codes`, in which E stands for the escape character, after clearing it.
    private func show(_ codes: String, _ computer: Mach5Computer) throws -> [String] {
        computer.console.type("read E\n\u{1B}\n")
        _ = try output(of: "echo -n \"\(codes.replacingOccurrences(of: "~E", with: "${E}"))\" > /Home/codes", computer)
        try type("clear; cat codes; sleep 2\n", computer)
        let lines = try kept(computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        return lines
    }

    func testItKnowsTheCodesOfTheScreen() throws {
        let computer = try startedComputer()
        func check(_ codes: String, _ wanted: [String], line: UInt = #line) throws {
            // What was on the screen before is above; the new is at the end.
            let lines = Array(try show(codes + "~E[20;1Hend", computer).drop { $0 != wanted[0] })
            XCTAssertEqual(Array(lines.prefix(wanted.count)), wanted, line: line)
        }
        // Rows that scroll between others that stay, both ways, and lines put in and taken out.
        try check("first\n1\n2\n3\nlast~E[2;4r~E[4;1H\n4~E[r", ["first", "2", "3", "4", "last"])
        try check("top\n1\n2\n3\nlast~E[2;4r~E[2;1H~EM0~E[r", ["top", "0", "1", "2", "last"])
        try check("head\na\nb\nc~E[2;1H~E[Lnew~E[4;1H~E[M", ["head", "new", "a", "c"])
        // Within a line.
        try check("start\nabcdef~E[2;3H~E[2P~E[2;1H~E[@_~E[2;5H~E[X", ["start", "_abe", ""])
        try check("begin\n12345678~E[2;3H~E[1K~E[2;6H~E[K", ["begin", "   45"])
        // A place that is remembered, moves, and the same letter again.
        try check("mark~E7~E[5;5Hfar~E8ed~E[2Gx~E[3dy~E[1E-~E[4b", ["mxrked", "", "  y", "-----", "    far"])
        // The other screen: nothing of it stays, and what comes after goes on where it was.
        try check("before ~E[?1049h~E[2Jother~E[3;3Hscreen~E[?1049lafter", ["before after", ""])
        // Letters of more than one byte, a wide one, one that is broken.
        try check("letters\n\u{e4}\u{250C}\u{2500}\u{4E2D}|~E[2;4H.", ["letters", "\u{e4}\u{250C}\u{2500}. |"])
        // Colours and marks of all kinds.
        try check("colours\n~E[1;4;38;5;200;48;2;1;2;3mA~E[22;24;39;49;91mB~E[38:2::9:8:7mC~E[m.", ["colours", "\u{1B}[0;1;4;38;5;200;48;2;1;2;3mA\u{1B}[0;38;5;9mB\u{1B}[0;38;2;9;8;7mC\u{1B}[0;37m."])
        // What it does not know it leaves out: titles, other alphabets, shapes of the caret.
        try check("quiet~E]8;;http://x~E\\\\~E(B~E[2 q~E[?12h~E[>4;1m~EP1;2qxx~E\\\\ly", ["quietly"])
        try type("echo ok\n", computer)
        XCTAssertTrue(try kept(computer).contains("ok"))
    }

    /// One click on the command that is being typed puts the caret there, also in one of several rows.
    func testAClickMovesTheCaretInACommand() throws {
        let computer = try startedComputer(), window = try window("Terminal", computer)
        func clickCell(_ row: Int, _ column: Int) throws { try click((window.x + 10 + 9 * column + 4, window.y + 32 + 10 + 18 * row + 9), computer) }
        try type("clear\n", computer)
        try type("echo one two > at", computer)
        try clickCell(0, 4 + 9)
        try type("X-", computer)
        try clickCell(0, 60)                        // right of it all: the end
        try type("tic", computer)
        try clickCell(0, 1)                         // the prompt: the beginning
        try type("echo no; ", computer)
        try clickCell(9, 3)                         // nothing is there
        try type("true; \n", computer)
        XCTAssertEqual(try contents("/Home/attic", computer), "[one X-two]")
        XCTAssertTrue(try kept(computer).contains("no"))
        // Three rows: letters put in and taken out in each, and what is shown is what is carried out.
        try type("clear\n", computer)
        var digits = Array(String(repeating: "0123456789", count: 18))
        try type("echo " + String(digits) + " > long", computer)
        func putIn(_ letter: String, _ row: Int, _ column: Int) throws { // the text begins at cell 9
            try clickCell(row, column)
            try type(letter, computer)
            digits.insert(Character(letter), at: row * 80 + column - 9)
        }
        try putIn("A", 0, 12)
        try putIn("B", 2, 5)
        try putIn("C", 1, 0)
        try putIn("D", 0, 79)
        try putIn("E", 1, 79)
        try clickCell(1, 40)
        try press(0x2A, computer)
        digits.remove(at: 80 + 40 - 9 - 1)
        let command = Array("~ $ echo " + String(digits) + " > long")
        try type("\necho after\n", computer)
        XCTAssertEqual(try contents("/Home/long", computer), "[" + String(digits) + "]")
        // And what is on the screen is that, once, with nothing over it.
        let rows = stride(from: 0, to: command.count, by: 80).map { String(command[$0..<min($0 + 80, command.count)]) }
        let lines = try kept(computer)
        XCTAssertEqual(Array(lines.drop { $0 != rows[0] }.prefix(5)), rows + ["", "~ $ echo after"], "\(lines.suffix(12))")
        // One that ends with a full row, and the row after it.
        try type("clear\n", computer)
        try type("echo " + String(repeating: "z", count: 80 - 9 - 6) + " > ful", computer)
        try type("l", computer)
        for _ in 0..<3 { try press(0x50, computer) }
        try press(0x4F, computer)
        try type("u", computer)
        try clickCell(0, 9)
        try type("y\n", computer)
        XCTAssertEqual(try contents("/Home/fuull", computer), "[y" + String(repeating: "z", count: 80 - 9 - 6) + "]")
    }

    func testTheTitleIsTheProgramsWhileItWantsOne() throws {
        let computer = try startedComputer()
        _ = try show("~E[22t~E]2;A program~E\\\\", computer)
        XCTAssertTrue(try windows(computer).contains { $0.title == "A program" })
        _ = try show("~E[23t", computer)
        XCTAssertTrue(try windows(computer).contains { $0.title == "Terminal" })
    }

    func testKeysClicksAndPastesReachAProgram() throws {
        let computer = try startedComputer()
        try move("Terminal", toX: 200, y: 100, computer)
        let window = try window("Terminal", computer)
        try type("echo -n 'so it is' > .desktop/Clipboard; keys\n", computer)
        let screen = picture(computer)
        // Boxes join: the upright line at the left of the first one goes through three rows without a gap.
        let left = window.x + 10 + 2 * 9 + 4, top = window.y + 32 + 10 + 2 * 18 + 9
        let ink = part(screen, x: left, y: top, width: 1, height: 1)
        XCTAssertNotEqual(ink, part(screen, x: left - 3, y: top + 20, width: 1, height: 1))
        XCTAssertTrue((0..<36).allSatisfy { part(screen, x: left, y: top + $0, width: 1, height: 1) == ink }, "the box has gaps")
        func key(_ usage: UInt32, _ modifiers: UInt32 = 0) throws {
            computer.input.key(usage: usage, down: true, modifiers: modifiers)
            computer.input.key(usage: usage, down: false, modifiers: modifiers)
            try computer.run(Mach5Computer.coreFrequency / 5)
        }
        for (usage, modifiers) in [(0x04, 0), (0x04, 1), (0x04, 2), (0x04, 4), (0x29, 0), (0x52, 0), (0x4F, 2), (0x4A, 0), (0x4B, 0), (0x4E, 1), (0x3A, 0), (0x3E, 0), (0x45, 5), (0x2B, 1), (0x28, 0), (0x28, 4), (0x2A, 0), (0x4C, 0), (0x2C, 2)] as [(UInt32, UInt32)] { try key(usage, modifiers) }
        try press(0x19, command: true, computer)        // paste
        let place = (x: window.x + 10 + 9 * 20 + 4, y: window.y + 32 + 10 + 18 * 12 + 9)
        try drag(place, (place.x + 27, place.y + 18), computer)
        computer.input.scroll(lines: -1)
        try computer.run(Mach5Computer.coreFrequency / 5)
        // Another size.
        try drag((window.right - 6, window.bottom - 6), (window.right - 6 - 90, window.bottom - 6 - 36), computer)
        try computer.run(Mach5Computer.coreFrequency)
        try key(0x06, 2)
        let lines = try kept(computer)
        let heard = lines.filter { ["key ", "mouse", "paste", "size "].contains(where: $0.hasPrefix) }
        let keys = ["a", "A", "Control-a", "Option-a", "Escape", "Up", "Control-Right", "Home", "Page Up", "Shift-Page Down", "F1", "F5", "Option-Shift-F12", "Shift-Tab", "Enter", "Option-Enter", "Backspace", "Delete", "Control-Space"]
        XCTAssertEqual(Array(heard.prefix(keys.count)), keys.map { "key " + $0 })
        let rest = heard.dropFirst(keys.count)
        XCTAssertEqual(rest.first, "paste 8 bytes: so it is")
        XCTAssertTrue(rest.contains("mouse press, button 0, row 12, column 20"), "\(rest)")
        XCTAssertTrue(rest.contains("mouse drag, button 0, row 13, column 23"), "\(rest)")
        XCTAssertTrue(rest.contains("mouse release, button 0, row 13, column 23"), "\(rest)")
        XCTAssertTrue(rest.contains("mouse wheel up, button 0, row 13, column 23"), "\(rest)")
        XCTAssertTrue(rest.last?.hasPrefix("size 70 x 23") == true, "\(rest)")
        XCTAssertFalse(lines.contains { $0.contains("Control-C ends") }, "the other screen was kept")
        XCTAssertTrue(lines.contains { $0.hasSuffix("; keys") })
    }

    /// The shell clears up after a program that could not.
    func testAProgramThatIsKilledLeavesTheTerminalUsable() throws {
        let computer = try startedComputer()
        try type("keys\n", computer)
        let process = try XCTUnwrap(try output(of: "ps", computer).split(separator: "\n").first { $0.hasSuffix(" keys") || $0.contains(" keys ") }?.split(separator: " ").first)
        _ = try output(of: "kill -9 \(process)", computer)
        try computer.run(Mach5Computer.coreFrequency)
        try type("cat\nit is echoed\n", computer)
        try press(0x07, computer)
        computer.input.key(usage: 0x06, down: true, modifiers: 2)
        computer.input.key(usage: 0x06, down: false, modifiers: 2)
        try click(try window("Terminal", computer).handle, computer)
        try type("echo again\n", computer)
        let lines = try kept(computer)
        XCTAssertEqual(lines.filter { $0 == "it is echoed" }.count, 2, "\(lines)")
        XCTAssertTrue(lines.contains("again"), "\(lines)")
        XCTAssertFalse(lines.contains { $0.contains("[<") }, "\(lines)")
    }
}
