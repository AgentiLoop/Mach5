import ImageIO
import Pads
import XCTest
import Arcade
import Archive
@testable import Mach5Core

/// Arcade's boards on this Mac, and its window in X51. The game is one made for these tests, so
/// that they need nobody's chips; those in Roms, if there are any, are all tried too.
final class ArcadeTests: DesktopTestCase {
    private var folder: URL!
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("arcade-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder); super.tearDown() }

    /// Lamp, for the Pac-Man board: the whole screen is blue, green while the lever is pushed right
    /// and red while it is pushed down, and a tone of 439 Hz sounds. In an archive, under names that say nothing.
    private func makeLamp(in home: URL) throws {
        let program: [UInt8] = [
            0xF3, 0x31, 0xF0, 0x4F,                                                         // no interrupts; a stack
            0x3E, 0x01, 0x21, 0x00, 0x44, 0x77, 0x11, 0x01, 0x44, 0x01, 0xFF, 0x03, 0xED, 0xB0, // color group 1 everywhere
            0x32, 0x01, 0x50, 0x32, 0x53, 0x50,                                             // sound on; the tone is 0x12C0
            0x3E, 0x02, 0x32, 0x52, 0x50, 0x3E, 0x0C, 0x32, 0x51, 0x50, 0x3E, 0x0F, 0x32, 0x55, 0x50,
            0x32, 0xC0, 0x50, 0x3A, 0x00, 0x50, 0x0F, 0x0F, 0xE6, 0x03,                     // 0x27: all is well; right and down
            0x21, 0x00, 0x40, 0x77, 0x11, 0x01, 0x40, 0x01, 0xFF, 0x03, 0xED, 0xB0, 0xC3, 0x27, 0x00
        ]
        XCTAssertEqual(program[0x27], 0x32)
        var tiles = [UInt8](repeating: 0, count: 0x2000), colors = [UInt8](repeating: 0, count: 0x120)
        for tile in 0..<256 { for byte in 0..<16 { tiles[tile * 16 + byte] = (tile & 2 != 0 ? 0xF0 : 0) | (tile & 1 != 0 ? 0x0F : 0) } }
        colors.replaceSubrange(1..<4, with: [0x07, 0x38, 0xC0])         // red, green, blue
        colors.replaceSubrange(0x24..<0x28, with: [0, 1, 2, 3])
        let wave = [UInt8](repeating: 15, count: 16) + [UInt8](repeating: 0, count: 240)
        let chips = [("program", program + [UInt8](repeating: 0, count: 0x4000 - program.count)), ("tiles", tiles), ("colors", colors), ("sound", wave)]
        let games = home.appendingPathComponent("Arcade")
        try FileManager.default.createDirectory(at: games, withIntermediateDirectories: true)
        var text = "controls lamp\nidle 0 ff\nhold 0 04 right\nhold 0 08 down\nswitch 2 03 01 Oil\nis 01 Full\nis 02 Half\ngame lamp 2026 pacman 90 none lamp Lamp\nby Nobody\n"
        for (index, chip) in chips.enumerated() {
            try Data(chip.1).write(to: folder.appendingPathComponent("a\(index)"))
            text += "chip \(chip.0) 0 \(String(chip.1.count, radix: 16)) \(String(archiveChecksum(0, chip.1, chip.1.count), radix: 16)) lamp.\(index)\n"
        }
        try Data("nobody's".utf8).write(to: folder.appendingPathComponent("a9"))
        try Data(text.utf8).write(to: games.appendingPathComponent("Games"))
        try pack(["a0", "a1", "a2", "a3", "a9"], into: games.appendingPathComponent("some.zip"))
    }

    /// Files and folders in `folder`, by their names there.
    private func pack(_ names: [String], into archive: URL, _ options: [String] = []) throws {
        let zip = Process()
        zip.executableURL = URL(fileURLWithPath: "/usr/bin/zip")
        zip.currentDirectoryURL = folder
        zip.arguments = ["-q", "-r"] + options + [archive.path] + names
        try zip.run()
        zip.waitUntilExit()
        XCTAssertEqual(zip.terminationStatus, 0)
    }

    /// Each complete game with the folder or archive that it is listed under.
    private func listed(_ collection: UnsafeMutablePointer<Collection>) -> [String] {
        (0..<Int(collection.pointee.listedCount)).map { number in
            let one = collection.pointee.listed[number], root = String(cString: collection.pointee.places[0].path) + "/"
            return String(cString: collection.pointee.places[Int(one.place)].path).replacingOccurrences(of: root, with: "") + ": " + String(cString: one.game.pointee.title)
        }.sorted()
    }

    private func readCollection(games: URL, files: URL) -> UnsafeMutablePointer<Collection> {
        let collection = UnsafeMutablePointer<Collection>.allocate(capacity: 1)      // stays until the tests end
        collection.initialize(to: Collection())
        readGames(collection, games.path)
        findFiles(collection, files.path)
        matchFiles(collection)
        return collection
    }
    private func complaint(_ collection: UnsafeMutablePointer<Collection>) -> String { withUnsafeBytes(of: collection.pointee.complaint) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) } }

    /// 20 million cycles of whatever random memory says, and the sum of all that came of it. The number is from
    /// the day this Z80 passed `zexall`, which compares every instruction and flag with a real one's.
    func testTheProcessorDoesWhatItDidWhenAllItsInstructionsWereCompared() {
        let processor = UnsafeMutablePointer<Processor>.allocate(capacity: 1), memory = UnsafeMutablePointer<UInt8>.allocate(capacity: 0x10000)
        defer { processor.deallocate(); memory.deallocate() }
        processor.initialize(to: Processor())
        processor.pointee.readPort = { _, port in UInt8(truncatingIfNeeded: port &* 7) }
        processor.pointee.writePort = { _, _, _ in }
        var number: UInt32 = 0x12345678, sum: UInt32 = 0
        for _ in 0..<200 {
            for place in 0..<0x10000 { number ^= number << 13; number ^= number >> 17; number ^= number << 5; memory[place] = UInt8(truncatingIfNeeded: number) }
            resetProcessor(processor)
            placeMemory(processor, 0, 0x10000, memory, memory)
            for _ in 0..<10 {
                runProcessor(processor, 10000)
                processor.pointee.hasUrgentInterrupt = 1
                withUnsafeBytes(of: processor.pointee.registers) { sum = archiveChecksum(sum, $0.bindMemory(to: UInt8.self).baseAddress, 8) }
            }
            sum = archiveChecksum(sum, memory, 0x10000)
        }
        XCTAssertEqual(String(sum, radix: 16), "b0acb6e2")
    }

    func testAGameThatWasAddedIsFoundInAnArchiveAndPlayed() throws {
        try makeLamp(in: folder)
        let games = folder.appendingPathComponent("Arcade"), collection = readCollection(games: games.appendingPathComponent("Games"), files: games)
        XCTAssertEqual(complaint(collection), "")
        XCTAssertEqual(collection.pointee.fileCount, 5)
        XCTAssertEqual((0..<5).filter { collection.pointee.files[$0].isKnown == 0 }.map { String(cString: collection.pointee.files[$0].name) }, ["a9"])
        XCTAssertEqual(listed(collection), ["some.zip: Lamp"])
        let game = try XCTUnwrap(findGame(collection, "lamp"))
        XCTAssertEqual(game.pointee.missingCount, 0)
        let board = try XCTUnwrap(openBoard(collection, game))
        defer { closeBoard(board) }
        func color(holding held: UInt32) -> UInt32 {
            setPorts(board, game, held)
            for _ in 0..<3 { board.pointee.soundCount = 0; board.pointee.kind.pointee.runPicture(board) }
            let pixels = UnsafeBufferPointer(start: board.pointee.picture, count: 288 * 224)
            XCTAssertEqual(Set(pixels).count, 1)
            return pixels[0]
        }
        XCTAssertEqual(color(holding: 0), 0xFF0000FF)
        XCTAssertEqual(color(holding: 1 << ActionRight.rawValue), 0xFF00FF00)
        XCTAssertEqual(color(holding: 1 << ActionDown.rawValue), 0xFFFF0000)
        XCTAssertEqual(board.pointee.ports.2, 0xFD)
        game.pointee.chosen[0] = 1
        XCTAssertEqual(color(holding: 0), 0xFF0000FF)
        XCTAssertEqual(board.pointee.ports.2, 0xFE, "a switch did not turn")
        XCTAssertEqual(board.pointee.soundCount, 364, accuracy: 1)
    }

    /// Folders with archives, archives in archives, folders in archives, a game's folder with others in it, and archives nobody can read.
    func testGamesAreListedUnderTheirFoldersAndArchives() throws {
        try makeLamp(in: folder)
        let manager = FileManager.default, chips = ["a0", "a1", "a2", "a3"], games = folder.appendingPathComponent("Arcade/Games"), shelf = folder.appendingPathComponent("Shelf")
        for name in ["Shelf/Boards", "Shelf/Loose/part", "Shelf/Group/Inner", "Shelf/Empty", "in", "deep"] { try manager.createDirectory(at: folder.appendingPathComponent(name), withIntermediateDirectories: true) }
        for (name, place) in zip(chips, ["Loose", "Loose", "Loose/part", "Loose/part"]) { try manager.copyItem(at: folder.appendingPathComponent(name), to: shelf.appendingPathComponent("\(place)/\(name)")) }
        for name in chips { try manager.copyItem(at: folder.appendingPathComponent(name), to: shelf.appendingPathComponent("Group/Inner/\(name)")); try manager.copyItem(at: folder.appendingPathComponent(name), to: folder.appendingPathComponent("in/\(name)")) }
        try pack(chips, into: shelf.appendingPathComponent("Boards/lamp.zip"))
        try pack(["in", "a9"], into: shelf.appendingPathComponent("folders.ZIP"))
        try pack(chips, into: folder.appendingPathComponent("deep/lamp.zip"), ["-0"])
        try pack(["deep"], into: shelf.appendingPathComponent("outer.zip"))
        try pack(["a0", "a1"], into: shelf.appendingPathComponent("half.zip"))
        try pack(chips, into: shelf.appendingPathComponent("secret.zip"), ["-P", "word"])
        try Data("this is no archive, though it says so".utf8).write(to: shelf.appendingPathComponent("broken.zip"))
        let collection = readCollection(games: games, files: shelf)
        XCTAssertEqual(listed(collection), ["Boards/lamp.zip: Lamp", "Group/Inner: Lamp", "Loose: Lamp", "folders.ZIP: Lamp", "outer.zip: Lamp"])
        let places = (0..<Int(collection.pointee.placeCount)).map { collection.pointee.places[$0] }
        XCTAssertEqual(Set(places.filter { $0.isDamaged != 0 }.map { String(cString: $0.name) }), ["broken.zip", "secret.zip"])
        XCTAssertEqual(places.first { String(cString: $0.name) == "Group" }?.gameCount, 1)
        XCTAssertEqual(places[0].gameCount, 5)
        let half = try XCTUnwrap(places.firstIndex { String(cString: $0.name) == "half.zip" })
        XCTAssertEqual(countChips(collection, findGame(collection, "lamp"), Int32(half)), 2)
        // From each alone it can be played: what is in the archives is really read.
        for name in ["Boards", "Loose", "Group", "folders.ZIP", "outer.zip"] {
            let alone = folder.appendingPathComponent("alone-\(name)")
            try manager.createDirectory(at: alone, withIntermediateDirectories: true)
            try manager.moveItem(at: shelf.appendingPathComponent(name), to: alone.appendingPathComponent(name))
            let one = readCollection(games: games, files: alone), board = try XCTUnwrap(openBoard(one, findGame(one, "lamp")), name)
            for _ in 0..<3 { board.pointee.soundCount = 0; board.pointee.kind.pointee.runPicture(board) }
            XCTAssertEqual(board.pointee.picture[0], 0xFF0000FF, name)
            closeBoard(board)
        }
    }

    /// Two games that share all but one chip, in archives of their own as MAME has them: whole ones, and one with only what is new.
    func testAGameIsListedUnderTheArchiveWithItsOwnChips() throws {
        try makeLamp(in: folder)
        let games = folder.appendingPathComponent("Arcade/Games"), shelf = folder.appendingPathComponent("Shelf"), wave = [UInt8](repeating: 0, count: 64) + [UInt8](repeating: 15, count: 192)
        try FileManager.default.createDirectory(at: shelf, withIntermediateDirectories: true)
        try Data(wave).write(to: folder.appendingPathComponent("b3"))
        var text = try String(contentsOf: games, encoding: .utf8)
        let lamp = text.components(separatedBy: "\n").filter { $0.hasPrefix("chip") && !$0.hasPrefix("chip sound") }
        text += "game torch 2026 pacman 90 none lamp Torch\n" + (lamp + ["chip sound 0 100 \(String(archiveChecksum(0, wave, wave.count), radix: 16)) torch.3"]).joined(separator: "\n") + "\n"
        try Data(text.utf8).write(to: games)
        try pack(["a0", "a1", "a2", "a3"], into: shelf.appendingPathComponent("lamp.zip"))
        try pack(["b3"], into: shelf.appendingPathComponent("torch.zip"))
        XCTAssertEqual(listed(readCollection(games: games, files: shelf)), ["lamp.zip: Lamp", "torch.zip: Torch"])
        try pack(["a0", "a1", "a2", "a3", "b3"], into: shelf.appendingPathComponent("all.zip"))
        XCTAssertEqual(listed(readCollection(games: games, files: shelf)), ["all.zip: Lamp", "all.zip: Torch", "lamp.zip: Lamp", "torch.zip: Torch"])
    }

    /// An archive that is cut off or has wrong bytes in it gives no wrong game, and nothing is read beyond its end.
    func testDamagedArchivesGiveNoWrongGames() throws {
        try makeLamp(in: folder)
        let games = folder.appendingPathComponent("Arcade/Games"), shelf = folder.appendingPathComponent("Shelf"), file = shelf.appendingPathComponent("some.zip")
        try FileManager.default.createDirectory(at: shelf, withIntermediateDirectories: true)
        try pack(["Arcade/some.zip", "a0"], into: folder.appendingPathComponent("nested.zip"), ["-0"])
        var number: UInt32 = 2463534242
        func random(_ limit: Int) -> Int { number ^= number << 13; number ^= number >> 17; number ^= number << 5; return Int(number) % limit }
        for name in ["Arcade/some.zip", "nested.zip"] {
            let whole = [UInt8](try Data(contentsOf: folder.appendingPathComponent(name)))
            for _ in 0..<300 {
                var bytes = random(3) == 0 ? Array(whole.prefix(random(whole.count) + 1)) : whole
                for _ in 0..<random(6) { bytes[random(4) == 0 ? random(bytes.count) : max(0, bytes.count - 1 - random(min(500, bytes.count)))] = UInt8(random(256)) }
                try Data(bytes).write(to: file)
                let collection = readCollection(games: games, files: shelf), game = try XCTUnwrap(findGame(collection, "lamp"))
                guard game.pointee.missingCount == 0, let board = openBoard(collection, game) else { continue }
                board.pointee.kind.pointee.runPicture(board)
                board.pointee.kind.pointee.runPicture(board)
                XCTAssertEqual(board.pointee.picture[0], 0xFF0000FF)
                closeBoard(board)
            }
        }
    }

    func testMistakesInAFileOfGamesAreNamed() throws {
        for (text, expected) in [("game a 1980 pacman 90 none nobody A", "line 1: no controls"), ("controls c\n\ngame a 1980 toaster 90 none c A", "line 3: there is no such board"),
                                 ("controls c\ngame a 1980 pacman 90 none c A\nchip tiles 1fff 2 12345678 a", "line 3: that is not on this board"),
                                 ("controls c\ngame a 1980 pacman 90 none c A\nchip tiles 0 2 12345678 a 0 ff000002", "line 3: that is not on this board"),
                                 ("controls c\nhold 7 01 up", "line 2: a port is"), ("controls c\nhold 0 01 dance", "line 2: nobody can"), ("tea", "line 1: nothing it could belong to")] {
            let file = folder.appendingPathComponent("Games")
            try Data(text.utf8).write(to: file)
            let found = complaint(readCollection(games: file, files: folder))
            XCTAssertTrue(found.contains(expected), "\(text): \(found)")
        }
    }

    /// The anniversary board with a program of our own: its Z180 moves its memory to where the board's is, multiplies for a
    /// color, and one of the clocks within it interrupts 921.6 times a second to turn the loudness over.
    func testTheAnniversaryBoardsZ180() throws {
        var program = [UInt8](repeating: 0, count: 0x40000)
        func put(_ place: Int, _ bytes: [UInt8]) { program.replaceSubrange(place..<place + bytes.count, with: bytes) }
        put(0x00, [0xC3, 0x80, 0x00])
        put(0x24, [0x60, 0x00])                                                 // where the first clock's interrupt goes
        put(0x60, [0xF5, 0xED, 0x38, 0x10, 0xED, 0x38, 0x0C,                    // it is over once both were read
                   0x3A, 0x00, 0x50, 0xEE, 0xC0, 0x32, 0x00, 0x50, 0xD3, 0x89, 0xF1, 0xFB, 0xC9])
        put(0x80, [0x3E, 0x44, 0xED, 0x39, 0x3A, 0x3E, 0x40, 0xED, 0x39, 0x38, 0x31, 0x00, 0x58,    // 0x4000 is 0x44000 from now on
                   0x21, 0x00, 0x60, 0x06, 0x10, 0x36, 0xFF, 0x23, 0x10, 0xFB,  // tile 0 is full
                   0x01, 0x07, 0x03, 0xED, 0x4C, 0x21, 0x00, 0x44, 0x71, 0x11, 0x01, 0x44, 0x01, 0xFF, 0x03, 0xED, 0xB0,   // of color group 3 * 7
                   0x3E, 0x60, 0x32, 0x00, 0x50, 0x3E, 0x20, 0xED, 0x39, 0x33,
                   0x3E, 0xE7, 0xED, 0x39, 0x0E, 0x3E, 0x03, 0xED, 0x39, 0x0F, 0x3E, 0x11, 0xED, 0x39, 0x10,               // 1000 ticks
                   0xFB, 0x76, 0xD3, 0x80, 0x18, 0xFB])
        var colors = [UInt8](repeating: 0, count: 0x8000)
        colors[(21 * 4 + 3) * 16] = 0x07
        var text = "controls none\ngame own 2026 anniversary 90 none none Own\n"
        for (name, bytes) in [("program", program), ("colors", colors)] {
            try Data(bytes).write(to: folder.appendingPathComponent(name))
            text += "chip \(name) 0 \(String(bytes.count, radix: 16)) \(String(archiveChecksum(0, bytes, bytes.count), radix: 16)) \(name)\n"
        }
        try Data(text.utf8).write(to: folder.appendingPathComponent("Games"))
        let collection = readCollection(games: folder.appendingPathComponent("Games"), files: folder)
        XCTAssertEqual(complaint(collection), "")
        let board = try XCTUnwrap(openBoard(collection, findGame(collection, "own")))
        defer { closeBoard(board) }
        var turns = 0, last: Int16 = 0
        for picture in 0..<200 {                                                // longer than it lets a program be silent
            board.pointee.soundCount = 0
            board.pointee.kind.pointee.runPicture(board)
            guard picture >= 140 else { continue }
            withUnsafeBytes(of: &board.pointee.sound) { for sample in $0.bindMemory(to: Int16.self).prefix(Int(board.pointee.soundCount)) where abs(Int(sample)) > 2000 {
                if (sample < 0) != (last < 0) { turns += 1 }
                last = sample
            } }
        }
        XCTAssertEqual(turns, 912, accuracy: 3)                                 // in 60 pictures of 304128 cycles
        XCTAssertEqual(Set(UnsafeBufferPointer(start: board.pointee.picture, count: 288 * 224)), [0xFFFF0000])
    }

    /// Both revisions of the anniversary Pac-Man are the same game on boards that differ. With the same hands they show the
    /// same maze with everybody in the same places, and are as loud, second by second. Needs their chips.
    func testBothRevisionsOfTheAnniversaryPacManPlayTheSame() throws {
        let collection = readCollection(games: Self.project.appendingPathComponent("X51/Arcade/Games"), files: Self.project.appendingPathComponent("Roms"))
        func play(_ name: String) throws -> (pictures: [[UInt32]], loudness: [Double], ship: Int) {
            let game = try XCTUnwrap(findGame(collection, name))
            guard game.pointee.missingCount == 0 else { throw XCTSkip("no chips of \(name)") }
            let board = try XCTUnwrap(openBoard(collection, game))
            defer { closeBoard(board) }
            var pictures: [[UInt32]] = [], samples: [Double] = [], ship = 0
            for picture in 0..<2300 {
                let coin = (1000..<1006).contains(picture) || (1040..<1046).contains(picture), start = (1100..<1106).contains(picture)
                setPorts(board, game, coin ? 1 << ActionCoin1.rawValue : start ? 1 << ActionStart1.rawValue : 0)
                board.pointee.soundCount = 0
                board.pointee.kind.pointee.runPicture(board)
                if picture >= 1100 { withUnsafeBytes(of: &board.pointee.sound) { samples += $0.bindMemory(to: Int16.self).prefix(Int(board.pointee.soundCount)).map(Double.init) } }
                let shown = UnsafeBufferPointer(start: board.pointee.picture, count: 288 * 224)
                if [1200, 1350, 2100, 2250].contains(picture) { pictures.append(Array(shown)) }
                // The menu's ship, at the left of the word Galaga.
                if picture == 1090 { for row in 145..<203 { for column in 212..<228 where shown[row * 288 + column] == 0xFFFF0000 { ship += 1 } } }
            }
            let loudness = stride(from: 0, to: samples.count - 22050, by: 22050).map { second in (samples[second..<second + 22050].reduce(0) { $0 + $1 * $1 } / 22050).squareRoot() }
            return (pictures, loudness, ship)
        }
        let second = try play("25pacmano"), third = try play("25pacman")
        for (number, (left, right)) in zip(second.pictures, third.pictures).enumerated() { XCTAssertEqual(zip(left, right).filter { $0 != $1 }.count, 0, "picture \(number)") }
        for (number, (left, right)) in zip(second.loudness, third.loudness).enumerated() { XCTAssertEqual(right, left, accuracy: left * 0.1 + 50, "second \(number)") }
        XCTAssertGreaterThan(second.loudness.max() ?? 0, 3000)
        XCTAssertGreaterThan(second.ship, 10)
        XCTAssertEqual(third.ship, second.ship)
    }

    /// The file of games is right, and each game there are chips for on this Mac shows something and is heard.
    func testEveryGameThereAreChipsForPlays() throws {
        let collection = readCollection(games: Self.project.appendingPathComponent("X51/Arcade/Games"), files: Self.project.appendingPathComponent("Roms"))
        XCTAssertEqual(complaint(collection), "")
        XCTAssertGreaterThan(collection.pointee.gameCount, 100)
        for number in 0..<Int(collection.pointee.gameCount) where collection.pointee.games[number].missingCount == 0 {
            let game = collection.pointee.games + number, name = String(cString: game.pointee.name)
            let board = try XCTUnwrap(openBoard(collection, game), name)
            defer { closeBoard(board) }
            var loudest: Int16 = 0
            for picture in 0..<1800 {
                setPorts(board, game, (900..<908).contains(picture) ? 1 << ActionCoin1.rawValue : (1000..<1008).contains(picture) ? 1 << ActionStart1.rawValue : 0)
                board.pointee.soundCount = 0
                board.pointee.kind.pointee.runPicture(board)
                withUnsafeBytes(of: &board.pointee.sound) { for sample in $0.bindMemory(to: Int16.self).prefix(Int(board.pointee.soundCount)) { loudest = max(loudest, sample) } }
            }
            let colors = Set(UnsafeBufferPointer(start: board.pointee.picture, count: Int(board.pointee.kind.pointee.width * board.pointee.kind.pointee.height)))
            XCTAssertGreaterThan(colors.count, 3, "\(name) shows nothing")
            XCTAssertGreaterThan(loudest, 1000, "\(name) is silent")
        }
    }

    /// Not only the superuser of the console: what is complete on this Mac is so for the desktop's user.
    func testTheDesktopsUserHasTheGames() throws {
        let collection = readCollection(games: Self.project.appendingPathComponent("X51/Arcade/Games"), files: Self.project.appendingPathComponent("Roms"))
        let count = (0..<Int(collection.pointee.gameCount)).filter { collection.pointee.games[$0].missingCount == 0 }.count
        let computer = try startedComputer()
        try computer.typeOnKeyboard("/Apps/Arcade -l > games\n")      // in the Terminal's window
        try computer.run(Mach5Computer.coreFrequency * 3)
        let said = try output(of: "tail -n 1 /Home/games", computer)
        XCTAssertTrue(said.contains("\n\(count) games of "), "\(count) on this Mac, but \(said)")
    }

    /// How many cards after the first in Arcade that of Lamp's archive is, and how many after the first in there Lamp's own.
    private func stepsToLamp(_ computer: Mach5Computer) throws -> (card: Int, within: Int) {
        let games = try output(of: "/Apps/Arcade --list-launcher-games", computer).split(separator: "\n").map { $0.split(separator: "\t").map(String.init) }.filter { $0.count == 4 }
        let folder = try XCTUnwrap(games.first { $0[0] == "lamp" }?[2])
        let folders = Set(games.map { $0[2] }).sorted { $0.lowercased() < $1.lowercased() }
        let card = try XCTUnwrap(folders.firstIndex(of: folder)), within = try XCTUnwrap(games.filter { $0[2] == folder }.firstIndex { $0[0] == "lamp" })
        return (card + 2, within)
    }

    /// A folder or archive gets a picture of its own from an SVG, a PNG or a WebP; what is none changes nothing.
    func testAFolderGetsItsOwnPicture() throws {
        let home = folder.appendingPathComponent("Home"), shelf = home.appendingPathComponent("VCS/Shelf")
        try FileManager.default.createDirectory(at: shelf.appendingPathComponent("Inner"), withIntermediateDirectories: true)
        try makeLamp(in: home)
        try Data(count: 4096).write(to: shelf.appendingPathComponent("One.bin"))
        try Data(count: 4096).write(to: shelf.appendingPathComponent("Inner/Two.bin"))
        try Data(#"<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 100"><rect width="200" height="100" fill="red"/></svg>"#.utf8).write(to: home.appendingPathComponent("red.svg"))
        let context = CGContext(data: nil, width: 300, height: 300, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        context.setFillColor(CGColor(srgbRed: 0, green: 1, blue: 0, alpha: 1))
        context.fill(CGRect(x: 0, y: 0, width: 300, height: 300))
        let png = try XCTUnwrap(CGImageDestinationCreateWithURL(home.appendingPathComponent("green.png") as CFURL, "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(png, try XCTUnwrap(context.makeImage()), nil)
        XCTAssertTrue(CGImageDestinationFinalize(png))
        // One of those in WebEngineTests.testWebP: gray in the middle.
        try XCTUnwrap(Data(base64Encoded: "UklGRsgAAABXRUJQVlA4ILwAAAAwBACdASoYABAAPm0skkWkIqGYBABABsSzgF+c7gW+QoX91dmyAkuYMlgA/s4HH7amSZVqRYDMBB8tC0prJylPRS+9YAv+Hxz7LFXRzih/MuS9j0++/HOcWQXhAi2qmkp7QJRiu9mRvwVmYQ81HUUho+Jzi65qx4ODY7TeSQiMwlIk9dSJBJpxVptQqWQ73rZ17y2a/+3M5Irr2yZ3f/gswZBFN+Mn+i0ITWQsaELNjGOVRASyCOkgMEkAAA==")).write(to: home.appendingPathComponent("gray.webp"))
        try Data("this is no picture".utf8).write(to: home.appendingPathComponent("bad.png"))
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        let computer = try startedComputer(build: folder)
        computer.display.pointerIsSeparate = true
        func pictureOf(_ emulator: String, _ game: String) throws -> [String] {
            try output(of: "/Apps/\(emulator) --list-launcher-games", computer).split(separator: "\n").map { $0.split(separator: "\t").map(String.init) }.first { $0[0] == game }.map { Array($0[2...]) } ?? []
        }
        func color(_ x: Int, _ y: Int) -> [UInt8] { Array(part(picture(computer), x: x, y: y, width: 1, height: 1)[1...]) }
        // What is typed goes on after /Home/, where the field begins.
        /// The middle of the picture beside the emulator's list.
        func preview(_ emulator: String) throws -> [UInt8] { let shown = try window(emulator, computer); return color(shown.x + 344 + 8 + 48, shown.y + 32 + 276 + 56) }
        func pill(_ emulator: String, _ number: Int) throws { let shown = try window(emulator, computer); try click((shown.x + 344 + 114 + 42 + number * 92, shown.y + 32 + 276 + 84), computer) }
        func choose(_ emulator: String, _ file: String) throws {
            try pill(emulator, 0)
            try computer.run(Mach5Computer.coreFrequency)
            try computer.typeOnKeyboard("\(file)\n")
            try computer.run(Mach5Computer.coreFrequency * 3)
        }
        let red: [UInt8] = [255, 0, 0], green: [UInt8] = [0, 255, 0]
        XCTAssertEqual(try pictureOf("Arcade", "lamp"), ["/Home/Arcade/some.zip", "pacman"])
        XCTAssertEqual(try pictureOf("VCS", "/Home/VCS/Shelf/Inner/Two.bin"), ["/Home/VCS/Shelf", "atari-arcade"], "a folder in a folder is part of it")
        let steps = try stepsToLamp(computer)
        _ = try output(of: "/Apps/Arcade & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        try press(0x16, computer)                                           // S: some.zip
        let usual = try preview("Arcade")
        try choose("Arcade", "red.svg")
        XCTAssertEqual(try preview("Arcade"), red)
        let first = try pictureOf("Arcade", "lamp")
        XCTAssertTrue(first[1].hasPrefix("/Home/GameChanger/Pictures/Arcade-"), "\(first)")
        try choose("Arcade", "bad.png")
        XCTAssertEqual(try windows(computer).filter { $0.title == "Arcade" }.count, 2, "nobody says that it is no picture")
        try press(0x28, computer)
        XCTAssertEqual(try preview("Arcade"), red)
        XCTAssertEqual(try pictureOf("Arcade", "lamp"), first)
        try press(0x14, command: true, computer)
        // In Game Changer the archive's card has it, and in there the game's; then another one while it is open.
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        func step(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try computer.run(Mach5Computer.coreFrequency) } }
        func card(_ number: Int) -> [UInt8] { color(170 + number % 4 * 313, 380) }
        try press(0x04, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        try step(Array(repeating: 0x4F, count: steps.card))
        XCTAssertEqual(card(steps.card), red)
        try step([0x28])
        XCTAssertEqual(card(0), red)
        for (file, wanted) in [("green.png", green), ("gray.webp", [94, 97, 89])] {
            try press(0x04, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            try step([0x4F, 0x28])                                          // Arcade64
            XCTAssertEqual(try title(inFront: computer), "Arcade")
            try press(0x16, computer)
            try choose("Arcade", file)
            try press(0x14, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency * 3)
            XCTAssertEqual(try title(inFront: computer), "Game Changer")
            try step(Array(repeating: 0x4F, count: steps.card - 1))
            for (found, part) in zip(card(steps.card), wanted) { XCTAssertEqual(Double(found), Double(part), accuracy: 30, file) }
            try step([0x28])
        }
        try press(0x14, computer)
        // Back to the usual one; and the same in VCS, whose window takes a picture from the desktop too.
        _ = try output(of: "/Apps/Arcade & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        try press(0x16, computer)
        try pill("Arcade", 1)
        XCTAssertEqual(try preview("Arcade"), usual)
        XCTAssertEqual(try pictureOf("Arcade", "lamp"), ["/Home/Arcade/some.zip", "pacman"])
        try press(0x14, command: true, computer)
        _ = try output(of: "/Apps/VCS & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        try press(0x16, computer)                                           // S: Shelf
        try choose("VCS", "green.png")
        XCTAssertEqual(try preview("VCS"), green)
        XCTAssertTrue(try pictureOf("VCS", "/Home/VCS/Shelf/One.bin")[1].hasPrefix("/Home/GameChanger/Pictures/VCS-"))
        let shown = try window("VCS", computer)
        try drag(icon(try place(of: "gray.webp", computer)), (shown.x + 500, shown.y + 200), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        for (found, part) in zip(try preview("VCS"), [94, 97, 89]) { XCTAssertEqual(Double(found), Double(part), accuracy: 30, "what is dropped on the window") }
        try press(0x14, command: true, computer)
    }

    func testLauncherPlaysNativeGamesAndReturns() throws {
        let home = folder.appendingPathComponent("Home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        try makeLamp(in: home)
        let generator = Process()
        generator.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        generator.arguments = ["python3", Self.project.appendingPathComponent("Tests/vcs-games.py").path, home.appendingPathComponent("VCS").path]
        try generator.run(); generator.waitUntilExit()
        XCTAssertEqual(generator.terminationStatus, 0)
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        let computer = try startedComputer(build: folder)
        computer.display.pointerIsSeparate = true
        let lampSteps = try stepsToLamp(computer)
        let vcsGames = try output(of: "/Apps/VCS --list-games", computer).split(separator: "\n").filter { $0.hasPrefix("/Home/VCS/") && $0.contains("\t") }
        let laneIndex = try XCTUnwrap(vcsGames.firstIndex { $0.hasSuffix("\tLane Catch") })
        let lanePath = String(vcsGames[laneIndex].split(separator: "\t")[0])
        func configPath(_ emulator: String, _ game: String) -> String {
            let hash = game.utf8.reduce(UInt32(2166136261)) { ($0 ^ UInt32($1)) &* 16777619 }
            return "/Home/GameChanger/Games/\(emulator)-\(String(format: "%08x", hash))-0.conf"
        }
        let arcadeConfig = configPath("Arcade", "lamp"), vcsConfig = configPath("VCS", lanePath)
        for mode in ["--widescreen", "--letterbox"] {
            _ = try output(of: "/Apps/GameChanger \(mode) & true", computer)
            try computer.run(Mach5Computer.coreFrequency * 5)
            for (shortcut, steps, title, config, identifier) in [
                (UInt32(0x04), lampSteps.within, "Lamp", arcadeConfig, "lamp"),
                (UInt32(0x19), 1 + laneIndex, "Lane Catch", vcsConfig, lanePath)
            ] {
                try press(shortcut, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), "Game Changer")
                if title == "Lamp" { // the card of its archive opens the section
                    for key in Array(repeating: UInt32(0x4F), count: lampSteps.card) + [0x28] { try press(key, computer); try computer.run(Mach5Computer.coreFrequency) }
                }
                for _ in 0..<steps {
                    try press(0x4F, computer)
                    try computer.run(Mach5Computer.coreFrequency)
                }
                let launcher = part(picture(computer), x: 100, y: 250, width: 1000, height: 300)
                try press(0x28, computer) // The individual card, with no emulator-browser navigation.
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), title)
                var shown = try XCTUnwrap(windows(computer).first { $0.title == title && $0.isFocused })
                if mode == "--widescreen" {
                    XCTAssertEqual([shown.x, shown.y, shown.width, shown.height], [0, 0, 1280, 800])
                } else {
                    XCTAssertLessThan(shown.width, 1280, "the saved per-game windowed preference must survive a launcher restart")
                    try press(0x09, command: true, computer)
                }
                let text = try contents(config, computer)
                XCTAssertTrue(text.contains("game=\(identifier)\n"), text)
                if title == "Lane Catch" {
                    try press(0x2C, computer) // Reset to the middle lane before checking input.
                    try computer.run(Mach5Computer.coreFrequency)
                }
                let before = part(picture(computer), x: 0, y: 656, width: 1280, height: 32)
                if title == "Lamp" { XCTAssertEqual(part(picture(computer), x: 640, y: 400, width: 1, height: 1), [255, 0, 0, 255]) }
                computer.input.key(usage: 0x4F, down: true, modifiers: 0)
                try computer.run(title == "Lamp" ? Mach5Computer.coreFrequency / 2 : Mach5Computer.coreFrequency * 2)     // the PowerPC takes longer for a cartridge
                if title == "Lamp" { XCTAssertEqual(part(picture(computer), x: 640, y: 400, width: 1, height: 1), [255, 0, 255, 0]) }
                else { XCTAssertFalse(part(picture(computer), x: 0, y: 656, width: 1280, height: 32) == before) }
                computer.input.key(usage: 0x4F, down: false, modifiers: 0)
                try press(0x14, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), "Game Changer")
                XCTAssertTrue(part(picture(computer), x: 100, y: 250, width: 1000, height: 300) == launcher)
                try press(0x06, command: true, computer) // Configure this game without playing it.
                try computer.run(Mach5Computer.coreFrequency)
                let emulator = title == "Lamp" ? "Arcade" : "VCS"
                XCTAssertEqual(try self.title(inFront: computer), emulator)
                XCTAssertFalse(try windows(computer).contains { $0.title == title })
                shown = try window(emulator, computer)
                if mode == "--widescreen" {
                    try click((shown.x + shown.width - 40, shown.y + 32 + 198 + 13), computer)
                    XCTAssertTrue(try contents(config, computer).contains("fullscreen=no\n"))
                    _ = try output(of: "echo '# retained launcher metadata' >> \(config)", computer)
                } else {
                    XCTAssertTrue(try contents(config, computer).contains("# retained launcher metadata"))
                }
                if title == "Lamp" {
                    try press(0x16, command: true, computer)
                    XCTAssertTrue(try contents(config, computer).contains(mode == "--widescreen" ? "sound=no\n" : "sound=yes\n"))
                } else {
                    try click(item(2, of: try menu("VCS", computer)), computer)
                    let video = try menu("Video", computer)
                    try computer.dragPointer(from: (video.x + 30, video.y + 13), to: (430, 113))
                    try computer.run(Mach5Computer.coreFrequency / 2)
                    try click(item(mode == "--widescreen" ? 2 : 0, of: try menu("Video", computer)), computer)
                    let saved = try contents(config, computer)
                    XCTAssertTrue(saved.contains(mode == "--widescreen" ? "video=persist" : "video=original"), saved)
                }
                try press(0x14, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), "Game Changer")
                XCTAssertFalse(computer.display.pointerImage.allSatisfy { $0 == 0 }, "Game Changer shows the pointer")
                XCTAssertTrue(part(picture(computer), x: 100, y: 250, width: 1000, height: 300) == launcher)
                try press(0x28, computer)
                try computer.run(Mach5Computer.coreFrequency)
                XCTAssertEqual(try self.title(inFront: computer), title)
                shown = try XCTUnwrap(windows(computer).first { $0.title == title && $0.isFocused })
                XCTAssertLessThan(shown.width, 1280, "the game must use its saved configuration")
                try press(0x14, command: true, computer)
                try computer.run(Mach5Computer.coreFrequency)
            }
            try press(0x14, computer)
        }
    }

    /// A card leads to the emulator or the game that is running already, and an emulator that is running plays the game that is wanted.
    func testLauncherGoesToWhatIsRunning() throws {
        let home = folder.appendingPathComponent("Home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        try makeLamp(in: home)
        let generator = Process()
        generator.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        generator.arguments = ["python3", Self.project.appendingPathComponent("Tests/vcs-games.py").path, home.appendingPathComponent("VCS").path]
        try generator.run(); generator.waitUntilExit()
        XCTAssertEqual(generator.terminationStatus, 0)
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        let computer = try startedComputer(build: folder)
        let vcsGames = try output(of: "/Apps/VCS --list-games", computer).split(separator: "\n").filter { $0.hasPrefix("/Home/VCS/") && $0.contains("\t") }
        let catchPlace = 1 + (try XCTUnwrap(vcsGames.firstIndex { $0.hasSuffix("\tLane Catch") })), dodgePlace = 1 + (try XCTUnwrap(vcsGames.firstIndex { $0.hasSuffix("\tLane Dodge") }))
        func steps(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try computer.run(Mach5Computer.coreFrequency) } }
        func open(_ shortcut: UInt32, _ keys: [UInt32]) throws -> String? {
            XCTAssertEqual(try title(inFront: computer), "Game Changer")
            try press(shortcut, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            // The section may have been open: then its first card is chosen by leaving and entering it.
            try steps([0x52])
            try press(shortcut, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            try steps(keys + [0x28])
            try computer.run(Mach5Computer.coreFrequency)
            return try title(inFront: computer)
        }
        func right(_ count: Int) -> [UInt32] { Array(repeating: 0x4F, count: count) }
        func backToLauncher() throws {
            try click((597, 745), computer)         // its icon in the dock, after the Editor's
            try computer.run(Mach5Computer.coreFrequency)
        }
        let vcs: UInt32 = 0x19, arcade: UInt32 = 0x04
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertEqual(try open(vcs, []), "VCS")
        try backToLauncher()
        XCTAssertEqual(try open(vcs, []), "VCS", "the emulator that is running")
        try backToLauncher()
        XCTAssertEqual(try open(vcs, right(catchPlace)), "Lane Catch", "the emulator is running, the game is not")
        XCTAssertEqual(try windows(computer).first { $0.isFocused }?.width, 1280, "the game's own configuration says full screen")
        try steps([0x29, 0x13])                     // out of the full screen, and paused: the same game is still so later
        let shown = try window("Lane Catch", computer), y = shown.y + 32 + shown.height / 2
        func middle() -> [UInt8] { part(picture(computer), x: shown.x + shown.width / 2 - 60, y: y - 20, width: 120, height: 40) }
        let paused = middle()
        try backToLauncher()
        XCTAssertEqual(try open(vcs, right(catchPlace)), "Lane Catch")
        XCTAssertTrue(middle() == paused, "the game that is running goes on where it was")
        try backToLauncher()
        XCTAssertEqual(try open(vcs, []), "Lane Catch", "the emulator's card leads to it whatever it plays")
        try backToLauncher()
        XCTAssertEqual(try open(vcs, right(dodgePlace)), "Lane Dodge")
        XCTAssertFalse(try windows(computer).contains { $0.title == "Lane Catch" || $0.title == "VCS" }, "there is one VCS")
        try steps([0x29])
        try backToLauncher()
        // The other emulator starts while this one is running.
        XCTAssertEqual(try open(arcade, right(1)), "Arcade")
        try backToLauncher()
        let lampSteps = try stepsToLamp(computer)
        XCTAssertEqual(try open(arcade, right(lampSteps.card) + [0x28] + right(lampSteps.within)), "Lamp")
        XCTAssertFalse(try windows(computer).contains { $0.title == "Arcade" }, "there is one Arcade")
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        // Another Game Changer, which has not started the VCS that is running, hears of its end as well.
        try steps([0x14])
        XCTAssertFalse(try windows(computer).contains { $0.title == "Game Changer" })
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertEqual(try open(vcs, []), "Lane Dodge")
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertFalse(try windows(computer).contains { $0.title == "Lane Dodge" })
        XCTAssertEqual(try open(vcs, right(catchPlace)), "Lane Catch", "nothing is running: it is started")
    }

    /// A game is in Game Changer until its emulator is told otherwise, by the game or by all in a folder, and that is kept.
    /// A copy of one is not, until somebody wants it there.
    func testTheEmulatorsSayWhatGameChangerShows() throws {
        let home = folder.appendingPathComponent("Home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        try makeLamp(in: home)
        let generator = Process()
        generator.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        generator.arguments = ["python3", Self.project.appendingPathComponent("Tests/vcs-games.py").path, home.appendingPathComponent("VCS").path]
        try generator.run(); generator.waitUntilExit()
        XCTAssertEqual(generator.terminationStatus, 0)
        let definitions = home.appendingPathComponent("Arcade/Games")       // the same chips, by somebody else
        var text = try String(contentsOf: definitions, encoding: .utf8)
        text += "game torch 2026 pacman 90 none lamp Torch\nby bootleg (Nobody)\n" + text.split(separator: "\n").filter { $0.hasPrefix("chip") }.joined(separator: "\n") + "\n"
        try Data(text.utf8).write(to: definitions)
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        let computer = try startedComputer(build: folder)
        func games(_ emulator: String, _ option: String = "--list-launcher-games") throws -> [String] {
            try output(of: "/Apps/\(emulator) \(option)", computer).split(separator: "\n").compactMap { let parts = $0.split(separator: "\t"); return parts.count > 1 ? String(parts[1]) : nil }
        }
        computer.display.pointerIsSeparate = true
        /// The switch in the window, which says "Show in Game Changer" for a game and "Show all" for a folder.
        func turnSwitch(_ emulator: String) throws {
            let shown = try window(emulator, computer)
            try click((shown.x + min(shown.width, 330 + 14 + 440 + 14) - 14 - 29, shown.y + 32 + 224 + 13), computer)
            computer.input.movePointer(x: 640, y: 650)      // over no card, or it would choose that one
        }
        func cards() -> [UInt8] { part(picture(computer), x: 70, y: 250, width: 1140, height: 300) }
        func step(_ keys: [UInt32]) throws { for key in keys { try press(key, computer); try computer.run(Mach5Computer.coreFrequency) } }
        let arcade = try games("Arcade"), vcs = try games("VCS")
        XCTAssertTrue(arcade.contains("Lamp") && vcs.contains("Lane Catch") && vcs.contains("Lane Dodge"))
        XCTAssertEqual(vcs, try games("VCS", "--list-games"))
        let every = try games("Arcade", "--list-games")
        XCTAssertTrue(every.contains("Torch"))
        for copy in ["Torch", "Crazy Mazey", "Ghost Muncher", "Hangly-Man (set 1)"] { XCTAssertFalse(arcade.contains(copy), copy) }
        for original in ["Puck Man (Japan, set 1)", "Pac-Man (Midway)", "Abscam"] where every.contains(original) { XCTAssertTrue(arcade.contains(original), original) }
        // Every game is in the folder or archive right in /Home/Arcade that its chips are from.
        let others = ["crazym", "ghostmun", "komemokos", "pacmanbl", "pac90"]
        _ = try output(of: "mkdir -p /Home/GameChanger/Hidden; chmod 777 /Home/GameChanger /Home/GameChanger/Hidden", computer)
        for name in others { _ = try output(of: "echo +\(name) >> /Home/GameChanger/Hidden/Arcade", computer) }
        let wanted = try output(of: "/Apps/Arcade --list-launcher-games", computer).split(separator: "\n").map { $0.split(separator: "\t") }.filter { $0.count == 4 }
        XCTAssertEqual(wanted.contains { $0[0] == "crazym" }, every.contains("Crazy Mazey"))
        for parts in wanted {
            XCTAssertEqual(parts[2], parts[0] == "lamp" ? "/Home/Arcade/some.zip" : parts[0].hasPrefix("25pacman") ? "/Home/Arcade/25pacman.zip" : "/Home/Arcade/puckman.zip", String(parts[1]))
            XCTAssertEqual(parts[3], "pacman", "all of them are for Pac-Man's boards or of its name")
        }
        _ = try output(of: "rm /Home/GameChanger/Hidden/Arcade", computer)
        // Game Changer, in Atari, on the emulator's card: VCS is opened from there.
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 5)
        try press(0x19, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        let all = cards()
        try step([0x28])
        XCTAssertEqual(try title(inFront: computer), "VCS")
        for _ in 0..<20 { try press(0x52, computer) }                       // the folder around all
        try turnSwitch("VCS")
        XCTAssertEqual(try games("VCS"), [])
        XCTAssertEqual(try games("VCS", "--list-games"), vcs, "they are still in the emulator")
        try press(0x51, computer)                                           // the first in it, back alone
        try turnSwitch("VCS")
        XCTAssertEqual(try games("VCS"), [vcs[0]])
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        XCTAssertFalse(cards() == all, "Game Changer still shows what was taken out")
        // Kept: the emulator says so too when it is started again, and the folder's switch brings all back.
        try step([0x28])
        for _ in 0..<20 { try press(0x52, computer) }
        try turnSwitch("VCS")
        XCTAssertEqual(try games("VCS"), vcs)
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertTrue(cards() == all)
        try press(0x14, computer)
        // Arcade: L goes to Lamp, once some.zip is open.
        _ = try output(of: "/Apps/Arcade & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        for key in [UInt32(0x16), 0x4F, 0x0F] { try press(key, computer) }
        try turnSwitch("Arcade")
        XCTAssertEqual(try games("Arcade"), arcade.filter { $0 != "Lamp" })
        XCTAssertEqual(try games("Arcade", "--list-games"), every)
        XCTAssertEqual(try contents("/Home/GameChanger/Hidden/Arcade", computer), "[lamp]")
        try press(0x50, computer)                                           // some.zip: none of two is there, so all are wanted
        try turnSwitch("Arcade")
        XCTAssertEqual(Set(try games("Arcade")), Set(arcade + ["Torch"]))
        try turnSwitch("Arcade")
        XCTAssertEqual(try games("Arcade"), arcade.filter { $0 != "Lamp" })
        try press(0x14, command: true, computer)
    }

    /// A volume from before has the test games, and as folders what comes as archives now. Only what is the same goes.
    func testWhatXOnceBroughtIsTidiedAway() throws {
        let home = folder.appendingPathComponent("Home"), system = folder.appendingPathComponent("System/Arcade/Roms"), manager = FileManager.default
        for place in [system, home.appendingPathComponent("VCS"), folder.appendingPathComponent("made")] { try manager.createDirectory(at: place, withIntermediateDirectories: true) }
        for name in ["Same", "Changed", "More"] {
            for (file, text) in [("one", "first"), ("in/two", "second")] {
                let place = folder.appendingPathComponent("\(name)/\(file)")
                try manager.createDirectory(at: place.deletingLastPathComponent(), withIntermediateDirectories: true)
                try Data(text.utf8).write(to: place)
            }
            try pack([name], into: system.appendingPathComponent("\(name).zip"))
            try manager.createDirectory(at: home.appendingPathComponent("Arcade"), withIntermediateDirectories: true)
            try manager.moveItem(at: folder.appendingPathComponent(name), to: home.appendingPathComponent("Arcade/\(name)"))
        }
        try Data("fIrst".utf8).write(to: home.appendingPathComponent("Arcade/Changed/one"))
        try Data("mine".utf8).write(to: home.appendingPathComponent("Arcade/More/in/three"))
        let generator = Process()
        generator.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        generator.arguments = ["python3", Self.project.appendingPathComponent("Tests/vcs-games.py").path, folder.appendingPathComponent("made").path]
        try generator.run(); generator.waitUntilExit()
        try manager.copyItem(at: folder.appendingPathComponent("made/Lane Catch.bin"), to: home.appendingPathComponent("VCS/LaneCatch.bin"))
        try Data("a game of somebody's".utf8).write(to: home.appendingPathComponent("VCS/LaneDodge.bin"))
        for file in ["BootROM.bin", "X51.img"] { try manager.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.importFolder(folder.appendingPathComponent("System"), into: volume.node(at: "System"))
        try volume.commit()
        let computer = try startedComputer(build: folder)
        let arcade = try output(of: "ls /Home/Arcade", computer), games = try output(of: "ls /Home/VCS", computer)
        for name in ["Same.zip", "Changed/", "Changed.zip", "More/", "More.zip"] { XCTAssertTrue(arcade.contains(name), "\(name): \(arcade)") }
        XCTAssertFalse(arcade.contains("Same/"), arcade)
        XCTAssertEqual(try contents("/Home/Arcade/More/in/three", computer), "[mine]")
        XCTAssertEqual(try contents("/Home/Arcade/Changed/one", computer), "[fIrst]")
        XCTAssertFalse(games.contains("LaneCatch.bin"), games)
        XCTAssertTrue(games.contains("LaneDodge.bin"), games)
    }

    /// A pad chooses a game in the list and plays it; a spinner turns the paddle of a cartridge.
    func testGamesArePlayedWithControllers() throws {
        let home = folder.appendingPathComponent("Home")
        try FileManager.default.createDirectory(at: home.appendingPathComponent("VCS"), withIntermediateDirectories: true)
        try makeLamp(in: home)
        // Meter: the color of the whole picture is how many lines the paddle's capacitor took to fill, and black while its button is held.
        let program: [UInt8] = [
            0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA9, 0x02, 0x85, 0x00, 0x85, 0x02, 0x85, 0x02, 0x85, 0x02, 0xA9, 0x00, 0x85, 0x00,       // three lines of VSYNC
            0xA9, 0x82, 0x85, 0x01, 0xA2, 0x25, 0x85, 0x02, 0xCA, 0xD0, 0xFB,                 // it is emptied while nothing is shown
            0xA5, 0x80, 0x2C, 0x80, 0x02, 0x30, 0x02, 0xA9, 0x00, 0x85, 0x09, 0xA9, 0x00, 0x85, 0x01, 0xA0, 0x00, 0xA2, 0xC0,
            0x85, 0x02, 0xA5, 0x08, 0x30, 0x01, 0xC8, 0xCA, 0xD0, 0xF6, 0x84, 0x80, 0xA9, 0x02, 0x85, 0x01, 0xA2, 0x1E, 0x85, 0x02, 0xCA, 0xD0, 0xFB, 0x4C, 0x05, 0xF0
        ]
        try Data(program + [UInt8](repeating: 0xEA, count: 4092 - program.count) + [0x00, 0xF0, 0x00, 0xF0]).write(to: home.appendingPathComponent("VCS/Meter.bin"))
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        let computer = try startedComputer(build: folder), pad = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "Pad"))
        func hold(_ buttons: X51ControllerButton..., leaning: Int32 = 0) throws {
            computer.input.changeController(pad) { $0.buttons = buttons.reduce(0) { $0 | 1 << $1.rawValue }; $0.axes.0 = leaning }
            try computer.run(Mach5Computer.coreFrequency / 2)
        }
        func color(_ title: String) throws -> [UInt8] {
            let shown = try window(title, computer), start = ((shown.y + 32 + (shown.height - 32) / 2) * 1280 + shown.x + shown.width / 2) * 4
            return Array(picture(computer)[start..<start + 4])
        }
        let green: [UInt8] = [255, 0, 255, 0], blue: [UInt8] = [255, 0, 0, 255], red: [UInt8] = [255, 255, 0, 0]
        try click(Self.dockSlots[8], computer)
        try computer.run(Mach5Computer.coreFrequency)
        for key in [0x16, 0x4F, 0x0F] as [UInt32] { try press(key, computer) }       // to Lamp in the list
        try hold(X51ButtonSouth); try hold()
        XCTAssertEqual(try title(inFront: computer), "Lamp", "the pad did not start it")
        XCTAssertEqual(try color("Lamp"), blue)
        try hold(X51ButtonRight)
        XCTAssertEqual(try color("Lamp"), green, "the cross to the right")
        try hold(leaning: 30000)
        XCTAssertEqual(try color("Lamp"), green, "the stick to the right")
        try hold(leaning: 6000)
        XCTAssertEqual(try color("Lamp"), blue, "a stick nearly at rest")
        try hold(X51ButtonDown)
        XCTAssertEqual(try color("Lamp"), red)
        try hold()
        // Not while another window has the focus.
        _ = try output(of: "/Apps/Clock & true", computer)
        try computer.run(Mach5Computer.coreFrequency)
        if try title(inFront: computer) != "Lamp" { try hold(X51ButtonRight); XCTAssertEqual(try color("Lamp"), blue, "it played behind another window"); try hold(); try click(Self.dockSlots[8], computer); try computer.run(Mach5Computer.coreFrequency) }
        XCTAssertEqual(try title(inFront: computer), "Lamp")
        try hold(X51ButtonSelect, X51ButtonStart); try hold()
        XCTAssertEqual(try title(inFront: computer), "Arcade", "Select and Start did not lead back to the list")

        let spinner = try XCTUnwrap(computer.input.addController(X51ControllerPointer, name: "Spinner"))
        _ = try output(of: "touch /Home/.desktop/VCS; chmod 666 /Home/.desktop/VCS; attr /Home/.desktop/VCS Paddles yes", computer)
        _ = try output(of: "/Apps/VCS /Home/VCS/Meter.bin & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try title(inFront: computer), "Meter")
        let middle = try color("Meter")
        XCTAssertNotEqual(middle, [255, 0, 0, 0], "there is no paddle")
        func turn(_ way: Int32) throws { computer.input.changeController(spinner) { $0.turned.0 &+= way }; try computer.run(Mach5Computer.coreFrequency) }
        try turn(120)
        let turned = try color("Meter")
        XCTAssertNotEqual(turned, middle, "the spinner turned nothing")
        try turn(-120)
        XCTAssertEqual(try color("Meter"), middle, "and back again")
        computer.input.changeController(spinner) { $0.buttons = 1 }
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try color("Meter"), [255, 0, 0, 0], "its button")
    }

    func testAGameIsPlayedInItsWindow() throws {
        let home = folder.appendingPathComponent("Home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        try makeLamp(in: home)
        for file in ["BootROM.bin", "X51.img"] { try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(file), to: folder.appendingPathComponent(file)) }
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: folder.appendingPathComponent("X51.img")))
        try volume.importFolder(home, into: volume.node(at: "Home"), owner: SystemVolume.desktopUser)
        try volume.commit()
        var heard: [Int16] = []
        let computer = try startedComputer(build: folder) { $0.chime.onGoOn = { heard += $0 } }
        XCTAssertTrue(try output(of: "/Apps/Arcade -l", computer).contains("lamp         pacman     Lamp\n"))
        try click(Self.dockSlots[8], computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Arcade")
        // It is in some.zip, beside what is in Roms if there is anything: S goes to the next with that letter, Right
        // opens it if it is not open. Left twice closes it, and Return opens it again.
        let list = try self.window("Arcade", computer)
        func rowsInSight() -> [UInt8] { let shown = picture(computer); return (list.y + 40..<list.y + 400).flatMap { shown[($0 * 1280 + list.x + 20) * 4 ..< ($0 * 1280 + list.x + 300) * 4] } }
        try press(0x16, computer)
        try press(0x4F, computer)
        try press(0x0F, computer)
        let opened = rowsInSight()
        try press(0x50, computer)
        try press(0x50, computer)
        XCTAssertNotEqual(rowsInSight(), opened)
        try press(0x28, computer)
        try press(0x0F, computer)
        XCTAssertEqual(rowsInSight(), opened)
        try press(0x28, computer)
        XCTAssertEqual(try title(inFront: computer), "Lamp", "L and Return did not start it")
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Arcade Open", computer).contains("/Home/Arcade/some.zip"))
        let window = try window("Lamp", computer)
        func color() -> [UInt8] {       // alpha, red, green, blue
            let start = ((window.y + 32 + (window.height - 32) / 2) * 1280 + window.x + window.width / 2) * 4
            return Array(picture(computer)[start..<start + 4])
        }
        let green: [UInt8] = [255, 0, 255, 0], blue: [UInt8] = [255, 0, 0, 255]
        XCTAssertEqual(color(), blue)
        computer.input.key(usage: 0x4F, down: true, modifiers: 0)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(color(), green, "right is held")
        computer.input.key(usage: 0x4F, down: false, modifiers: 0)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(color(), blue, "right was let go")
        // A second of its sound is a second long, and the tone is right.
        heard = []
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(Double(heard.count), 22050, accuracy: 1200)
        let rises = zip(heard, heard.dropFirst()).filter { $0 < 0 && $1 >= 0 }.count
        XCTAssertEqual(Double(rises) * 22050 / Double(max(heard.count, 1)), 439, accuracy: 6)
        // Nor is it late while the screen is kept busy: at no moment is more owed than the Mac has in store.
        heard = []
        var owed = 0.0, mostOwed = 0.0
        for step in 0..<400 {
            if step == 20 { computer.console.type("/Apps/Editor & /Apps/Settings & /Apps/Browser & true\n") }
            if step == 200 { computer.console.type("for a in 1 2 3 4 5 6 7 8; do ls -l /System/Programs; done\n") }
            if step > 250 { computer.input.movePointer(x: 200 + step, y: 300 + step / 4) }
            let before = heard.count
            try computer.run(Mach5Computer.coreFrequency / 100)
            owed = max(0, owed + 220.5 - Double(heard.count - before))
            mostOwed = max(mostOwed, owed)
        }
        // The PowerPC's 200 MHz are not enough to open three programs meanwhile: it is some 200 ms late then.
        if computer.processorKind == .arm64 { XCTAssertLessThan(mostOwed, Double(SoundStream.leastCushion)) }
        // Nor by programs that never stop computing. The PowerPC has little left for those beside the game.
        if computer.processorKind == .arm64 {
            _ = try output(of: "for a in 1 2 3 4 5 6 7 8; do sh -c 'while true; do true; done' & echo $! >> /Temporary/busy; done", computer)
            try computer.run(Mach5Computer.coreFrequency / 2)
            heard = []
            owed = 0; mostOwed = 0
            for _ in 0..<200 {
                let before = heard.count
                try computer.run(Mach5Computer.coreFrequency / 100)
                owed = max(0, owed + 220.5 - Double(heard.count - before))
                mostOwed = max(mostOwed, owed)
            }
            XCTAssertEqual(Double(heard.count), 44100, accuracy: 1200)
            XCTAssertLessThan(mostOwed, Double(SoundStream.leastCushion))
            XCTAssertGreaterThan(try output(of: "ps | grep -c 'sh$'; for a in $(cat /Temporary/busy); do kill $a; done", computer).split(separator: "\n").compactMap { Int($0) }.first ?? 0, 7, "nobody was busy")
        }
        _ = try output(of: "true", computer)
        try click(Self.dockSlots[8], computer)
        XCTAssertEqual(try title(inFront: computer), "Lamp")
        try press(0x13, computer)   // P
        heard = []
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(heard.count, 0, "a game that waits is heard")
        try press(0x13, computer)
        XCTAssertGreaterThan(heard.count, 1000)
        // The green button with Option: the window reaches the screen's edges, title and all, and comes back.
        func clickFillWithOption() throws {
            let shown = try self.window("Lamp", computer)
            computer.input.movePointer(x: shown.x + 42, y: shown.y + 16)
            for isDown in [true, false] { computer.input.button(0, down: isDown, modifiers: 4); try computer.run(Mach5Computer.coreFrequency / 50) }
            try computer.run(Mach5Computer.coreFrequency)
        }
        try clickFillWithOption()
        XCTAssertEqual(try windows(computer).filter { $0.title == "Lamp" }.map { [$0.x, $0.y, $0.width, $0.height] }, [[0, 0, 1280, 800]])
        XCTAssertNotEqual(Array(picture(computer)[(16 * 1280 + 700) * 4 ..< (16 * 1280 + 700) * 4 + 4]), [255, 0, 0, 0], "it has no title")
        XCTAssertTrue(try menuTitles(computer).contains("Lamp") || menuTitles(computer).contains("Arcade"))
        try clickFillWithOption()
        XCTAssertEqual(try self.window("Lamp", computer), window)
        // The green button: the game has the whole screen, dock, menus and corners, and still hears keys. Escape: it goes on in its window.
        func corners() -> [[UInt8]] { let shown = picture(computer); return [0, 1279, 799 * 1280, 800 * 1280 - 1].map { Array(shown[$0 * 4 ..< $0 * 4 + 4]) } }
        func middle() -> [UInt8] { Array(picture(computer)[(400 * 1280 + 700) * 4 ..< (400 * 1280 + 700) * 4 + 4]) }
        let black: [UInt8] = [255, 0, 0, 0], whole = [0, 0, 1280, 800]
        func place() throws -> [Int] { let front = try XCTUnwrap(windows(computer).first(where: \.isFocused)); XCTAssertEqual(front.title, "Lamp"); return [front.x, front.y, front.width, front.height] }
        let ordinary = try place()
        try click((window.x + 42, window.y + 16), computer)
        XCTAssertEqual(try place(), whole)
        XCTAssertEqual(corners(), [black, black, black, black])
        XCTAssertEqual(Array(picture(computer)[(745 * 1280 + 640) * 4 ..< (745 * 1280 + 640) * 4 + 4]), blue, "the dock is in front")
        XCTAssertEqual(middle(), blue)
        computer.input.key(usage: 0x4F, down: true, modifiers: 0)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(middle(), green, "right is held")
        computer.input.key(usage: 0x4F, down: false, modifiers: 0)
        // What opens meanwhile does not take the keys away.
        _ = try output(of: "/Apps/Editor & true", computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try place(), whole)
        XCTAssertEqual(corners(), [black, black, black, black])
        try press(0x29, computer)
        XCTAssertTrue(try windows(computer).contains { $0.title == "Lamp" && [$0.x, $0.y, $0.width, $0.height] == ordinary })
        XCTAssertFalse(try windows(computer).contains { $0.width == 1280 })
        XCTAssertNotEqual(corners()[0], black)
        try click(window.handle, computer)
        XCTAssertEqual(color(), blue, "the game does not go on in its window")
        try press(0x29, computer)   // Escape
        XCTAssertEqual(try title(inFront: computer), "Arcade")
        // The option beside the list turns it on and off, and Play follows it.
        let shown = try self.window("Arcade", computer), option = (x: shown.x + shown.width - 40, y: shown.y + 32 + 198 + 13)
        func setting() throws -> String { try output(of: "attr /Home/.desktop/Arcade 'Full Screen'", computer) }
        try click(option, computer)
        XCTAssertTrue(try setting().contains("yes"))
        try click((shown.x + 500, shown.y + 32 + 166), computer)       // Play
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try place(), whole)
        try press(0x29, computer)
        try press(0x29, computer)
        XCTAssertEqual(try title(inFront: computer), "Arcade")
        try click(option, computer)
        XCTAssertTrue(try setting().contains("no"))
        // On the full screen it is on; turned off there, the list is back in its window.
        try press(0x09, command: true, computer)
        XCTAssertTrue(try windows(computer).contains { $0.width == 1280 })
        try click((344 + 440 - 30, 198 + 13), computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertFalse(try windows(computer).contains { $0.width == 1280 })
        XCTAssertTrue(try setting().contains("no"))
        // Told to start so, every game does; Escape twice is the list again.
        try click(item(1, of: try menu("Arcade", computer)), computer)      // Game
        try click(item(4, of: try menu("Game", computer)), computer)        // Start in Full Screen
        XCTAssertTrue(try output(of: "attr /Home/.desktop/Arcade 'Full Screen'", computer).contains("yes"))
        try press(0x14, command: true, computer)
        try click(Self.dockSlots[8], computer)
        try computer.run(Mach5Computer.coreFrequency)
        for _ in 0..<20 where try title(inFront: computer) != "Lamp" {
            try press(0x29, computer); try press(0x29, computer)
            try press(0x0F, computer); try press(0x28, computer)
        }
        XCTAssertEqual(try place(), whole)
        try press(0x29, computer)
        XCTAssertEqual(try place()[2...], ordinary[2...])
        // Command-F is there and back; Command-Q from there leaves nothing behind.
        try press(0x09, command: true, computer)
        XCTAssertEqual(try place(), whole)
        try press(0x09, command: true, computer)
        XCTAssertEqual(try place()[2...], ordinary[2...])
        try press(0x09, command: true, computer)
        try press(0x14, command: true, computer)
        XCTAssertFalse(try windows(computer).contains { ["Lamp", "Arcade"].contains($0.title) })
        XCTAssertNotEqual(corners()[0], black)
    }
}
