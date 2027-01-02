import XCTest
@testable import Mach5Core

/// X51's desktop used as a person would: by the display, the keyboard and the mouse. The
/// `windows` command, run on the serial console, tells where the windows are.
class DesktopTestCase: XCTestCase {
    struct ListedWindow: Equatable {
        var isFocused: Bool, number: Int, group: Int, x: Int, y: Int, width: Int, height: Int, title: String
        var right: Int { x + width }
        var bottom: Int { y + height }
        /// A place on the title button.
        var handle: (x: Int, y: Int) { (x + width / 2, y + 16) }
    }

    var disk: URL?

    /// What ./build.sh made for the processor the tests are about: MACH5_PROCESSOR=Arm64, or the
    /// PowerPC (Tests/arm64.sh).
    static let buildFolder: URL = {
        let folder = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("X51/Build")
        return ProcessInfo.processInfo.environment["MACH5_PROCESSOR"] == "Arm64" ? folder.appendingPathComponent("Arm64") : folder
    }()

    /// How many processors the tests' Arm64 computers have: one, or with MACH5_PROCESSORS=4 Tests/arm64.sh that many.
    static let processorCount = ProcessInfo.processInfo.environment["MACH5_PROCESSORS"].flatMap { Int($0) } ?? 1

    override func tearDown() { if let disk { try? FileManager.default.removeItem(at: disk) } }

