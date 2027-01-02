import XCTest
@testable import Mach5Core

/// Windows, menus and the dock.
final class ScreenTests: DesktopTestCase {
    func testKeysReachTheShellInTheWindow() throws {
        let computer = try startedComputer()
        XCTAssertGreaterThan(Set(picture(computer)).count, 50, "the display is blank")
        XCTAssertTrue(try window("Terminal", computer).isFocused)
        try computer.typeOnKeyboard("echo \"Typed: ~!@#$%^&*()_+{}|:<>?[];',./-=\" > keys\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertTrue(try output(of: "cat /Home/keys", computer).contains("Typed: ~!@#$%^&*()_+{}|:<>?[];',./-="))
        XCTAssertTrue(try output(of: "stat /Home/keys", computer).contains("user 100"), "the window's shell is not the desktop user's")
    }

    func testCommandQQuitsTheProgramInFrontAlone() throws {
        let computer = try startedComputer()
        XCTAssertTrue(try window("Terminal", computer).isFocused)
        try press(0x14, command: true, computer)
        let left = try windows(computer).map(\.title)
        XCTAssertFalse(left.contains("Terminal"), "Command-Q did not quit it")
        XCTAssertTrue(left.contains("Clock") && left.contains("Monitor"), "Command-Q quit more than one program")
    }

    func testCommandHHidesTheProgramInFrontAndTheDockBringsItBack() throws {
        let computer = try startedComputer()
        try press(0x11, command: true, computer) // another Terminal, a program of its own
        try computer.run(Mach5Computer.coreFrequency)
        let before = try windows(computer).filter { $0.title == "Terminal" }
        XCTAssertEqual(before.count, 2)
        try press(0x0B, command: true, computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor"])
        let next = try XCTUnwrap(try title(inFront: computer))
        XCTAssertEqual(try menuTitles(computer), [next])
        // Both are back where they were, the same in front, and take keys.
        try click(Self.dockSlots[6], computer)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }, before)
        try computer.typeOnKeyboard("echo fine > keys\n")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertTrue(try output(of: "cat /Home/keys", computer).contains("fine\n"))
        // The menu's item does the same, one program after another, down to the desktop.
        for _ in 0..<3 {
            let front = try XCTUnwrap(try title(inFront: computer)), main = try menu(front, computer)
            try click(item((main.height - 26) / 24 - 2, of: main), computer)
            XCTAssertFalse(try windows(computer).contains { $0.title == front }, "\(front) is not hidden")
        }
        XCTAssertEqual(try windows(computer), [])
        XCTAssertEqual(try menuTitles(computer), ["Files"])
        try press(0x0B, command: true, computer) // the desktop itself stays
        XCTAssertEqual(try menuTitles(computer), ["Files"])
        try click(Self.dockSlots[1], computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Clock"])
    }

    func testCommandOptionHHidesEveryOtherProgram() throws {
        let computer = try startedComputer()
        let before = try windows(computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        try press(0x0B, command: true, option: true, computer)
        XCTAssertEqual(try windows(computer), before.filter { $0.title == "Terminal" })
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        try click(Self.dockSlots[1], computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Terminal"])
        // The menu's item does the same.
        try click(item(0, of: try menu("Clock", computer)), computer)
        try click(item(1, of: try menu("Info", computer)), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Clock"])
        XCTAssertEqual(try title(inFront: computer), "Clock")
    }

    func testCommandEscapeHidesAndShowsTheMenusOfTheProgramInFront() throws {
        let computer = try startedComputer()
        let before = try windows(computer), main = try menu("Terminal", computer)
        try click(item(1, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "Shell"])
        try press(0x29, command: true, computer)
        XCTAssertEqual(try menuTitles(computer), [])
        XCTAssertEqual(try windows(computer), before, "the windows did not stay as they were")
        // Another program has its own, and these stay hidden when it is in front again.
        try click(Self.dockSlots[1], computer)
        XCTAssertEqual(try menuTitles(computer), ["Clock"])
        try click(Self.dockSlots[6], computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        XCTAssertEqual(try menuTitles(computer), [])
        // Held down, as the Pi's keyboard repeats it, it counts once; the open menu was closed.
        for _ in 0..<4 { computer.input.key(usage: 0x29, down: true, modifiers: 8) }
        computer.input.key(usage: 0x29, down: false, modifiers: 8)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try windows(computer, menus: true), [main])
        // Hidden, their keys still work.
        try press(0x29, command: true, computer)
        XCTAssertEqual(try menuTitles(computer), [])
        try press(0x14, command: true, computer)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Terminal" }, "Command-Q did not quit it")
        XCTAssertFalse(try menuTitles(computer).isEmpty)
    }

    func testAWindowJoinedToAHiddenOneIsLeftAlone() throws {
        let computer = try startedComputer()
        let clock = try window("Clock", computer)
        try move("Terminal", toX: clock.right + 5, y: clock.y, computer)
        XCTAssertEqual(try window("Terminal", computer).group, try window("Clock", computer).group)
        try press(0x0B, command: true, computer)
        let alone = try window("Clock", computer)
        XCTAssertEqual(alone.group, alone.number)
        try move("Clock", toX: clock.x + 40, y: clock.y + 150, computer)
        try click(Self.dockSlots[6], computer)
        let back = try window("Terminal", computer)
        XCTAssertEqual([back.x, back.y], [clock.right, clock.y], "it was moved while it was hidden")
        XCTAssertTrue(back.isFocused)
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

    func testAWindowFillsTheScreenAndGoesBack() throws {
        let computer = try startedComputer(), before = try window("Terminal", computer)
        func clickFill() throws {
            let window = try window("Terminal", computer)
            computer.input.movePointer(x: window.x + 40, y: window.y + 16)
            for isDown in [true, false] { computer.input.button(0, down: isDown, modifiers: 4); try computer.run(Mach5Computer.coreFrequency / 50) }
            try computer.run(Mach5Computer.coreFrequency)
        }
        try clickFill()
        let filled = try window("Terminal", computer)
        XCTAssertEqual([filled.x, filled.y], [0, 0])
        XCTAssertLessThanOrEqual(filled.width, 1280); XCTAssertGreaterThan(filled.width, 1240)
        XCTAssertLessThanOrEqual(filled.height, 800); XCTAssertGreaterThan(filled.height, 740)
        try clickFill()
        XCTAssertEqual(try window("Terminal", computer), before)
        // Joined to another it leaves that where it is.
        let clock = try window("Clock", computer)
        try clickFill()
        XCTAssertEqual(try window("Clock", computer), clock)
    }

    func testGreenButtonsEnterFullScreenAndEscapeRestoresTheWindow() throws {
        let computer = try startedComputer()
        for title in ["Terminal", "Terminal"] {
            let before = try window(title, computer)
            try click((before.x + 40, before.y + 16), computer)
            let whole = try window(title, computer)
            XCTAssertEqual([whole.x, whole.y, whole.width, whole.height], [0, 0, 1280, 800])
            let shown = picture(computer)
            let paper = Array(shown[(400 * 1280 + 1200) * 4 ..< (400 * 1280 + 1200) * 4 + 4])
            for pixel in [0, 1279, 799 * 1280, 800 * 1280 - 1, 745 * 1280 + 640] {
                XCTAssertEqual(Array(shown[pixel * 4 ..< pixel * 4 + 4]), paper, "a title, menu, dock or corner covers full screen")
            }
            try computer.typeOnKeyboard("echo whole > fullscreen-test\n")
            try computer.run(Mach5Computer.coreFrequency / 5)
            XCTAssertTrue(try output(of: "cat /Home/fullscreen-test", computer).contains("whole\n"))
            try press(0x29, computer)
            XCTAssertEqual(try window(title, computer), before)
        }
        for title in ["Clock", "Monitor"] {
            try click(try window(title, computer).handle, computer)
            let before = try window(title, computer)
            func fill() throws {
                let shown = try window(title, computer)
                computer.input.movePointer(x: shown.x + 40, y: shown.y + 16)
                for down in [true, false] { computer.input.button(0, down: down, modifiers: 4); try computer.run(Mach5Computer.coreFrequency / 50) }
                try computer.run(Mach5Computer.coreFrequency)
            }
            try fill()
            let filled = try window(title, computer)
            XCTAssertEqual([filled.x, filled.y, filled.width, filled.height], [0, 0, 1280, 800])
            try click((40, 16), computer)
            let whole = try window(title, computer)
            XCTAssertEqual([whole.x, whole.y, whole.width, whole.height], [0, 0, 1280, 800])
            XCTAssertTrue(whole.isFocused)
            try drag((1274, 794), (1100, 650), computer)
            XCTAssertEqual(try window(title, computer), whole, "full screen must not have resize grips")
            try press(0x29, computer)
            XCTAssertEqual(try window(title, computer), filled)
            try fill()
            XCTAssertEqual(try window(title, computer), before)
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

        // The rings near the end of the title part them.
        let joined = try window("Clock", computer)
        try computer.click(x: joined.right - 46, y: joined.y + 16)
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

    func testAWindowIsResizedByItsLeftCorner() throws {
        let computer = try startedComputer()
        try move("Terminal", toX: 300, y: 120, computer)
        let before = try window("Terminal", computer)
        try computer.dragPointer(from: (before.x + 6, before.bottom - 6), to: (before.x + 126, before.bottom + 74))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let after = try window("Terminal", computer)
        XCTAssertEqual([after.x, after.y, after.width, after.height], [before.x + 120, before.y, before.width - 120, before.height + 80])
        // Far too small: the program decides how small it can be, and the right edge stays.
        try computer.dragPointer(from: (after.x + 6, after.bottom - 6), to: (after.right - 20, after.y + 40))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let smallest = try window("Terminal", computer)
        XCTAssertGreaterThan(smallest.width, 180)
        XCTAssertEqual([smallest.right, smallest.y], [after.right, after.y])
        // The right corner leaves the left edge alone again.
        try computer.dragPointer(from: (smallest.right - 6, smallest.bottom - 6), to: (smallest.right + 94, smallest.bottom + 54))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let last = try window("Terminal", computer)
        XCTAssertEqual([last.x, last.y, last.width], [smallest.x, smallest.y, smallest.width + 100])
    }

    func testAWindowRollsUpIntoItsTitleAndDownAgain() throws {
        let computer = try startedComputer()
        for title in ["Monitor", "Clock"] {
            let window = try window(title, computer)
            try click((window.x + 18, window.y + 16), computer)
        }
        try move("Terminal", toX: 300, y: 120, computer)
        let before = try window("Terminal", computer)
        func below(_ x: Int, _ y: Int) -> [UInt8] { part(picture(computer), x: x + 20, y: y + 100, width: 300, height: 200) }
        let shown = below(before.x, before.y)

        try doubleClick(before.handle, computer)
        let rolled = try window("Terminal", computer)
        XCTAssertEqual([rolled.x, rolled.y, rolled.width, rolled.height], [before.x, before.y, before.width, 32])
        let backdrop = below(before.x, before.y)
        XCTAssertFalse(backdrop == shown, "the contents are still there")
        // It still has the keys; what it draws does not show until it is down.
        try computer.typeOnKeyboard("echo rolled > /Home/rolled; ls /\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try contents("/Home/rolled", computer), "[rolled]")
        XCTAssertTrue(below(before.x, before.y) == backdrop, "a rolled-up window drew below its title")

        // Two slow clicks are not a double click, nor is a click after a drag.
        try click(rolled.handle, computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        try click(rolled.handle, computer)
        XCTAssertEqual(try window("Terminal", computer).height, 32)
        try move("Terminal", toX: 200, y: 200, computer)
        let moved = try window("Terminal", computer)
        XCTAssertEqual([moved.x, moved.y, moved.height], [200, 200, 32])
        try doubleClick(moved.handle, computer)
        let down = try window("Terminal", computer)
        XCTAssertEqual([down.x, down.y, down.width, down.height], [200, 200, before.width, before.height])
        XCTAssertFalse(below(200, 200) == shown, "what was written while it was rolled up is missing")

        try doubleClick(down.handle, computer)
        try click((down.x + 18, down.y + 16), computer)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Terminal" })
    }

    /// A swish up and one down, for windows and menus, and none for anything else.
    func testRollingUpAndDownSounds() throws {
        var played: [[Int16]] = []
        let computer = try startedComputer { $0.chime.onPlay = { played.append($0) } }
        let folder = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../X51/Files/System/Sounds")
        let sounds = try ["ShadeUp.snd", "ShadeDown.snd"].map { name in
            let file = [UInt8](try Data(contentsOf: folder.appendingPathComponent(name)))
            return stride(from: 28, to: file.count, by: 2).map { Int16(bitPattern: UInt16(file[$0]) << 8 | UInt16(file[$0 + 1])) }
        }
        let handle = try window("Terminal", computer).handle, main = try menu("Terminal", computer)
        try click(handle, computer)
        XCTAssertEqual(played.count, 0, "a single click sounds")
        for (count, place) in [handle, handle, (main.x + 40, main.y + 13), (main.x + 40, main.y + 13)].enumerated() {
            try doubleClick(place, computer)
            XCTAssertEqual(played.count, count + 1)
            XCTAssertTrue(played.last == sounds[count % 2], "not the sound for that way")
        }
        // Half a sample is refused.
        _ = try output(of: "echo ab > /dev/sound", computer)
        XCTAssertEqual(played.count, 4)
    }

    /// What is done to windows has its sounds, which Settings turns off, makes quieter and chooses.
    func testSettingsHasTheSoundsTheirVolumeAndTheBeep() throws {
        var played: [[Int16]] = []
        let computer = try startedComputer { $0.chime.onPlay = { played.append($0) } }
        func sound(_ name: String) throws -> [Int16] {
            let file = [UInt8](try Data(contentsOf: Self.buildFolder.appendingPathComponent("Root/System/Sounds/\(name).snd")))
            return stride(from: 28, to: file.count, by: 2).map { Int16(bitPattern: UInt16(file[$0]) << 8 | UInt16(file[$0 + 1])) }
        }
        func expect(_ names: String..., line: UInt = #line) throws {
            XCTAssertTrue(try played == names.map(sound), "\(played.count) sounds, not \(names)", line: line)
            played = []
        }
        let monitor = try window("Monitor", computer)
        try click((monitor.x + 18, monitor.y + 16), computer)
        try move("Terminal", toX: 20, y: 200, computer)
        try expect()
        let terminal = try window("Terminal", computer)
        func join() throws { try move("Clock", toX: terminal.right + 5, y: terminal.y, button: 1, computer) }
        func part() throws { let clock = try window("Clock", computer); try click((clock.right - 46, clock.y + 16), computer) }
        func minimize() throws { let clock = try window("Clock", computer); try click((clock.right - 18, clock.y + 16), computer) }
        func expand() throws { try click((Self.dockSlots[7].x - 36, Self.dockSlots[7].y), computer) }
        try join()
        try expect("Link")
        // A press that moves nothing is silent; taken straight out it parts, and rolling up has its own sound only.
        let joined = try window("Clock", computer).handle
        try computer.dragPointer(from: joined, to: joined, button: 1)
        try computer.run(Mach5Computer.coreFrequency / 2)
        try expect()
        try move("Clock", toX: terminal.right + 80, y: terminal.y + 60, button: 1, computer)
        try expect("Unlink")
        try join()
        try part()
        try expect("Link", "Unlink")
        try minimize()
        try expand()
        try expect("Minimize", "Restore")

        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        try move("Settings", toX: 380, y: 60, computer)
        played = []
        let settings = try window("Settings", computer)
        func choose(_ x: Int, _ y: Int) throws { try click((settings.x + x, settings.y + 32 + y), computer) }
        try showPage(.sound, of: settings, computer)
        for (number, name) in ["Ping", "Pop", "Frog", "Funk", "Tink", "Basso"].enumerated() {
            try choose(20 + number % 3 * 271 + 60, 132 + number / 3 * 36 + 14)
            try expect("Beep" + name)
        }
        // Half the volume is a quarter of the samples.
        try choose(190 + 120, 74)
        XCTAssertTrue(try played == [sound("BeepBasso").map { Int16(Int($0) * 2500 / 10000) }])
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System volume", computer).contains("50"))
        played = []
        try choose(180, 74)
        try expect()
        try choose(190 + 240, 74)
        try expect("BeepBasso")

        // Each kind has its switch.
        for row in 0..<4 { try choose(40, 238 + row * 33 + 14) }
        let kept = try output(of: "attr /Home/.desktop/System", computer)
        for name in ["hasBeeps", "hasLinkSounds", "hasMinimizeSounds", "hasShadeSounds"] { XCTAssertTrue(kept.contains("\(name): 0"), kept) }
        try click((settings.x + 18, settings.y + 16), computer)
        try join()
        try part()
        try minimize()
        try expand()
        try doubleClick(terminal.handle, computer)
        try expect()
    }

    /// A bell character in what a program prints beeps. Any file of samples has some.
    func testTheTerminalBeepsForTheBell() throws {
        var played: [[Int16]] = []
        let computer = try startedComputer { $0.chime.onPlay = { played.append($0) } }
        try computer.typeOnKeyboard("ls /System\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(played.count, 0)
        try computer.typeOnKeyboard("cat /System/Sounds/BeepBasso.snd\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertGreaterThan(played.count, 0)
        XCTAssertLessThan(played.count, 40, "a beep for every bell")
    }

    func testJoinedWindowsPartWhenOneRollsUpAndJoinAgain() throws {
        let computer = try startedComputer()
        let monitor = try window("Monitor", computer)
        try click((monitor.x + 18, monitor.y + 16), computer)
        try move("Clock", toX: 400, y: 60, button: 1, computer)
        let clock = try window("Clock", computer)
        try move("Terminal", toX: clock.x, y: clock.bottom, button: 1, computer)
        XCTAssertEqual(try window("Terminal", computer).group, try window("Clock", computer).group)
        try doubleClick(clock.handle, computer)
        XCTAssertNotEqual(try window("Terminal", computer).group, try window("Clock", computer).group)
        try doubleClick(clock.handle, computer)
        XCTAssertEqual(try window("Clock", computer).height, clock.height)
        XCTAssertEqual(try window("Terminal", computer).group, try window("Clock", computer).group)
    }

    func testMenusRollUp() throws {
        let computer = try startedComputer()
        let main = try menu("Terminal", computer)
        try click(item(0, of: main), computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal", "Info"])
        let title = (x: main.x + 40, y: main.y + 13)
        try doubleClick(title, computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"], "a menu hangs from a rolled-up one")
        XCTAssertEqual(try menu("Terminal", computer).height, 26)
        // Each program's is rolled up or not by itself.
        try click(try window("Clock", computer).handle, computer)
        XCTAssertGreaterThan(try menu("Clock", computer).height, 26)
        try click(try window("Terminal", computer).handle, computer)
        XCTAssertEqual(try menu("Terminal", computer).height, 26)
        try doubleClick(title, computer)
        XCTAssertEqual(try menu("Terminal", computer).height, main.height)

        // One that is torn off.
        try click(item(0, of: main), computer)
        let info = try menu("Info", computer)
        try drag((info.x + 20, info.y + 13), (620, 500), computer)
        let torn = try menu("Info", computer)
        try doubleClick((torn.x + 20, torn.y + 13), computer)
        let rolled = try menu("Info", computer)
        XCTAssertEqual([rolled.x, rolled.y, rolled.height], [torn.x, torn.y, 26])
        try doubleClick((torn.x + 20, torn.y + 13), computer)
        XCTAssertEqual(try menu("Info", computer).height, torn.height)
    }

    /// The time over the date, both as they are now: each minute the one is another, and at midnight the other too.
    func testTheClocksIconShowsTheTimeAndTheDate() throws {
        var date = DateComponents(year: 2026, month: 12, day: 28, hour: 22, minute: 58, second: 0)
        date.timeZone = TimeZone(identifier: "UTC")
        var seconds = UInt32(try XCTUnwrap(Calendar(identifier: .gregorian).date(from: date)).timeIntervalSince1970)
        let computer = try startedComputer { $0.keystone.wallClockSeconds = { seconds } }
        computer.display.pointerIsSeparate = true
        let place = Self.dockSlots[1]
        func icon() -> (time: [UInt8], day: [UInt8]) {
            let shown = picture(computer)
            return (part(shown, x: place.x - 22, y: 727, width: 44, height: 13), part(shown, x: place.x - 17, y: 742, width: 34, height: 31))
        }
        func at(_ later: UInt32) throws -> (time: [UInt8], day: [UInt8]) {
            seconds += later
            try computer.run(Mach5Computer.coreFrequency * 3 / 2)
            return icon()
        }
        let first = try at(0)
        XCTAssertGreaterThan(stride(from: 0, to: first.time.count, by: 4).filter { first.time[$0 + 2] > 130 && first.time[$0 + 1] < 110 }.count, 60, "no green digits")
        XCTAssertGreaterThan(stride(from: 0, to: first.day.count, by: 4).filter { first.day[$0 + 1] > 200 && first.day[$0 + 3] > 200 }.count, 500, "no white page")
        XCTAssertTrue(try at(30).time == first.time, "it is the same minute")
        let next = try at(30)
        XCTAssertFalse(next.time == first.time)
        XCTAssertTrue(next.day == first.day)
        let tomorrow = try at(3600)             // 23:59, and then the 29th
        XCTAssertTrue(tomorrow.day == first.day)
        XCTAssertFalse(try at(60).day == first.day)
        // The same time of day a week later: the same time and weekday, another day and month.
        let january = try at(7 * 86400 - 120 - 3600 + 60)
        XCTAssertFalse(january.day == first.day)
        XCTAssertTrue(january.time == next.time || january.time == first.time)
        try click(place, computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
    }

    /// The dock shows a program without one as any other.
    func testEveryProgramHasAnIconOfItsOwn() throws {
        let root = Self.buildFolder.appendingPathComponent("Root"), usual = try Data(contentsOf: root.appendingPathComponent("System/Icons/Program"))
        for name in try FileManager.default.contentsOfDirectory(atPath: root.appendingPathComponent("Apps").path) {
            for size in ["", "2x"] {
                let icon = try? Data(contentsOf: root.appendingPathComponent("System/Icons/\(name)\(size)"))
                XCTAssertNotNil(icon, "\(name)\(size) has no icon")
                XCTAssertNotEqual(icon, usual, name)
            }
        }
    }

    func testTheDockBringsProgramsForwardAndStartsThem() throws {
        let computer = try startedComputer()
        XCTAssertEqual(try dockOrder([1, 3, 4, 6], computer), ["Clock", "Home", "Monitor", "Terminal"])
        try click(Self.dockSlots[3], computer)
        try click((try window("Home", computer).x + 18, try window("Home", computer).y + 16), computer)
        // One that is not running starts, and only once however often it is clicked.
        let clock = try window("Clock", computer)
        try click((clock.x + 18, clock.y + 16), computer)
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Monitor", "Terminal"])
        try computer.click(x: Self.dockSlots[1].x, y: Self.dockSlots[1].y)
        try computer.click(x: Self.dockSlots[1].x, y: Self.dockSlots[1].y)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try windows(computer).filter { $0.title == "Clock" }.count, 1)
        XCTAssertEqual(try title(inFront: computer), "Clock")
        // The other button's menu starts one more; clicks then go from one to the next.
        try computer.dragPointer(from: Self.dockSlots[6], to: Self.dockSlots[6], button: 1)
        try click((Self.dockSlots[6].x, 658), computer)
        try computer.run(Mach5Computer.coreFrequency)
        let first = try XCTUnwrap(try windows(computer).first(where: \.isFocused))
        XCTAssertEqual(try windows(computer).filter { $0.title == "Terminal" }.count, 2)
        try click(Self.dockSlots[6], computer)
        let second = try XCTUnwrap(try windows(computer).first(where: \.isFocused))
        XCTAssertEqual(second.title, "Terminal")
        XCTAssertNotEqual(first.number, second.number)
    }

    func testAProgramIsTakenOutOfTheDockAndPutBack() throws {
        let computer = try startedComputer()
        func choose(_ row: Int, at place: (x: Int, y: Int)) throws {     // of two
            try computer.dragPointer(from: place, to: place, button: 1)
            try computer.run(Mach5Computer.coreFrequency / 2)
            try click((place.x, 658 + row * 28), computer)
        }
        func isRemoved(_ name: String) throws -> Bool { try output(of: "attr /Home/.desktop/Dock 2>&1", computer).contains("removed \(name)") }
        func close(_ title: String) throws {
            let window = try window(title, computer)
            try click((window.x + 18, window.y + 16), computer)
        }
        /// Where a place is when `count` programs are missing, `before` of them to its left.
        func slot(_ place: Int, without count: Int, before: Int) -> (x: Int, y: Int) {
            (Self.dockSlots[place].x + count * 36 - before * 72, Self.dockSlots[place].y)
        }
        // Browser does not run and goes at once.
        try choose(1, at: Self.dockSlots[0])
        XCTAssertTrue(try isRemoved("Browser"))
        try click(slot(1, without: 1, before: 1), computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
        // Clock runs: it stays until it has ended.
        try choose(1, at: slot(1, without: 1, before: 1))
        XCTAssertTrue(try isRemoved("Clock"))
        try click(slot(4, without: 1, before: 1), computer)
        XCTAssertEqual(try title(inFront: computer), "Monitor")
        try close("Clock")
        try click(slot(6, without: 2, before: 2), computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")

        // They are still out after a restart.
        try computer.run(Mach5Computer.coreFrequency)
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        try click(slot(4, without: 2, before: 2), computer)
        XCTAssertEqual(try title(inFront: computer), "Monitor")
        // The divider's menu puts both back; the switch is where it was.
        let switchPlace = slot(7, without: 2, before: 2)
        try choose(1, at: (switchPlace.x - 43, switchPlace.y))
        XCTAssertFalse(try isRemoved("Browser"))
        XCTAssertFalse(try isRemoved("Clock"))
        try click(Self.dockSlots[7], computer)
        XCTAssertEqual(try title(inFront: computer), "Power")
    }

    func testTheDockPutsWhatIsUsedMostFirst() throws {
        let computer = try startedComputer()
        XCTAssertEqual(try dockOrder([1, 3, 4, 6], computer), ["Clock", "Home", "Monitor", "Terminal"])
        func dock() -> [UInt8] { part(picture(computer), x: 309, y: 716, width: 576, height: 60) }
        // Work in the Terminal, with the pointer away from the dock.
        computer.input.movePointer(x: 640, y: 300)
        try computer.run(Mach5Computer.coreFrequency)
        let before = dock()
        for _ in 0..<8 { try computer.typeOnKeyboard("true\n"); try computer.run(Mach5Computer.coreFrequency * 2) }
        XCTAssertNotEqual(dock(), before)
        XCTAssertEqual(try dockOrder([8, 9, 3, 10], computer), ["Terminal", "Clock", "Home", "Monitor"])
        computer.input.movePointer(x: 640, y: 300)

        // It is remembered from one start to the next.
        try computer.run(Mach5Computer.coreFrequency * 6)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Dock", computer).contains("Terminal: "))
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try dockOrder([8, 9, 3, 10], computer), ["Terminal", "Clock", "Home", "Monitor"])
    }

    /// Round at the top, square at the bottom, with nothing of the desktop under it.
    func testTheDockStandsOnTheEdgeOfTheScreen() throws {
        let computer = try startedComputer(), shown = picture(computer)
        func color(_ x: Int, _ y: Int) -> [Int] { part(shown, x: x, y: y, width: 1, height: 1).map(Int.init) }
        func difference(_ one: [Int], _ other: [Int]) -> Int { zip(one, other).map { abs($0 - $1) }.max()! }
        let left = Self.dockSlots[3].x - 36 - 12, right = Self.dockSlots[7].x + 36 + 12 - 1
        for (corner, inside) in [(left + 2, left + 40), (right - 2, right - 40)] {
            XCTAssertLessThan(difference(color(corner, 799), color(inside, 799)), 12, "the lower corner at \(corner) is not square")
            XCTAssertGreaterThan(difference(color(corner, 718), color(inside, 718)), 20, "the upper corner at \(corner) is not round")
        }
    }

    func testTheDockStandsAtAnyEdge() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        func color(_ place: (x: Int, y: Int)) -> [Int] { part(picture(computer), x: place.x, y: place.y, width: 1, height: 1).map(Int.init) }
        try showPage(.windows, of: settings, computer)
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer)       // by name: the places stay the same
        func edgeSetting() throws -> String { try output(of: "attr /Home/.desktop/System dockEdge", computer) }
        // Away from everything else, so that the backdrop is what is compared with.
        for title in ["Monitor", "Clock", "Terminal"] { let one = try window(title, computer); try click((one.x + 18, one.y + 16), computer) }
        for edge in [1, 2, 3, 0] {
            let before = DockPlace(edge: edge), empty = color(before.bare)
            try click(settings.handle, computer)
            try showPage(.windows, of: settings, computer)
            try click((settings.x + 190 + edge * 98 + 46, settings.y + 32 + 302), computer)
            try computer.run(Mach5Computer.coreFrequency * 3 / 2)
            XCTAssertTrue(try edgeSetting().contains("\(edge)"))
            XCTAssertNotEqual(color(before.bare), empty, "no shelf at edge \(edge)")
            // Clock is the fourth: after Files, Arcade and Browser. It opens, and is closed again.
            try click(before.icon(3), computer)
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertEqual(try title(inFront: computer), "Clock", "edge \(edge)")
            let clock = try window("Clock", computer)
            if edge == 3 {      // no title is ever under it: opened, dragged up, and as large as the screen
                let depth = before.scaled(84)
                XCTAssertGreaterThanOrEqual(clock.y, depth)
                try drag(clock.handle, (clock.handle.x, 10), computer)
                XCTAssertEqual(try window("Clock", computer).y, depth)
            }
            let now = try window("Clock", computer)
            try click((now.x + 18, now.y + 16), computer)
            XCTAssertFalse(try windows(computer).contains { $0.title == "Clock" }, "edge \(edge)")
        }
        // It is where it was at first.
        try click(Self.dockSlots[7], computer)
        XCTAssertEqual(try title(inFront: computer), "Power")
    }

    /// A window that fills the screen begins under a dock at the top, and is as large as the screen again when that has gone.
    func testAFilledWindowMakesRoomForTheDock() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.windows, of: settings, computer)
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer)       // by name: Settings is the tenth
        try click(window("Terminal", computer).handle, computer)
        let terminal = try window("Terminal", computer), depth = DockPlace(edge: 3).scaled(84)
        computer.input.movePointer(x: terminal.x + 42, y: terminal.y + 16)              // with Option; without, it is above the dock
        for isDown in [true, false] { computer.input.button(0, down: isDown, modifiers: 4); try computer.run(Mach5Computer.coreFrequency / 50) }
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try window("Terminal", computer).y, 0)
        var shownAt = 0
        func choose(_ edge: Int) throws {
            try click(DockPlace(edge: shownAt).icon(9), computer)
            XCTAssertEqual(try title(inFront: computer), "Settings")
            let now = try window("Settings", computer)
            try click((now.x + 190 + edge * 98 + 46, now.y + 32 + 302), computer)
            try computer.run(Mach5Computer.coreFrequency * 3 / 2)
            shownAt = edge
        }
        try choose(3)
        let under = try window("Terminal", computer)
        XCTAssertEqual(under.y, depth)
        XCTAssertLessThanOrEqual(under.bottom, 800); XCTAssertGreaterThan(under.bottom, 740)
        try choose(0)
        let whole = try window("Terminal", computer)
        XCTAssertEqual(whole.y, 0); XCTAssertGreaterThan(whole.bottom, 740)
    }

    /// At a side it hides under that side, and the edge brings it back; after a restart it is still there.
    func testTheDockHidesAtASideAndIsThereAfterARestart() throws {
        let computer = try startedComputer(), place = DockPlace(edge: 1)
        computer.display.pointerIsSeparate = true
        func set(_ name: String, _ value: Int) throws { _ = try output(of: "attr /Home/.desktop/System \(name) \(value)", computer) }
        func shelf() -> [UInt8] { part(picture(computer), x: 0, y: place.start + 30, width: 40, height: 300) }
        func point(_ x: Int, _ y: Int) throws { computer.input.movePointer(x: x, y: y); try computer.run(Mach5Computer.coreFrequency * 3 / 2) }
        func restart() throws {
            let count = computer.restartCount
            computer.console.type("sync; shutdown -r\n")
            for _ in 0..<300 where computer.restartCount == count { try computer.run(Mach5Computer.coreFrequency / 100) }
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        _ = try output(of: "touch /Home/.desktop/System; chmod 666 /Home/.desktop/System", computer)
        try set("dockEdge", 1)
        try restart()
        try point(700, 700)
        let shown = shelf()
        XCTAssertGreaterThan(Set(stride(from: 0, to: shown.count, by: 4).map { Array(shown[$0..<$0 + 4]) }).count, 100, "there are no icons at the left")
        try set("dockHides", 1)
        try restart()
        try point(700, 700)
        let hidden = shelf()
        XCTAssertFalse(hidden == shown)
        try point(0, place.start + 200)
        XCTAssertFalse(shelf() == hidden, "the edge does not bring it back")
        try point(700, 700)
        XCTAssertTrue(shelf() == hidden)
    }

    /// The shelf becomes clearer while the slider is held, the icons do not, and the pointer is the dock's all the same.
    func testTheDocksOpacity() throws {
        let computer = try startedComputer(), place = DockPlace(edge: 0)
        computer.display.pointerIsSeparate = true
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.windows, of: settings, computer)
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer)       // by name: the places stay the same
        try computer.run(Mach5Computer.coreFrequency)
        func color(_ x: Int, _ y: Int) -> [Int] { part(picture(computer), x: x, y: y, width: 1, height: 1)[1...].map(Int.init) }
        func distance(_ one: [Int], _ other: [Int]) -> Int { zip(one, other).map { abs($0 - $1) }.reduce(0, +) }
        let bare = place.bare, icon = place.icon(3), y = settings.y + 32 + 366
        func slide(_ percent: Int) throws { try drag((settings.x + 190 + 120, y), (settings.x + 190 + percent * 240 / 100, y), computer); try computer.run(Mach5Computer.coreFrequency / 2) }
        let solid = color(bare.x, bare.y), clock = color(icon.x, icon.y), beside = color(place.start - 60, bare.y)
        try slide(0)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System dockOpacity", computer).contains("0"))
        XCTAssertLessThan(distance(color(bare.x, bare.y), beside), 24, "at 0 there is only the backdrop")
        XCTAssertEqual(color(icon.x, icon.y), clock)
        // A window behind the clear shelf does not get the click, but the dock's icon does.
        let terminal = try window("Terminal", computer)
        try drag(terminal.handle, (terminal.handle.x, 700), computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        try click(settings.handle, computer)
        try click(bare, computer)
        XCTAssertEqual(try title(inFront: computer), "Settings", "the click went through the shelf")
        try click(icon, computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
        try click(settings.handle, computer)
        try slide(50)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System dockOpacity", computer).contains("50"))
        let half = color(bare.x, bare.y)
        XCTAssertGreaterThan(distance(half, solid), 8)
        try slide(100)
        XCTAssertLessThan(distance(color(bare.x, bare.y), solid), 8, "all of it is as it was, with another window behind it")
    }

    func testTheDockLetsThePointerThroughWhereItIsClear() throws {
        let computer = try startedComputer()
        // The Monitor goes behind the dock's window but beside its shelf.
        try move("Monitor", toX: 860, y: 420, computer)
        try click(window("Terminal", computer).handle, computer)
        try click((1000, 700), computer)
        XCTAssertEqual(try title(inFront: computer), "Monitor")
    }

    func testNothingIsSeenThroughTheShelfUnderTheProgramInFront() throws {
        let computer = try startedComputer(), slot = Self.dockSlots[6]
        // The Terminal, which is in front and dark, goes behind the dock, under its own place there.
        try move("Terminal", toX: 400, y: 400, computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        XCTAssertGreaterThan(try window("Terminal", computer).bottom, slot.y)
        func color(_ x: Int) -> [UInt8] { Array(part(picture(computer), x: x, y: slot.y, width: 1, height: 1)[1...]) }
        // Beside its icon the shelf is lit, so it is lighter there than further out, where it is not.
        let lit = color(slot.x - 31), plain = color(slot.x - 35)
        for part in 0..<3 { XCTAssertGreaterThan(lit[part], plain[part], "lit \(lit), plain \(plain)") }
    }

    func testAWindowIsMinimizedIntoTheDockAndComesBack() throws {
        let computer = try startedComputer()
        // With one window in it the dock is a slot wider, and everything moves half a slot left.
        let kept = (x: Self.dockSlots[7].x - 36, y: Self.dockSlots[7].y)
        func minimize(_ title: String) throws {
            let window = try window(title, computer)
            try click((window.right - 18, window.y + 16), computer)
        }
        let terminal = try window("Terminal", computer)
        try minimize("Terminal")
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor"])
        XCTAssertNotNil(try title(inFront: computer))
        try click(kept, computer)
        let back = try window("Terminal", computer)
        XCTAssertEqual([back.x, back.y, back.width, back.height, back.number], [terminal.x, terminal.y, terminal.width, terminal.height, terminal.number])
        XCTAssertTrue(back.isFocused)
        // The program's own place in the dock brings it back too.
        try minimize("Terminal")
        try click((Self.dockSlots[6].x - 36, Self.dockSlots[6].y), computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        // The dock is as it was, and the switch is where it was.
        try click(Self.dockSlots[7], computer)
        XCTAssertEqual(try title(inFront: computer), "Power")
    }

    func testTheDividerScalesTheDock() throws {
        let computer = try startedComputer(docks: (0, 3))     // the dock for files takes none of the room there is
        // The divider is 7 points before the power switch's place: 36 before its middle.
        let divider = (x: Self.dockSlots[7].x - 43, y: Self.dockSlots[7].y)
        try drag(divider, (divider.x, divider.y - 8), computer)       // more than 11 and it would not fit the screen
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System dockIconSize", computer).contains("64"))
        // A seventh larger, about the middle of the screen.
        func slot(_ place: Int) -> (x: Int, y: Int) { (640 + (Self.dockSlots[place].x - 640) * 8 / 7, 738) }
        try click(slot(1), computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
        try click(slot(6), computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
        // Down again, further than it goes.
        let larger = (x: 640 + (divider.x - 640) * 8 / 7, y: 738)
        try drag(larger, (larger.x, 799), computer)
        let size = try output(of: "attr /Home/.desktop/System dockIconSize", computer)
        XCTAssertTrue(size.contains("24"), size)
        try click((640 + (Self.dockSlots[1].x - 640) * 24 / 56, 775), computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
    }

    func testTheDockHidesAndComesBackFromTheEdge() throws {
        let computer = try startedComputer()
        let divider = (x: Self.dockSlots[7].x - 43, y: Self.dockSlots[7].y), item = (x: divider.x, y: 686)
        // The first icons; the pointer, which is in the picture, stays away from them.
        func dock() -> [UInt8] { part(picture(computer), x: 345, y: 716, width: 280, height: 60) }
        func menu() -> [UInt8] { part(picture(computer), x: 918, y: 674, width: 90, height: 24) }
        func point(_ x: Int, _ y: Int) throws {
            computer.input.movePointer(x: x, y: y)
            try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        }
        func openMenu() throws {
            try computer.dragPointer(from: divider, to: divider, button: 1)
            try computer.run(Mach5Computer.coreFrequency / 2)
        }
        try point(640, 100)
        let shown = dock(), withoutMenu = menu()
        // A click elsewhere closes the menu.
        try openMenu()
        XCTAssertFalse(menu() == withoutMenu)
        try click(window("Terminal", computer).handle, computer)
        XCTAssertTrue(menu() == withoutMenu)

        try openMenu()
        try click(item, computer)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System dockHides", computer).contains("1"))
        try point(640, 100)
        let hidden = dock()
        XCTAssertFalse(hidden == shown)
        // Where it was the pointer now goes through; from the edge it comes back, and stays.
        try point(700, 745)
        XCTAssertTrue(dock() == hidden)
        try point(700, 799)
        XCTAssertFalse(dock() == hidden)
        try point(700, 795)
        XCTAssertFalse(dock() == hidden)
        try click(Self.dockSlots[1], computer)
        XCTAssertEqual(try title(inFront: computer), "Clock")
        try point(640, 100)
        XCTAssertTrue(dock() == hidden)

        try point(700, 799)
        try openMenu()
        try click(item, computer)
        try point(640, 100)
        XCTAssertFalse(dock() == hidden)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/System dockHides", computer).contains("0"))
    }

    func testThePowerSwitchAsksAndSwitchesOff() throws {
        let computer = try startedComputer()
        try click(Self.dockSlots[7], computer)
        let question = try window("Power", computer)
        // Three as wide as each other, 9 apart, and each label whole.
        computer.input.movePointer(x: 100, y: 600)
        try computer.run(Mach5Computer.coreFrequency / 5)
        let each = (question.width - 54) / 3
        for index in 0..<3 {
            let left = question.x + 18 + index * (each + 9), room = roomBesideLabel(from: left, to: left + each, middle: question.y + 32 + 111, computer)
            XCTAssertGreaterThanOrEqual(min(room.left, room.right), 10, "button \(index): \(room)")
            XCTAssertLessThanOrEqual(abs(room.left - room.right), 3, "button \(index): \(room)")
        }
        try click((question.x + 64, question.y + 32 + 111), computer)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Power" })
        try click(Self.dockSlots[7], computer)
        try click((question.right - 64, question.y + 32 + 111), computer)
        XCTAssertTrue(computer.isPoweredOff)
    }

    func testTheDesktopOutlivesItsPrograms() throws {
        let computer = try startedComputer()
        try computer.typeOnKeyboard("exit\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Terminal" })
        func kill(_ name: String) throws {
            let line = try output(of: "ps | grep \(name)", computer).split(separator: "\n").first { $0.contains("asleep") }
            _ = try output(of: "kill -9 \(try XCTUnwrap(line?.split(separator: " ").first))", computer)
            try computer.run(Mach5Computer.coreFrequency * 2)
        }
        // A program that is killed takes its window with it; the dock comes back by itself.
        try kill("Monitor")
        XCTAssertEqual(try windows(computer).map(\.title), ["Clock"])
        try computer.run(Mach5Computer.coreFrequency * 2)
        try kill("dock")
        try click(Self.dockSlots[6], computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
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

    /// A trackpad's points: less than a line is seen too, and what follows each other fast adds up.
    func testATrackpadScrollsByLessThanALine() throws {
        let computer = try startedComputer()
        let terminal = try window("Terminal", computer)
        computer.input.movePointer(x: terminal.x + 400, y: terminal.y + 60)
        try computer.typeOnKeyboard("seq 300\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        func text(_ down: Int = 0) -> [UInt8] { part(picture(computer), x: terminal.x + 8, y: terminal.y + 60 + down, width: 300, height: 250) }
        func scroll(_ points: Int, times: Int = 1) throws {
            for _ in 0..<times { computer.input.scroll(lines: 0, points: points) }
            try computer.run(Mach5Computer.coreFrequency / 10)
        }
        let atEnd = text()
        try scroll(-5)
        XCTAssertTrue(text(5) == atEnd, "it has not moved by 5 points")
        try scroll(-5, times: 4)
        XCTAssertTrue(text(25) == atEnd, "it has not moved by 25 points")
        try scroll(7, times: 3)
        XCTAssertTrue(text(4) == atEnd, "it is not back by 21 points")
        try scroll(5, times: 3)     // farther than the end
        XCTAssertTrue(text() == atEnd, "it is not at the end again")
    }

    func testTextsAndFoldersGoWithTheFingers() throws {
        let computer = try startedComputer()
        try computer.typeOnKeyboard("seq 300 > long; open long /System/Programs\n")
        try computer.run(Mach5Computer.coreFrequency)
        for title in ["long", "Programs"] {
            let shown = try XCTUnwrap(windows(computer).first { $0.title.hasPrefix(title) })
            try click((shown.x + 200, shown.y + 16), computer)
            computer.input.movePointer(x: shown.x + 150, y: shown.y + 150)
            try computer.run(Mach5Computer.coreFrequency / 5)
            func content(_ down: Int = 0) -> [UInt8] { part(picture(computer), x: shown.x + 24, y: shown.y + 130 + down, width: 90, height: 100) }
            func scroll(_ points: Int) throws { computer.input.scroll(lines: 0, points: points); try computer.run(Mach5Computer.coreFrequency / 10) }
            try scroll(150)
            computer.input.movePointer(x: shown.right - 60, y: shown.y + 150)       // nothing is lit under it
            try scroll(1)
            let before = content(40)
            try scroll(5)
            XCTAssertTrue(content(35) == before, "\(title) has not moved by 5 points")
            try scroll(20)
            XCTAssertTrue(content(15) == before, "\(title) has not moved by 25 points")
            try scroll(-25)
            XCTAssertTrue(content(40) == before, "\(title) is not back")
        }
    }

    // Terminal's main menu: Info, Shell (New Terminal, Interrupt, Close), View (Clear, Large Text), Hide, Quit.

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
        try click(try XCTUnwrap(try windows(computer).first(where: \.isFocused)).handle, computer)
        XCTAssertEqual(try menuTitles(computer), ["Terminal"])
        try click(item(0, of: main), computer)
        try click(item(0, of: menu("Info", computer)), computer)
        let about = try window("About Terminal", computer)
        XCTAssertTrue(about.isFocused)
        // It shows the program's icon, wherever that is not seen through.
        let icon = [UInt8](try Data(contentsOf: Self.buildFolder.appendingPathComponent("Icons/Terminal"))).dropFirst(12).map { $0 }
        let shown = part(picture(computer), x: about.x + 22, y: about.y + 32 + 22, width: 64, height: 64)
        let solid = stride(from: 0, to: icon.count, by: 4).filter { icon[$0] == 255 }
        XCTAssertGreaterThan(solid.count, 1000)
        XCTAssertTrue(solid.allSatisfy { icon[$0 + 1...$0 + 3] == shown[$0 + 1...$0 + 3] })
    }

    /// The light along the top of menu items and buttons is a color of its own, whatever is behind.
    func testNothingIsSeenThroughMenusAndButtons() throws {
        let computer = try startedComputer(), menuLight: [UInt8] = [0x45, 0x55, 0x6F], buttonLight: [UInt8] = [0x53, 0x64, 0x7F]
        func color(_ x: Int, _ y: Int) -> [UInt8] { Array(part(picture(computer), x: x, y: y, width: 1, height: 1)[1...]) }
        let main = try menu("Terminal", computer)
        for row in 0..<5 { XCTAssertEqual(color(main.x + 40, main.y + 26 + row * 24), menuLight) }
        try click(Self.dockSlots[7], computer)
        let question = try window("Power", computer)
        XCTAssertTrue((question.y + 32 + 90..<question.y + 32 + 111).contains { color(question.x + 64, $0) == buttonLight })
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
