import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// The size of the screen, changed in Settings with the mouse.
final class DisplayTests: DesktopTestCase {
    private static let sizes = [[1024, 640], [1280, 800], [1440, 900], [1680, 1050], [1920, 1200]]
    /// Where in Settings those are, then 5120 x 2880, which is 2560 x 1440 HiDPI, and a larger one that was added. Between them are the sizes that are there with and without HiDPI.
    private static let places = [0, 1, 2, 3, 6, 8, 9]

    private func size(_ computer: Mach5Computer) -> [Int] { [computer.display.width, computer.display.height] }

    private func dockSlot(_ place: Int, _ computer: Mach5Computer) -> (x: Int, y: Int) {
        (Self.dockSlots[place].x + (computer.display.width / computer.display.scale - 1280) / 2, Self.dockSlots[place].y + computer.display.height / computer.display.scale - 800)
    }

    private func openSettings(_ computer: Mach5Computer) throws {
        try click(dockSlot(5, computer), computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.windows, of: settings, computer)
        try click((settings.x + 190 + 104 + 49, settings.y + 32 + 154), computer) // the dock by name: its places stay the same
        try showPage(.screen, of: settings, computer)
    }

    private func choose(_ number: Int, _ computer: Mach5Computer) throws { try choose(place: Self.places[number], computer) }
    private func choose(place: Int, _ computer: Mach5Computer) throws {
        let settings = try XCTUnwrap(try windows(computer).last { $0.title == "Settings" && $0.height > 300 })
        try click(gridPlace(place, of: settings), computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    private func question(_ computer: Mach5Computer) throws -> ListedWindow? { try windows(computer).first { $0.title == "Settings" && $0.height < 200 } }

    /// 0: Go Back, 1: Keep.
    private func answer(_ fromRight: Int, _ computer: Mach5Computer) throws {
        let question = try XCTUnwrap(try question(computer), "nothing was asked")
        try click((question.right - 18 - 50 - 110 * fromRight, question.bottom - 29), computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    /// The colours along the edges of the picture: none of them black, which nothing on the desktop is.
    private func assertPictureReachesTheEdges(_ computer: Mach5Computer, line: UInt = #line) {
        let (width, height) = (computer.display.width, computer.display.height), pixels = picture(computer)
        for (x, y) in [(width - 1, 2), (width - 2, height - 1), (2, height - 1), (width - 1, height / 2)] {
            let start = (y * width + x) * 4
            XCTAssertGreaterThan(pixels[start + 1...start + 3].reduce(0) { $0 + Int($1) }, 20, "black at \(x), \(y)", line: line)
        }
    }

    func testEverySizeCanBeUsedAndIsKept() throws {
        let computer = try startedComputer()
        try openSettings(computer)
        for number in [4, 0, 3, 2, 1, 2] {
            try choose(number, computer)
            XCTAssertEqual(size(computer), Self.sizes[number])
            assertPictureReachesTheEdges(computer)
            try answer(1, computer)
            XCTAssertNil(try question(computer))
            for window in try windows(computer) {
                XCTAssertTrue(window.x >= 0 && window.y >= 0 && window.right <= Self.sizes[number][0] && window.bottom <= Self.sizes[number][1], "\(window) at \(Self.sizes[number])")
            }
            // The dock went along.
            try click(dockSlot(6, computer), computer)
            XCTAssertEqual(try title(inFront: computer), "Terminal")
            try click(dockSlot(5, computer), computer)
            XCTAssertEqual(try title(inFront: computer), "Settings")
        }
        // Long past the time to go back it is still there, and after a restart as well.
        try computer.run(Mach5Computer.coreFrequency * 16)
        XCTAssertEqual(size(computer), [1440, 900])
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        XCTAssertEqual(size(computer), [1440, 900], "the window on the Mac would jump")
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(size(computer), [1440, 900])
        assertPictureReachesTheEdges(computer)
        // Windows snap to the edge where it is now. Settings came back too, in front of this one.
        try click(dockSlot(4, computer), computer)
        let monitor = try window("Monitor", computer)
        try move("Monitor", toX: 1440 - monitor.width - 9, y: 200, computer)
        XCTAssertEqual(try window("Monitor", computer).right, 1440)
        XCTAssertFalse(try output(of: "true", computer).contains("panic"))
    }

    func testWithoutAnAnswerTheOldSizeComesBackAndTheWindowsToo() throws {
        let computer = try startedComputer()
        try move("Clock", toX: 1040, y: 500, computer)
        try openSettings(computer)
        let before = try windows(computer)
        try choose(0, computer)
        XCTAssertEqual(size(computer), [1024, 640])
        XCTAssertLessThanOrEqual(try window("Clock", computer).right, 1024)
        try computer.run(Mach5Computer.coreFrequency * 12)
        XCTAssertEqual(size(computer), [1024, 640], "it did not wait")
        try computer.run(Mach5Computer.coreFrequency * 4)
        XCTAssertEqual(size(computer), [1280, 800])
        XCTAssertEqual(try windows(computer), before)
        assertPictureReachesTheEdges(computer)

        // Said outright, and by trying one after another.
        try choose(4, computer)
        try answer(0, computer)
        XCTAssertEqual(size(computer), [1280, 800])
        try choose(3, computer)
        try choose(2, computer)
        XCTAssertEqual(size(computer), [1440, 900])
        try answer(0, computer)
        XCTAssertEqual(size(computer), [1280, 800])
        XCTAssertEqual(try windows(computer), before)
        XCTAssertFalse(try output(of: "attr /Home/.desktop/System", computer).contains("displaySize: 1440"))
    }

    func testTheOldSizeComesBackEvenIfSettingsIsGone() throws {
        let computer = try startedComputer()
        try openSettings(computer)
        try choose(4, computer)
        let line = try output(of: "ps | grep Settings", computer).split(separator: "\n").first { $0.contains("asleep") }
        _ = try output(of: "kill -9 \(try XCTUnwrap(line?.split(separator: " ").first))", computer)
        XCTAssertEqual(size(computer), [1920, 1200])
        try computer.run(Mach5Computer.coreFrequency * 16)
        XCTAssertEqual(size(computer), [1280, 800])
        try click(dockSlot(6, computer), computer)
        XCTAssertEqual(try title(inFront: computer), "Terminal")
    }

    func testIconsComeIntoViewAndGoBackToTheirPlaces() throws {
        let computer = try clearedComputer("echo far > far; chmod 666 far")
        try computer.dragPointer(from: icon(try place(of: "far", computer)), to: icon((1080, 400)))
        try computer.run(Mach5Computer.coreFrequency / 2)
        let put = try place(of: "far", computer)
        XCTAssertEqual([put.x, put.y], [1080, 400])
        try openSettings(computer)
        try choose(0, computer)
        try answer(1, computer)
        let settings = try window("Settings", computer)
        try click((settings.x + 18, settings.y + 16), computer)
        let there = try place(of: "far", computer)
        XCTAssertEqual([there.x, there.y], [1080, 400], "its place was forgotten")
        // It is at the right edge now, and opens from there; the basket is in its corner, and what the dock leaves of it can be used.
        try doubleClick(icon((832, 400)), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["far"])
        let far = try window("far", computer)
        try click((far.x + 18, far.y + 16), computer)
        try doubleClick((1024 - 208 + 96, 640 - 116 + 16), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["Basket"])

        try openSettings(computer)
        try choose(1, computer)
        try answer(1, computer)
        for title in ["Settings", "Basket"] { let window = try window(title, computer); try click((window.x + 18, window.y + 16), computer) }
        try doubleClick(icon((1080, 400)), computer)
        XCTAssertEqual(try windows(computer).map(\.title), ["far"])
    }

    /// Of main memory, and of video memory; with Arm64 programs and pictures have the same, and this is twice that.
    private func freeMemory(_ computer: Mach5Computer) throws -> (main: Int, video: Int) {
        let words = try output(of: "uname -a", computer).split(separator: " ").map(String.init)
        let free = words.indices.filter { words[$0] == "of" }.compactMap { Int(words[$0 - 1]) }
        if computer.processorKind == .arm64, free.count == 1 { return (free[0], free[0]) }
        guard free.count == 2 else { throw EmulationError.configuration("uname says \(words)") }
        return (free[0], free[1])
    }
    private func freeMegabytes(_ computer: Mach5Computer) throws -> Int { try freeMemory(computer).video }

    /// The largest size with two full windows takes nothing from the programs' memory, where that is another.
    func testPicturesHaveTheirMemory() throws {
        let computer = try startedComputer { $0.display.addSize(width: 5760, height: 3240, scale: 2) }
        let isShared = computer.processorKind == .arm64, said = try output(of: "uname -a", computer)
        let main = Mach5Computer.defaultMemorySize(computer.processorKind) >> 20, video = Mach5Computer.defaultVideoMemorySize(computer.processorKind) >> 20
        XCTAssertTrue(said.contains("of \(isShared ? main + video : main) MB of memory free"), said)
        XCTAssertEqual(said.contains("of \(video) MB of video memory free"), !isShared, said)
        try openSettings(computer)
        let before = try freeMemory(computer)
        try choose(6, computer)
        try answer(1, computer)
        for (title, slot) in [("Terminal", 6), ("Monitor", 4)] {
            try click(dockSlot(slot, computer), computer) // in front of the other
            let window = try window(title, computer)
            try move(title, toX: 0, y: 0, button: 1, computer)
            try computer.dragPointer(from: ((window.width - 6) * 2, (window.height - 6) * 2), to: (5750, 3000))
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertGreaterThan(try self.window(title, computer).width, 2800, title)
        }
        let after = try freeMemory(computer)
        if !isShared { XCTAssertLessThan(abs(after.main - before.main), 3) }
        XCTAssertGreaterThan(before.video - after.video, 350)
        assertPictureReachesTheEdges(computer)
    }

    /// Where the pictures' part is too small for any window, they are in the programs', which is behind 4 GB: the same is seen.
    func testPicturesGoOnInTheProgramsMemory() throws {
        guard Self.buildFolder.lastPathComponent == "Arm64" else { throw XCTSkip("a PowerPC's pictures have only their own") }
        var shown: [[UInt8]] = []
        for size in [nil, 256 << 10] as [Int?] {
            let computer = try startedComputer(videoMemorySize: size) { $0.display.addSize(width: 5760, height: 3240, scale: 2) }
            for title in ["Monitor", "Clock"] { let window = try window(title, computer); try click((window.x + 18, window.y + 16), computer) }
            try openSettings(computer)
            try choose(6, computer)
            try answer(1, computer)
            assertPictureReachesTheEdges(computer)
            shown.append(picture(computer))
            if let disk { try FileManager.default.removeItem(at: disk) }
            computer.discardProcessor()
        }
        XCTAssertTrue(shown[0] == shown[1], "another picture")
    }

    /// A copy that takes only what has changed is the same as one of everything.
    func testOnlyWhatHasChangedIsCopied() throws {
        let computer = try startedComputer { $0.display.addSize(width: 5760, height: 3240, scale: 2) }
        try openSettings(computer)
        try choose(6, computer)
        try answer(1, computer)
        computer.display.pointerIsSeparate = true
        let copied = PrismDisplay.CopiedPicture(), byteCount = computer.display.width * computer.display.height * 4
        let kept = UnsafeMutablePointer<UInt8>.allocate(capacity: byteCount), whole = UnsafeMutablePointer<UInt8>.allocate(capacity: byteCount)
        defer { kept.deallocate(); whole.deallocate() }
        for turn in 0..<4 {
            if turn > 0 { try move("Settings", toX: 300 * turn, y: 200, button: 1, computer) }
            try computer.run(Mach5Computer.coreFrequency / 60)
            computer.display.copyPicture(into: kept, since: copied)
            computer.display.copyPicture(into: whole)
            XCTAssertEqual(memcmp(kept, whole, byteCount), 0, "after \(turn) moves")
        }
    }

    /// Pictures take the room they need and no more, and give all of it back.
    func testMemoryFollowsTheSizeOfTheScreen() throws {
        let computer = try startedComputer()
        try openSettings(computer)
        try choose(0, computer)
        try answer(1, computer)
        let atFirst = try freeMegabytes(computer)
        for number in [4, 2, 4, 3, 1, 4] {
            try choose(number, computer)
            try answer(1, computer)
        }
        XCTAssertGreaterThan(try freeMegabytes(computer), 1024 - 60, "at 1920 x 1200")
        try choose(0, computer)
        try answer(1, computer)
        XCTAssertLessThanOrEqual(abs(try freeMegabytes(computer) - atFirst), 1)
        // What the programs have, with their pictures, is most of what is used.
        let lines = try output(of: "ps", computer).split(separator: "\n").filter { $0.contains("KB") }
        let shares = lines.reduce(0) { sum, line in sum + (line.split(separator: " ").compactMap { $0.hasSuffix("KB") ? Int($0.dropLast(2)) : nil }.last ?? 0) }
        XCTAssertGreaterThan(shares, 7 * 1024)
    }

    /// How many of the squares of 2 x 2 pixels that make up a point have more than one color.
    private func detail(_ computer: Mach5Computer, x: Int, y: Int, width: Int, height: Int) -> Int {
        let pixels = picture(computer), row = computer.display.width
        func pixel(_ x: Int, _ y: Int) -> ArraySlice<UInt8> { pixels[(y * row + x) * 4 + 1 ..< (y * row + x) * 4 + 4] }
        var count = 0
        for pointY in y..<y + height { for pointX in x..<x + width {
            let first = Array(pixel(pointX * 2, pointY * 2))
            if [(1, 0), (0, 1), (1, 1)].contains(where: { Array(pixel(pointX * 2 + $0.0, pointY * 2 + $0.1)) != first }) { count += 1 }
        } }
        return count
    }

    /// Dcast's wide picture fills a screen of 5120 x 2880, with every pixel of it; the original ones are blocks of 8 x 6 there.
    func testDcastsWidePictureFillsALargeScreen() throws {
        let computer = try startedComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("the PowerPC has no GPU") }
        computer.display.pointerIsSeparate = true
        try openSettings(computer)
        try choose(5, computer)
        try answer(1, computer)
        XCTAssertEqual(size(computer), [5120, 2880])
        try press(0x14, command: true, computer)
        _ = try output(of: "/Apps/Dcast '/Home/Dcast/Paper Airplane.bin' & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        func chooseVideo(_ row: Int) throws {
            if try !menuTitles(computer).contains("Video") { try click(item(2, of: menu("Dcast", computer)), computer); try computer.run(Mach5Computer.coreFrequency / 2) }
            try click(item(row, of: menu("Video", computer)), computer)
            try computer.run(Mach5Computer.coreFrequency / 2)
        }
        try chooseVideo(4)
        try press(0x09, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        func isBlack(_ x: Int, _ y: Int) -> Bool { let start = (y * 5120 + x) * 4; return picture(computer)[start + 1...start + 3].allSatisfy { $0 == 0 } }
        for (x, y) in [(1, 1), (5118, 1), (1, 2878), (5118, 2878)] { XCTAssertFalse(isBlack(x, y), "at \(x), \(y)") }
        /// How many pixels are not as the first of their block of 8 x 6, around the airplane.
        func broken() -> Int {
            let shown = picture(computer)
            var count = 0
            for y in 1200..<1680 { for x in 1200..<2000 where shown[(y * 5120 + x) * 4 + 1] != shown[(y / 6 * 6 * 5120 + x / 8 * 8) * 4 + 1] { count += 1 } }
            return count
        }
        XCTAssertGreaterThan(broken(), 0, "it is not drawn with every pixel")
        try press(0x09, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        try chooseVideo(1)
        try press(0x09, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertFalse(isBlack(1, 1)); XCTAssertFalse(isBlack(5118, 2878))
        XCTAssertEqual(broken(), 0)
        XCTAssertEqual(computer.facet.failureCount, 0)
    }

    /// The sizes with two pixels to a point: a Mac's screen of 2880 x 1620 points, and 5K.
    func testFineSizesHaveTwiceTheDetailAndTheSamePlaces() throws {
        let computer = try startedComputer {
            XCTAssertTrue($0.display.addSize(width: 5760, height: 3240, scale: 2))
            XCTAssertTrue($0.display.addSize(width: 1280, height: 800))
            XCTAssertFalse($0.display.addSize(width: 9000, height: 5000, scale: 2))
            XCTAssertFalse($0.display.addSize(width: 2048, height: 1280, scale: 2))
        }
        XCTAssertEqual(computer.display.sizes.map { [$0.width, $0.height, $0.scale] }, Self.sizes[..<4].map { $0 + [1] } + [[1920, 1080, 1], [3840, 2160, 2], [1920, 1200, 1], [2560, 1440, 1], [5120, 2880, 2], [5760, 3240, 2], [3840, 2160, 1]])
        try openSettings(computer)
        try choose(0, computer)
        try answer(1, computer)
        let atFirst = try freeMegabytes(computer), sizes = Dictionary(uniqueKeysWithValues: try windows(computer).map { ($0.title, [$0.width, $0.height]) })
        for number in [5, 6, 5, 1, 6, 5] {
            try choose(number, computer)
            let size = computer.display.sizes[Self.places[number]]
            XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [size.width, size.height, size.scale])
            assertPictureReachesTheEdges(computer)
            try answer(1, computer)
            for window in try windows(computer) { XCTAssertEqual([window.width, window.height], sizes[window.title], window.title) }
        }
        // Titles, what the programs draw, the dock and its icons.
        let terminal = try window("Terminal", computer), clock = try window("Clock", computer)
        try click(terminal.handle, computer)
        XCTAssertGreaterThan(detail(computer, x: terminal.x + 40, y: terminal.y + 4, width: terminal.width - 80, height: 24), 100, "the title")
        XCTAssertGreaterThan(detail(computer, x: terminal.x + 8, y: terminal.y + 40, width: 60, height: 40), 30, "the terminal's text")
        XCTAssertGreaterThan(detail(computer, x: clock.x + 10, y: clock.y + 40, width: 200, height: 200), 500, "the clock's dial")
        let slot = dockSlot(3, computer)
        XCTAssertGreaterThan(detail(computer, x: slot.x - 24, y: slot.y - 30, width: 48, height: 48), 200, "an icon in the dock")
        // The pointer is as large as before, with more pixels.
        func pointerPixels(_ x: Int, _ y: Int) -> Int {
            computer.input.movePointer(x: 1000, y: 2000)
            _ = try? computer.run(Mach5Computer.coreFrequency / 20)
            let without = picture(computer)
            computer.input.movePointer(x: x, y: y)
            _ = try? computer.run(Mach5Computer.coreFrequency / 20)
            let with = picture(computer), row = computer.display.width
            return (0..<4096).filter { let at = ((y - 4 + $0 / 64) * row + x - 4 + $0 % 64) * 4; return with[at + 1] != without[at + 1] }.count
        }
        XCTAssertGreaterThan(pointerPixels(700, 2300), 400)

        try move("Terminal", toX: 0, y: 0, computer)
        try computer.dragPointer(from: ((terminal.width - 6) * 2, (terminal.height - 6) * 2), to: (5110, 2700))
        try computer.run(Mach5Computer.coreFrequency)
        let grown = try window("Terminal", computer)
        XCTAssertGreaterThan(grown.width, 2500)
        XCTAssertGreaterThan(grown.height, 1300)
        // Kept over a restart.
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(size(computer), [5120, 2880])
        assertPictureReachesTheEdges(computer)
        let back = try window("Terminal", computer)
        XCTAssertEqual([back.width, back.height], [grown.width, grown.height])
        try openSettings(computer)
        try choose(0, computer)
        try answer(1, computer)
        // The Terminal is still larger than it was then, in its own picture and the server's, and
        // Settings, which came back at two pixels to a point, has its six backdrops that fine.
        let large = try window("Terminal", computer), backdrops = 6 * 258 * 72 * 4 * 3
        let growth = ((large.width * large.height - terminal.width * terminal.height) * 4 * 2 + backdrops) >> 20
        XCTAssertLessThanOrEqual(abs(try freeMegabytes(computer) + growth - atFirst), 2)
        XCTAssertFalse(computer.console.transcriptText.contains("panic"))
    }

    /// 1080p and 1440p are there with one pixel to a point and with two, for the same room, and the choice is kept.
    func testTheUsualSizesHaveHiDPIToo() throws {
        let computer = try startedComputer()
        try openSettings(computer)
        for (place, width, height, scale) in [(4, 1920, 1080, 1), (5, 3840, 2160, 2), (7, 2560, 1440, 1), (8, 5120, 2880, 2), (9, 3840, 2160, 1)] {
            try choose(place: place, computer)
            XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [width, height, scale])
            assertPictureReachesTheEdges(computer)
            try answer(1, computer)
            XCTAssertNil(try question(computer))
            XCTAssertTrue(try output(of: "attr /Home/.desktop/System", computer).contains("displaySize: \(width) \(height) \(scale)"))
            for window in try windows(computer) { XCTAssertTrue(window.right <= width / scale && window.bottom <= height / scale, "\(window) at \(width) x \(height), \(scale)") }
        }
        computer.console.type("sync; shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [3840, 2160, 1])
        XCTAssertFalse(computer.console.transcriptText.contains("panic"))
    }

    /// Someone who had chosen 2880 x 1620 gets the same with every pixel of the screen.
    func testASizeKeptFromBeforeBecomesTheFineOne() throws {
        let computer = try startedComputer { $0.display.addSize(width: 5760, height: 3240, scale: 2) }
        try openSettings(computer)
        try choose(2, computer)
        try answer(1, computer)
        _ = try output(of: "attr /Home/.desktop/System displaySize '2880 1620'; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [5760, 3240, 2])
    }

    /// 2560 x 1440 HiDPI was 2560 x 1440 pixels once, with room for 1280 x 720 points.
    func testAHiDPISizeKeptFromBeforeHasItsRoom() throws {
        let computer = try startedComputer()
        try openSettings(computer)
        try choose(2, computer)
        try answer(1, computer)
        _ = try output(of: "attr /Home/.desktop/System displaySize '2560 1440 2'; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [5120, 2880, 2])
    }

    /// More large windows than there is memory for: a program may end, the desktop does not.
    func testTheDesktopOutlivesAFullMemory() throws {
        let computer = try startedComputer(ramSize: Self.buildFolder.lastPathComponent == "Arm64" ? 1536 << 20 : nil, videoMemorySize: 384 << 20)     // nothing behind that
        try openSettings(computer)
        try choose(5, computer)
        try answer(1, computer)
        for _ in 0..<5 {
            try click(dockSlot(6, computer), computer) // in front, for the key
            try computer.run(Mach5Computer.coreFrequency / 2)
            try press(0x11, command: true, computer)
            try computer.run(Mach5Computer.coreFrequency)
            guard let terminal = try windows(computer).last(where: { $0.title == "Terminal" && $0.isFocused }), terminal.width < 2000 else { continue }
            try computer.dragPointer(from: ((terminal.right - 6) * 2, (terminal.bottom - 6) * 2), to: (5110, 2800))
            try computer.run(Mach5Computer.coreFrequency)
        }
        let said = computer.console.transcriptText
        XCTAssertTrue(said.contains("Out of memory") || said.contains("out of memory") || said.contains("ot enough memory"), String(said.suffix(800)))
        XCTAssertFalse(said.contains("panic"))
        XCTAssertFalse(said.contains("windowserver: drawing"))
        XCTAssertNotNil(try windows(computer).first { $0.title == "Settings" })
        assertPictureReachesTheEdges(computer)
    }

    /// The Mac's window copies the picture only when its state is another.
    func testThePictureChangesOnlyWithItsState() throws {
        let computer = try startedComputer()
        var state = computer.display.pictureState, shown = picture(computer), sameCount = 0
        for frame in 0..<240 {
            if frame == 60 { computer.input.movePointer(x: 300, y: 300) }
            if frame == 120 { computer.console.type("open /Home\n") }
            if frame % 17 == 0 { computer.input.key(usage: 0x04, down: true, modifiers: 0) }
            try computer.run(Mach5Computer.coreFrequency / 60)
            let newState = computer.display.pictureState, newShown = picture(computer)
            if newState == state { sameCount += 1; XCTAssertEqual(newShown, shown, "frame \(frame)") }
            (state, shown) = (newState, newShown)
        }
        XCTAssertGreaterThan(sameCount, 100)
        XCTAssertLessThan(sameCount, 235)
    }

    /// What measure.sh prints is counted where it measures: StrataSphere fills the largest screen with a page, which is scrolled.
    func testWhatDrawingCostsIsCounted() throws {
        let text = "<title>Measured</title><body style='margin:0;background:#204060'><div style='height:900px;background:#ff8000'></div><div style='height:9000px;background:linear-gradient(#0040ff,#40ff00)'></div>"
        let server = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Type: text/html", "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
        let computer = try startedComputer { $0.causeway.cable = Gateway() }, display = computer.display
        _ = try output(of: "network wait", computer)
        try openSettings(computer)
        try choose(5, computer)
        try answer(1, computer)
        XCTAssertEqual([display.width, display.height, display.scale], [5120, 2880, 2])
        try click(dockSlot(6, computer), computer)  // the Terminal in front, for the keys
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        var small: ListedWindow?
        for _ in 0..<60 where small == nil {
            for _ in 0..<100 { try step(computer) }
            small = try windows(computer).first { $0.title == "Measured" }
        }
        let opened = try XCTUnwrap(small, "StrataSphere has no page: \(String(computer.console.transcriptText.suffix(300)))")
        try click((opened.x + 42, opened.y + 16), computer)     // the button that makes it fill the screen
        for _ in 0..<400 { try step(computer) }
        let window = try self.window("Measured", computer)
        XCTAssertEqual([window.x, window.y, window.width], [0, 0, 2560])
        display.pointerIsSeparate = true
        computer.input.movePointer(x: 2560, y: 1700)
        try computer.run(Mach5Computer.coreFrequency / 2)
        let orange = part(picture(computer), x: 2560, y: 1000, width: 1, height: 1)
        XCTAssertEqual(Array(orange[1...]), [0xFF, 0x80, 0], "the page is not there")

        let copied = PrismDisplay.CopiedPicture()
        _ = display.changedPart(since: copied)
        let before = display.measure
        for _ in 0..<60 {
            computer.input.scroll(lines: 2, points: 32)
            try computer.run(Mach5Computer.coreFrequency / 60)
        }
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertNotEqual(part(picture(computer), x: 2560, y: 1000, width: 1, height: 1), orange, "the page was not scrolled")
        let changedPart = display.changedPart(since: copied), after = display.measure
        XCTAssertEqual(after.frames - before.frames, 90)
        XCTAssertGreaterThan(after.lists, before.lists)
        XCTAssertGreaterThan(after.seconds, before.seconds)
        XCTAssertLessThanOrEqual(after.glassWaitSeconds - before.glassWaitSeconds, after.seconds - before.seconds)
        XCTAssertEqual(after.commands[0], 0, "commands that made no sense")
        let changed = (0...8).filter { after.commands[$0] > before.commands[$0] }
        XCTAssertFalse(changed.isEmpty)
        // The window is brought to the glass again and again: more pixels than it has, by far.
        XCTAssertGreaterThan(zip(after.pixels, before.pixels).map(-).reduce(0, +), 2 * 5120 * 2880)
        if let changedPart {    // nil on a Mac without a GPU
            XCTAssertGreaterThan(changedPart.width * changedPart.height, 5120 * 2000)
            XCTAssertEqual(after.glassFrames, before.glassFrames + 1)
            XCTAssertEqual(after.glassPixels - before.glassPixels, changedPart.width * changedPart.height)
            XCTAssertEqual(after.largestGlassPixels, 5120 * 2880, "the first copy is of everything")
        }
        let lines = after.lines(since: before, picturePixels: display.width * display.height)
        XCTAssertEqual(lines.count, changed.count + 2, lines.joined(separator: "\n"))
        XCTAssertTrue(lines[0].hasPrefix("\(after.lists - before.lists) draw lists, "), lines[0])
        XCTAssertTrue(lines.last?.contains("the whole picture is 14.75") == true, lines.last ?? "")
        XCTAssertFalse(computer.console.transcriptText.contains("panic"))
    }

    /// A pointer that is shown separately is not in the picture, and moving it does not change that.
    func testThePointerCanBeSeparate() throws {
        let computer = try startedComputer(), display = computer.display
        func move(_ x: Int, _ y: Int) throws { computer.input.movePointer(x: x, y: y); try computer.run(Mach5Computer.coreFrequency / 10) }
        try move(1000, 600)
        let with = picture(computer)
        display.pointerIsSeparate = true
        let without = picture(computer), pointer = try XCTUnwrap(display.pointer), image = [UInt8](display.pointerImage)
        XCTAssertNotEqual(part(with, x: 990, y: 590, width: 40, height: 40), part(without, x: 990, y: 590, width: 40, height: 40))
        XCTAssertEqual(image.count, pointer.size * pointer.size * 4)
        // The image over the picture is what the display shows with its pointer in it.
        for row in 0..<pointer.size { for column in 0..<pointer.size where image[(row * pointer.size + column) * 4] == 255 {
            let at = ((pointer.top + row) * display.width + pointer.left + column) * 4
            XCTAssertEqual(Array(with[at + 1 ..< at + 4]), Array(image[(row * pointer.size + column) * 4 + 1 ..< (row * pointer.size + column) * 4 + 4]))
        } }
        try move(1010, 605)
        let moved = try XCTUnwrap(display.pointer)
        XCTAssertEqual([moved.left - pointer.left, moved.top - pointer.top], [10, 5])
        XCTAssertEqual(moved.imageVersion, pointer.imageVersion)
        XCTAssertEqual(part(picture(computer), x: 990, y: 590, width: 60, height: 60), part(without, x: 990, y: 590, width: 60, height: 60))
    }
}
