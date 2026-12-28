import XCTest
@testable import Mach5Core

/// The desktop as it was left: its windows, where and as large as they were, with what they showed.
final class LastDesktopTests: DesktopTestCase {
    /// As when the Mac's app is quit: the computer runs on for a moment and is gone. Another one starts from its volume.
    private func quitAndStart(_ computer: Mach5Computer, build: URL = buildFolder, _ prepare: (Mach5Computer) -> Void = { _ in }) throws -> Mach5Computer {
        try computer.run(Mach5Computer.coreFrequency * 7 / 2)
        computer.discardProcessor()
        let left = try XCTUnwrap(disk), copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: left, to: copy)
        try FileManager.default.removeItem(at: left)
        disk = copy
        try SystemVolume.update(copy, from: build.appendingPathComponent("X51.img"))     // as the app does; only another build changes it
        let next = try Mach5Computer(rom: [UInt8](try Data(contentsOf: build.appendingPathComponent("BootROM.bin"))), processorCount: Self.processorCount)
        try next.storage.attach(image: copy)
        next.compilesBlocks = true
        prepare(next)
        try next.run(Mach5Computer.coreFrequency * 4)
        return next
    }

    /// Everything but the numbers, which every start gives anew; from back to front.
    private func places(_ computer: Mach5Computer) throws -> [String] {
        try windows(computer).map { "\($0.title) \($0.x),\($0.y) \($0.width)x\($0.height)\($0.isFocused ? " in front" : "")" }
    }

    func testWindowsComeBackWhereAndAsLargeAsTheyWere() throws {
        var computer = try startedComputer()
        let clock = try window("Clock", computer)
        try click((clock.x + 18, clock.y + 16), computer)
        try move("Terminal", toX: 300, y: 200, computer)
        let terminal = try window("Terminal", computer)
        try drag((terminal.right - 6, terminal.bottom - 6), (terminal.right - 150, terminal.bottom - 90), computer)
        XCTAssertLessThan(try window("Terminal", computer).width, terminal.width - 100)
        try computer.typeOnKeyboard("/Apps/Editor /Home/Welcome.txt &\n")
        try computer.run(Mach5Computer.coreFrequency)
        try move("Welcome.txt", toX: 90, y: 60, computer)
        // Text without a file, two folders, a window rolled up, and one that cannot be resized.
        try press(0x11, command: true, computer)
        try computer.typeOnKeyboard("words")
        try computer.run(Mach5Computer.coreFrequency * 2)
        try move("Untitled (edited)", toX: 200, y: 330, computer)
        try click(Self.dockSlots[3], computer)
        try move("Home", toX: 500, y: 420, computer)
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        try move("Settings", toX: 340, y: 0, computer)
        try doubleClick(window("Monitor", computer).handle, computer)
        XCTAssertEqual(try window("Monitor", computer).height, 32)
        try click(window("Home", computer).handle, computer)
        let before = try places(computer)
        XCTAssertEqual(before.count, 6, "\(before)")

        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), before)
        // It goes on being kept, and rolls down to its old size.
        try doubleClick(window("Monitor", computer).handle, computer)
        XCTAssertEqual(try window("Monitor", computer).height, 372)
        let again = try places(computer)
        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), again)
    }

    func testJoinedWindowsStayJoinedAndAnEmptyDesktopEmpty() throws {
        var computer = try startedComputer()
        let monitor = try window("Monitor", computer)
        try move("Terminal", toX: monitor.x - (try window("Terminal", computer)).width - 5, y: monitor.y, computer)
        XCTAssertEqual(try window("Terminal", computer).group, try window("Monitor", computer).group)
        let before = try places(computer)
        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), before)
        XCTAssertEqual(try window("Terminal", computer).group, try window("Monitor", computer).group)
        for window in try windows(computer) { try click((window.x + 18, window.y + 16), computer) }
        XCTAssertEqual(try places(computer), [])
        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), [])
    }

    /// One volume for both processors: only the system and the programs change with the processor.
    func testTheOtherProcessorHasTheSameDesktop() throws {
        let arm64 = Self.buildFolder, powerPC = arm64.deletingLastPathComponent()
        try XCTSkipUnless(arm64.lastPathComponent == "Arm64", "needs a virtual machine: Tests/arm64.sh")
        var computer = try startedComputer(build: powerPC)
        XCTAssertEqual(computer.processorKind, .powerPC)
        try move("Terminal", toX: 300, y: 200, computer)
        let clock = try window("Clock", computer)
        try click((clock.x + 18, clock.y + 16), computer)
        _ = try output(of: "echo from the PowerPC > /Home/note; attr /Home/note position '400 300'; touch /Home/.desktop/System; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System backdrop 2", computer)
        let command = "cat /Home/note; attr /Home/note; attr /Home/.desktop/System; ls -a /Home"
        let before = try places(computer), kept = try output(of: command, computer)
        XCTAssertTrue(kept.contains("from the PowerPC") && kept.contains("400 300") && kept.contains("backdrop: 2"), kept)

        computer = try quitAndStart(computer, build: arm64)
        XCTAssertEqual(computer.processorKind, .arm64)
        XCTAssertTrue(try output(of: "uname -a", computer).contains("Arm64"))
        XCTAssertEqual(try places(computer), before)
        XCTAssertEqual(try output(of: command, computer), kept)
        _ = try output(of: "echo and from the Arm64 >> /Home/note", computer)
        try move("Terminal", toX: 120, y: 90, computer)
        let moved = try places(computer)

        computer = try quitAndStart(computer, build: powerPC)
        XCTAssertTrue(try output(of: "uname -a", computer).contains("PowerPC"))
        XCTAssertEqual(try places(computer), moved)
        XCTAssertTrue(try output(of: "cat /Home/note", computer).contains("from the PowerPC\nand from the Arm64"))
        XCTAssertTrue(try output(of: "verify", computer).contains("0 damaged blocks, 0 wrong name counts, 0 bad directory entries"))
    }

    /// Its text, its directory and the commands typed; not after it was closed.
    func testATerminalComesBackWithItsTextDirectoryAndCommands() throws {
        func type(_ text: String, _ computer: Mach5Computer) throws {
            try computer.typeOnKeyboard(text)
            try computer.run(Mach5Computer.coreFrequency)
        }
        func text(_ number: Int, _ computer: Mach5Computer) throws -> String { try output(of: "cat /Home/.desktop/Terminals/\(number)", computer) }
        var computer = try startedComputer()
        try type("mkdir Work; cd Work; seq 40; echo -n red; ls /System\n", computer)
        try type("echo first > proof\n", computer)
        // A second one, narrower, with other text.
        try press(0x11, command: true, computer)
        try type("echo the other one\n", computer)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 2)
        let second = try XCTUnwrap(try windows(computer).first(where: \.isFocused))
        try drag((second.right - 6, second.bottom - 6), (second.right - 150, second.bottom - 90), computer)
        try computer.run(Mach5Computer.coreFrequency)
        let before = try places(computer), firstText = try text(1, computer), secondText = try text(2, computer)
        XCTAssertTrue(firstText.contains("\n39\n40\n") && firstText.contains("~/Work $ echo first > proof"), firstText)
        XCTAssertTrue(secondText.contains("$ echo the other one\nthe other one\n"), secondText)
        let shown = part(picture(computer), x: second.x + 10, y: second.y + 42, width: 400, height: 40)

        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), before)
        XCTAssertEqual(try text(1, computer), firstText)
        XCTAssertEqual(try text(2, computer), secondText)
        XCTAssertTrue(shown == part(picture(computer), x: second.x + 10, y: second.y + 42, width: 400, height: 40), "the second Terminal shows something else")
        // Up twice in the second: the last command of all, then the one before it.
        try press(0x52, computer)
        try press(0x52, computer)
        try type("; pwd >> proof\n", computer)
        XCTAssertEqual(try output(of: "cat /Home/proof", computer).split(separator: "\n").suffix(2), ["first", "/Home"])
        // Closed, it is forgotten; the first is still in its directory.
        try press(0x1A, command: true, computer)
        XCTAssertFalse(try output(of: "ls /Home/.desktop/Terminals", computer).contains("2"))
        try click(try window("Terminal", computer).handle, computer)
        try type("pwd > place\n", computer)
        XCTAssertTrue(try output(of: "cat /Home/Work/place", computer).contains("/Home/Work\n"))
        // Cleared text does not come back to the screen.
        try type("clear\n", computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Terminals/1 shape", computer).contains("80 25 0"))
        computer = try quitAndStart(computer)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Terminals/1 shape", computer).contains("80 25 0"))
        // A new one after the last was closed is empty.
        try press(0x1A, command: true, computer)
        for place in [Self.dockSlots[8]] + Self.dockSlots[..<7] where try !windows(computer).contains(where: { $0.title == "Terminal" }) {   // the order is that of use: first the place beside Files
            try click(place, computer)
            try computer.run(Mach5Computer.coreFrequency)
        }
        XCTAssertFalse(try output(of: "cat /Home/.desktop/Terminals/* 2>&1", computer).contains("39"))
        // In large text it has the same size too, and colours stay.
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        try press(0x17, command: true, computer)
        computer.console.type("read escape\n\u{1B}\n")
        _ = try output(of: "echo \"${escape}[31mred ${escape}[7mreversed${escape}[0m plain\" > /Home/colours", computer)
        try type("cat colours\n", computer)
        let large = try places(computer), largeText = try text(1, computer)
        XCTAssertTrue(largeText.contains("\u{1B}[0;31mred \u{1B}[0;7;31mreversed\u{1B}[0;37m plain\n"), largeText)
        computer = try quitAndStart(computer)
        XCTAssertEqual(try places(computer), large)
        XCTAssertEqual(try text(1, computer), largeText)
    }

    func testTheBrowserComesBackToItsPage() throws {
        let address = "https://example.org/" + String(repeating: "a long way/", count: 20) + "end"
        var views: [PortholeView] = [], asked: [String] = []
        func attach(_ computer: Mach5Computer) {
            computer.porthole.onOpen = { view in
                views.append(view)
                view.onMessage = { if $0.kind == .go { asked.append($0.text) } }
            }
        }
        var computer = try startedComputer()
        attach(computer)
        try computer.typeOnKeyboard("/Apps/Browser example.org &\n")
        try computer.run(Mach5Computer.coreFrequency)
        views[0].post(PortholeMessage(.address, body: Data(address.utf8)))
        try computer.run(Mach5Computer.coreFrequency / 5)
        let shown = try window("Browser", computer)
        try drag((shown.right - 6, shown.bottom - 6), (shown.right - 206, shown.bottom - 106), computer)
        try move("Browser", toX: 222, y: 99, computer)
        let before = try places(computer)
        computer = try quitAndStart(computer, attach)
        XCTAssertEqual(asked, ["example.org", address])
        XCTAssertEqual(try places(computer), before)
    }

    /// Nothing that is gone holds up the rest, and with the setting off the chosen programs start.
    func testWhatIsGoneIsLeftOutAndTheSettingTurnsItOff() throws {
        var computer = try startedComputer()
        _ = try output(of: "mkdir /Home/Work; chmod 777 /Home/Work", computer)
        try computer.typeOnKeyboard("open /Home/Work\n")
        try computer.run(Mach5Computer.coreFrequency)
        let clock = try window("Clock", computer)
        try click((clock.x + 18, clock.y + 16), computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Monitor", "Terminal", "Work"])
        _ = try output(of: "rmdir /Home/Work; mkdir /Home/Other", computer)
        computer = try quitAndStart(computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Monitor", "Terminal"])

        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.startup, of: settings, computer)
        try click((settings.x + 40, settings.y + 32 + 294), computer)
        XCTAssertTrue(try output(of: "ls /Home/.desktop/Terminals", computer).contains("1.directory"))
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("remembersDesktop: 0"))
        computer = try quitAndStart(computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor", "Terminal"])
        XCTAssertFalse(try output(of: "ls /Home/.desktop/Terminals; echo", computer).split(separator: "\n").dropFirst().contains("1"), "the text is kept with the setting off")
    }
}
