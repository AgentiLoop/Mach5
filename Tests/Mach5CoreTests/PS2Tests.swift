import XCTest
@testable import Mach5Core

/// PS2, X51's PlayStation 2: its window and what Game Changer has of it. Nothing here needs the ROM of a real console: a file that only looks
/// like one is enough. What is in the PlayStation has Tests/PS2.
final class PS2Tests: DesktopTestCase {
    private func seconds(_ count: Double, _ computer: Mach5Computer) throws { try computer.run(Int(Double(Mach5Computer.coreFrequency) * count)) }

    /// Folders are sections of Game Changer, a folder with one disc is that game, a console's ROM is none, and what is switched off in the list is not there.
    func testGameChangerHasTheFoldersWithGames() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("PS2-\(UUID().uuidString)"), home = folder.appendingPathComponent("Home")
        defer { try? FileManager.default.removeItem(at: folder) }
        var rom = Data(count: 4 << 20)
        rom.replaceSubrange(0x2700..<0x2705, with: Data("RESET".utf8))
        for (file, content) in ["Racing/Fast Cars/disc.iso", "Racing/Fast Cars/notes.txt", "Racing/More/Slow.elf", "Single/image.bin", "Single/image.cue", "Two/one.iso", "Two/two.iso", "Empty/rom1.bin"].map({ ($0, Data("nothing".utf8)) }) + [("Empty/console.bin", rom)] {
            let path = home.appendingPathComponent("PS2/" + file)
            try FileManager.default.createDirectory(at: path.deletingLastPathComponent(), withIntermediateDirectories: true)
            try content.write(to: path)
        }
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        do {
            let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
            try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
            try volume.commit()
        }
        let computer = try startedComputer(build: folder)
        computer.display.pointerIsSeparate = true
        func games(_ option: String) throws -> [String] { try output(of: "/Apps/PS2 \(option)", computer).split(separator: "\n").map(String.init).filter { $0.contains("\t") } }
        let fast = "/Home/PS2/Racing/Fast Cars/disc.iso\tFast Cars", slow = "/Home/PS2/Racing/More/Slow.elf\tSlow", racing = "\t/Home/PS2/Racing\tps2", two = "\t/Home/PS2/Two\tps2"
        let browser = "browser\tPS2 Browser", single = "/Home/PS2/Single/image.bin\tSingle", discs = ["/Home/PS2/Two/one.iso\tone", "/Home/PS2/Two/two.iso\ttwo"]
        XCTAssertEqual(try games("--list-games"), [browser, fast, slow, single] + discs)
        XCTAssertEqual(try games("--list-launcher-games"), [browser, fast + racing, slow + racing, single] + discs.map { $0 + two })

        // The list: My games, PS2 Browser, Empty, Racing with Fast Cars and More with Slow, Single, Two. The folder's switch, then a game's.
        _ = try output(of: "/Apps/PS2 & true", computer)
        try seconds(1, computer)
        let shown = try window("PS2", computer)
        XCTAssertEqual([shown.width, shown.height], [720, 632], "as Dcast's")
        func row(_ number: Int) throws { try click((shown.x + 200, shown.y + 32 + 14 + number * 24 + 12), computer); try seconds(0.6, computer) }
        func flip() throws { try click((shown.x + 344 + 200, shown.y + 32 + 224 + 13), computer); try seconds(0.3, computer) }
        try row(3); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [browser, single] + discs.map { $0 + two })
        try row(4); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [browser, fast + racing, single] + discs.map { $0 + two })
        try row(1); try flip()
        XCTAssertEqual(try games("--list-launcher-games"), [fast + racing, single] + discs.map { $0 + two })
        XCTAssertEqual(try games("--list-games").count, 6)
        try press(0x14, command: true, computer)

        // Game Changer: the emulator, then Racing and Two, and Single that is in none.
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try seconds(5, computer)
        func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
        func step(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try seconds(1, computer) } }
        try step([0x4F, 0x28])
        let console = cards()
        try step([0x28])
        let playStation = cards()
        XCTAssertFalse(console == playStation)
        try step([0x4F, 0x28])
        XCTAssertFalse(cards() == playStation, "Racing's card leads nowhere")
        try step([0x4F])
        let alone = cards()
        try step([0x4F])
        XCTAssertTrue(cards() == alone, "Racing has one game")
        try step([0x52])
        XCTAssertTrue(cards() == playStation, "back from Racing")
        try step([0x52])
        XCTAssertTrue(cards() == console, "PlayStation 2 is in Console")
        try press(0x13, command: true, computer)
        try seconds(1, computer)
        XCTAssertTrue(cards() == playStation)
        // The emulator's own card opens it without playing.
        try step([0x28])
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "PS2")
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        XCTAssertTrue(cards() == playStation)
        try step([0x4F, 0x4F, 0x4F])
        let chosen = cards()
        try press(0x06, command: true, computer)            // its settings, without playing
        try seconds(2, computer)
        XCTAssertEqual(try title(inFront: computer), "PS2")
        XCTAssertTrue(try output(of: "cat /Home/GameChanger/Games/PS2-*.conf", computer).contains("game=/Home/PS2/Single/image.bin"))
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertTrue(cards() == chosen)
        try press(0x14, computer)

        guard computer.processorKind == .arm64 else { return }
        // Played as Game Changer does it, on the whole screen; Escape leads to the window, then to the list.
        _ = try output(of: "echo game=browser > /Home/play; echo fullscreen=yes >> /Home/play; echo sound=no >> /Home/play; chmod 666 /Home/play; /Apps/PS2 --config /Home/play & true", computer)
        try seconds(3, computer)
        let playing = try XCTUnwrap(windows(computer).first(where: \.isFocused))
        XCTAssertEqual(playing.title, "PS2 Browser"); XCTAssertEqual([playing.width, playing.height], [1280, 800])
        try press(0x29, computer); try seconds(0.5, computer)
        XCTAssertEqual(try window("PS2 Browser", computer).width, 720)
        try press(0x29, computer); try seconds(0.5, computer)
        XCTAssertEqual(try title(inFront: computer), "PS2")
        // It is running, so Game Changer starts no other but tells it what to play: after the emulator, Racing and Two comes the browser again.
        _ = try output(of: "rm /Home/GameChanger/Hidden/PS2; /Apps/GameChanger --widescreen & true", computer)
        try seconds(5, computer)
        try press(0x13, command: true, computer)
        try seconds(1, computer)
        try step([0x4F, 0x4F, 0x4F, 0x28])
        try seconds(2, computer)
        let again = try XCTUnwrap(windows(computer).first(where: \.isFocused))
        XCTAssertEqual(again.title, "PS2 Browser"); XCTAssertEqual([again.width, again.height], [1280, 800])
        XCTAssertEqual(try windows(computer).filter { $0.title == "PS2 Browser" }.count, 2, "its window and the whole screen: another PS2 was started")
        try press(0x14, command: true, computer)
        try seconds(1, computer)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertEqual(computer.facet.failureCount, 0)
    }
}
