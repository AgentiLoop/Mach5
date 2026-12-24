import Foundation
import ImageIO
import Mach5Core
import Mach5Network
import UniformTypeIdentifiers

/// StrataSphere, X51's own browser, fills a display of 5120 x 2880 with a page of the real web: what that costs this Mac
/// while the page stands, is scrolled, and has the pointer moving over it.
final class PageMeasurement {
    struct ListedWindow {
        var x: Int, y: Int, width: Int, height: Int, title: String
        var handle: (x: Int, y: Int) { (x + width / 2, y + 16) }
    }

    static let usualAddress = "https://macxt.xcf.ai"
    let computer: Mach5Computer
    private let address: String, gateway = Gateway()
    private let second = Mach5Computer.coreFrequency
    private let copiedByTheGlass = PrismDisplay.CopiedPicture()

    init(rom: URL, disk: URL, address: String) throws {
        self.address = address
        computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)))
        try computer.storage.attach(image: disk)
        computer.compilesBlocks = true
        computer.causeway.cable = gateway
        computer.display.pointerIsSeparate = true       // as in the window
        if computer.processorKind == .arm64 { Facet.prepare() }
    }

    /// A 200th of a second of the guest; the Mac answers in its own time, so a guest that waits for it must not run far ahead.
    private func step() throws {
        try computer.run(second / 200)
        if gateway.awaitsAnswer { Thread.sleep(forTimeInterval: 0.001) }
    }
    private func wait(seconds: Double) throws { for _ in 0..<Int(seconds * 200) { try step() } }

    func output(of command: String) throws -> String {
        let start = computer.console.transcriptText.utf8.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<6000 {
            try step()
            let text = String(decoding: Array(computer.console.transcriptText.utf8.dropFirst(start)), as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
        }
        throw EmulationError.configuration("\(command) did not finish:\n\(computer.console.transcriptText.suffix(1500))")
    }

    func windows() throws -> [ListedWindow] {
        try output(of: "windows").split(separator: "\n").compactMap { line in
            let fields = line.dropFirst().split(separator: " ", maxSplits: 4).map(String.init)
            let numbers = fields.prefix(4).flatMap { $0.split(whereSeparator: { ",x".contains($0) }) }.compactMap { Int($0) }
            guard numbers.count == 6, fields.count == 5 else { return nil }
            return ListedWindow(x: numbers[2], y: numbers[3], width: numbers[4], height: numbers[5], title: fields[4].trimmingCharacters(in: .whitespaces))
        }
    }

    /// In points.
    private func click(_ place: (x: Int, y: Int)) throws {
        computer.input.movePointer(x: place.x * computer.display.scale, y: place.y * computer.display.scale)
        try wait(seconds: 0.1)
        computer.input.button(0, down: true)
        try wait(seconds: 0.1)
        computer.input.button(0, down: false)
        try wait(seconds: 0.5)
    }

    private func savePicture(to file: URL) throws {
        let width = computer.display.width, height = computer.display.height
        var pixels = [UInt8](repeating: 0, count: width * height * 4)
        computer.display.copyPicture(into: &pixels)
        guard let context = CGContext(data: &pixels, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue),
              let image = context.makeImage(), let destination = CGImageDestinationCreateWithURL(file as CFURL, UTType.png.identifier as CFString, 1, nil) else { throw EmulationError.configuration("Cannot write \(file.path)") }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination) else { throw EmulationError.configuration("Cannot write \(file.path)") }
    }

    /// So many seconds of the guest, a frame at a time, as fast as this Mac can; `each` does something before every frame.
    private func phase(_ name: String, seconds: Int, _ each: (Int) -> Void = { _ in }) throws {
        computer.display.measure.largestGlassPixels = 0
        let display = computer.display, facet = computer.facet, before = display.measure
        let runs = facet.runCount, waited = facet.secondsWaited, failures = facet.failureCount
        var pictures = 0, state = display.pictureState, longest = 0.0, late = 0
        let started = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), processorStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)
        for frame in 0..<seconds * 60 {
            each(frame)
            let frameStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)
            try computer.run(second / 60)
            let took = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - frameStart) / 1e9
            longest = max(longest, took)
            if took > 1.0 / 60 { late += 1 }
            _ = display.changedPart(since: copiedByTheGlass)        // what the glass would have to copy
            let now = display.pictureState
            if now != state { pictures += 1; state = now }
        }
        let wall = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - started) / 1e9, processor = Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processorStart) / 1e9
        let time = Double(seconds), facetRuns = facet.runCount - runs
        print("\n== \(name), \(seconds) seconds")
        print(String(format: "   %.1f new pictures a second; it took %.0f %% of the time this Mac has for it and %.0f %% of one processor; the longest frame %.1f ms, %d of %d longer than a 60th of a second",
                     Double(pictures) / time, wall / time * 100, processor / time * 100, longest * 1000, late, seconds * 60))
        print(String(format: "   Facet (the GPU for the page's layers): %.1f runs a second, %.2f ms waited for each, %d commands not done",
                     Double(facetRuns) / time, facetRuns > 0 ? (facet.secondsWaited - waited) / Double(facetRuns) * 1000 : 0, facet.failureCount - failures))
        for line in display.measure.lines(since: before, picturePixels: display.width * display.height) { print("   " + line) }
    }

    func measure(pictureFile: URL?) throws {
        try computer.run(second * 3 / 2)
        _ = try output(of: "network wait > /dev/null; mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System displaySize '5120 2880'; sync")
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(second / 100) }
        try computer.run(second * 3)
        _ = try output(of: "network wait > /dev/null")
        guard computer.display.width == 5120, computer.display.height == 2880, computer.display.scale == 2 else {
            throw EmulationError.configuration("the display is \(computer.display.width) x \(computer.display.height), not 5120 x 2880")
        }
        // Only StrataSphere is to be seen: the Clock and the Monitor go, the Terminal that starts it is behind it.
        for title in ["Monitor", "Clock"] { if let window = try windows().first(where: { $0.title == title }) { try click((window.x + 18, window.y + 16)) } }
        guard let terminal = try windows().first(where: { $0.title == "Terminal" }) else { throw EmulationError.configuration("there is no Terminal to start StrataSphere from") }
        try click(terminal.handle)
        try computer.typeOnKeyboard("/Apps/StrataSphere '\(address)' &\n")
        var small: ListedWindow?
        for _ in 0..<30 where small == nil {
            try wait(seconds: 1)
            small = try windows().first { $0.title != "Terminal" }
        }
        guard let small else { throw EmulationError.configuration("StrataSphere did not open:\n\(computer.console.transcriptText.suffix(600))") }
        try click((small.x + 42, small.y + 16))     // the button that makes it fill the screen
        try wait(seconds: 12)                       // the page comes
        for _ in 0..<4000 where gateway.awaitsAnswer { try step() }
        guard let window = try windows().first(where: { $0.title != "Terminal" }), window.x == 0, window.y == 0, window.width == computer.display.width / computer.display.scale else {
            throw EmulationError.configuration("StrataSphere does not fill the screen: \(try windows())")
        }
        print("The display: \(computer.display.width) x \(computer.display.height), \(computer.display.scale) pixels to a point; processor \(computer.processorKind)")
        print("StrataSphere: \(window.width) x \(window.height) points at \(window.x), \(window.y), showing \(address) (\"\(window.title)\")")
        computer.input.movePointer(x: 2560, y: 1700)
        try wait(seconds: 1)

        try phase("The page as it stands", seconds: 10)
        try phase("The page is scrolled down", seconds: 5) { _ in self.computer.input.scroll(lines: 2, points: 32) }
        try phase("The page is scrolled up again", seconds: 5) { _ in self.computer.input.scroll(lines: -2, points: -32) }
        try phase("The pointer moves over the page", seconds: 5) { frame in self.computer.input.movePointer(x: 1200 + frame % 120 * 20, y: 900 + frame % 90 * 10) }

        if let pictureFile { try savePicture(to: pictureFile) }
        let total = computer.display.measure
        print(String(format: "\nSince the start: %d lists, %.1f ms in them, %.1f of that waiting for the GPU's copies, %.1f ms of processor time; %d commands made no sense", total.lists, total.seconds * 1000, total.glassWaitSeconds * 1000, total.processorSeconds * 1000, total.commands[0]))
        if let pipelines = SharedGPU.board?.pipelines {
            pipelines.save()
            print("The GPU's programs: \(pipelines.counts.found) came from the disk, \(pipelines.counts.compiled) were compiled")
        }
        // The desktop is kept as it is now: whoever starts X51 from this volume next finds StrataSphere filling the screen.
        computer.input.movePointer(x: 2560, y: 1700)
        try wait(seconds: 1)
        _ = try output(of: "sync")
    }
}