    /// The docks are where `docks` says, unless the volume has settings already: nil leaves them where they are at first, the one for
    /// programs at the right and the one for files at the bottom. Edges are 0 to 3: bottom, left, right, top.
    func startedComputer(ramSize: Int? = nil, videoMemorySize: Int? = nil, build: URL = buildFolder, docks: (programs: Int, files: Int)? = (0, 2), _ prepare: (Mach5Computer) -> Void = { _ in }) throws -> Mach5Computer {
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: build.appendingPathComponent("X51.img"), to: copy)
        disk = copy
        if let docks { try placeDocks(docks, on: copy) }
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: build.appendingPathComponent("BootROM.bin"))), ramSize: ramSize, videoMemorySize: videoMemorySize, processorCount: Self.processorCount)
        try computer.storage.attach(image: copy)
        computer.compilesBlocks = true
        prepare(computer)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        // On a Mac that is busy with other things they can take longer.
        let first: Set = ["Clock", "Monitor", "Terminal"]
        var shown = Set(try windows(computer).map(\.title))
        for _ in 0..<20 where shown != first {
            try computer.run(Mach5Computer.coreFrequency / 4)
            shown = Set(try windows(computer).map(\.title))
        }
        XCTAssertEqual(shown, first)
        return computer
    }

    private func placeDocks(_ docks: (programs: Int, files: Int), on disk: URL) throws {
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: disk)), home = try volume.node(at: "/Home"), user = try volume.information(of: home).owner
        let folder = try (try? volume.lookup(".desktop", in: home)) ?? volume.create(".desktop", in: home, kind: VolumeImage.kindDirectory, permissions: 0o755, owner: user)
        let settings = try (try? volume.lookup("System", in: folder)) ?? volume.create("System", in: folder, kind: VolumeImage.kindFile, permissions: 0o666, owner: user)
        for (name, edge) in [("dockEdge", docks.programs), ("fileDockEdge", docks.files)] where try volume.attribute(name, of: settings) == nil {
            try volume.setAttribute(name, of: settings, to: Array("\(edge)".utf8))
        }
        try volume.commit()
    }

    /// What a command prints on the serial console.
    func output(of command: String, _ computer: Mach5Computer) throws -> String {
        let start = computer.console.transcript.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<500 {
            try computer.run(Mach5Computer.coreFrequency / 100)
            let text = String(decoding: computer.console.transcript[start...], as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
        }
        XCTFail("\(command) did not finish:\n\(computer.console.transcriptText.suffix(2000))")
        return ""
    }

    func windows(_ computer: Mach5Computer, menus: Bool = false) throws -> [ListedWindow] {
        try output(of: menus ? "windows -m" : "windows", computer).split(separator: "\n").compactMap { line in
            let fields = line.dropFirst().split(separator: " ", maxSplits: 4).map(String.init)
            let numbers = fields.prefix(4).flatMap { $0.split(whereSeparator: { ",x".contains($0) }) }.compactMap { Int($0) }
            guard numbers.count == 6, fields.count == 5 else { return nil }
            return ListedWindow(isFocused: line.hasPrefix("*"), number: numbers[0], group: numbers[1], x: numbers[2], y: numbers[3], width: numbers[4], height: numbers[5], title: fields[4].trimmingCharacters(in: .whitespaces))
        }
    }

    func window(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer).first { $0.title == title }, "there is no window \(title)")
    }

    func menu(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer, menus: true).first { $0.title == title }, "there is no menu \(title)")
    }

    func menuTitles(_ computer: Mach5Computer) throws -> Set<String> { Set(try windows(computer, menus: true).map(\.title)) }

    /// The middle of a menu's item, counted from 0.
    func item(_ row: Int, of menu: ListedWindow) -> (x: Int, y: Int) { (menu.x + 40, menu.y + 26 + row * 24 + 12) }

    /// Places are in points, as `windows` lists them.
    func click(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try computer.click(x: place.x * computer.display.scale, y: place.y * computer.display.scale)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    /// Drags a window by its title so that its corner comes to (x, y), or where that snaps to.
    func move(_ title: String, toX x: Int, y: Int, button: UInt32 = 0, _ computer: Mach5Computer) throws {
        let window = try window(title, computer), handle = window.handle
        let scale = computer.display.scale
        try computer.dragPointer(from: (handle.x * scale, handle.y * scale), to: ((handle.x + x - window.x) * scale, (handle.y + y - window.y) * scale), button: button)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    func picture(_ computer: Mach5Computer) -> [UInt8] {
        var pixels = [UInt8](repeating: 0, count: computer.display.width * computer.display.height * 4)
        computer.display.copyPicture(into: &pixels)
        return pixels
    }

    func part(_ picture: [UInt8], x: Int, y: Int, width: Int, height: Int) -> [UInt8] {
        (y..<y + height).flatMap { row in picture[(row * 1280 + x) * 4 ..< (row * 1280 + x + width) * 4] }
    }

    // The dock: Browser, Clock, Editor, Files, which stands at the left of them all, Monitor, Settings and,
    // after StrataSphere, Terminal, then the power switch; and Arcade, beside Files, Dcast, and PS2. Dcast is after Clock, Game Changer after Editor, PS2 after Monitor, VCS after Terminal. The order changes with use.

    static let dockSlots = [309, 381, 525, 165, 669, 813, 957, 1115, 237, 453, 741].map { (x: $0, y: 745) }

    // The tabs of Settings, and places on their pages, from the window's corner.
    enum SettingsPage: Int { case look, windows, sound, screen, network, startup, about }

    func showPage(_ page: SettingsPage, of settings: ListedWindow, _ computer: Mach5Computer) throws {
        let middles = [55, 170, 291, 407, 531, 658, 775]    // on each tab whichever is in front
        try click((settings.x + middles[page.rawValue], settings.y + 32 + 24), computer)
    }

    /// The middle of a control in the grid of three columns that the pages Screen and Startup have.
    func gridPlace(_ index: Int, of settings: ListedWindow) -> (x: Int, y: Int) { (settings.x + 20 + index % 3 * 271 + 20, settings.y + 32 + 112 + index / 3 * 38 + 14) }

    func title(inFront computer: Mach5Computer) throws -> String? { try windows(computer).first(where: \.isFocused)?.title }

    /// Where the dock is at each edge: along it, clear of the main menu's corner and of the dock for files, which is at the right, or at
    /// the bottom if this one is at the right; and as large as there is room for.
    struct DockPlace {
        let edge: Int, size: Int, start: Int, length: Int, width: Int, height: Int
        func scaled(_ length: Int) -> Int { (length * size + 28) / 56 }
        init(edge: Int, files: Int = 2, filesLength: Int = 112, width: Int = 1280, height: Int = 800) {       // 0 to 3: bottom, left, right, top; 13 programs and the power switch
            let whole = edge == 1 || edge == 2 ? height : width, first = 8 + (edge == 1 ? 184 : edge == 3 ? 136 : 0)
            let isAround = (edge == 0 && files == 2) || (edge == 2 && files == 0), last = whole - 8 - (edge == files ? filesLength + 8 : isAround ? 104 : 0)
            var size = 57, length = 0
            repeat {
                size -= 1
                length = 2 * ((12 * size + 28) / 56) + 14 * ((72 * size + 28) / 56) + (14 * size + 28) / 56
            } while length > last - first
            self.edge = edge; self.size = size; self.length = length; self.width = width; self.height = height
            start = max(first, min(edge == 1 || edge == 2 ? first : (whole - length) / 2, last - length))
        }
        func point(_ along: Int, _ depth: Int) -> (x: Int, y: Int) { edge == 0 ? (along, height - 1 - depth) : edge == 1 ? (depth, along) : edge == 2 ? (width - 1 - depth, along) : (along, depth) }
        /// The middle of a program's icon, by its place from the first.
        func icon(_ place: Int) -> (x: Int, y: Int) { point(start + scaled(12) + place * scaled(72) + scaled(72) / 2, scaled(84) - scaled(9) - size / 2) }
        /// On the shelf before the first icon, where there is nothing else.
        var bare: (x: Int, y: Int) { point(start + scaled(6), scaled(42)) }
    }

    /// The basket at the end of the dock for files, which the tests have at the right.
    static let basket = (x: 1280 - 52, y: 800 - 4 - 52)

    /// The windows that places of the dock lead to, found by clicking each; their programs must
    /// be running, as four are from the start. Files answers with the folder Home.
    func dockOrder(_ places: [Int], _ computer: Mach5Computer) throws -> [String] {
        try places.map { place in
            try click(Self.dockSlots[place], computer)
            return try XCTUnwrap(try title(inFront: computer))
        }
    }

    /// A desktop with only its icons, after `command` has made some files.
    func clearedComputer(_ command: String = "true", docks: (programs: Int, files: Int)? = (0, 2)) throws -> Mach5Computer {
        let computer = try startedComputer(docks: docks)
        for title in ["Monitor", "Clock", "Terminal"] {
            let window = try window(title, computer)
            try click((window.x + 18, window.y + 16), computer)
        }
        // The console is not the desktop's user; what it makes has to be opened up.
        _ = try output(of: "cd /Home; \(command)", computer)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        return computer
    }

    func place(of name: String, _ computer: Mach5Computer) throws -> (x: Int, y: Int) {
        let numbers = try output(of: "attr /Home/\(name) position", computer).split(separator: "\n").last.map { $0.split(separator: " ").compactMap { Int($0) } } ?? []
        guard numbers.count == 2 else { throw EmulationError.configuration("\(name) has no place on the desktop") }
        return (numbers[0], numbers[1])
    }

    /// The middle of the picture of an icon whose tile is at `place`.
    func icon(_ place: (x: Int, y: Int)) -> (x: Int, y: Int) { (place.x + 96, place.y + 32) }

    /// The middle of icon number `index` in a folder window.
    func icon(_ index: Int, in window: ListedWindow) -> (x: Int, y: Int) {
        let columns = (window.width - 28) / 192
        return (window.x + 10 + index % columns * 192 + 96, window.y + 32 + 38 + 10 + index / columns * 100 + 32)
    }

    /// How much is free at the left and the right of a button's label, from one edge of the button to the other.
    func roomBesideLabel(from left: Int, to right: Int, middle: Int, _ computer: Mach5Computer) -> (left: Int, right: Int) {
        let shown = picture(computer)
        let written = (left + 3..<right - 3).filter { x in (middle - 8..<middle + 8).contains { shown[($0 * 1280 + x) * 4 + 1] > 140 } }
        guard let first = written.first, let last = written.last else { return (0, 0) }
        return (first - left, right - 1 - last)
    }

    func drag(_ start: (x: Int, y: Int), _ end: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try computer.dragPointer(from: start, to: end)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    func doubleClick(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        for _ in 0..<2 {
            computer.input.movePointer(x: place.x, y: place.y)
            computer.input.button(0, down: true)
            try computer.run(Mach5Computer.coreFrequency / 50)
            computer.input.button(0, down: false)
            try computer.run(Mach5Computer.coreFrequency / 50)
        }
        try computer.run(Mach5Computer.coreFrequency)
    }

    func press(_ usage: UInt32, command: Bool = false, option: Bool = false, _ computer: Mach5Computer) throws {
        let modifiers: UInt32 = (command ? 8 : 0) | (option ? 4 : 0)
        computer.input.key(usage: usage, down: true, modifiers: modifiers)
        computer.input.key(usage: usage, down: false, modifiers: modifiers)
        try computer.run(Mach5Computer.coreFrequency / 2)
    }

    func contents(_ path: String, _ computer: Mach5Computer) throws -> String {
        try output(of: "echo \"[$(cat \(path) 2>&1)]\"", computer).split(separator: "\n").dropFirst().joined(separator: "\n")
    }
}
