import AppKit
import Vision
import XCTest
@testable import Mach5Core
import Mach5Network

final class YouTubeMemoryTests: DesktopTestCase {
    func testHomepageMemory() throws {
        guard Self.buildFolder.lastPathComponent == "Arm64",
              ProcessInfo.processInfo.environment["MACH5_YOUTUBE_MEMORY"] == "1" else {
            throw XCTSkip("Opt in with MACH5_YOUTUBE_MEMORY=1 Tests/arm64.sh YouTubeMemoryTests")
        }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("youtube-memory-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        print("YOUTUBE_MEMORY_ARTIFACTS \(folder.path)")
        let root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("Root"), to: root)
        for name in ["System/Programs/webpage", "Apps/StrataSphere"] {
            let target = root.appendingPathComponent(name)
            try FileManager.default.removeItem(at: target)
            let built = name.hasPrefix("System/") ? String(name.dropFirst(7)) : name
            try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(built), to: target)
        }
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("BootROM.bin"), to: folder.appendingPathComponent("BootROM.bin"))
        try SystemVolume.create(at: folder.appendingPathComponent("X51.img"), from: root, name: "YouTube memory diagnostic", megabytes: nil)
        let computer = try startedComputer(build: folder) { $0.causeway.cable = Gateway() }
        defer {
            try? computer.console.transcriptText.write(to: folder.appendingPathComponent("console.txt"), atomically: true, encoding: .utf8)
            computer.discardProcessor()
        }
        _ = try output(of: "network wait", computer)
        print("YOUTUBE_MEMORY_BASELINE\n" + (try output(of: "ps", computer)))
        try computer.typeOnKeyboard("/Apps/StrataSphere 'https://www.youtube.com/' > /Home/youtube-load.log 2>&1 &\n")
        var exhausted = false
        for step in 0..<90 {
            let start = ProcessInfo.processInfo.systemUptime
            for tick in 0..<240 {
                try computer.run(Mach5Computer.coreFrequency / 120)
                let wait = start + Double(tick + 1) / 120 - ProcessInfo.processInfo.systemUptime
                if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            }
            let processes = try output(of: "ps", computer)
            print("YOUTUBE_MEMORY_STEP \(step)\n" + processes)
            XCTAssertTrue(processes.split(separator: "\n").contains { $0.split(whereSeparator: \.isWhitespace).last == "StrataSphere" }, "Browser must remain running")
            XCTAssertTrue(processes.contains("webpage"), "Page process must remain running")
            let log = try output(of: "cat /Home/youtube-script.log", computer)
            try log.write(to: folder.appendingPathComponent("browser-\(step).txt"), atomically: true, encoding: .utf8)
            let pixels = picture(computer)
            let width = computer.display.width, height = computer.display.height
            let provider = try XCTUnwrap(CGDataProvider(data: Data(pixels) as CFData))
            let image = try XCTUnwrap(CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue),
                provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent))
            let bitmap = NSBitmapImageRep(cgImage: image)
            try XCTUnwrap(bitmap.representation(using: .png, properties: [:])).write(to: folder.appendingPathComponent("load-\(step).png"))
            let request = VNRecognizeTextRequest()
            request.recognitionLevel = .accurate
            try VNImageRequestHandler(cgImage: image).perform([request])
            let text = (request.results ?? []).compactMap { $0.topCandidates(1).first?.string }.joined(separator: " | ")
            print("YOUTUBE_MEMORY_SCREEN \(step) \(text)")
            if (log + text).localizedCaseInsensitiveContains("out of memory") {
                exhausted = true
                print("YOUTUBE_MEMORY_ERROR \(log)")
                break
            }
        }
        XCTAssertFalse(exhausted, "YouTube homepage exhausted memory; inspect diagnostic artifacts")
    }
}
