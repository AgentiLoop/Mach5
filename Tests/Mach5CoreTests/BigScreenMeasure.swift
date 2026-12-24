import ImageIO
import UniformTypeIdentifiers
import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// A measurement, not a test: StrataSphere fills a 5120 x 2880 display, and how many pictures a second reach the glass
/// while its page stands, moves by itself and is scrolled, and what that costs this Mac. Only with
/// MACH5_BIG=ADDRESS[,ADDRESS...] (real pages), in Tests/arm64.sh; MACH5_BIG_PICTURES=FOLDER keeps what was on the glass.
final class BigScreenMeasure: DesktopTestCase {
    func testStrataSphereFillingTheLargestScreen() throws {
        guard let pages = ProcessInfo.processInfo.environment["MACH5_BIG"] else { throw XCTSkip("MACH5_BIG names no page") }
        setvbuf(stdout, nil, _IOLBF, 0)     // whoever watches sees each line when it is written
        for page in pages.split(separator: ",") { try measure(String(page)) }
    }

    private func processorSeconds() -> Double {
        var usage = rusage()
        getrusage(RUSAGE_SELF, &usage)
        return Double(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + Double(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6
    }

    private func keep(_ computer: Mach5Computer, as name: String) throws {
        guard let folder = ProcessInfo.processInfo.environment["MACH5_BIG_PICTURES"] else { return }
        let width = computer.display.width, height = computer.display.height
        var pixels = picture(computer)
        let context = try XCTUnwrap(CGContext(data: &pixels, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue))
        let file = URL(fileURLWithPath: folder).appendingPathComponent(name + ".png")
        let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(file as CFURL, UTType.png.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(destination, try XCTUnwrap(context.makeImage()), nil)
        XCTAssertTrue(CGImageDestinationFinalize(destination))
    }

    private func measure(_ address: String) throws {
        let gateway = Gateway(), computer = try startedComputer { $0.causeway.cable = gateway }
        defer { computer.discardProcessor() }
        _ = try outputInTime(of: "network wait > /dev/null; mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System displaySize '5120 2880'; sync", computer)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [5120, 2880, 2])
        _ = try outputInTime(of: "network wait > /dev/null", computer)
        for title in ["Monitor", "Clock"] {
            let window = try window(title, computer)
            try click((window.x + 18, window.y + 16), computer)
        }
        try click(self.window("Terminal", computer).handle, computer)
        try computer.typeOnKeyboard("/Apps/StrataSphere '\(address)' &\n")
        var shown: ListedWindow?
        for _ in 0..<30 where shown == nil {
            for _ in 0..<200 { try step(computer) }
            shown = try windows(computer).first { $0.title != "Terminal" }
        }
        let small = try XCTUnwrap(shown, "there is no StrataSphere")
        try click((small.x + 42, small.y + 16), computer)       // the button that makes it fill the screen
        for _ in 0..<2400 { try step(computer) }                 // the page comes
        let window = try XCTUnwrap(try windows(computer).first { $0.title != "Terminal" })
        print("BIG \(address): display \(computer.display.width) x \(computer.display.height), window \(window.width) x \(window.height) points at \(window.x),\(window.y), \"\(window.title)\"")
        XCTAssertEqual([window.x, window.y, window.width], [0, 0, 2560])
        try keep(computer, as: "loaded")
        computer.input.movePointer(x: 2560, y: 1700)

        func phase(_ name: String, seconds: Int, _ each: (Int) -> Void = { _ in }) throws {
            var pictures = 0, state = computer.display.pictureState, longest = 0.0, late = 0
            let runs = computer.facet.runCount, waited = computer.facet.secondsWaited, failures = computer.facet.failureCount
            let started = ProcessInfo.processInfo.systemUptime, used = processorSeconds()
            for frame in 0..<seconds * 60 {
                each(frame)
                let before = ProcessInfo.processInfo.systemUptime
                try computer.run(Mach5Computer.coreFrequency / 60)
                let took = ProcessInfo.processInfo.systemUptime - before
                longest = max(longest, took)
                if took > 0.020 { late += 1 }
                let now = computer.display.pictureState
                if now != state { pictures += 1; state = now }
            }
            let real = ProcessInfo.processInfo.systemUptime - started, time = Double(seconds), processor = processorSeconds() - used
            let facetRuns: Int = computer.facet.runCount - runs, facetSeconds: Double = computer.facet.secondsWaited - waited
            let each: Double = facetRuns > 0 ? facetSeconds / Double(facetRuns) * 1000 : 0
            var line = String(format: "BIG %@ %@: %.1f pictures a second", address, name, Double(pictures) / time)
            line += String(format: "; of this Mac's time %.0f %%, of a processor %.0f %%", real / time * 100, processor / time * 100)
            line += String(format: "; longest frame %.0f ms, %d of %d late", longest * 1000, late, seconds * 60)
            line += String(format: "; Facet %.0f runs a second, %.1f ms each, %d not done", Double(facetRuns) / time, each, computer.facet.failureCount - failures)
            print(line)
        }
        try phase("as it stands", seconds: 10)
        let tellsOfPrograms = ProcessInfo.processInfo.environment["MACH5_BIG_PROGRAMS"] != nil
        if tellsOfPrograms { print("BIG programs before:\n" + (try output(of: "ps", computer))) }
        try phase("scrolled down", seconds: 5) { _ in computer.input.scroll(lines: 2, points: 32) }
        if tellsOfPrograms { print("BIG programs after:\n" + (try output(of: "ps", computer))) }
        try keep(computer, as: "scrolled")
        try phase("scrolled up", seconds: 5) { _ in computer.input.scroll(lines: -2, points: -32) }
        try phase("pointer moving", seconds: 5) { frame in computer.input.movePointer(x: 1200 + frame % 120 * 20, y: 900 + frame % 90 * 10) }
        try keep(computer, as: "end")
    }
}
