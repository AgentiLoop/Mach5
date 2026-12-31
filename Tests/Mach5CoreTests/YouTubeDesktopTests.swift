import AppKit
import Vision
import XCTest
@testable import Mach5Core
import Mach5Network

final class YouTubeDesktopTests: DesktopTestCase {
    func testLiveEmbedThroughStrataSphere() throws {
        guard Self.buildFolder.lastPathComponent == "Arm64",
              ProcessInfo.processInfo.environment["MACH5_LIVE_YOUTUBE"] == "1" else {
            throw XCTSkip("Opt in with MACH5_LIVE_YOUTUBE=1 Tests/arm64.sh YouTubeDesktopTests")
        }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("youtube-desktop-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        print("YOUTUBE_ARTIFACTS \(folder.path)")
        let root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("Root"), to: root)
        for name in ["System/Programs/webpage", "Apps/StrataSphere"] {
            let target = root.appendingPathComponent(name)
            try FileManager.default.removeItem(at: target)
            let built = name.hasPrefix("System/") ? String(name.dropFirst(7)) : name
            try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(built), to: target)
        }
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("BootROM.bin"), to: folder.appendingPathComponent("BootROM.bin"))
        try SystemVolume.create(at: folder.appendingPathComponent("X51.img"), from: root, name: "YouTube desktop diagnostic", megabytes: nil)
        let lock = NSLock()
        var samples = 0, peak = 0
        let computer = try startedComputer(build: folder) {
            $0.causeway.cable = Gateway()
            $0.chime.onGoOn = { pcm in
                lock.withLock {
                    samples += pcm.count
                    peak = max(peak, pcm.map { abs(Int($0)) }.max() ?? 0)
                }
            }
        }
        defer {
            try? computer.console.transcriptText.write(to: folder.appendingPathComponent("console.txt"), atomically: true, encoding: .utf8)
            computer.discardProcessor()
        }
        func run(_ seconds: Double) throws {
            let start = ProcessInfo.processInfo.systemUptime
            for tick in 0..<Int(seconds * 120) {
                try computer.run(Mach5Computer.coreFrequency / 120)
                let wait = start + Double(tick + 1) / 120 - ProcessInfo.processInfo.systemUptime
                if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            }
        }
        func snapshot(_ name: String) throws -> ([UInt8], [VNRecognizedTextObservation]) {
            let pixels = picture(computer)
            let width = computer.display.width, height = computer.display.height
            let provider = try XCTUnwrap(CGDataProvider(data: Data(pixels) as CFData))
            let image = try XCTUnwrap(CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue),
                provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent))
            let bitmap = NSBitmapImageRep(cgImage: image)
            try XCTUnwrap(bitmap.representation(using: .png, properties: [:])).write(to: folder.appendingPathComponent(name + ".png"))
            let request = VNRecognizeTextRequest()
            request.recognitionLevel = .accurate
            try VNImageRequestHandler(cgImage: image).perform([request])
            let observations = request.results ?? []
            print("YOUTUBE_SCREEN \(name) " + observations.compactMap { $0.topCandidates(1).first?.string }.joined(separator: " | "))
            return (pixels, observations)
        }
        _ = try output(of: "network wait", computer)
        try computer.typeOnKeyboard("/Apps/StrataSphere 'https://vidz.xcf.ai/#youtube-test' &\n")
        var button: VNRecognizedTextObservation?
        var positioned = false
        for step in 0..<12 {
            try run(2)
            let (_, text) = try snapshot("load-\(step)")
            button = text.first { $0.topCandidates(1).first?.string.localizedCaseInsensitiveContains("Play YouTube test") == true }
            if let button {
                if positioned { break }
                let bounds = button.boundingBox
                computer.input.movePointer(x: Int(bounds.midX * Double(computer.display.width)),
                    y: Int((1 - bounds.midY) * Double(computer.display.height)))
                computer.input.scroll(lines: 12)
                positioned = true
                continue
            }
            if let heading = text.first(where: { $0.topCandidates(1).first?.string.contains("YouTube playback test") == true }) {
                let bounds = heading.boundingBox
                computer.input.movePointer(x: Int(bounds.midX * Double(computer.display.width)),
                    y: Int((1 - bounds.midY) * Double(computer.display.height)))
                computer.input.scroll(lines: 5)
            }
        }
        for playback in 0..<2 {
            if playback > 0 {
                let (_, text) = try snapshot("replay-ready")
                button = text.first { $0.topCandidates(1).first?.string.localizedCaseInsensitiveContains("Play YouTube test") == true }
            }
            let target = try XCTUnwrap(button, "Play button not visible; inspect diagnostic screenshots")
            let bounds = target.boundingBox
            let x = Int(bounds.midX * Double(computer.display.width))
            let y = Int((1 - bounds.midY) * Double(computer.display.height))
            lock.withLock { samples = 0; peak = 0 }
            computer.input.movePointer(x: x, y: y)
            computer.input.button(0, down: true)
            try run(0.02)
            computer.input.button(0, down: false)
            var playing = false, failed = false
            var sums = Set<UInt64>()
            var previousSamples = 0, audioIntervals = 0
            for step in 0..<20 {
                try run(2)
                let (pixels, text) = try snapshot("play-\(playback)-\(step)")
                let lines = text.compactMap { $0.topCandidates(1).first?.string }
                playing = playing || lines.contains { $0.contains("Playing:") }
                failed = failed || lines.contains { $0.contains("YouTube error:") }
                // Sample only the picture above the button, not the changing diagnostics below it.
                let width = computer.display.width
                var sum: UInt64 = 0
                for row in max(0, y - 240)..<max(0, y - 100) {
                    for col in max(0, x)..<min(width, x + 160) {
                        let at = (row * width + col) * 4
                        for channel in 1...3 { sum &+= UInt64(pixels[at + channel]) * UInt64((row + col) % 251 + 1) }
                    }
                }
                sums.insert(sum)
                let audio = lock.withLock { (samples, peak) }
                if audio.0 - previousSamples > 22050 { audioIntervals += 1 }
                previousSamples = audio.0
                print("YOUTUBE_PLAY playback=\(playback) step=\(step) picture=\(sum) samples=\(audio.0) peak=\(audio.1)")
            }
            XCTAssertTrue(playing, "No advancing playback reported on the actual desktop, playback \(playback)")
            XCTAssertFalse(failed, "YouTube reported an error on the actual desktop, playback \(playback)")
            XCTAssertGreaterThan(sums.count, 3, "Embedded picture did not change, playback \(playback)")
            XCTAssertGreaterThan(lock.withLock { peak }, 100, "No nonzero decoded sound reached Chime, playback \(playback)")
            XCTAssertGreaterThan(lock.withLock { samples }, 350000, "Audio stopped before most of the 19-second clip played, playback \(playback)")
            XCTAssertGreaterThanOrEqual(audioIntervals, 8, "Audio did not advance across enough playback intervals, playback \(playback)")
        }
    }
}
