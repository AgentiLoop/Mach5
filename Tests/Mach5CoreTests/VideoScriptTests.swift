import XCTest
import WebEngine

/// The real Page.js and native bridge, with a host whose readiness is controlled by the test.
final class VideoScriptTests: XCTestCase {
    private static var active: Host!
    private static var cardCalls = 0

    func testPresentationNamesAreReservedWithoutCardWork() {
        let previous = cardHost
        defer { cardHost = previous }
        var host = CardHost()
        host.open = { VideoScriptTests.cardCalls += 1; return 1 }
        host.run = { _, _ in VideoScriptTests.cardCalls += 1; return 1 }
        withUnsafePointer(to: &host) { pointer in
            cardHost = pointer
            XCTAssertEqual(hasCard(), 1)
            let calls = Self.cardCalls
            let first = reserveCardNames(3)
            XCTAssertNotEqual(first, 0)
            XCTAssertEqual(reserveCardNames(2), first + 3)
            XCTAssertEqual(reserveCardNames(0), 0)
            XCTAssertEqual(reserveCardNames(UInt32.max), 0)
            XCTAssertEqual(reserveCardNames(1), first + 5)
            XCTAssertEqual(Self.cardCalls, calls)
            cardHost = nil
            XCTAssertEqual(reserveCardNames(1), 0)
            XCTAssertEqual(Self.cardCalls, calls)
        }
    }

    private final class Host {
        var notes: [String] = []
        var requests: [(Int32, String)] = []
        var cancelled: [Int32] = []
        var operations: [ScriptVideoOperation] = []
        var opened: [[UInt8]] = []
        var jobs = Set<UnsafeMutablePointer<Node>>()
        var closes = 0
        var failsOpen = false
        var state = ScriptVideoState(position: 0, duration: 2, width: 64, height: 48, ready: 1, paused: 1, ended: 0, error: 0)
        let document: UnsafeMutablePointer<Document>
        var scripts: OpaquePointer!

        init(supported: Bool = true) {
            let html = "<html><body><video id='film'><source src='/first.mp4'></video></body></html>"
            document = html.withCString { readDocument($0, html.utf8.count, "utf-8") }!
            VideoScriptTests.active = self
            var host = ScriptHost()
            host.memory = 32 << 20
            host.patience = 5000
            host.milliseconds = { UInt32(truncatingIfNeeded: Int(Date().timeIntervalSince1970 * 1000)) }
            host.isUnwanted = { 0 }
            host.view = { width, height, scroll, scale in
                width?.pointee = 640; height?.pointee = 480; scroll?.pointee = 0; scale?.pointee = 1
            }
            host.readStore = { _ in }
            host.cookies = { _ in }
            host.note = { text in VideoScriptTests.active.notes.append(String(cString: text!)) }
            host.fetch = { request in
                let request = request!.pointee
                VideoScriptTests.active.requests.append((request.number, String(cString: request.address)))
            }
            host.stopFetching = { VideoScriptTests.active.cancelled.append($0) }
            if supported {
                host.video = { _, node, operation, bytes, length, state in
                    let host = VideoScriptTests.active!, node = node!
                    host.operations.append(operation)
                    if operation == ScriptVideoClose {
                        host.jobs.remove(node); host.closes += 1
                        return 1
                    }
                    if operation == ScriptVideoOpen {
                        host.opened.append(Array(UnsafeBufferPointer(start: bytes, count: length)))
                        host.jobs.insert(node)
                        if host.failsOpen { return 0 }
                    }
                    if operation == ScriptVideoPlay { host.state.paused = 0 }
                    if operation == ScriptVideoPause { host.state.paused = 1 }
                    state!.pointee = host.state
                    return 1
                }
            }
            scripts = startScripts(document, "https://example.test/page", &host)
            XCTAssertNotNil(scripts)
            run("var v = document.getElementById('film'); var events = []; for (const name of ['loadstart','loadedmetadata','loadeddata','canplay','play','playing','pause','ended','error','emptied']) v.addEventListener(name, () => events.push(name)); var results = []; function check(ok) { if (!ok) throw new Error('video check failed'); }")
        }

        func run(_ source: String, file: StaticString = #filePath, line: UInt = #line) {
            let before = notes.count
            runLink(scripts, source + "; console.log('video checked')")
            XCTAssertTrue(notes.dropFirst(before).contains("video checked"), notes.dropFirst(before).joined(separator: "\n"), file: file, line: line)
            XCTAssertFalse(notes.dropFirst(before).contains { $0.contains("error:") }, notes.joined(separator: "\n"), file: file, line: line)
        }

        func answer(_ index: Int, status: Int32 = 200, bytes: [UInt8] = [1, 2, 3]) {
            let request = requests[index]
            bytes.withUnsafeBytes { body in
                answerScripts(scripts, request.0, status, request.1, "Content-Type: video/mp4\r\n", body.baseAddress?.assumingMemoryBound(to: CChar.self), body.count)
            }
        }

