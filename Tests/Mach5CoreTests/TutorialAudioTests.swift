import XCTest
@testable import Mach5Core
import Mach5Network

final class TutorialAudioTests: DesktopTestCase {
    func testNativeTutorialSoundAndControls() throws {
        guard Self.buildFolder.lastPathComponent == "Arm64" else { throw XCTSkip("run with Tests/arm64.sh TutorialAudioTests") }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("tutorial-audio-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        let root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("Root"), to: root)
        for name in ["System/Programs/webpage", "Apps/StrataSphere"] {
            let target = root.appendingPathComponent(name)
            try FileManager.default.removeItem(at: target)
            let built = name.hasPrefix("System/") ? String(name.dropFirst(7)) : name
            try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(built), to: target)
        }
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("BootROM.bin"), to: folder.appendingPathComponent("BootROM.bin"))
        try SystemVolume.create(at: folder.appendingPathComponent("X51.img"), from: root, name: "Tutorial audio test", megabytes: nil)
        let repository = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let movie = try Data(contentsOf: repository.appendingPathComponent("Site/vidz/public/media/what-is-x51.mp4"))
        let html = """
        <html><head><title>ready</title><style>body{margin:0}video{display:block;width:320px;height:180px}</style></head>
        <body><video id="film" src="film.mp4"></video><script>
        const film = document.getElementById('film'); let step = 0;
        film.addEventListener('error', () => { document.title = 'failed'; });
        document.body.addEventListener('click', () => {
            step++;
            if (step === 1) { film.play().catch(() => { document.title = 'failed'; }); document.title = 'playing'; }
            if (step === 2) { film.muted = true; document.title = 'muted'; }
            if (step === 3) { film.muted = false; document.title = 'unmuted'; }
            if (step === 4) { film.pause(); document.title = 'paused'; }
            if (step === 5) { film.play().catch(() => { document.title = 'failed'; }); document.title = 'resumed'; }
            if (step === 6) {
                if (film.currentTime <= 1) { document.title = 'failed'; return; }
                film.currentTime = 0;
                if (film.currentTime !== 0 || film.ended) { document.title = 'failed'; return; }
                document.title = 'restarting';
                film.play().then(() => {
                    const timer = setInterval(() => {
                        if (film.currentTime > 0.25) { clearInterval(timer); document.title = 'restarted'; }
                    }, 50);
                }, () => { document.title = 'failed'; });
            }
            if (step === 7) { film.src = 'film.mp4?replacement'; film.play().catch(() => { document.title = 'failed'; }); document.title = 'replaced'; }
            if (step === 8) { film.pause(); film.removeAttribute('src'); film.load(); document.title = 'closed'; }
        });
        </script></body></html>
        """
        let server = try WebServer { path, _, send in
            let isMovie = path.hasPrefix("/film.mp4")
            let body = isMovie ? movie : Data(html.utf8)
            send(WebServer.head("200 OK", "Content-Type: \(isMovie ? "video/mp4" : "text/html; charset=utf-8")", "Content-Length: \(body.count)", "Connection: close") + body)
        }
        let lock = NSLock()
        var captured: [Int16] = [], packets = 0
        let computer = try startedComputer(build: folder) {
            $0.causeway.cable = Gateway()
            $0.chime.onGoOn = { samples in lock.withLock { captured.append(contentsOf: samples); packets += 1 } }
        }
        defer { computer.discardProcessor() }
        _ = try output(of: "network wait", computer)
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        var opened: ListedWindow?
        for _ in 0..<300 where opened == nil {
            try computer.run(Mach5Computer.coreFrequency / 100)
            Thread.sleep(forTimeInterval: 0.005)
            opened = try windows(computer).first { $0.title == "ready" }
        }
        let browser = try XCTUnwrap(opened, computer.console.transcriptText)
        func run(_ seconds: Double) throws {
            let start = ProcessInfo.processInfo.systemUptime
            for tick in 0..<Int(seconds * 120) {
                try computer.run(Mach5Computer.coreFrequency / 120)
                let wait = start + Double(tick + 1) / 120 - ProcessInfo.processInfo.systemUptime
                if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            }
        }
        func advance(_ title: String) throws {
            try click((browser.x + 100, browser.y + 100), computer)
            XCTAssertTrue(try windows(computer).contains { $0.title == title }, title)
        }
        func measure(_ title: String, audible: Bool, writes: Bool = true) throws {
            lock.withLock { captured.removeAll(keepingCapacity: true); packets = 0 }
            try run(1)
            let (samples, count) = lock.withLock { (captured, packets) }
            let peak = samples.map { abs(Int($0)) }.max() ?? 0
            print("TUTORIAL_AUDIO \(title) packets=\(count) samples=\(samples.count) peak=\(peak)")
            if writes { XCTAssertGreaterThan(samples.count, 11025, title) }
            else { XCTAssertEqual(count, 0, title) }
            if audible { XCTAssertGreaterThan(peak, 100, title) }
            else { XCTAssertEqual(peak, 0, title) }
        }
        try advance("playing")
        for _ in 0..<100 {
            if lock.withLock({ captured.contains { abs(Int($0)) > 100 } }) { break }
            try run(0.1)
        }
        try measure("playing", audible: true)
        try advance("muted")
        try run(0.3)
        try measure("muted", audible: false)
        try advance("unmuted")
        try measure("unmuted", audible: true)
        try advance("paused")
        try run(0.3)
        try measure("paused", audible: false, writes: false)
        try advance("resumed")
        try measure("resumed", audible: true)
        try click((browser.x + 100, browser.y + 100), computer)
        for _ in 0..<100 {
            if try windows(computer).contains(where: { $0.title == "restarted" || $0.title == "failed" }) { break }
            try run(0.1)
        }
        XCTAssertTrue(try windows(computer).contains { $0.title == "restarted" }, "Restart must reset and advance playback")
        try measure("restarted", audible: true)
        try advance("replaced")
        try run(2)
        try measure("replaced", audible: true)
        try advance("closed")
        try run(0.3)
        try measure("closed", audible: false, writes: false)
        XCTAssertFalse(computer.console.transcriptText.contains("panic"))
    }
}
