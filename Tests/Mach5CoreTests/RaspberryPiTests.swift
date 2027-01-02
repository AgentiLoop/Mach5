#if arch(arm64)
import XCTest
@testable import Mach5Core

/// X51 on a Raspberry Pi. QEMU has no Pi 5, but a Pi 4 with the same kinds of devices at other
/// places, and that one starts here from a card as ./card.sh makes it (X51/Kernel/RaspberryPi).
final class RaspberryPiTests: DesktopTestCase {
    static let drawnTogether = "drawing: 64d828dd, error 0\n", calculatedTogether = "calculating: 5686c7b2, error 0\n", drawnByLists = ["\npicture 150ca894\n", "\nlarge ba97acf5, "]
    private static let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private static let qemu = "/opt/homebrew/bin/qemu-system-aarch64"
    private var folder: URL!
    private var card: URL { folder.appendingPathComponent("Card.img") }

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("Pi-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: folder); super.tearDown() }

    @discardableResult
    private func start(_ path: String, _ arguments: [String], typing: String? = nil, seconds: Double = 60) throws -> String {
        let process = Process(), output = Pipe(), input = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.standardOutput = output; process.standardError = output; process.standardInput = input
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        let limit = Date(timeIntervalSinceNow: seconds)
        var isTyped = false
        while process.isRunning && Date() < limit {
            usleep(20_000)
            if let typing, !isTyped, lock.withLock({ text }).contains("~ # ") { input.fileHandleForWriting.write(Data(typing.utf8)); isTyped = true }
        }
        XCTAssertFalse(process.isRunning, "\(path) did not end:\n\(lock.withLock { text })")
        process.terminate()
        process.waitUntilExit()
        usleep(50_000)
        output.fileHandleForReading.readabilityHandler = nil
        XCTAssertEqual(process.terminationStatus, 0, lock.withLock { text })
        return lock.withLock { text }
    }

    private func use(_ typed: String) throws -> String {
        let kernel = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4/Kernel.img").path
        let text = try start(Self.qemu, ["-M", "raspi4b", "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", kernel, "-drive", "file=\(card.path),if=sd,format=raw"], typing: typed)
        XCTAssertFalse(text.contains("panic"), text)
        return text
    }

    func testX51StartsFromItsCardAndChecksItself() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        try FileManager.default.copyItem(at: Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4/Card.img"), to: card)
        let first = try use("uname -a; sh /System/Tests/system.sh; echo kept > /Home/note; shutdown\n")
        XCTAssertTrue(first.contains("Raspberry Pi 4"), first)
        XCTAssertTrue(first.contains(" passed, 0 failed"), first)
        // More than 2 GB: such a card counts in sectors.
        let file = try FileHandle(forWritingTo: card)
        try file.truncate(atOffset: 4 << 30)
        try file.close()
        XCTAssertTrue(try use("echo [$(cat /Home/note)]; shutdown\n").contains("[kept]"))

        try checkVolume(megabytes: 4096 - 65)
    }

    /// The volume on the card, on the Mac: sound, and as large as it should be.
    private func checkVolume(megabytes: Int) throws {
        let volume = folder.appendingPathComponent("volume.img"), whole = try Data(contentsOf: card, options: .alwaysMapped)
        let begin = CardImage.volumeStart * 512, sectors = (0..<4).reduce(0) { $0 | Int(whole[446 + 16 + 12 + $1]) << (8 * $1) }
        XCTAssertEqual(sectors, megabytes * 2048)
        try whole[begin..<begin + min(sectors * 512, 512 << 20)].write(to: volume)      // X51 fills it from the front
        let file = try FileHandle(forWritingTo: volume)
        try file.truncate(atOffset: UInt64(sectors * 512))
        try file.close()
        let mounted = try VolumeImage(mounting: FileVolumeMedium(url: volume)), result = try mounted.verify()
        XCTAssertEqual(mounted.volumeInformation.blockCount, UInt32(megabytes * 256))
        XCTAssertEqual([result.damagedBlocks, result.wrongLinkCounts, result.badDirectoryEntries], [0, 0, 0])
    }

    /// The Pi 5's image is as small as it can be. X51 gives its volume the whole card, once, and again on a larger one.
    func testTheVolumeGrowsToTheCardsSize() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64"), volume = folder.appendingPathComponent("small.img"), mach5 = Self.project.appendingPathComponent(".build/release/Mach5").path
        try start(mach5, ["create-volume", "--from", build.appendingPathComponent("Root").path, "--image", volume.path, "--fit"])
        try start(mach5, ["create-card", "--boot", build.appendingPathComponent("RaspberryPi4/Boot").path, "--volume", volume.path, "--image", card.path, "--exact"])
        func size(_ url: URL) throws -> Int { try XCTUnwrap(FileManager.default.attributesOfItem(atPath: url.path)[.size] as? Int) }
        let small = try size(volume)
        XCTAssertLessThan(small, 128 << 20)
        XCTAssertEqual(try size(card), CardImage.volumeStart * 512 + small)

        let large = 12 * (try size(build.appendingPathComponent("Root/System/Programs/webpage")))
        XCTAssertGreaterThan(large, 17 << 20, "more than the image has room for")
        for (round, megabytes) in [1024, 8192, 65536].enumerated() {      // the first describes its size in the old way
            let file = try FileHandle(forWritingTo: card)
            try file.truncate(atOffset: UInt64(megabytes) << 20)
            try file.close()
            let grown = try use("cat /Home/note*; echo round \(round) > /Home/note\(round); cat $(for n in $(seq 1 12); do echo /System/Programs/webpage; done) > /Home/large; wc -c /Home/large; df; shutdown\n")
            XCTAssertTrue(grown.contains(" to \(megabytes - 65) MB.\n"), grown)
            XCTAssertTrue(grown.contains(" of \(megabytes - 65) MB used"), grown)
            XCTAssertTrue(grown.contains("\(large)"), grown)
            for earlier in 0..<round { XCTAssertTrue(grown.contains("\nround \(earlier)\n"), grown) }
            let again = try use("df; wc -c /Home/large; shutdown\n")
            XCTAssertFalse(again.contains("The volume grows"), again)
            XCTAssertTrue(again.contains(" of \(megabytes - 65) MB used") && again.contains("\(large)"), again)
            try checkVolume(megabytes: megabytes - 65)
        }
    }

    /// The kernel draws there itself what Prism does on the Mach5: the desktop is the same, pixel by pixel.
    func testItsDesktopLooksLikeTheMach5s() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4"), screen = folder.appendingPathComponent("screen.ppm")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let mach5 = try startedComputer(docks: nil)
        try mach5.run(Mach5Computer.coreFrequency * 2)
        let wanted = picture(mach5)
        // The Terminal with the pointer in it, the menu, and the dock without the corner of the Monitor above it, which goes on drawing,
        // and without the time on the Clock's icon, which QEMU's Pi does not know.
        let places = [(x: 0, y: 0, width: 125, height: 122), (x: 140, y: 40, width: 740, height: 502), (x: 360, y: 742, width: 57, height: 58), (x: 417, y: 700, width: 483, height: 100), (x: 900, y: 733, width: 20, height: 67)]

