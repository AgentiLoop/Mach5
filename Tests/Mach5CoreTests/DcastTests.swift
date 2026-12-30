import Pads
import XCTest
@testable import Mach5Core

/// Dcast, X51's Dreamcast: its window, with the paper airplane that comes with it. What is in the Dreamcast has Tests/dreamcast.sh.
final class DcastTests: DesktopTestCase {
    private func seconds(_ count: Double, _ computer: Mach5Computer) throws { try computer.run(Int(Double(Mach5Computer.coreFrequency) * count)) }
    private func hold(_ usage: UInt32, _ count: Double, _ computer: Mach5Computer) throws {
        computer.input.key(usage: usage, down: true, modifiers: 0)
        try seconds(count, computer)
        computer.input.key(usage: usage, down: false, modifiers: 0)
        try seconds(0.2, computer)
    }

    func testAnAirplaneFliesOnTheDreamcast() throws {
        var loudest = 0
        let computer = try startedComputer()
        computer.chime.onGoOn = { samples in loudest = max(loudest, samples.map { abs(Int($0)) }.max() ?? 0) }
        _ = try output(of: "/Apps/Dcast & true", computer)
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Dcast")
        let window = try window("Dcast", computer)
        XCTAssertEqual([window.width, window.height], [720, 632])
        /// The color at a place of the Dreamcast's picture, red, green and blue. It is 720 x 540, in the middle of 600.
        func color(_ x: Int, _ y: Int) -> [Int] { part(picture(computer), x: window.x + x * 9 / 8, y: window.y + 32 + 30 + y * 9 / 8, width: 1, height: 1)[1...].map(Int.init) }
        /// Whether the airplane is there: its upper wing is nearly white, and nothing else is.
        func isThere(_ x: Int, _ y: Int) -> Bool { color(x - 10, y - 10).allSatisfy { $0 > 215 } }
        let list = color(400, 440)
        try press(0x28, computer)
        guard computer.processorKind == .arm64 else {
            try seconds(1, computer)
            XCTAssertEqual(try windows(computer).filter { $0.title == "Dcast" }.count, 2, "it does not say that the PowerPC has no GPU")
            return
        }
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Paper Airplane")
        XCTAssertTrue(isThere(200, 230), "\(color(190, 220))")
        XCTAssertNotEqual(color(400, 440), list)
        // Two panes go through each other in the middle: at the left the blue one is in front, at the right the red one.
        XCTAssertGreaterThan(color(350, 200)[1], color(500, 200)[1] + 10); XCTAssertGreaterThan(color(500, 200)[0], color(350, 200)[0] + 10)

        // The cross by keys, as far as it goes.
        try hold(0x50, 1.5, computer); XCTAssertTrue(isThere(40, 230), "to the left")
        try hold(0x51, 1.5, computer); XCTAssertTrue(isThere(40, 420), "down")
        // The stick and a button of a controller.
        let pad = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "Pad"))
        computer.input.changeController(pad) { $0.axes.0 = 32767 }
        try seconds(2.5, computer)
        computer.input.changeController(pad) { $0.axes.0 = 0 }
        XCTAssertTrue(isThere(600, 420), "to the right by the stick: \(color(590, 410))")
        loudest = 0
        try seconds(0.3, computer)
        XCTAssertEqual(loudest, 0, "it hums by itself")
        computer.input.changeController(pad) { $0.buttons = 1 << UInt32(X51ButtonSouth.rawValue) }
        try seconds(0.3, computer)
        let red = color(590, 410)
        XCTAssertTrue(red[0] > 215 && red[2] < 130, "\(red)")
        XCTAssertGreaterThan(loudest, 1000, "it does not hum")
        computer.input.changeController(pad) { $0.buttons = 0 }
        try seconds(0.3, computer)

        // Paused, it does not hear of keys.
        try press(0x13, computer)
        try hold(0x52, 0.5, computer); XCTAssertTrue(isThere(600, 420), "it is paused")
        try press(0x13, computer)
        try hold(0x52, 1.5, computer); XCTAssertTrue(isThere(600, 40), "it goes on")

        // The whole screen: 1067 x 800 in the middle of 1280.
        try press(0x09, command: true, computer)
        try seconds(1, computer)
        let large = part(picture(computer), x: 107 + 590 * 5 / 3, y: 30 * 5 / 3, width: 1, height: 1)[1...], beside = part(picture(computer), x: 20, y: 400, width: 1, height: 1)[1...]
        XCTAssertTrue(large.allSatisfy { $0 > 215 }, "\(large)"); XCTAssertEqual(Array(beside), [0, 0, 0])
        try press(0x29, computer)
        try seconds(0.5, computer)
        XCTAssertEqual(try self.window("Paper Airplane", computer), try XCTUnwrap(windows(computer).first(where: \.isFocused)))
        XCTAssertTrue(isThere(600, 40), "in its window again")

        // Back to the list, and once more from the beginning.
        try press(0x29, computer)
        try seconds(0.5, computer)
        XCTAssertEqual(try title(inFront: computer), "Dcast"); XCTAssertEqual(color(400, 440), list)
        try press(0x28, computer)
        try seconds(1, computer)
        XCTAssertTrue(isThere(200, 230), "from the beginning")
        XCTAssertGreaterThan(computer.facet.drawCount, 0); XCTAssertEqual(computer.facet.failureCount, 0)
    }

    /// The menu Video: its choices are seen in the picture, and Dcast has them again when it is opened the next time.
    func testThePictureIsAsTheMenuVideoSays() throws {
        let computer = try startedComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("the PowerPC has no GPU") }
        computer.display.pointerIsSeparate = true
        func open() throws {
            _ = try output(of: "/Apps/Dcast '/Home/Dcast/Paper Airplane.bin' & true", computer)
            try seconds(2, computer)
        }
        func choose(_ row: Int) throws {
            let entry = try menu("Dcast", computer), rows = try menuTitles(computer)
            if !rows.contains("Video") { try click(item(2, of: entry), computer); try seconds(0.5, computer) }
            try click(item(row, of: menu("Video", computer)), computer)
            try seconds(0.5, computer)
        }
        /// Where the picture is in the window: how much is black above it, and at its left.
        func edges() throws -> [Int] {
            let window = try window("Paper Airplane", computer), shown = picture(computer)
            func isBlack(_ x: Int, _ y: Int) -> Bool { part(shown, x: window.x + x, y: window.y + 32 + y, width: 1, height: 1)[1...].allSatisfy { $0 == 0 } }
            return [(0..<300).first { !isBlack(360, $0) } ?? -1, (0..<300).first { !isBlack($0, 300) } ?? -1]
        }
        func airplane() throws -> [UInt8] { let window = try window("Paper Airplane", computer); return part(picture(computer), x: window.x + 100, y: window.y + 132, width: 500, height: 300) }
        try open()
        try press(0x13, computer); try press(0x13, computer)
        XCTAssertEqual(try edges(), [30, 0], "720 x 540 of 720 x 600")
        let usual = try airplane()
        try choose(2)
        XCTAssertEqual(try edges(), [30, 0]); XCTAssertFalse(try airplane() == usual, "antialiasing changes nothing")
        try choose(2)
        XCTAssertTrue(try airplane() == usual, "it stays without antialiasing")
        try choose(1)
        XCTAssertEqual(try edges(), [60, 40], "640 x 480 of 720 x 600")
        let original = try airplane()
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        try open()
        XCTAssertEqual(try edges(), [60, 40], "it was forgotten"); XCTAssertTrue(try airplane() == original)
        try choose(0)
        XCTAssertEqual(try edges(), [30, 0]); XCTAssertTrue(try airplane() == usual)
        try choose(4)
        XCTAssertEqual(try edges(), [97, 0], "720 x 405 of 720 x 600")
        let wide = try airplane()
        try choose(5)
        XCTAssertTrue(try airplane() == wide, "only a program that is known has its score moved")
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Dcast", computer).contains("Keep Shapes: no"))
        try choose(5)
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Dcast", computer).contains("Keep Shapes: yes"))
        // Fog, shadows, bump maps, drawing into textures and the pace of the screen are on until they are switched off. The airplane has none of them.
        for (row, name) in [(6, "Fog"), (7, "Shadows"), (8, "Bump Maps"), (9, "Drawn Textures"), (10, "Match Screen")] {
            try choose(row)
            XCTAssertTrue(try output(of: "attr /Home/.desktop/Dcast", computer).contains("\(name): no"))
            XCTAssertTrue(try airplane() == wide, name)
            try choose(row)
            XCTAssertTrue(try output(of: "attr /Home/.desktop/Dcast", computer).contains("\(name): yes"))
        }
        try choose(4)
        XCTAssertEqual(try edges(), [30, 0]); XCTAssertTrue(try airplane() == usual)
        XCTAssertEqual(computer.facet.failureCount, 0)
    }

    /// The airplane once more, but its instruction that reads the stick reads the right trigger: at rest it flies to the left, held whole to the right.
    func testATriggerThatIsHeldALittleIsHeldALittle() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Dcast-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        do {
            let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img"))), node = try volume.node(at: "/System/Dcast/Paper Airplane.bin")
            let stick = try XCTUnwrap(Data(volume.contents(of: node)).range(of: Data([0x23, 0x50, 0x0C, 0x64])), "mov.l @(12,r2),r0; extu.b r0,r4")
            try volume.write([0x2A, 0x84], to: node, at: UInt32(stick.lowerBound))      // mov.b @(10,r2),r0
            try volume.commit()
        }
        let computer = try startedComputer(build: folder)
        guard computer.processorKind == .arm64 else { throw XCTSkip("the Dreamcast needs a GPU") }
        _ = try output(of: "/Apps/Dcast & true", computer)
        try seconds(1, computer)
        let window = try window("Dcast", computer), pad = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "Pad"))
        func isThere(_ x: Int, _ y: Int) -> Bool { part(picture(computer), x: window.x + (x - 4) * 9 / 8, y: window.y + 32 + 30 + (y - 10) * 9 / 8, width: 1, height: 1)[1...].allSatisfy { $0 > 215 } }
        /// macOS calls a trigger pressed as soon as it moves at all.
        func pull(_ way: Int32, _ count: Double = 2.5) throws { computer.input.changeController(pad) { $0.axes.5 = way; $0.buttons = way > 0 ? 1 << X51ButtonRightTrigger.rawValue : 0 }; try seconds(count, computer) }
        try press(0x28, computer)
        try seconds(2.5, computer)
        XCTAssertTrue(isThere(40, 230), "at rest")
        try pull(128); XCTAssertTrue(isThere(40, 230), "touched")
        try pull(8000); XCTAssertTrue(isThere(40, 230), "a quarter")
        try pull(32767); XCTAssertTrue(isThere(600, 230), "whole")
        try pull(8000, 6); XCTAssertTrue(isThere(40, 230), "a quarter again, which is half as fast")
        // One that is only a button has no way to say how far, and the shoulder is a trigger too.
        for button in [X51ButtonRightTrigger, X51ButtonRightShoulder] {
            computer.input.changeController(pad) { $0.axes.5 = 0; $0.buttons = 1 << button.rawValue }
            try seconds(2.5, computer); XCTAssertTrue(isThere(600, 230), "only a button: \(button)")
            try pull(0); XCTAssertTrue(isThere(40, 230), "let go")
        }
    }

    /// Folders are sections of Game Changer, a folder with one disc is that game, and what is switched off in the list is not there.
    func testGameChangerHasTheFoldersWithGames() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Dcast-\(UUID().uuidString)"), home = folder.appendingPathComponent("Home")
        defer { try? FileManager.default.removeItem(at: folder) }
        for file in ["Racing/Fast Cars/disc.gdi", "Racing/Fast Cars/track01.bin", "Racing/Fast Cars/track03.bin", "Racing/More/Slow.elf", "Single/image.cue", "Single/image.bin", "Two/one.gdi", "Two/two.gdi", "Empty/notes.txt"] {
            let path = home.appendingPathComponent("Dcast/" + file)
            try FileManager.default.createDirectory(at: path.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data("nothing".utf8).write(to: path)
        }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        do {
            let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
            try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
            try volume.commit()
        }
        let computer = try startedComputer(build: folder)
        computer.display.pointerIsSeparate = true
        func games(_ option: String) throws -> [String] { try output(of: "/Apps/Dcast \(option)", computer).split(separator: "\n").map(String.init).filter { $0.contains("\t") } }
        let fast = "/Home/Dcast/Racing/Fast Cars/disc.gdi\tFast Cars", slow = "/Home/Dcast/Racing/More/Slow.elf\tSlow", racing = "\t/Home/Dcast/Racing\tdreamcast", two = "\t/Home/Dcast/Two\tdreamcast"
        let plane = "/Home/Dcast/Paper Airplane.bin\tPaper Airplane", single = "/Home/Dcast/Single/image.cue\tSingle", discs = ["/Home/Dcast/Two/one.gdi\tone", "/Home/Dcast/Two/two.gdi\ttwo"]
        XCTAssertEqual(try games("--list-games"), [plane, fast, slow, single] + discs)
        XCTAssertEqual(try games("--list-launcher-games"), [plane, fast + racing, slow + racing, single] + discs.map { $0 + two })

        // The list: My games, Empty, Paper Airplane, Racing with Fast Cars and More with Slow, Single, Two. The folder's switch, then a game's.
        _ = try output(of: "/Apps/Dcast & true", computer)
        try seconds(1, computer)
        let shown = try window("Dcast", computer)
        func row(_ number: Int) throws { try click((shown.x + 200, shown.y + 32 + 14 + number * 24 + 12), computer); try seconds(0.6, computer) }
        func flip() throws { try click((shown.x + 344 + 200, shown.y + 32 + 224 + 13), computer); try seconds(0.3, computer) }
        try row(3); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [plane, single] + discs.map { $0 + two })
        try row(4); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [plane, fast + racing, single] + discs.map { $0 + two })
        // Racing closed, Single is the row after it.
        try row(3); try press(0x50, computer); try row(4); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [plane, fast + racing] + discs.map { $0 + two })
        try press(0x14, command: true, computer)

        // Game Changer: the emulator, then Racing and Two, and the airplane that is in none.
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try seconds(5, computer)
        func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
        func step(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try seconds(1, computer) } }
        let first = cards()
        try step([0x4F, 0x28])
        try step([0x4F])                                    // PlayStation 2 is before it
        let console = cards()
        try step([0x28])
        let dreamcast = cards()
        XCTAssertFalse(first == console); XCTAssertFalse(console == dreamcast)
        try step([0x4F, 0x28])
        XCTAssertFalse(cards() == dreamcast, "Racing's card leads nowhere")
        try step([0x4F])
        let alone = cards()
        try step([0x4F])
        XCTAssertTrue(cards() == alone, "Racing has one game")
        try step([0x52])
        XCTAssertTrue(cards() == dreamcast, "back from Racing")
        try step([0x52])
        try step([0x4F])
        XCTAssertTrue(cards() == console, "Dreamcast is in Console")
        try press(0x07, command: true, computer)
        try seconds(1, computer)
        XCTAssertTrue(cards() == dreamcast)
        try step([0x4F, 0x4F, 0x4F])
        let chosen = cards()
        try press(0x06, command: true, computer)            // its settings, without playing
        try seconds(2, computer)
        XCTAssertEqual(try title(inFront: computer), "Dcast")
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        XCTAssertTrue(cards() == chosen)
        guard computer.processorKind == .arm64 else { return }
        // Played on the whole screen; Escape leads to the window, then to the list.
        try step([0x28])
        try seconds(1, computer)
        let playing = try XCTUnwrap(windows(computer).first(where: \.isFocused))
        XCTAssertEqual(playing.title, "Paper Airplane"); XCTAssertEqual([playing.width, playing.height], [1280, 800])
        try press(0x29, computer); try press(0x29, computer)
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Dcast")
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertTrue(cards() == chosen)
    }

    func testFilesThatAreNoProgramsAreRefused() throws {
        let computer = try startedComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("the Dreamcast needs a GPU") }
        let missing = try output(of: "/Apps/Dcast -c /Home/none.elf 5; echo result $?", computer), empty = try output(of: "touch /Home/empty.bin; /Apps/Dcast -c /Home/empty.bin 5; echo result $?", computer)
        XCTAssertTrue(missing.contains("It cannot be read.") && missing.contains("result 1"), missing)
        XCTAssertTrue(empty.contains("It is empty.") && empty.contains("result 1"), empty)
        let other = try output(of: "/Apps/Dcast -c /Apps/Clock 5; echo result $?", computer)
        XCTAssertTrue(other.contains("It is a program for another processor.") && other.contains("result 1"), other)
        let text = try output(of: "/Apps/Dcast -c /System/Licenses/QuickJS 5; echo result $?", computer)
        XCTAssertTrue(text.contains("it stopped at") && text.contains("result 1"), text)
        let right = try output(of: "/Apps/Dcast -c '/System/Dcast/Paper Airplane.bin' 60; echo result $?", computer)
        XCTAssertTrue(right.contains("60 pictures, 0 failed") && right.contains("result 0") && !right.contains("not there yet"), right)
    }
}