        func pump() {
            // Timers use QuickJS's monotonic clock; decoder state never advances by wall time.
            for _ in 0..<30 { _ = runScripts(scripts); Thread.sleep(forTimeInterval: 0.002) }
            XCTAssertFalse(notes.contains { $0.contains("error:") }, notes.joined(separator: "\n"))
        }

        func finish() {
            if scripts != nil { endScripts(scripts); scripts = nil }
        }
        deinit { finish(); freeDocument(document) }
    }

    override func tearDown() {
        Self.active?.finish()
        Self.active = nil
        super.tearDown()
    }

    func testMissingHostRejectsWithoutFetching() {
        let host = Host(supported: false)
        host.run("check(v.paused && v.readyState === 0 && Number.isNaN(v.duration)); check(v.canPlayType('video/mp4') === ''); v.play().then(() => results.push('wrong'), e => results.push(e.name))")
        host.pump()
        host.run("check(results.join() === 'NotSupportedError'); check(v.error.code === 4 && v.paused && events.includes('error'))")
        XCTAssertTrue(host.requests.isEmpty)
    }

    func testMetadataPendingPlayPauseResumeAndEnd() {
        let host = Host()
        host.run("v.load(); v.play().then(() => results.push('first'), e => results.push(e.name)); check(!v.paused && v.readyState === 0)")
        XCTAssertEqual(host.requests.count, 1)
        host.answer(0)
        host.pump()
        host.run("check(v.duration === 2 && v.videoWidth === 64 && v.videoHeight === 48 && v.readyState === 1); check(results.length === 0 && events.includes('loadedmetadata'))")
        host.run("v.pause(); check(v.paused)")
        host.pump()
        host.run("check(results.join() === 'AbortError'); v.play().then(() => results.push('resumed'))")
        host.state.ready = 3
        host.pump()
        host.run("check(results.join() === 'AbortError,resumed'); check(events.includes('loadeddata') && events.includes('canplay') && events.includes('playing')); v.pause()")
        host.pump()
        let polls = host.operations.filter { $0 == ScriptVideoPoll }.count
        host.pump()
        XCTAssertEqual(host.operations.filter { $0 == ScriptVideoPoll }.count, polls)
        host.run("v.play().then(() => results.push('again'))")
        host.state.position = 2; host.state.ended = 1; host.state.paused = 1
        host.pump()
        host.run("check(v.ended && v.paused && v.currentTime === 2 && events.includes('ended')); check(results.includes('again'))")
        XCTAssertEqual(host.opened, [[1, 2, 3]])
        XCTAssertEqual(host.jobs.count, 1)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testSourceReplacementIgnoresStaleFetchAndClosesJobs() {
        let host = Host()
        host.run("v.play().catch(e => results.push(e.name)); v.src = '/second.mp4'; v.play().then(() => results.push('second'))")
        XCTAssertEqual(host.requests.count, 2)
        XCTAssertTrue(host.cancelled.contains(host.requests[0].0))
        host.answer(0, bytes: [9])
        XCTAssertTrue(host.opened.isEmpty)
        host.state.ready = 3
        host.answer(1, bytes: [4, 5])
        host.pump()
        host.run("check(results.join() === 'AbortError,second'); check(v.currentSrc.endsWith('/second.mp4')); v.src = '/third.mp4'")
        XCTAssertTrue(host.jobs.isEmpty)
        host.answer(2, bytes: [6])
        host.pump()
        XCTAssertEqual(host.opened, [[4, 5], [6]])
        host.run("v.removeAttribute('src'); v.load()")
        XCTAssertTrue(host.jobs.isEmpty)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testOpenAndDecodeFailuresRejectAndClose() {
        let host = Host()
        host.failsOpen = true
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0)
        host.pump()
        host.run("check(v.error.code === 4 && results.join() === 'NotSupportedError')")
        XCTAssertTrue(host.jobs.isEmpty)
        host.failsOpen = false
        host.run("v.load(); v.play().catch(e => results.push(e.name))")
        host.answer(1)
        host.state.error = 3
        host.pump()
        host.run("check(v.error.code === 3 && v.paused && results.length === 2)")
        XCTAssertTrue(host.jobs.isEmpty)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testNetworkFailureAndTeardownWhilePlaying() {
        let host = Host()
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, status: 404)
        host.pump()
        host.run("check(v.error.code === 2 && results.join() === 'NotSupportedError'); v.load(); v.play().catch(() => {})")
        host.state.ready = 3
        host.answer(1)
        XCTAssertEqual(host.jobs.count, 1)
        let closes = host.closes
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertEqual(host.closes, closes + 1)
    }
}