        let process = Process(), monitor = Pipe()
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "null", "-monitor", "stdio", "-kernel", build.appendingPathComponent("Kernel.img").path, "-drive", "file=\(card.path),if=sd,format=raw"]
        process.standardInput = monitor; process.standardOutput = Pipe(); process.standardError = FileHandle.nullDevice
        try process.run()
        defer { process.terminate(); process.waitUntilExit() }
        var different = places.count
        for _ in 0..<60 where different > 0 {
            sleep(1)
            monitor.fileHandleForWriting.write(Data("screendump \(screen.path)\n".utf8))
            usleep(300_000)
            let head = Data("P6\n1280 800\n255\n".utf8)
            guard let shown = try? Data(contentsOf: screen), shown.starts(with: head), shown.count == head.count + 1280 * 800 * 3 else { continue }
            different = places.filter { place in
                (place.y..<place.y + place.height).contains { y in
                    (place.x..<place.x + place.width).contains { x in
                        (0..<3).contains { shown[head.count + (y * 1280 + x) * 3 + $0] != wanted[(y * 1280 + x) * 4 + 1 + $0] }
                    }
                }
            }.count
        }
        XCTAssertEqual(different, 0, "places that differ")
    }

    /// QEMU's Pi 4 with the keyboard and the pointer ./card.sh gives it: the Mac's, when it has a window.
    func testTheDesktopIsUsedOnThePi4() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4"), control = folder.appendingPathComponent("control").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        for end in [".in", ".out"] { XCTAssertEqual(mkfifo(control + end, 0o600), 0) }
        let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "stdio", "-monitor", "none", "-qmp", "pipe:\(control)", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-device", "usb-kbd", "-device", "usb-tablet"]
        process.standardInput = input; process.standardOutput = output; process.standardError = output
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }

        func waitFor(_ wanted: String, from start: Int) throws -> String {
            let limit = Date(timeIntervalSinceNow: 30)
            while Date() < limit {
                let part = String(lock.withLock { text }.dropFirst(start))
                if part.contains(wanted) { return part }
                usleep(20_000)
            }
            throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
        }
        func ask(_ command: String) throws -> String {
            let start = lock.withLock { text.count }
            input.fileHandleForWriting.write(Data((command + "; echo fin''ished\n").utf8))
            return try waitFor("finished\n", from: start)
        }
        _ = try waitFor("# ", from: 0)
        let events = try XCTUnwrap(FileHandle(forUpdatingAtPath: control + ".in"))
        func send(_ line: String, pause: UInt32 = 100_000) { events.write(Data((line + "\n").utf8)); usleep(pause) }
        func sendInput(_ list: String) { send(#"{"execute":"input-send-event","arguments":{"events":[\#(list)]}}"#) }
        var size = (width: 1280, height: 800)
        func point(_ x: Int, _ y: Int) {
            sendInput(#"{"type":"abs","data":{"axis":"x","value":\#((x * 32767 + size.width / 2) / (size.width - 1))}},{"type":"abs","data":{"axis":"y","value":\#((y * 32767 + size.height / 2) / (size.height - 1))}}"#)
        }
        func press(_ isDown: Bool) { sendInput(#"{"type":"btn","data":{"down":\#(isDown),"button":"left"}}"#) }
        send(#"{"execute":"qmp_capabilities"}"#)
        for _ in 0..<40 {
            if try ask("windows").split(separator: "\n").contains(where: { $0.hasPrefix("*") && $0.hasSuffix(" Terminal") }) { break }
            usleep(250_000)
        }
        sleep(2)
        for keys in "e c h o spc u s b spc shift+dot spc slash shift+h o m e slash o n e ret".split(separator: " ") {
            let list = keys.split(separator: "+").map { #"{"type":"qcode","data":"\#($0)"}"# }.joined(separator: ",")
            send(#"{"execute":"send-key","arguments":{"keys":[\#(list)],"hold-time":30}}"#)
        }
        usleep(500_000)
        let one = try ask("cat /Home/one")
        XCTAssertTrue(one.contains("\nusb\n"), one)
        point(1015, 56); press(true); point(900, 150); point(715, 256); press(false)
        usleep(400_000)
        let windows = try ask("windows")
        XCTAssertTrue(windows.split(separator: "\n").contains { $0.hasSuffix(" Clock") && $0.contains(" 600,240 ") }, windows)

        // Settings has more sizes than the one it began with, and they are used at once.
        var scale = 1
        func click(_ x: Int, _ y: Int) { point(x * scale, y * scale); press(true); press(false); usleep(800_000) }
        func corner(ofSettings isQuestion: Bool) throws -> (x: Int, y: Int, right: Int, bottom: Int) {
            for line in try ask("windows").split(separator: "\n") where line.hasSuffix(" Settings") {
                let numbers = line.split { !$0.isNumber }.compactMap { Int($0) }
                if (numbers[5] < 200) == isQuestion { return (numbers[2], numbers[3], numbers[2] + numbers[4], numbers[3] + numbers[5]) }
            }
            throw EmulationError.configuration("no such window of Settings")
        }
        let screen = folder.appendingPathComponent("screen.ppm")
        click(DockPlace(edge: 2, files: 0).icon(9).x, DockPlace(edge: 2, files: 0).icon(9).y)
        sleep(1)
        var settings = try corner(ofSettings: false)
        click(settings.x + 407, settings.y + 56)
        // From 1920 x 1080 on they are there with one pixel to a point and with two, for the same room. QEMU has no glass larger than 3840 x 2560: a larger picture is shrunk to that.
        for (place, width, height, fineness) in [(10, 1920, 1080, 1), (11, 3840, 2160, 2), (1, 1024, 768, 1), (15, 5120, 2880, 2), (18, 3840, 2160, 1)] {
            settings = try corner(ofSettings: false)
            click(settings.x + 40 + place % 3 * 271, settings.y + 158 + place / 3 * 38)
            size = (width, height)
            scale = fineness
            sleep(1)
            let question = try corner(ofSettings: true)
            click(question.right - 178, question.bottom - 29)       // Keep
            XCTAssertTrue(try ask("attr /Home/.desktop/System").contains("displaySize: \(width) \(height) \(fineness)\n"))
            send(#"{"execute":"screendump","arguments":{"filename":"\#(screen.path)"}}"#, pause: 500_000)
            XCTAssertTrue(try Data(contentsOf: screen).starts(with: Data("P6\n\(min(width, 3840)) \(min(height, 2560))\n".utf8)))
        }
        // It is kept: when the desktop starts again a click still finds the choice of two pixels to a point.
        _ = try ask("kill $(ps | grep windowserver | grep -v grep | while read number rest; do echo $number; done); sleep 4")
        for _ in 0..<40 { if try ask("windows").contains(" Settings\n") { break }; usleep(250_000) }
        sleep(2)
        settings = try corner(ofSettings: false)
        click(settings.x + 407, settings.y + 56)
        click(settings.x + 40 + 11 % 3 * 271, settings.y + 158 + 11 / 3 * 38)
        scale = 2
        sleep(1)
        let question = try corner(ofSettings: true)
        click(question.right - 68, question.bottom - 29)            // Go Back
        XCTAssertTrue(try ask("attr /Home/.desktop/System").contains("displaySize: 3840 2160 1\n"))
        XCTAssertFalse(lock.withLock { text }.contains("panic"))
    }

    /// On a glass that cannot change, as the Pi 5's, a picture of another size is stretched to it: as calculated here
    /// from what a glass of the picture's size shows, also where the pointer has been.
    func testAPictureOfAnotherSizeIsStretched() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        let glass = (width: 1280, height: 800), monitor = folder.appendingPathComponent("monitor").path, shot = folder.appendingPathComponent("shot")
        for board in ["RaspberryPi4", "UsbBench"] { try start(Self.project.appendingPathComponent("card.sh").path, [board]) }

        /// The bytes red, green, blue of what is on the glass.
        func shown(_ board: String, _ width: Int, _ height: Int) throws -> [UInt8] {
            let build = Self.project.appendingPathComponent("X51/Build/Arm64/\(board)"), isBench = board == "UsbBench"
            let machine = (isBench ? ["-M", "xlnx-zcu102", "-m", "1G"] : ["-M", "raspi4b"]) + ["-display", "none", "-kernel", build.appendingPathComponent("Kernel.img").path, "-drive", "file=\(card.path),if=sd,format=raw"]
            try? FileManager.default.removeItem(at: card)
            try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
            try start(Self.qemu, machine + ["-serial", "stdio", "-monitor", "none"], typing: "mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; "
                + "attr /Home/.desktop/System displaySize '\(width) \(height)'; sync; shutdown\n")
            let process = Process(), input = Pipe()
            process.executableURL = URL(fileURLWithPath: Self.qemu)
            process.arguments = machine + ["-serial", "null", "-monitor", "stdio"] + (isBench ? ["-device", "usb-mouse,bus=usb-bus.0"] : [])
            process.standardInput = input; process.standardOutput = FileHandle.nullDevice; process.standardError = FileHandle.nullDevice
            try process.run()
            defer { process.terminate(); process.waitUntilExit() }
            func tell(_ line: String, pause: UInt32) { input.fileHandleForWriting.write(Data((line + "\n").utf8)); usleep(pause) }
            func take() -> [UInt8]? {
                try? FileManager.default.removeItem(at: shot)
                tell(isBench ? "pmemsave 0x30000000 \(glass.width * glass.height * 4) \"\(shot.path)\"" : "screendump \(shot.path)", pause: 400_000)
                guard let bytes = (try? Data(contentsOf: shot)).map({ [UInt8]($0) }) else { return nil }
                if isBench { return bytes.count == glass.width * glass.height * 4 ? (0..<glass.width * glass.height).flatMap { [bytes[$0 * 4 + 2], bytes[$0 * 4 + 1], bytes[$0 * 4]] } : nil }
                let head = Array("P6\n\(width) \(height)\n255\n".utf8)
                return bytes.starts(with: head) ? Array(bytes[head.count...]) : nil
            }
            sleep(8)        // the desktop, with its first programs
            if isBench { for move in ["300 -200", "-700 90", "200 200", "-90 -300", "400 300", "-110 -90"] { tell("mouse_move " + move, pause: 60_000) } }
            // The pointer ends in the corner on the right, below everything.
            if isBench { for _ in 0..<12 { tell("mouse_move 120 120", pause: 60_000) } }
            sleep(1)
            for _ in 0..<20 { if let picture = take() { return picture } }
            throw EmulationError.configuration("\(board) shows no picture of its size")
        }

        for (width, height, frame) in [(1024, 640, (x: 0, y: 0, width: 1280, height: 800)), (1024, 768, (x: 106, y: 0, width: 1067, height: 800))] {
            let picture = try shown("RaspberryPi4", width, height), stretched = try shown("UsbBench", width, height)
            func between(_ place: Int, _ length: Int, _ count: Int) -> (Int, Int) {      // which pixel, and how much of the next in 256ths
                let from = min(max((Double(place) + 0.5) * Double(count) / Double(length) - 0.5, 0), Double(count - 1))
                return (Int(from), Int((from - from.rounded(.down)) * 256))
            }
            var worst = 0, different = 0
            // The Terminal and the desktop left of it, without the line in which its cursor blinks, and above the Pi 4's pointer in the middle; the Clock and the Monitor go on.
            for y in Array(0..<80) + Array(140..<390) { for x in frame.x..<frame.x + 700 {
                let (column, right) = between(x - frame.x, frame.width, width), (row, below) = between(y - frame.y, frame.height, height)
                for color in 0..<3 {
                    func at(_ x: Int, _ y: Int) -> Int { Int(picture[(min(y, height - 1) * width + min(x, width - 1)) * 3 + color]) }
                    let upper = at(column, row) * (256 - right) + at(column + 1, row) * right, lower = at(column, row + 1) * (256 - right) + at(column + 1, row + 1) * right
                    let off = abs((upper * (256 - below) + lower * below) >> 16 - Int(stretched[(y * glass.width + x) * 3 + color]))
                    worst = max(worst, off)
                    if off > 4 { different += 1 }
                }
            } }
            XCTAssertEqual(different, 0, "\(width) x \(height), at most \(worst) off")
            for x in Array(0..<frame.x) + Array(frame.x + frame.width..<glass.width) { XCTAssertEqual(Array(stretched[(300 * glass.width + x) * 3..<(300 * glass.width + x) * 3 + 3]), [0, 0, 0], "beside it at \(x)") }
        }
    }

    /// A keyboard behind a hub and a mouse, on the Pi 5's kind of USB controller, which QEMU has only
    /// in another computer (UsbBench in X51/Kernel/RaspberryPi/Peripherals.h).
    func testTheDesktopIsUsedThroughUSB() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "mon:stdio", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-device", "usb-mouse,bus=usb-bus.0,id=mouse",
                             "-device", "usb-hub,bus=usb-bus.1,port=1", "-device", "usb-kbd,bus=usb-bus.1,port=1.2,id=keyboard"]
        process.standardInput = input; process.standardOutput = output; process.standardError = output
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }

        func send(_ line: String) { input.fileHandleForWriting.write(Data(line.utf8)) }
        func waitFor(_ wanted: String, from start: Int, seconds: Double = 30) throws -> String {
            let limit = Date(timeIntervalSinceNow: seconds)
            while Date() < limit {
                let part = String(lock.withLock { text }.dropFirst(start))
                if part.contains(wanted) { return part }
                usleep(20_000)
            }
            throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
        }
        /// What X51's console, or with control-A C the monitor, answers.
        func ask(_ command: String) throws -> String {
            let start = lock.withLock { text.count }
            send(command + "; echo fin''ished\n")
            return try waitFor("finished\n", from: start)
        }
        func tellQEMU(_ commands: [String], pause: UInt32 = 60_000) {
            send("\u{1}c")
            for command in commands { send(command + "\n"); usleep(pause) }
            send("\u{1}c")
        }
        func press(_ keys: String) { tellQEMU(keys.split(separator: " ").map { "sendkey \($0) 20" }) }
        func moveMouse(_ x: Int, _ y: Int) {
            let steps = max(abs(x), abs(y)) / 100 + 1
            tellQEMU((0..<steps).map { "mouse_move \(x * ($0 + 1) / steps - x * $0 / steps) \(y * ($0 + 1) / steps - y * $0 / steps)" }, pause: 30_000)
        }
        func place(of title: String) throws -> String {
            try XCTUnwrap(try ask("windows").split(separator: "\n").first { $0.hasSuffix(" " + title) }.map { String($0.dropFirst().split(separator: " ")[2]) })
        }

        _ = try waitFor("# ", from: 0)
        for _ in 0..<40 {
            if try ask("windows").split(separator: "\n").contains(where: { $0.hasPrefix("*") && $0.hasSuffix(" Terminal") }) { break }
            usleep(250_000)
        }
        sleep(2)
        press("e c h o spc u s b spc shift-dot spc slash shift-h o m e slash o n e ret")
        let one = try ask("cat /Home/one")
        XCTAssertTrue(one.contains("\nusb\n"), one)
        // Held down a key goes on by itself; caps lock makes letters large.
        press("e c h o spc caps_lock")
        tellQEMU(["sendkey x 1200"], pause: 2_700_000)    // it waits as long again after it
        press("caps_lock spc shift-dot spc slash shift-h o m e slash t w o ret")
        let two = try ask("cat /Home/two")
        XCTAssertTrue(two.contains("\nXXXXX"), two)

        // The pointer begins in the middle, and takes the Clock by its title.
        XCTAssertEqual(try place(of: "Clock"), "900,40")
        moveMouse(1015 - 640, 56 - 400)
        tellQEMU(["mouse_button 1"], pause: 200_000)
        moveMouse(-300, 200)
        tellQEMU(["mouse_button 0"], pause: 400_000)
        XCTAssertEqual(try place(of: "Clock"), "600,240")

        // Pulled out and plugged in elsewhere.
        tellQEMU(["device_del mouse", "device_del keyboard"], pause: 1_000_000)
        tellQEMU(["device_add usb-mouse,bus=usb-bus.1,port=1.3"], pause: 1_500_000)
        moveMouse(-300, 0)
        tellQEMU(["mouse_button 1"], pause: 200_000)
        tellQEMU(["mouse_button 0"], pause: 400_000)
        XCTAssertTrue(try ask("windows").split(separator: "\n").contains { $0.hasPrefix("*") && $0.hasSuffix(" Terminal") }, "the click did not reach the Terminal")
        tellQEMU(["device_add usb-kbd,bus=usb-bus.0"], pause: 1_500_000)
        press("e c h o spc a g a i n spc shift-dot spc slash shift-h o m e slash t h r e e ret")
        let three = try ask("cat /Home/three")
        XCTAssertTrue(three.contains("\nagain\n"), three)
        XCTAssertFalse(lock.withLock { text }.contains("panic"))
    }

    /// The Pi 5's kind of Ethernet, which that computer has too: an address, a large file, and a cable
    /// that is pulled out and plugged in again.
    func testTheNetworkIsReachedByCable() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        let numbers = Data((1...400_000).map { "\($0)\n" }.joined().utf8)
        let server = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Length: \(numbers.count)")); send(numbers) }
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "mon:stdio", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-nic", "user"]
        process.standardInput = input; process.standardOutput = output; process.standardError = output
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }
        func waitFor(_ wanted: String, from start: Int) throws -> String {
            let limit = Date(timeIntervalSinceNow: 60)
            while Date() < limit {
                let part = String(lock.withLock { text }.dropFirst(start))
                if part.contains(wanted) { return part }
                usleep(20_000)
            }
            throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
        }
        func ask(_ command: String) throws -> String {
            let start = lock.withLock { text.count }
            input.fileHandleForWriting.write(Data((command + "; echo fin''ished\n").utf8))
            return try waitFor("finished\n", from: start)
        }
        func plug(_ state: String, _ told: String) throws {
            let start = lock.withLock { text.count }
            input.fileHandleForWriting.write(Data("\u{1}cset_link cadence_gem.0 \(state)\n".utf8))
            _ = try waitFor(told, from: start)
            input.fileHandleForWriting.write(Data("\u{1}c".utf8))
            usleep(200_000)
        }
        _ = try waitFor("# ", from: 0)
        XCTAssertTrue(try ask("network wait").contains("Address      10.0.2.15\n"))
        XCTAssertTrue(try ask("ping -c 2 10.0.2.2").contains("2 of 2 answered"))
        let same = try ask("seq 1 400000 > /Home/wanted; fetch -o /Home/big http://10.0.2.2:\(server.port)/ && cmp /Home/wanted /Home/big && echo the same")
        XCTAssertTrue(same.contains("\nthe same\n"), same)
        try plug("off", "the cable is unplugged")
        XCTAssertTrue(try ask("network").contains("No cable is plugged in."))
        try plug("on", "1000 megabits a second")
        let again = try ask("sleep 1; network; ping -c 2 10.0.2.2")
        XCTAssertTrue(again.contains("2 of 2 answered") && !again.contains("No cable"), again)
        XCTAssertFalse(lock.withLock { text }.contains("panic"))
    }

    /// The Wi-Fi's driver, with a chip that is only made up (RadioBench.c): what is in the air, a wrong
    /// password and the right one, a file, and the same network again after a restart.
    func testANetworkIsJoinedWithoutACable() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        let numbers = Data((1...200_000).map { "\($0)\n" }.joined().utf8)
        let server = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Length: \(numbers.count)")); send(numbers) }
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", build.appendingPathComponent("Kernel.img").path,
                         "-drive", "file=\(card.path),if=sd,format=raw", "-nic", "user", "-no-reboot"]
        // What is typed ahead waits, so the passwords come from a file, where nobody has to ask for them.
        let first = try start(Self.qemu, arguments, typing: "wifi scan; echo wrong horse > /Home/w; wifi join Bench < /Home/w; echo correct horse > /Home/w; wifi join Bench < /Home/w; "
            + "sleep 1; network wait; seq 1 200000 > /Home/a; fetch -o /Home/b http://10.0.2.2:\(server.port)/ && cmp /Home/a /Home/b && echo the same; ls -l /Home/.desktop/Wireless; shutdown\n")
        XCTAssertTrue(first.contains("\n -48 dBm  channel   1  password  Bench\n -70 dBm  channel   6  open      Open\n"), first)
        XCTAssertTrue(first.contains("wifi: the password is not right"), first)
        XCTAssertTrue(first.contains("\nIn the network Bench.\n") && first.contains("\nWi-Fi        "), first)
        XCTAssertTrue(first.contains("\nthe same\n") && first.contains("\n-rw------- "), first)
        XCTAssertTrue(first.contains("\nWi-Fi        02:58:35:31:00:02\n"), "the chip has another address:\n" + first)
        // The volume does not hold the password anywhere, but for the file it was typed into here.
        let whole = try Data(contentsOf: card, options: .alwaysMapped)
        XCTAssertNil(whole.range(of: Data("Bench\ncorrect horse".utf8)))
        XCTAssertNil(whole.range(of: Data("Bench".utf8) + Data(count: 31) + Data("correct horse".utf8)))
        let second = try start(Self.qemu, arguments, typing: "sleep 2; wifi; ping -c 1 10.0.2.2; sleep 30; cat /dev/messages; echo it was quiet; wifi leave; sleep 1; wifi; wifi join Mute < /dev/null; sleep 45; wifi; ping -c 1 10.0.2.2; shutdown\n", seconds: 150)
        XCTAssertTrue(second.contains("\nIn the network Bench.\n5 GHz, channel 40, 80 MHz wide, 433 Mbit/s, -48 dBm\n") && second.contains("1 of 1 answered") && second.contains("\nIn no network.\n"), second)
        // One that only has nothing to say is left alone.
        let quiet = second.components(separatedBy: "\nit was quiet\n")
        XCTAssertTrue(quiet.count == 2 && !quiet[0].contains("started again") && !quiet[0].contains("Wi-Fi: lost"), second)
        // The chip falls silent there without a word, and is started again.
        let after = second.components(separatedBy: "Wi-Fi: the chip is started again: it does not answer").dropFirst().joined()
        XCTAssertTrue(after.contains("Wi-Fi: joined Mute") && after.contains("\nIn the network Mute.\n") && after.contains("1 of 1 answered"), second)
        XCTAssertFalse((first + second).contains("panic"), first + second)
    }

    /// The same by the mouse and the keyboard, on the Wi-Fi tab Settings has there.
    func testANetworkIsJoinedInSettings() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench"), control = folder.appendingPathComponent("control").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        for end in [".in", ".out"] { XCTAssertEqual(mkfifo(control + end, 0o600), 0) }
        let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "stdio", "-monitor", "none", "-qmp", "pipe:\(control)", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-nic", "user", "-device", "usb-tablet,bus=usb-bus.0", "-device", "usb-kbd,bus=usb-bus.1"]
        process.standardInput = input; process.standardOutput = output; process.standardError = output
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }
        func waitFor(_ wanted: String, from start: Int) throws -> String {
            let limit = Date(timeIntervalSinceNow: 30)
            while Date() < limit {
                let part = String(lock.withLock { text }.dropFirst(start))
                if part.contains(wanted) { return part }
                usleep(20_000)
            }
            throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
        }
        func ask(_ command: String) throws -> String {
            let start = lock.withLock { text.count }
            input.fileHandleForWriting.write(Data((command + "; echo fin''ished\n").utf8))
            return try waitFor("finished\n", from: start)
        }
        /// Asks until the answer has this in it, or for 15 seconds.
        func answer(to command: String, has wanted: String) throws -> Bool {
            for _ in 0..<60 {
                if try ask(command).contains(wanted) { return true }
                usleep(250_000)
            }
            return false
        }
        _ = try waitFor("# ", from: 0)
        let events = try XCTUnwrap(FileHandle(forUpdatingAtPath: control + ".in"))
        func send(_ line: String) { events.write(Data((line + "\n").utf8)); usleep(100_000) }
        func sendInput(_ list: String) { send(#"{"execute":"input-send-event","arguments":{"events":[\#(list)]}}"#) }
        func click(_ x: Int, _ y: Int) {
            sendInput(#"{"type":"abs","data":{"axis":"x","value":\#((x * 32767 + 640) / 1279)}},{"type":"abs","data":{"axis":"y","value":\#((y * 32767 + 400) / 799)}}"#)
            for isDown in [true, false] { sendInput(#"{"type":"btn","data":{"down":\#(isDown),"button":"left"}}"#) }
            usleep(300_000)
        }
        func press(_ keys: String) {
            for key in keys.split(separator: " ") { send(#"{"execute":"send-key","arguments":{"keys":[{"type":"qcode","data":"\#(key)"}],"hold-time":30}}"#) }
        }
        send(#"{"execute":"qmp_capabilities"}"#)
        XCTAssertTrue(try answer(to: "windows", has: " Terminal\n"))
        sleep(3)
        click(DockPlace(edge: 2, files: 0).icon(9).x, DockPlace(edge: 2, files: 0).icon(9).y)
        XCTAssertTrue(try answer(to: "windows", has: " 840x446   Settings\n"))
        // The tab, on which X51 looks around by itself, and the strongest network.
        click(180 + 522, 90 + 56)
        XCTAssertTrue(try answer(to: "wifi", has: "In no network."))
        sleep(2)
        click(180 + 200, 90 + 159)
        press("w r o n g spc h o r s e ret")
        sleep(2)
        XCTAssertTrue(try ask("wifi").contains("In no network."))
        press(Array(repeating: "backspace", count: 11).joined(separator: " ") + " c o r r e c t spc h o r s e")
        click(180 + 770, 90 + 414)
        XCTAssertTrue(try answer(to: "wifi", has: "In the network Bench."))
        XCTAssertTrue(try ask("network wait; ping -c 1 10.0.2.2").contains("1 of 1 answered"))
        XCTAssertTrue(try answer(to: "ls /Home/.desktop", has: "Wireless"))      // kept, a moment after it was joined
        // Another one that does not work out: the first is there again. Then the open one.
        XCTAssertTrue(try ask("echo wrong > /Home/w; wifi join Nowhere < /Home/w; echo").contains("wifi: "))
        XCTAssertTrue(try answer(to: "wifi", has: "In the network Bench."))
        press("down ret")
        XCTAssertTrue(try answer(to: "wifi", has: "In the network Open."))
        click(180 + 659, 90 + 104)
        XCTAssertTrue(try answer(to: "wifi", has: "In no network."))
        XCTAssertFalse(try ask("ls /Home/.desktop").contains("Wireless"))
        XCTAssertFalse(lock.withLock { text }.contains("panic"))
    }

    /// A time server that always says the same time.
    private final class TimeServer {
        let port: UInt16
        private let socket = Darwin.socket(AF_INET, SOCK_DGRAM, 0)
        init(seconds: UInt32) throws {
            var address = sockaddr_in(), length = socklen_t(MemoryLayout<sockaddr_in>.size)
            address.sin_family = sa_family_t(AF_INET)
            address.sin_addr.s_addr = UInt32(0x7F000001).bigEndian
            let socket = socket
            let status = withUnsafeMutablePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(socket, $0, length) == 0 ? getsockname(socket, $0, &length) : -1 } }
            guard status == 0 else { throw EmulationError.configuration("no port for a time server") }
            port = UInt16(bigEndian: address.sin_port)
            Thread.detachNewThread {
                var question = [UInt8](repeating: 0, count: 100), sender = sockaddr_storage(), senderLength = socklen_t(MemoryLayout<sockaddr_storage>.size)
                while true {
                    senderLength = socklen_t(MemoryLayout<sockaddr_storage>.size)
                    let count = withUnsafeMutablePointer(to: &sender) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(socket, &question, 100, 0, $0, &senderLength) } }
                    if count < 0 { return }
                    if count != 48 { continue }
                    let time = withUnsafeBytes(of: (seconds &+ 2_208_988_800).bigEndian, Array.init) + [0, 0, 0, 0]
                    let answer = [0x24, 2, 0, 0xEC] + [UInt8](repeating: 0, count: 20) + question[40..<48] + time + time
                    _ = withUnsafePointer(to: &sender) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(socket, answer, 48, 0, $0, senderLength) } }
                }
            }
        }
        deinit { close(socket) }
    }

    /// The clock is set by a time server, shows the zone that is chosen, by command and in Settings, and goes along when summer begins.
    func testATimeServerSetsTheClock() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        let winter = try TimeServer(seconds: 1_800_000_000), spring = try TimeServer(seconds: 1_805_007_590)      // January 15, 08:00:00, and March 14, 06:59:50, ten seconds before New York's summer
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench"), control = folder.appendingPathComponent("control").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        for end in [".in", ".out"] { XCTAssertEqual(mkfifo(control + end, 0o600), 0) }
        let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "mon:stdio", "-qmp", "pipe:\(control)", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-nic", "user", "-device", "usb-tablet,bus=usb-bus.0", "-device", "usb-kbd,bus=usb-bus.1"]
        process.standardInput = input; process.standardOutput = output; process.standardError = output
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }
        func waitFor(_ wanted: String, from start: Int) throws -> String {
            let limit = Date(timeIntervalSinceNow: 60)
            while Date() < limit {
                let part = String(lock.withLock { text }.dropFirst(start))
                if part.contains(wanted) { return part }
                usleep(20_000)
            }
            throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
        }
        func ask(_ command: String) throws -> String {
            let start = lock.withLock { text.count }
            input.fileHandleForWriting.write(Data((command + "; echo fin''ished\n").utf8))
            return try waitFor("finished\n", from: start)
        }
        _ = try waitFor("# ", from: 0)
        // By itself it asks servers in the Internet, if this Mac is in it; not again before an hour is over.
        _ = try ask("network wait; sleep 12")

        let first = try ask("timekeeper zone Europe/Berlin; timekeeper sync 10.0.2.2:\(winter.port); date")
        XCTAssertTrue(first.contains("Zone    Europe/Berlin, UTC+01:00\nServer  10.0.2.2:\(winter.port), asked at 2027-01-15 09:00:00\nFriday, January 15, 2027 09:00:0"), first)
        let half = try ask("timekeeper zone Asia/Kolkata; date; timekeeper zone Asia/Atlantis; cat /Home/.desktop/TimeZone")
        XCTAssertTrue(half.contains("Friday, January 15, 2027 13:30:0") && half.contains("there is no zone Asia/Atlantis") && half.contains("\nAsia/Kolkata\n"), half)
        let before = try ask("timekeeper zone America/New_York; timekeeper sync 10.0.2.2:\(spring.port); date")
        XCTAssertTrue(before.contains("Sunday, March 14, 2027 01:59:5"), before)
        let after = try ask("sleep 45; date; timekeeper")
        XCTAssertTrue(after.contains("Sunday, March 14, 2027 03:00:") && after.contains("UTC-04:00\nServer  10.0.2.2:\(spring.port), asked at 2027-03-14 01:59:50"), after)

        // In Settings: the tab, what is looked for, and the first that is found.
        let events = try XCTUnwrap(FileHandle(forUpdatingAtPath: control + ".in"))
        func send(_ line: String) { events.write(Data((line + "\n").utf8)); usleep(100_000) }
        func sendInput(_ list: String) { send(#"{"execute":"input-send-event","arguments":{"events":[\#(list)]}}"#) }
        func click(_ x: Int, _ y: Int) {
            sendInput(#"{"type":"abs","data":{"axis":"x","value":\#((x * 32767 + 640) / 1279)}},{"type":"abs","data":{"axis":"y","value":\#((y * 32767 + 400) / 799)}}"#)
            for isDown in [true, false] { sendInput(#"{"type":"btn","data":{"down":\#(isDown),"button":"left"}}"#) }
            usleep(500_000)
        }
        func press(_ keys: String) { for key in keys.split(separator: " ") { send(#"{"execute":"send-key","arguments":{"keys":[{"type":"qcode","data":"\#(key)"}],"hold-time":30}}"#) } }
        func look(_ name: String) {
            guard let folder = ProcessInfo.processInfo.environment["MACH5_PICTURES"] else { return }
            input.fileHandleForWriting.write(Data("\u{1}cpmemsave 0x30000000 4096000 \"\(folder)/\(name).bgrx\"\n".utf8)); usleep(500_000)
            input.fileHandleForWriting.write(Data("\u{1}c".utf8)); usleep(200_000)
        }
        send(#"{"execute":"qmp_capabilities"}"#)
        click(DockPlace(edge: 2, files: 0).icon(9).x, DockPlace(edge: 2, files: 0).icon(9).y)
        sleep(2)
        click(180 + 599, 90 + 56)
        look("time")
        press("n e w spc y")
        look("search")
        press("ret")
        for _ in 0..<5 { press("backspace") }
        press("t o k")
        click(180 + 200, 90 + 159)
        sleep(1)
        look("tokyo")
        let chosen = try ask("cat /Home/.desktop/TimeZone; ls -l /Home/.desktop/TimeZone; timekeeper; date")
        XCTAssertTrue(chosen.contains("\nAsia/Tokyo\n") && chosen.contains("UTC+09:00") && chosen.contains("  100  100 ") && chosen.contains("Sunday, March 14, 2027 16:0"), chosen)
        XCTAssertFalse(lock.withLock { text }.contains("panic"))
    }

    /// From another computer: ./remote.sh with the key on the card runs commands, one with another key does not.
    func testItIsUsedFromAnotherComputer() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["UsbBench"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/UsbBench"), log = folder.appendingPathComponent("console.txt")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let port = 20_000 + Int(getpid()) % 20_000
        let process = Process()
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "xlnx-zcu102", "-m", "1G", "-display", "none", "-serial", "file:\(log.path)", "-monitor", "none", "-kernel", build.appendingPathComponent("Kernel.img").path,
                             "-drive", "file=\(card.path),if=sd,format=raw", "-nic", "user,hostfwd=tcp:127.0.0.1:\(port)-:5151"]
        process.standardOutput = FileHandle.nullDevice; process.standardError = FileHandle.nullDevice
        try process.run()
        defer { process.terminate(); process.waitUntilExit() }
        for _ in 0..<200 {
            if let said = try? Data(contentsOf: log), String(decoding: said, as: UTF8.self).contains("this computer is 10.0.2.15") { break }
            usleep(100_000)
        }
        func remote(_ command: String, input: Data? = nil, seconds: Int = 30) throws -> (output: String, status: Int32) {
            let client = Process(), output = Pipe(), given = folder.appendingPathComponent("input")
            client.executableURL = Self.project.appendingPathComponent("remote.sh")
            client.arguments = ["-a", "127.0.0.1", "-p", "\(port)", "-t", "\(seconds)"] + (input == nil ? [] : ["-i"]) + [command]
            if let input { try input.write(to: given); client.standardInput = try FileHandle(forReadingFrom: given) }
            client.standardOutput = output; client.standardError = output
            try client.run()
            let said = output.fileHandleForReading.readDataToEndOfFile()
            client.waitUntilExit()
            return (String(decoding: said, as: UTF8.self), client.terminationStatus)
        }
        let first = try remote("uname -a; echo trouble >&2; exit 7")
        XCTAssertTrue(first.output.contains("USB test bench") && first.output.hasSuffix("trouble\n") && first.status == 7, "\(first)")
        let numbers = (1...200_000).map { "\($0)\n" }.joined()
        XCTAssertEqual(try remote("cat > /Home/numbers", input: Data(numbers.utf8)).status, 0)
        XCTAssertTrue(try remote("cat /Home/numbers").output == numbers, "the file is not the same")
        XCTAssertTrue(try remote("cat /dev/messages").output.hasPrefix("X51 1.0\n"))
        // What takes too long is ended there too, and several can be asked for at once.
        XCTAssertEqual(try remote("sleep 60", seconds: 1).status, 124)
        let answers = NSCountedSet(), lock = NSLock()
        DispatchQueue.concurrentPerform(iterations: 5) { number in let said = try? remote("sleep 1; echo \(number)").output; lock.withLock { answers.add(said ?? "nothing") } }
        XCTAssertEqual(Set(answers.compactMap { $0 as? String }), Set((0..<5).map { "\($0)\n" }))
        XCTAssertFalse(try remote("ps").output.contains("  sleep\n"))

        let other = folder.appendingPathComponent("key"), client = Process(), output = Pipe()
        try Data((0..<32).map { _ in UInt8.random(in: 0...255) }).write(to: other)
        client.executableURL = Self.project.appendingPathComponent("X51/Build/remote")
        client.arguments = [other.path, "127.0.0.1", "\(port)", "10", "0", "echo done > /Home/done"]
        client.standardOutput = output; client.standardError = output
        try client.run()
        client.waitUntilExit()
        XCTAssertEqual(client.terminationStatus, 125)
        XCTAssertFalse(try remote("ls /Home").output.contains("done"))
    }

    /// As on the Pi 5: a moment to read, and then the desktop; or with Cmd-S a shell alone, which the keyboard types at.
    func testTheDesktopStartsByItselfOrCommandSGivesAShell() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4Radio"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4Radio")
        for presses in [false, true] {
            try? FileManager.default.removeItem(at: card)
            try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
            let process = Process(), input = Pipe(), output = Pipe(), lock = NSLock()
            var text = ""
            process.executableURL = URL(fileURLWithPath: Self.qemu)
            process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "mon:stdio", "-kernel", build.appendingPathComponent("Kernel.img").path,
                                 "-drive", "file=\(card.path),if=sd,format=raw", "-device", "usb-kbd"]
            process.standardInput = input; process.standardOutput = output; process.standardError = output
            output.fileHandleForReading.readabilityHandler = { file in
                let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
                lock.withLock { text += part }
            }
            try process.run()
            defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }
            func waitFor(_ wanted: String) throws {
                let limit = Date(timeIntervalSinceNow: 30)
                while Date() < limit { if lock.withLock({ text }).contains(wanted) { return }; usleep(20_000) }
                throw EmulationError.configuration("never saw \(wanted):\n\(lock.withLock { text }.suffix(3000))")
            }
            // Any faster, and QEMU may give a key before the one ahead of it.
            func press(_ keys: String) {
                input.fileHandleForWriting.write(Data("\u{1}c".utf8))
                for key in keys.split(separator: " ") { input.fileHandleForWriting.write(Data("sendkey \(key) 20\n".utf8)); usleep(160_000) }
                input.fileHandleForWriting.write(Data("\u{1}c".utf8))
            }
            try waitFor("Starting the desktop. Hold Cmd-S for single-user mode ....")      // the first dots may be there before the keyboard was found
            if !presses { try waitFor("single-user mode ..........\n") }
            if presses { press("meta_l-s"); try waitFor("Single-user mode.") }
            try waitFor("~ # ")
            if presses { press("e c h o spc k e y s spc shift-dot spc slash shift-h o m e slash k ret") }
            sleep(3)
            input.fileHandleForWriting.write(Data("ps; cat /Home/k; echo fin''ished\n".utf8))
            try waitFor("\nfinished")
            XCTAssertEqual(lock.withLock { text }.contains(" windowserver"), !presses)
            XCTAssertEqual(lock.withLock { text }.contains("\nkeys\n"), presses)
            // Single-user mode has no drivers and no services until its shell ends.
            func hasServices(_ word: String) throws -> [Bool] {
                let start = lock.withLock { text.count }
                input.fileHandleForWriting.write(Data("driver list; ps; echo \(word.prefix(2))''\(word.dropFirst(2))\n".utf8))
                try waitFor("\n" + word)
                let said = String(lock.withLock { text }.dropFirst(start))
                return [" DEVICES ", " timekeeper", " windowserver"].map { said.contains($0) }
            }
            XCTAssertEqual(try hasServices("looked"), [!presses, !presses, !presses])
            guard presses else { continue }
            input.fileHandleForWriting.write(Data("exit\n".utf8))
            sleep(6)
            XCTAssertEqual(try hasServices("again"), [true, true, true])
        }
    }

    /// The Pi's own drivers, which are loaded when X51 starts, and one that X51 compiles there: with an
    /// interrupt, a task, and programs that wait for it.
    func testLoadedDriversWork() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64"), root = folder.appendingPathComponent("Root"), volume = folder.appendingPathComponent("volume.img")
        let mach5 = Self.project.appendingPathComponent(".build/release/Mach5").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Root"), to: root)
        for name in ["pulse.c", "holder.c", "shares.c"] { try FileManager.default.copyItem(at: Self.project.appendingPathComponent("Tests/Compiler/\(name)"), to: root.appendingPathComponent("Home/\(name)")) }
        try start(mach5, ["create-volume", "--from", root.path, "--image", volume.path])
        try start(mach5, ["create-card", "--boot", build.appendingPathComponent("RaspberryPi4/Boot").path, "--volume", volume.path, "--image", card.path])
        let output = try use("sleep 1; cat /dev/temperature; echo on > /dev/light; cat /dev/light; echo blink > /dev/light; cat /dev/light; echo 2027-02-28 23:59:59 > /dev/clock; sleep 2; date; "
            + "cd /Home; cc -driver pulse.c && driver load pulse.driver; cat /dev/pulse; cat /dev/pulse; driver remove pulse light; driver load pulse.driver; cat /dev/pulse; driver remove pulse; cc -driver holder.c && cc -o shares shares.c && driver load holder.driver && ./shares; cat /dev/holder; cat /dev/holder; driver remove holder; ls /dev; verify; shutdown\n")
        XCTAssertTrue(output.contains("\n25.0\non\nblink\n"), output)
        XCTAssertTrue(output.contains("Monday, March 01, 2027 00:00:0"), output)
        let pulses = output.split(separator: "\n").filter { $0.hasPrefix("some ") && $0.hasSuffix(" pulses") }.compactMap { Int($0.split(separator: " ")[1]) }
        XCTAssertEqual(pulses.count, 3, output)
        XCTAssertTrue(pulses.count == 3 && pulses[1] > pulses[0] && pulses[2] < 10, "\(pulses)")
        XCTAssertEqual(output.components(separatedBy: "pulse: the task had 7").count, 3, output)
        XCTAssertFalse(output.contains("twice"), output)
        XCTAssertTrue(output.contains("held: 4\nstill there\nholds nothing\n"), output)
        XCTAssertFalse(output.contains("it took"), output)
        let devices = output.components(separatedBy: "\n").filter { $0.hasPrefix("console") || $0.hasPrefix("clock") || $0.hasPrefix("input") }.joined()
        XCTAssertTrue(devices.contains("clock") && !devices.contains("pulse") && !devices.contains("light"), output)
        XCTAssertTrue(output.contains("0 damaged blocks, 0 wrong name counts, 0 bad directory entries"), output)
    }

    /// A panic is in /System.panics after the restart that follows it, with what was said before it, once; and a second one after the first.
    func testAPanicIsKeptOverTheRestart() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64"), root = folder.appendingPathComponent("Root"), volume = folder.appendingPathComponent("volume.img")
        let mach5 = Self.project.appendingPathComponent(".build/release/Mach5").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Root"), to: root)
        try FileManager.default.copyItem(at: Self.project.appendingPathComponent("Tests/Compiler/panic.c"), to: root.appendingPathComponent("Home/panic.c"))
        try start(mach5, ["create-volume", "--from", root.path, "--image", volume.path])
        try start(mach5, ["create-card", "--boot", build.appendingPathComponent("RaspberryPi4/Boot").path, "--volume", volume.path, "--image", card.path])

        let process = Process(), output = Pipe(), input = Pipe(), lock = NSLock()
        var text = ""
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "stdio", "-monitor", "none", "-kernel", build.appendingPathComponent("RaspberryPi4/Kernel.img").path, "-drive", "file=\(card.path),if=sd,format=raw"]
        process.standardOutput = output; process.standardError = output; process.standardInput = input
        output.fileHandleForReading.readabilityHandler = { file in
            let part = String(decoding: file.availableData, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            lock.withLock { text += part }
        }
        try process.run()
        defer { process.terminate(); process.waitUntilExit(); output.fileHandleForReading.readabilityHandler = nil }
        /// What is said from the last time this was asked on, until `wanted` is in it.
        var seen = 0
        func waitFor(_ wanted: String, seconds: Double = 60) throws -> String {
            let limit = Date(timeIntervalSinceNow: seconds)
            while Date() < limit {
                let new = lock.withLock { String(text.dropFirst(seen)) }
                if let range = new.range(of: wanted) { seen += new.distance(from: new.startIndex, to: range.upperBound); return String(new[..<range.upperBound]) }
                usleep(50_000)
            }
            XCTFail("no \"\(wanted)\" in:\n\(lock.withLock { String(text.dropFirst(seen)) })")
            throw CancellationError()
        }
        func type(_ line: String) { input.fileHandleForWriting.write(Data((line + "\n").utf8)) }

        XCTAssertFalse(try waitFor("~ # ").contains("The last start ended"))
        for count in 1...2 {
            type("cd /Home; cc -driver panic.c && driver load panic.driver; cat /dev/panic")
            _ = try waitFor("X51 kernel panic: bad address ")
            let started = try waitFor("~ # ", seconds: 150)
            XCTAssertTrue(started.contains(": X51 kernel panic: bad address ") && started.contains("All of it is in /System.panics."), started)
            type("grep -c 'kernel panic: bad' /System.panics; echo counted")
            let counted = try waitFor("\ncounted")
            // The second text has what the start before it said of the first panic, too.
            XCTAssertTrue(counted.contains(count == 1 ? "\n1\n" : "\n3\n"), counted)
        }
        type("cat /System.panics; echo; echo shown")
        let shown = try waitFor("\nshown")
        XCTAssertEqual(shown.components(separatedBy: "\n==== 20").count, 3, shown)
        XCTAssertTrue(shown.contains("The driver panic did this") && shown.contains("while running cat") && shown.contains("Volume \""), shown)
        type("sync; shutdown -r")
        _ = try waitFor("\nX51 1.0\n", seconds: 90)
        XCTAssertFalse(try waitFor("~ # ", seconds: 90).contains("The last start ended"))
        type("verify")
        _ = try waitFor("0 damaged blocks, 0 wrong name counts, 0 bad directory entries")
    }

    /// All four processors run programs, on both computers, which start them in different ways.
    func testFourProcessorsWorkAtOnce() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        let build = Self.project.appendingPathComponent("X51/Build/Arm64"), root = folder.appendingPathComponent("Root"), volume = folder.appendingPathComponent("volume.img")
        let mach5 = Self.project.appendingPathComponent(".build/release/Mach5").path
        try FileManager.default.copyItem(at: build.appendingPathComponent("Root"), to: root)
        for name in ["memory", "processors", "threads", "drawing", "together", "desktop", "ontime"] { try FileManager.default.copyItem(at: Self.project.appendingPathComponent("Tests/Compiler/\(name).c"), to: root.appendingPathComponent("Home/\(name).c")) }
        try start(mach5, ["create-volume", "--from", root.path, "--image", volume.path])
        for (board, machine) in [("RaspberryPi4", ["-M", "raspi4b"]), ("UsbBench", ["-M", "xlnx-zcu102", "-m", "1G", "-smp", "4"])] {
            try start(Self.project.appendingPathComponent("card.sh").path, [board])
            try? FileManager.default.removeItem(at: card)
            try start(mach5, ["create-card", "--boot", build.appendingPathComponent("\(board)/Boot").path, "--volume", volume.path, "--image", card.path])
            let output = try start(Self.qemu, machine + ["-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot", "-kernel", build.appendingPathComponent("\(board)/Kernel.img").path,
                                                         "-drive", "file=\(card.path),if=sd,format=raw"], typing: "cd /Home; for name in memory processors threads drawing together desktop ontime; do cc -o $name $name.c; done; ./processors && ./processors; "
                                                         + "./threads && ./threads; ./drawing; ./together; ./desktop; ./ontime; ./memory; verify; shutdown\n", seconds: 280)
            XCTAssertEqual(output.components(separatedBy: "\n4 processors\n").count, 6, output)
            XCTAssertEqual(output.components(separatedBy: "\nall right\n").count, 8, output)
            XCTAssertTrue(output.contains(board == "RaspberryPi4" ? "\n1981 MB of memory for all\n" : " MB of memory for all\n"), output)     // QEMU's Pi 4 has 2 GB
            // What one processor makes of it, too (testThreadsWorkOnOneProcessor), and of the lists Prism does.
            for line in Self.drawnByLists { XCTAssertTrue(output.contains(line), output) }
            XCTAssertTrue(output.contains(Self.drawnTogether) && output.contains(Self.calculatedTogether), output)
            let said = folder.appendingPathComponent("desktop"), scenes = output.components(separatedBy: Self.calculatedTogether).last ?? ""
            try (scenes.components(separatedBy: "desktop done\n")[0] + "desktop done\n").write(to: said, atomically: true, encoding: .utf8)
            XCTAssertEqual(try start(Self.project.appendingPathComponent("Tests/opengl.sh").path, ["compare", said.path]), "")
            XCTAssertTrue(output.contains("0 damaged blocks, 0 wrong name counts, 0 bad directory entries"), output)
            XCTAssertFalse(output.contains("panic"), output)
        }
    }

    /// Without a cable for the console, the monitor has to tell why X51 did not start: here the card has
    /// no volume.
    func testTheMonitorTellsWhyItDoesNotStart() throws {
        guard FileManager.default.fileExists(atPath: Self.qemu) else { throw XCTSkip("needs QEMU: brew install qemu") }
        try start(Self.project.appendingPathComponent("card.sh").path, ["RaspberryPi4"])
        let build = Self.project.appendingPathComponent("X51/Build/Arm64/RaspberryPi4"), screen = folder.appendingPathComponent("screen.ppm"), serial = folder.appendingPathComponent("serial.txt")
        try FileManager.default.copyItem(at: build.appendingPathComponent("Card.img"), to: card)
        let file = try FileHandle(forWritingTo: card)
        try file.seek(toOffset: 446 + 16 + 4)       // the kind of the second partition
        try file.write(contentsOf: Data([0]))
        try file.close()

        let process = Process(), monitor = Pipe()
        process.executableURL = URL(fileURLWithPath: Self.qemu)
        process.arguments = ["-M", "raspi4b", "-display", "none", "-serial", "file:\(serial.path)", "-monitor", "stdio", "-kernel", build.appendingPathComponent("Kernel.img").path, "-drive", "file=\(card.path),if=sd,format=raw"]
        process.standardInput = monitor; process.standardOutput = Pipe(); process.standardError = FileHandle.nullDevice
        try process.run()
        defer { process.terminate(); process.waitUntilExit() }
        // QEMU crashes if it is asked for the picture while X51 is choosing the picture's size.
        for _ in 0..<150 {
            if let said = try? Data(contentsOf: serial), String(decoding: said, as: UTF8.self).contains("kernel panic: ") { break }
            usleep(200_000)
        }
        /// How much ink there is in each line of text; Meridian's are 23 pixels high, below a margin of 16.
        func inkInLines() -> [Int] {
            monitor.fileHandleForWriting.write(Data("screendump \(screen.path)\n".utf8))
            usleep(300_000)
            let head = Data("P6\n1280 800\n255\n".utf8)
            guard let shown = try? Data(contentsOf: screen), shown.starts(with: head), shown.count == head.count + 1280 * 800 * 3 else { return [] }
            return (0..<8).map { line in
                (0..<23 * 1280).filter { shown[head.count + ((16 + line * 23) * 1280 + $0) * 3] > 127 }.count
            }
        }
        var ink: [Int] = []
        for _ in 0..<30 {
            ink = inkInLines()
            if ink.count == 8, ink[6] > 0 { break }
            usleep(200_000)
        }
        // The name, the memory, the display, the missing partition, an empty line, the panic, and in what.
        XCTAssertEqual(ink.prefix(7).map { $0 > 50 }, [true, true, true, true, false, true, true], "\(ink)")
    }

    /// macOS's own check of the partition the firmware reads.
    func testTheFirmwaresPartitionIsSound() throws {
        let volume = folder.appendingPathComponent("volume.img"), partition = folder.appendingPathComponent("firmware.img")
        try Data(count: 8 * 4096).write(to: volume)
        let kernel = Data((0..<100_000).map { UInt8(truncatingIfNeeded: $0 * 7) })
        try CardImage.create(at: card, files: [("config.txt", Data("kernel=x51pi5.img\n".utf8)), ("empty.txt", Data()), ("x51pi5.img", kernel)], volume: volume)
        let whole = try Data(contentsOf: card), begin = CardImage.firmwareStart * 512
        XCTAssertEqual(whole.count.nonzeroBitCount, 1)
        try whole[begin..<begin + CardImage.firmwareSectors * 512].write(to: partition)
        XCTAssertTrue(try start("/sbin/fsck_msdos", ["-n", partition.path]).contains("3 files"))
        XCTAssertNotNil(whole.range(of: kernel))
        XCTAssertThrowsError(try CardImage.create(at: card, files: [("a_long_name.img", Data())], volume: volume))
    }
}
#endif
