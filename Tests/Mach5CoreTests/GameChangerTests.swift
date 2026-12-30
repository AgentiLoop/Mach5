import XCTest
@testable import Mach5Core

final class GameChangerTests: DesktopTestCase {
    func testLayoutsAndLetterboxNavigation() throws {
        let computer = try startedComputer()
        let checked = try output(of: "/Apps/GameChanger --check-layout; echo status=$?", computer)
        XCTAssertTrue(checked.contains("all 38 layouts passed"), checked)
        XCTAssertTrue(checked.contains("status=0"), checked)
        _ = try output(of: "/Apps/GameChanger --letterbox & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertTrue(try windows(computer).contains { $0.title == "Game Changer" }, computer.console.transcriptText)
        let shown = try window("Game Changer", computer)
        XCTAssertEqual([shown.x, shown.y, shown.width, shown.height], [0, 0, 1280, 800])
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        func strip(_ y: Int) -> [UInt8] { let pixels = picture(computer); return Array(pixels[(y * 1280 + 100) * 4..<(y * 1280 + 1100) * 4]) }
        let black = Array(repeating: [UInt8](arrayLiteral: 255, 0, 0, 0), count: 1000).flatMap { $0 }
        XCTAssertEqual(strip(10), black)
        XCTAssertEqual(strip(790), black)
        let home = strip(350)
        XCTAssertNotEqual(home, black, "the artwork was not drawn")
        try press(0x28, computer) // Arcade
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertNotEqual(strip(350), home)
        try press(0x52, computer) // Back
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(strip(350), home)
        try press(0x0F, computer) // Widescreen
        XCTAssertNotEqual(strip(10), black)
        try press(0x0F, computer)
        XCTAssertEqual(strip(10), black)
        try press(0x14, computer)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Game Changer" })
    }

    func testUltrawideHiDPIAndLiveResize() throws {
        let computer = try startedComputer {
            XCTAssertTrue($0.display.addSize(width: 2560, height: 1080, scale: 1))
        }
        computer.display.pointerIsSeparate = true
        _ = try output(of: "/Apps/Settings & true", computer)
        try computer.run(Mach5Computer.coreFrequency)
        for (width, height, scale) in [(2560, 1080, 1), (2560, 1440, 2)] {
            let settings = try window("Settings", computer)
            try showPage(.screen, of: settings, computer)
            let index = try XCTUnwrap(computer.display.sizes.firstIndex { $0.width == width && $0.height == height && $0.scale == scale })
            try click(gridPlace(index, of: settings), computer)
            XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [width, height, scale])
            _ = try output(of: "/Apps/GameChanger --letterbox & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
            let shown = try window("Game Changer", computer)
            XCTAssertEqual([shown.x, shown.y, shown.width, shown.height], [0, 0, width / scale, height / scale])
            let pixels = picture(computer)
            func pixel(_ x: Int, _ y: Int) -> [UInt8] { Array(pixels[(y * width + x) * 4..<(y * width + x + 1) * 4]) }
            if width * 9 > height * 16 {
                XCTAssertEqual(pixel(10, height / 2), [255, 0, 0, 0])
                XCTAssertEqual(pixel(width - 10, height / 2), [255, 0, 0, 0])
            }
            XCTAssertNotEqual(pixel(width / 2, height / 2), [255, 0, 0, 0])
            // Settings' unanswered trial restores the display while the launcher is running.
            try computer.run(Mach5Computer.coreFrequency * 16)
            XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [1280, 800, 1])
            XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "resize must preserve cursor visibility")
            let resized = try window("Game Changer", computer)
            XCTAssertEqual([resized.x, resized.y, resized.width, resized.height], [0, 0, 1280, 800])
            let restored = picture(computer)
            XCTAssertEqual(Array(restored[(10 * 1280 + 100) * 4..<(10 * 1280 + 101) * 4]), [255, 0, 0, 0])
            try press(0x14, computer)
        }
        XCTAssertFalse(computer.console.transcriptText.contains("panic"))
    }

    func testGridActionsAndSavedLetterbox() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        let folders = Set(try output(of: "/Apps/Arcade --list-launcher-games", computer).split(separator: "\n").compactMap { line -> Substring? in let parts = line.split(separator: "\t"); return parts.count == 4 ? parts[2] : nil })
        // Nine cards are always there. The grid is in the middle, so with a third row the first two are half a row higher.
        let up = ((9 + folders.count + 4) / 5 - 2) * 104
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "mouse navigation must be enabled by default")
        let home = part(picture(computer), x: 100, y: 300, width: 1000, height: 200)
        try press(0x0A, computer) // Grid
        let grid = picture(computer)
        XCTAssertEqual(part(grid, x: 10, y: 350, width: 10, height: 10), Array(repeating: [UInt8](arrayLiteral: 255, 0, 0, 0), count: 100).flatMap { $0 })
        XCTAssertNotEqual(part(grid, x: 100, y: 300, width: 1000, height: 200), home)
        // Console's 21-point system-font label centers its 172-point stack in a 192-point cell.
        XCTAssertEqual(part(grid, x: 454, y: 202 - up, width: 1, height: 1), [255, 0, 0, 0])
        XCTAssertEqual(part(grid, x: 454, y: 210 - up, width: 1, height: 1), [255, 26, 26, 26])
        let label = part(grid, x: 374, y: 361 - up, width: 160, height: 21)
        XCTAssertTrue(stride(from: 1, to: label.count, by: 4).contains { label[$0] > 200 }, "the separate system-font grid label must be visible")
        let belowLabel = part(grid, x: 374, y: 382 - up, width: 160, height: 10)
        XCTAssertTrue(stride(from: 1, to: belowLabel.count, by: 4).allSatisfy { belowLabel[$0] == 0 }, "the text must fit inside the centered stack")
        func cellBackground() -> [UInt8] { part(picture(computer), x: 200, y: 268 - up, width: 2, height: 2) }
        let inactive = cellBackground()
        computer.input.movePointer(x: 268, y: 268 - up)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(cellBackground(), inactive, "hover must not select a grid cell")
        try click((320, 268 - up), computer) // Arcade has no direct action in grid mode
        let selected = cellBackground()
        XCTAssertNotEqual(selected, inactive)
        computer.input.movePointer(x: 454, y: 268 - up)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(cellBackground(), selected, "selection must survive moving to another cell")
        func gridMiddle() -> [UInt8] { part(picture(computer), x: 190, y: 260, width: 900, height: 350) }
        let unscrolled = gridMiddle()
        computer.input.scroll(lines: 100)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertTrue(gridMiddle() == unscrolled, "the rows fit, so there is nothing to scroll")
        let black: [UInt8] = [255, 0, 0, 0]
        // After Atari and Arcade64 in the second row are the folders with games, as many as this Mac has, PlayStation 2 and Dreamcast.
        for (cell, x) in [268, 454, 640, 826, 1012].enumerated() where cell > folders.count + 3 { XCTAssertEqual(part(picture(computer), x: x, y: 418 - up, width: 1, height: 1), black, "a card with nothing behind it is shown") }
        XCTAssertEqual(cellBackground(), selected)
        try press(0x0A, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(part(picture(computer), x: 100, y: 300, width: 1000, height: 200), home)
        try press(0x0A, computer)
        try click((1012, 268 - up), computer) // Safari, last cell of the first row
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try title(inFront: computer), "Not found")      // it begins with a page from the net, and there is none
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "the child must restore the pointer")
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        try press(0x52, computer) // Leave grid
        try press(0x0F, computer) // Save letterbox
        try press(0x14, computer)
        _ = try output(of: "/Apps/GameChanger & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertEqual(part(picture(computer), x: 100, y: 10, width: 1000, height: 1), Array(repeating: [UInt8](arrayLiteral: 255, 0, 0, 0), count: 1000).flatMap { $0 })
        try press(0x14, computer)
    }

    func testEmulatorCardsReturnToBothLayouts() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            for (key, title, steps) in [(UInt32(0x19), "VCS", 0), (UInt32(0x04), "Arcade", 1)] {
                try press(key, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), "Game Changer", "a section shortcut must not start an emulator")
                for _ in 0..<steps {
                    try press(0x4F, computer)
                    try computer.run(Mach5Computer.coreFrequency)
                }
                let before = part(picture(computer), x: 100, y: 250, width: 1000, height: 300)
                try press(0x28, computer)
                try computer.run(Mach5Computer.coreFrequency * 2)
                XCTAssertEqual(try self.title(inFront: computer), title, "the emulator card must open setup without playing")
                XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
                try press(0x09, command: true, computer) // Full Screen in either emulator.
                try computer.run(Mach5Computer.coreFrequency)
                let fullscreen = try XCTUnwrap(windows(computer).first { $0.title == title && $0.isFocused })
                XCTAssertEqual([fullscreen.x, fullscreen.y, fullscreen.width, fullscreen.height], [0, 0, 1280, 800])
                XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 }, "fullscreen \(title) must hide the pointer")
                try press(0x29, computer)
                XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "leaving fullscreen must restore the pointer")
                try press(0x09, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 })
                try press(0x14, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), "Game Changer")
                XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
                XCTAssertTrue(part(picture(computer), x: 100, y: 250, width: 1000, height: 300) == before, "return must preserve section, selection and layout")
            }
            try press(0x14, computer)
        }
    }

    func testAtariSectionCardAndParentNavigation() throws {
        let fixture = FileManager.default.temporaryDirectory.appendingPathComponent("atari-section-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: fixture, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: fixture) }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: fixture.appendingPathComponent(file)) }
        let temporary = fixture.appendingPathComponent("Temporary")
        try FileManager.default.createDirectory(at: temporary, withIntermediateDirectories: true)
        let games = ["/Home/VCS/LaneCatch.bin", "/Home/VCS/LaneDodge.bin"]
        try Data("\(games[0])\tLane Catch\n\(games[1])\tLane Dodge\n".utf8).write(to: temporary.appendingPathComponent("vcs-games"))
        let emulator = """
        #!/System/Programs/sh
        if [ "$1" = "--list-launcher-games" ]; then
            cat /Temporary/vcs-games
        else
            echo "$1" > /Temporary/vcs-action
            cat "$2" >> /Temporary/vcs-action
        fi
        """
        try Data((emulator + "\n").utf8).write(to: temporary.appendingPathComponent("VCS"))
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: fixture.appendingPathComponent("X51.img")))
        try volume.importFolder(temporary, into: volume.node(at: "Temporary"))
        try volume.commit()
        let computer = try startedComputer(build: fixture)
        computer.display.pointerIsSeparate = true
        _ = try output(of: "cp /Temporary/VCS /Apps/VCS; chmod 755 /Apps/VCS", computer)
        XCTAssertTrue(try output(of: "/Apps/VCS --list-launcher-games", computer).contains("Lane Dodge"))
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
            func step(_ key: UInt32) throws {
                try press(key, computer)
                try computer.run(Mach5Computer.coreFrequency)
            }
            let home = cards()
            try step(0x28) // Arcade.
            let arcade = cards()
            try step(0x28) // The existing Atari card.
            let atari = cards()
            XCTAssertTrue(atari != arcade && atari != home)
            XCTAssertEqual(try title(inFront: computer), "Game Changer")
            for identifier in games {
                try step(0x4F) // Skip the emulator card, then visit each game.
                let selected = cards()
                for configure in [false, true] {
                    _ = try output(of: "rm -f /Temporary/vcs-action", computer)
                    try press(configure ? 0x06 : 0x28, command: configure, computer)
                    try computer.run(Mach5Computer.coreFrequency)
                    let action = try contents("/Temporary/vcs-action", computer)
                    XCTAssertTrue(action.contains(configure ? "--configure\n" : "--config\n"), action)
                    XCTAssertTrue(action.contains("game=\(identifier)\n"), action)
                    XCTAssertEqual(try title(inFront: computer), "Game Changer")
                    XCTAssertTrue(cards() == selected, "return must preserve the selected VCS game, \(mode)")
                }
            }
            try step(0x4F)
            XCTAssertTrue(cards() == atari, "each VCS game must appear exactly once inside Atari")
            try step(0x52)
            XCTAssertTrue(cards() == arcade, "Atari's parent must be Arcade")
            try click((170, 380), computer) // Atari, first card of Arcade.
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertTrue(cards() == atari)
            try step(0x52)
            try press(0x0A, computer)
            try click((268, 476), computer) // Atari, first cell of the grid's second row.
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertTrue(cards() == atari, "the grid card must open the same Atari area")
            try step(0x52)
            XCTAssertTrue(cards() == arcade)
            try press(0x0A, computer)
            try press(0x19, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertTrue(cards() == atari, "Command-V must leave the grid for Atari")
            try step(0x52)
            XCTAssertTrue(cards() == arcade)
            try step(0x52)
            XCTAssertTrue(cards() == home)
            try press(0x14, computer)
        }
    }
    /// Whatever folders the emulators name are sections, with what is in them; games in none are beside their cards.
    func testFoldersOfGamesAreSections() throws {
        let fixture = FileManager.default.temporaryDirectory.appendingPathComponent("pacman-section-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: fixture, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: fixture) }
        let source = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let definitions = try String(contentsOf: source.appendingPathComponent("X51/Arcade/Games"), encoding: .utf8)
        let folder = "/Home/Arcade/Pac-Man.zip\tpacman"
        var games: [(String, String, String)] = definitions.split(separator: "\n").compactMap { line in
            let fields = line.split(separator: " ", maxSplits: 7)
            guard fields.count == 8, fields[0] == "game", ["pacman", "pacman32k", "piranha"].contains(fields[3]) else { return nil }
            return (String(fields[1]), String(fields[7]), folder)
        }
        games += [
            ("pacmanblv", "Pac-Man (Video Dens, Spanish bootleg on Galaxian hardware, set 1)", folder),
            ("pacmanblva", "Pac-Man (Video Dens, Spanish bootleg on Galaxian hardware, set 2)", folder)
        ]
        XCTAssertEqual(games.first?.0, "puckman")
        for identifier in ["abscam", "baracuda", "bucaner", "bucanera", "mspacmab", "piranha", "theglobme"] {
            XCTAssertTrue(games.contains { $0.0 == identifier }, identifier)
        }
        // Replace the emulator only on this test's disposable disk: no protected game material is needed.
        let catalog = (games + [("galaxian", "Galaxian (Namco set 1)", ""), ("lamp", "Lamp", "")])      // in no folder
            .map { "\($0.0)\t\($0.1)" + ($0.2.isEmpty ? "" : "\t\($0.2)") }.joined(separator: "\n")
        let emulator = """
        #!/System/Programs/sh
        if [ "$1" = "--list-games" ]; then
            cat /Temporary/pacman-games
        elif [ "$1" = "--list-launcher-games" ]; then
            cat /Temporary/pacman-games
        else
            echo "$1" > /Temporary/pacman-action
            cat "$2" >> /Temporary/pacman-action
        fi
        """
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: fixture.appendingPathComponent(file)) }
        let apps = fixture.appendingPathComponent("Apps"), temporary = fixture.appendingPathComponent("Temporary")
        for directory in [apps, temporary] { try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true) }
        try Data((catalog + "\n").utf8).write(to: temporary.appendingPathComponent("pacman-games"))
        try Data((emulator + "\n").utf8).write(to: apps.appendingPathComponent("Arcade"))
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: apps.appendingPathComponent("Arcade").path)
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: fixture.appendingPathComponent("X51.img")))
        try volume.importFolder(apps, into: volume.node(at: "Temporary"))
        try volume.importFolder(temporary, into: volume.node(at: "Temporary"))
        try volume.commit()
        let computer = try startedComputer(build: fixture)
        computer.display.pointerIsSeparate = true
        let plain = try output(of: "/Apps/Arcade --list-games", computer).split(separator: "\n").filter { $0.contains("\t") }
        let detailed = try output(of: "/Apps/Arcade --list-launcher-games", computer).split(separator: "\n").filter { $0.contains("\t") }
        XCTAssertTrue(detailed.allSatisfy { [2, 4].contains($0.split(separator: "\t").count) })
        let shown = Set(detailed.map { $0.split(separator: "\t").prefix(2).joined(separator: "\t") })
        XCTAssertTrue(shown.isSubset(of: plain.map(String.init)), "copies are only in the plain list")
        _ = try output(of: "cp /Temporary/Arcade /Apps/Arcade; chmod 755 /Apps/Arcade", computer)
        let listed = try output(of: "/Apps/Arcade --list-launcher-games", computer)
        XCTAssertTrue(listed.contains("Pac-Man (SegaSA / Sonic)"), listed)
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
            func step(_ key: UInt32) throws {
                try press(key, computer)
                try computer.run(Mach5Computer.coreFrequency)
            }
            try press(0x04, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            let arcade = cards()
            for _ in 0..<2 { try step(0x4F) }
            try step(0x28) // The folder's card opens a section, not a game.
            let pacman = cards()
            XCTAssertTrue(pacman != arcade)
            XCTAssertEqual(try title(inFront: computer), "Game Changer")
            for (identifier, _, _) in games {
                let selected = cards()
                for configure in [false, true] {
                    _ = try output(of: "rm -f /Temporary/pacman-action", computer)
                    try press(configure ? 0x06 : 0x28, command: configure, computer)
                    try computer.run(Mach5Computer.coreFrequency)
                    let action = try contents("/Temporary/pacman-action", computer)
                    XCTAssertTrue(action.contains(configure ? "--configure\n" : "--config\n"), action)
                    XCTAssertTrue(action.contains("game=\(identifier)\n"), action)
                    XCTAssertEqual(try title(inFront: computer), "Game Changer")
                    XCTAssertTrue(cards() == selected, "return must preserve the selected Pac-Man game, \(mode)")
                }
                try step(0x4F)
            }
            XCTAssertTrue(cards() == pacman, "the subsection must contain each Pac-Man variant exactly once")
            try step(0x52)
            XCTAssertTrue(cards() == arcade, "Back must return to Arcade")
            for _ in 0..<3 { try step(0x4F) }
            for identifier in ["galaxian", "lamp"] {
                try press(0x06, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertTrue(try contents("/Temporary/pacman-action", computer).contains("game=\(identifier)\n"))
                try step(0x4F)
            }
            XCTAssertTrue(cards() == arcade, "Pac-Man games must not remain loose in Arcade")

            try press(0x0A, computer)
            try click((640, 476), computer) // Pac-Man, third cell of the grid's last row: the folders are after the catalog's.
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertTrue(cards() == pacman, "the grid card must open the same subsection")
            try step(0x52)
            XCTAssertTrue(cards() == arcade)
            try press(0x14, computer)
        }
    }



    /// Up to ten pages have a dot each, in one line; more have two arrows and the page's number. The emulators are asked
    /// again when one comes back, and the chosen card stays chosen.
    func testManyPagesHaveArrowsAndNewGamesAppear() throws {
        let fixture = FileManager.default.temporaryDirectory.appendingPathComponent("many-pages-\(UUID().uuidString)"), temporary = fixture.appendingPathComponent("Temporary")
        try FileManager.default.createDirectory(at: temporary, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: fixture) }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: fixture.appendingPathComponent(file)) }
        func list(_ numbers: ClosedRange<Int>) -> String { numbers.map { "/Home/VCS/\($0).bin\tGame \($0)\n" }.joined() }
        // With the emulator's own card: 40 cards are ten pages, 45 are twelve.
        for (name, text) in [("ten", list(1...39)), ("twelve", list(1...44)), ("less", list(8...12)),
                             ("VCS", "#!/System/Programs/sh\nif [ \"$1\" = \"--list-launcher-games\" ]; then\n    cat /Temporary/games\nelse\n    cat \"$2\" > /Temporary/action\n    cp /Temporary/next /Temporary/games\nfi\n")] {
            try Data(text.utf8).write(to: temporary.appendingPathComponent(name))
        }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: fixture.appendingPathComponent("X51.img")))
        try volume.importFolder(temporary, into: volume.node(at: "Temporary"))
        try volume.commit()
        let computer = try startedComputer(build: fixture)
        computer.display.pointerIsSeparate = true
        _ = try output(of: "cp /Temporary/VCS /Apps/VCS; chmod 755 /Apps/VCS; cp /Temporary/ten /Temporary/games", computer)
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
        func rows() -> [UInt8] { part(picture(computer), x: 400, y: 690, width: 480, height: 100) }
        func step(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try computer.run(Mach5Computer.coreFrequency) } }
        /// Starts the chosen game, whose emulator leaves another list behind and ends.
        func playAndLeave(_ next: String) throws -> String {
            _ = try output(of: "cp /Temporary/\(next) /Temporary/next", computer)
            try step([0x28])
            try computer.run(Mach5Computer.coreFrequency * 3)
            XCTAssertEqual(try title(inFront: computer), "Game Changer")
            return try contents("/Temporary/action", computer)
        }
        try press(0x19, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        // Ten dots: 14 wide and 42 apart, the first of them white.
        let dotTop = 800 - 54
        func dot(_ index: Int) -> [UInt8] { part(picture(computer), x: 640 - (9 * 42 + 14) / 2 + index * 42 + 7, y: dotTop + 7, width: 1, height: 1) }
        XCTAssertEqual(dot(0), [255, 255, 255, 255])
        for index in 1..<10 { XCTAssertNotEqual(dot(index), [255, 255, 255, 255]); XCTAssertNotEqual(dot(index), part(picture(computer), x: 640 - 196 + index * 42 - 14, y: dotTop + 7, width: 1, height: 1), "no dot \(index)") }
        try step([0x4F, 0x4F])
        let second = cards(), withDots = rows()
        XCTAssertTrue(try playAndLeave("twelve").contains("game=/Home/VCS/2.bin\n"))
        XCTAssertTrue(cards() == second, "the chosen game stays chosen")
        XCTAssertFalse(rows() == withDots, "twelve pages have no dots")
        // The arrows at both sides of the number, and the keys, turn the pages; they go round.
        let first = rows()
        func arrow(_ side: Int) throws { try click((640 + side * 90, 800 - 47), computer); try computer.run(Mach5Computer.coreFrequency) }
        try arrow(1)
        XCTAssertFalse(rows() == first, "the number did not change")
        XCTAssertFalse(cards() == second)
        try arrow(-1)
        XCTAssertTrue(rows() == first)
        try arrow(-1)
        let last = cards()
        XCTAssertTrue(try playAndLeave("twelve").contains("game=/Home/VCS/44.bin\n"), "the last page has the last game alone")
        XCTAssertTrue(cards() == last)
        try arrow(1)
        XCTAssertTrue(rows() == first)
        // Of a list that has become shorter the same game is chosen, if it is still there; if not, the nearest.
        try step(Array(repeating: 0x4F, count: 10))
        XCTAssertTrue(try playAndLeave("less").contains("game=/Home/VCS/10.bin\n"))
        XCTAssertTrue(try playAndLeave("ten").contains("game=/Home/VCS/10.bin\n"), "another game was chosen")
        XCTAssertTrue(try playAndLeave("ten").contains("game=/Home/VCS/10.bin\n"))
        try press(0x14, computer)
    }

    /// What is in brackets is left out where the name is the only one without it, and what is still too long ends after a
    /// whole word: the cards look as if the short names had been given.
    func testLongNamesAreShortened() throws {
        let fixture = FileManager.default.temporaryDirectory.appendingPathComponent("long-names-\(UUID().uuidString)"), temporary = fixture.appendingPathComponent("Temporary")
        try FileManager.default.createDirectory(at: temporary, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: fixture) }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: fixture.appendingPathComponent(file)) }
        for (file, names) in [("long", ["Komemokos (hack of 'Pac-Man (Cirsa, Spanish bootleg)')", "Pac-Man (Midway, speedup hack)", "Pac-Man (Hearts)"]),
                              ("short", ["Komemokos", "Pac-Man (Midway...", "Pac-Man (Hearts)"]), ("other", ["Komemokos", "Pac-Man (Midway)", "Pac-Man (Hearts)"])] {
            try Data(names.enumerated().map { "/\($0.offset)\t\($0.element)\n" }.joined().utf8).write(to: temporary.appendingPathComponent(file))
        }
        try Data("#!/System/Programs/sh\ncat /Temporary/games\n".utf8).write(to: temporary.appendingPathComponent("VCS"))
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: fixture.appendingPathComponent("X51.img")))
        try volume.importFolder(temporary, into: volume.node(at: "Temporary"))
        try volume.commit()
        let computer = try startedComputer(build: fixture)
        computer.display.pointerIsSeparate = true
        _ = try output(of: "cp /Temporary/VCS /Apps/VCS; chmod 755 /Apps/VCS", computer)
        func cards(_ file: String) throws -> [UInt8] {
            _ = try output(of: "cp /Temporary/\(file) /Temporary/games; /Apps/GameChanger --widescreen & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            try press(0x19, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            defer { try? press(0x14, computer) }
            return part(picture(computer), x: 0, y: 250, width: 1280, height: 300)
        }
        let long = try cards("long")
        XCTAssertTrue(long == (try cards("short")))
        XCTAssertFalse(long == (try cards("other")))
    }

    func testHighlightNeverDarkensTheBackdrop() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        let selected = picture(computer)
        try press(0x4F, computer)
        let unselected = picture(computer)
        var brighter = 0
        // First card: (73,282), 195-square; icon: (86,295), 168-square.
        // Check the whole border, including its antialiased rounded corners.
        for y in 280..<479 { for x in 71..<270 where x < 86 || x >= 254 || y < 295 || y >= 463 {
            let pixel = (y * 1280 + x) * 4
            for channel in 1...3 {
                if selected[pixel + channel] > unselected[pixel + channel] { brighter += 1 }
                XCTAssertGreaterThanOrEqual(selected[pixel + channel], unselected[pixel + channel], "dark border at \(x),\(y)")
            }
            XCTAssertEqual(selected[pixel], 255, "highlight must remain opaque over the backdrop")
        } }
        XCTAssertGreaterThan(brighter, 100)
        try press(0x14, computer)
    }

    func testPanningPreservesProgressThroughVerticalMovement() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            try press(0x29, computer) // Opt into rotary navigation.
            XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 })
            func cards() -> [UInt8] { part(picture(computer), x: 100, y: 280, width: 1000, height: 200) }
            func progress() -> [UInt8] { part(picture(computer), x: 590, y: 510, width: 100, height: 110) }
            let first = cards()
            try press(0x4F, computer)
            let second = cards()
            XCTAssertTrue(first != second)
            for direction in [-1, 1] {
                // Rebase without contributing a horizontal movement.
                try press(0x29, computer)
                try press(0x29, computer)
                computer.input.movePointer(x: 640, y: 150)
                try computer.run(Mach5Computer.coreFrequency / 20)
                for step in 1...7 {
                    computer.input.movePointer(x: 640 + direction * step * 25, y: 150 + step - 1)
                    try computer.run(Mach5Computer.coreFrequency / 20)
                    let beforeVertical = progress()
                    computer.input.movePointer(x: 640 + direction * step * 25, y: 150 + step)
                    try computer.run(Mach5Computer.coreFrequency / 20)
                    XCTAssertTrue(progress() == beforeVertical, "vertical movement reset \(direction) pan at step \(step), \(mode)")
                    let expected = (direction < 0) == (step == 7) ? first : second
                    XCTAssertTrue(cards() == expected, "pan must change selection exactly at 175 points")
                }
            }
            try press(0x14, computer)
        }
    }

    func testOnlyCardsWithSomethingBehindThemAreShown() throws {
        let computer = try startedComputer()
        // No games at all: the Pac-Man's section is empty then, and so is its card.
        _ = try output(of: "echo '#!/System/Programs/sh' > /Apps/Arcade; chmod 755 /Apps/Arcade", computer)
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
        func steps(_ count: Int) throws { for _ in 0..<count { try press(0x4F, computer); try computer.run(Mach5Computer.coreFrequency) } }
        let home = cards()
        try steps(3)
        XCTAssertFalse(cards() == home)
        try steps(1)
        XCTAssertTrue(cards() == home, "Arcade, Console, Internet and System; no Computer")
        try press(0x28, computer)
        try computer.run(Mach5Computer.coreFrequency)
        let arcade = cards()
        try steps(1)
        XCTAssertFalse(cards() == arcade)
        try steps(1)
        XCTAssertTrue(cards() == arcade, "Atari and Arcade64 only")
        try press(0x14, computer)
    }

    func testKeyboardSelectionSurvivesPointerMode() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            func cards() -> [UInt8] { part(picture(computer), x: 70, y: 280, width: 1140, height: 230) }
            let first = cards()
            try press(0x4F, computer)
            let second = cards()
            XCTAssertTrue(first != second)
            try press(0x50, computer)
            try press(0x29, computer)
            XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 })
            try press(0x29, computer)
            XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
            try press(0x4F, computer)
            XCTAssertTrue(cards() == second, "Right must highlight the selected card with the pointer visible, \(mode)")
            computer.input.movePointer(x: 640, y: 100)
            try computer.run(Mach5Computer.coreFrequency / 2)
            XCTAssertTrue(cards() == second, "moving away from cards must preserve selection, \(mode)")
            try press(0x50, computer)
            XCTAssertTrue(cards() == first, "Left must restore the first highlight, \(mode)")
            try press(0x14, computer)
        }
    }

    func testStartupMotionSettlesInBothLayouts() throws {
        let computer = try startedComputer()
        computer.display.pointerIsSeparate = true
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            func cards() -> [UInt8] { part(picture(computer), x: 70, y: 200, width: 1140, height: 350) }
            var previous = cards(), changes = 0
            // Loading the artwork takes different amounts of guest time on each processor.
            for _ in 0..<60 {
                try computer.run(Mach5Computer.coreFrequency / 10)
                let frame = cards()
                if frame != previous { changes += 1 }
                previous = frame
            }
            XCTAssertGreaterThan(changes, 3, "startup must animate without input, \(mode)")
            try computer.run(Mach5Computer.coreFrequency * 2)
            let settled = cards()
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertTrue(cards() == settled, "the spring must stop redrawing at rest")
            XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
            try press(0x14, computer)
        }
    }

    func testBrowserLaunchAndReturn() throws {
        let computer = try startedComputer()
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "mouse navigation must show the cursor by default")
        try press(0x29, computer)
        XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 }, "Escape must enable rotary navigation and hide the cursor")
        try press(0x29, computer)
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 })
        try press(0x29, computer) // Return from the browser must preserve rotary mode.
        try press(0x4F, computer); try press(0x4F, computer)
        try press(0x28, computer) // Internet
        try computer.run(Mach5Computer.coreFrequency)
        try press(0x28, computer) // Safari maps to X51 Browser
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try title(inFront: computer), "Not found")      // it begins with a page from the net, and there is none
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "the child must restore the pointer")
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertTrue(computer.display.pointerImage.allSatisfy { $0 == 0 }, "return must preserve rotary mode and hide the pointer")
        try press(0x14, computer)
        XCTAssertTrue(computer.display.pointerImage.contains { $0 != 0 }, "quit must restore the pointer")
    }
}
