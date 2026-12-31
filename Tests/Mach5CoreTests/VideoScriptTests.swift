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

    func testVideoImageSizingAndInvalidationWithoutCPUPixels() throws {
        let previous = pagesHaveScripts
        pagesHaveScripts = 1
        defer { pagesHaveScripts = previous }
        let html = "<html><body style='margin:0'><video id='film'></video></body></html>"
        let document = try XCTUnwrap(html.withCString { readDocument($0, html.utf8.count, "utf-8") })
        var page = Page()
        defer { freePage(&page); freeDocument(document) }
        let node = try XCTUnwrap(nodeWithIdentity(document, "film"))
        let image = try XCTUnwrap(imageOf(document, node))
        XCTAssertEqual(imageOf(document, node), image)
        XCTAssertEqual(image.pointee.video, node)
        XCTAssertNil(image.pointee.canvas)
        XCTAssertNil(image.pointee.board)
        XCTAssertNil(image.pointee.bitmap.pixels)
        XCTAssertEqual(image.pointee.bitmap.width, 300)
        XCTAssertEqual(image.pointee.bitmap.height, 150)
        XCTAssertEqual(image.pointee.bitmap.isOpaque, 1)
        XCTAssertEqual(document.pointee.drawings, image)
        XCTAssertNil(document.pointee.images)
        styleDocument(document, 640, 480)
        layOutDocument(document, 640, 480, &page)
        let initial = try XCTUnwrap((0..<Int(page.count)).map { page.items[$0] }.first { $0.kind == ItemImage && $0.node == node })
        XCTAssertEqual(initial.width, 300)
        XCTAssertEqual(initial.height, 150)
        image.pointee.bitmap.width = 64
        image.pointee.bitmap.columns = 64
        image.pointee.bitmap.height = 48
        image.pointee.bitmap.rows = 48
        layOutDocument(document, 640, 480, &page)
        let resized = try XCTUnwrap((0..<Int(page.count)).map { page.items[$0] }.first { $0.kind == ItemImage && $0.node == node })
        XCTAssertEqual(resized.width, 64)
        XCTAssertEqual(resized.height, 48)
        touchCanvas(document, image)
        XCTAssertEqual(document.pointee.hasNewPixels, 1)
        XCTAssertEqual(image.pointee.isChanged, 1)
        var patches = Patches()
        showCanvases(document, &page, 0, 480, &patches)
        XCTAssertGreaterThan(patches.count, 0)
        XCTAssertEqual(document.pointee.hasNewPixels, 0)
        XCTAssertEqual(image.pointee.isChanged, 0)
        XCTAssertNil(image.pointee.bitmap.pixels)
        XCTAssertNil(image.pointee.shown)
        patches.count = 0
        showCanvases(document, &page, 0, 480, &patches)
        XCTAssertEqual(patches.count, 0)
    }
    func testVideoTextureOnlyPresentationEligibility() throws {
        let previousScripts = pagesHaveScripts, previousHost = cardHost
        pagesHaveScripts = 1
        defer { pagesHaveScripts = previousScripts; cardHost = previousHost }
        let html = "<html><body style='margin:0'><video id='film' style='display:block;width:64px;height:48px'></video></body></html>"
        let document = try XCTUnwrap(html.withCString { readDocument($0, html.utf8.count, "utf-8") })
        var page = Page()
        defer { freePage(&page); freeDocument(document) }
        let node = try XCTUnwrap(nodeWithIdentity(document, "film"))
        let image = try XCTUnwrap(imageOf(document, node))
        image.pointee.bitmap.width = 64; image.pointee.bitmap.columns = 64
        image.pointee.bitmap.height = 48; image.pointee.bitmap.rows = 48
        styleDocument(document, 64, 48)
        layOutDocument(document, 64, 48, &page)
        let memory = UnsafeMutablePointer<UInt8>.allocate(capacity: 2 << 20)
        let pixels = UnsafeMutablePointer<UInt8>.allocate(capacity: 64 * 48 * 4)
        memory.initialize(repeating: 0, count: 2 << 20)
        pixels.initialize(repeating: 0, count: 64 * 48 * 4)
        defer { memory.deallocate(); pixels.deallocate() }
        var host = CardHost()
        host.memory = memory; host.size = 2 << 20
        host.aim = pixels; host.aimBytes = 64 * 48 * 4
        host.open = { VideoScriptTests.cardCalls += 1; return 1 }
        host.run = { _, commands in
            XCTAssertGreaterThan(commands, 0)
            VideoScriptTests.cardCalls += 1
            return 1
        }
        var picture = Picture(pixels: UnsafeMutableRawPointer(pixels), bytesPerRow: 64 * 4, width: 64, height: 48, scale: 1)
        withUnsafeMutablePointer(to: &host) { pointer in
            cardHost = UnsafePointer(pointer)
            XCTAssertEqual(hasCard(), 1)
            let calls = Self.cardCalls
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 0)
            image.pointee.videoTexture = 7
            pointer.pointee.aim = nil
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 0)
            pointer.pointee.aim = pixels
            pointer.pointee.isDirect = 1
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 0)
            pointer.pointee.isDirect = 0
            cardHost = nil
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 0)
            XCTAssertEqual(Self.cardCalls, calls)
            cardHost = UnsafePointer(pointer)
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 1)
            XCTAssertEqual(Self.cardCalls, calls + 1)
            XCTAssertNil(image.pointee.board)
            XCTAssertNil(image.pointee.bitmap.pixels)
            XCTAssertNil(image.pointee.shown)
            image.pointee.videoTexture = 0
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 0)
            XCTAssertEqual(Self.cardCalls, calls + 1)
            cardHost = previousHost
        }
    }
    func testScrollingPresentsVideoWithoutANewFrame() throws {
        let previousScripts = pagesHaveScripts, previousHost = cardHost
        pagesHaveScripts = 1
        defer { pagesHaveScripts = previousScripts; cardHost = previousHost }
        let html = "<html><body style='margin:0;height:240px'><video id='film' style='display:block;margin-left:8px;width:48px;height:96px'></video></body></html>"
        let document = try XCTUnwrap(html.withCString { readDocument($0, html.utf8.count, "utf-8") })
        var page = Page()
        defer { forgetAhead(); forgetBehind(); freePage(&page); freeDocument(document) }
        let node = try XCTUnwrap(nodeWithIdentity(document, "film"))
        let image = try XCTUnwrap(imageOf(document, node))
        image.pointee.bitmap.width = 64; image.pointee.bitmap.columns = 64
        image.pointee.bitmap.height = 96; image.pointee.bitmap.rows = 96
        image.pointee.videoTexture = 7
        styleDocument(document, 64, 48)
        layOutDocument(document, 64, 48, &page)
        let memory = UnsafeMutablePointer<UInt8>.allocate(capacity: 2 << 20)
        let pixels = UnsafeMutablePointer<UInt8>.allocate(capacity: 64 * 48 * 4)
        memory.initialize(repeating: 0, count: 2 << 20)
        pixels.initialize(repeating: 0, count: 64 * 48 * 4)
        defer { memory.deallocate(); pixels.deallocate() }
        var host = CardHost()
        host.memory = memory; host.size = 2 << 20
        host.aim = pixels; host.aimBytes = 64 * 48 * 4
        host.open = { return 1 }
        host.run = { _, commands in
            XCTAssertGreaterThan(commands, 0)
            VideoScriptTests.cardCalls += 1
            return 1
        }
        var picture = Picture(pixels: UnsafeMutableRawPointer(pixels), bytesPerRow: 64 * 4, width: 64, height: 48, scale: 1)
        withUnsafePointer(to: &host) { pointer in
            cardHost = pointer
            XCTAssertEqual(paintAroundCanvas(&page, 0, &picture), 1)
            var before = 0.0
            for scroll in [8.0, 16.0, 0.0, 40.0, 48.0, 8.0] {
                let calls = Self.cardCalls
                paintScrolled(&page, before, scroll, &picture)
                XCTAssertGreaterThan(Self.cardCalls, calls, "Video was not presented when scrolling from \(before) to \(scroll)")
                XCTAssertNil(image.pointee.bitmap.pixels)
                XCTAssertEqual(image.pointee.videoTexture, 7)
                forgetBehindAt(nil, 0, 0, 0, 64, 48)
                var patches = Patches()
                patches.count = 1
                patches.list.0 = Patch(left: 0, top: 0, right: 64, bottom: 48)
                let repaintCalls = Self.cardCalls
                _ = paintPatches(&page, scroll, &picture, &patches)
                XCTAssertGreaterThan(Self.cardCalls, repaintCalls, "Video was not presented after its background changed at \(scroll)")
                before = scroll
            }
        }
    }


    private final class Host {
        var notes: [String] = []
        var requests: [(Int32, String)] = []
        var cancelled: [Int32] = []
        var pulls: [Int32] = []
        var streamingRequests: [Bool] = []
        var operations: [ScriptVideoOperation] = []
        var opened: [[UInt8]] = []
        var appended: [[UInt8]] = []
        var accepted: [UInt8] = []
        var appendLimit = 65536
        var invalidConsumption = false
        var failsAppend = false
        var failsFinish = false
        var finishedInputs: [[UInt8]] = []
        var jobs = Set<UnsafeMutablePointer<Node>>()
        var closes = 0
        var failsOpen = false
        var gains: [Double] = []
        var state = ScriptVideoState(position: 0, duration: 2, gain: .nan, width: 64, height: 48, ready: 1, paused: 1, ended: 0, error: 0, consumed: 0, inputPending: 0)
        let document: UnsafeMutablePointer<Document>
        var scripts: OpaquePointer!

        init(supported: Bool = true, streaming: Bool = false) {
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
            host.randomBytes = { bytes, length in
                guard let bytes else { return -1 }
                arc4random_buf(bytes, length)
                return 0
            }
            host.readStore = { _ in }
            host.cookies = { _ in }
            host.note = { text in VideoScriptTests.active.notes.append(String(cString: text!)) }
            host.fetch = { request in
                let request = request!.pointee
                VideoScriptTests.active.requests.append((request.number, String(cString: request.address)))
                VideoScriptTests.active.streamingRequests.append(request.isStreaming != 0)
            }
            host.stopFetching = { VideoScriptTests.active.cancelled.append($0) }
            if streaming { host.pullFetching = { VideoScriptTests.active.pulls.append($0) } }
            if supported {
                host.video = { _, node, operation, bytes, length, state in
                    let host = VideoScriptTests.active!, node = node!
                    host.operations.append(operation)
                    if operation != ScriptVideoClose, let gain = state?.pointee.gain, gain.isFinite { host.gains.append(gain) }
                    if operation == ScriptVideoClose {
                        host.jobs.remove(node); host.closes += 1
                        return 1
                    }
                    if operation == ScriptVideoOpen || operation == ScriptVideoOpenStream {
                        if operation == ScriptVideoOpen { host.opened.append(Array(UnsafeBufferPointer(start: bytes, count: length))) }
                        else { XCTAssertNil(bytes); XCTAssertEqual(length, 0); host.accepted = [] }
                        host.jobs.insert(node)
                        if host.failsOpen { return 0 }
                    }
                    var consumed = 0
                    if operation == ScriptVideoAppend {
                        XCTAssertTrue(host.jobs.contains(node))
                        let part = Array(UnsafeBufferPointer(start: bytes, count: length))
                        host.appended.append(part)
                        if host.failsAppend { return 0 }
                        consumed = min(length, host.appendLimit)
                        host.accepted.append(contentsOf: part.prefix(consumed))
                        if host.invalidConsumption { consumed = length + 1 }
                    }
                    if operation == ScriptVideoFinish {
                        XCTAssertTrue(host.jobs.contains(node))
                        XCTAssertNil(bytes); XCTAssertEqual(length, 0)
                        if host.failsFinish { return 0 }
                        host.finishedInputs.append(host.accepted)
                    }
                    if operation == ScriptVideoPlay { host.state.paused = 0 }
                    if operation == ScriptVideoPause { host.state.paused = 1 }
                    state!.pointee = host.state
                    state!.pointee.consumed = consumed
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

        func answer(_ index: Int, phase: ScriptFetchPhase, status: Int32 = 200, bytes: [UInt8] = []) {
            let request = requests[index]
            bytes.withUnsafeBytes { body in
                streamAnswerScripts(scripts, request.0, phase, status, request.1, "Content-Type: video/mp4\r\n", body.baseAddress?.assumingMemoryBound(to: CChar.self), body.count)
            }
            pump()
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
    func testVideoGainMutePauseAndReplacement() {
        let host = Host()
        host.state.ready = 3
        host.run(#"""
            check(v.volume === 1 && !v.muted && !v.defaultMuted);
            var changes = 0; v.onvolumechange = () => changes++;
            for (const value of [-1, 2, NaN, Infinity]) {
                var rejected = false; try { v.volume = value; } catch (e) { rejected = true; }
                check(rejected && v.volume === 1);
            }
            v.volume = 0.5; v.muted = true;
            v.play().catch(() => {});
            """#)
        host.answer(0)
        host.pump()
        XCTAssertEqual(host.gains, [0])
        host.run("check(changes === 2); v.muted = false; v.volume = 0.25; v.pause(); v.muted = true; v.volume = 0.75; v.muted = false")
        host.pump()
        XCTAssertEqual(host.gains, [0, 0.5, 0.25, 0, 0, 0.75])
        host.run("check(changes === 7 && v.paused && !v.defaultMuted); v.volume = 0.75; v.muted = false; v.defaultMuted = true; check(v.defaultMuted && !v.muted); v.play().catch(() => {})")
        host.pump()
        host.run("check(changes === 7); v.src = '/next.mp4'; v.play().catch(() => {})")
        host.answer(1)
        host.pump()
        XCTAssertEqual(host.gains.last, 0.75)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testRestartAtZeroDuringPlaybackPauseAndEnd() {
        for mode in ["playing", "paused", "ended"] {
            let host = Host()
            host.state.ready = 3
            host.run("v.volume = 0.5; v.play().catch(() => {})")
            host.answer(0)
            host.pump()
            host.state.position = 1
            if mode == "ended" { host.state.ended = 1; host.state.paused = 1 }
            host.pump()
            if mode == "paused" { host.run("v.pause()") }
            let closes = host.closes
            host.run(#"var seeks = []; for (const name of ['seeking','timeupdate','seeked']) v.addEventListener(name, () => seeks.push(name)); v.addEventListener('seeked', () => v.play().then(() => results.push('restarted'), () => {})); check(v.currentTime === 1 && !v.seeking); var wasPaused = v.paused; v.currentTime = 0; check(v.currentTime === 0 && !v.ended && v.seeking && v.paused === wasPaused)"#)
            XCTAssertEqual(host.closes, closes + 1, mode)
            XCTAssertEqual(host.requests.count, 2, mode)
            guard host.requests.count == 2 else { host.finish(); continue }
            XCTAssertEqual(host.requests[0].1, host.requests[1].1)
            host.state.position = 0; host.state.ended = 0; host.state.paused = 1; host.state.ready = 1
            host.answer(1)
            host.pump()
            host.run("check(v.seeking && seeks.join(',') === 'seeking' && results.length === 0 && v.paused === wasPaused)")
            host.state.ready = 3
            host.pump()
            host.run("check(!v.seeking && seeks.join(',') === 'seeking,timeupdate,seeked'); check(results.includes('restarted') && !v.paused && v.currentTime === 0 && v.volume === 0.5)")
            XCTAssertEqual(host.opened.count, 2, mode)
            XCTAssertEqual(host.gains.last, 0.5, mode)
            host.state.position = 0.25
            host.pump()
            host.run("check(v.currentTime === 0.25); var rejected = false; try { v.currentTime = 1; } catch (e) { rejected = e.name === 'NotSupportedError'; } check(rejected && !v.seeking)")
            host.finish()
            XCTAssertTrue(host.jobs.isEmpty)
        }
    }

    func testRestartSeekingClearsOnFailureAndReplacement() {
        for mode in ["error", "replacement"] {
            let host = Host()
            host.state.ready = 3
            host.run("v.play().catch(() => {})")
            host.answer(0)
            host.pump()
            host.state.position = 1
            host.pump()
            host.run("v.pause(); var completed = 0; v.addEventListener('seeked', () => completed++); v.currentTime = 0; check(v.seeking)")
            host.state.position = 0; host.state.paused = 1; host.state.ready = 1
            if mode == "error" {
                host.answer(1, status: 500)
            } else {
                host.run("v.src = '/replacement.mp4'; check(!v.seeking)")
                host.answer(1)
                host.state.ready = 3
                host.answer(2)
            }
            host.pump()
            host.run("check(!v.seeking && completed === 0)")
            if mode == "error" { host.run("check(v.error.code === 2)") }
            host.finish()
            XCTAssertTrue(host.jobs.isEmpty)
        }
    }

    func testInitialMutedAttributeSuppliesZeroGain() {
        let host = Host()
        host.run("v.setAttribute('muted', ''); check(v.muted && v.defaultMuted); v.play().catch(() => {})")
        host.answer(0)
        host.pump()
        XCTAssertEqual(host.gains, [0])
        host.finish()
    }

    func testNativeVideoSnapshotsKeepPendingInputSeparateFromConsumptionAndReadiness() {
        let host = Host(), bytes = fragmentedInput(24)
        host.appendLimit = 0
        host.state.inputPending = 65536
        host.run(#"""
            var snapshots = [], originalIterator = Array.prototype[Symbol.iterator];
            Array.prototype[Symbol.iterator] = function () {
                if (this.length === 10 && this[2] === 64 && this[3] === 48 && typeof this[5] === 'boolean')
                    snapshots.push(this.slice());
                return originalIterator.call(this);
            };
            v.play().then(() => results.push('played'), e => results.push(e.name));
            """#)
        host.answer(0, bytes: bytes)
        host.pump()
        host.run(#"""
            check(snapshots.length > 0);
            check(snapshots.every(s => s[8] === 0 && s[9] === 65536));
            var blockedSnapshot = snapshots.at(-1);
            snapshots.length = 0;
            """#)
        XCTAssertTrue(host.accepted.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)

        host.appendLimit = 7
        host.state.inputPending = 17
        for _ in 0..<4 { host.pump() }
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertEqual(host.finishedInputs, [bytes])
        host.run(#"""
            check(snapshots.some(s => s[8] === 7 && s[9] === 17));
            check(snapshots.some(s => s[8] === 0 && s[9] === 17));
            check(snapshots.every(s => s[9] === 17));
            check(blockedSnapshot[8] === 0 && blockedSnapshot[9] === 65536);
            snapshots.length = 0;
            """#)

        host.state.inputPending = 0
        host.pump()
        host.run(#"""
            check(snapshots.length > 0 && snapshots.every(s => s[8] === 0 && s[9] === 0));
            check(v.readyState === 1 && !v.ended && results.length === 0);
            check(!events.includes('loadeddata') && !events.includes('playing'));
            Array.prototype[Symbol.iterator] = originalIterator;
            """#)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }



    func testMediaSourceAttachmentAndReplacement() {
        let host = Host()
        host.run(#"""
            var source = new MediaSource(), url = URL.createObjectURL(source), sourceEvents = [];
            source.onsourceopen = () => sourceEvents.push('open');
            source.onsourceclose = () => sourceEvents.push('close');
            check(source.readyState === 'closed' && Number.isNaN(source.duration));
            check(source.sourceBuffers.length === 0 && [...source.activeSourceBuffers].length === 0);
            check(!MediaSource.isTypeSupported('video/mp4; codecs="avc1.42E01E"'));
            function throwsName(call, name) { var caught = ''; try { call(); } catch (e) { caught = e.name; } check(caught === name); }
            throwsName(() => source.addSourceBuffer(), 'TypeError');
            throwsName(() => source.addSourceBuffer('video/mp4'), 'InvalidStateError');
            v.src = url;
            check(source.readyState === 'closed' && sourceEvents.length === 0);
            """#)
        host.pump()
        host.run(#"""
            check(source.readyState === 'open' && sourceEvents.join() === 'open');
            check(v.currentSrc === url && v.readyState === 0);
            throwsName(() => source.addSourceBuffer('video/mp4'), 'NotSupportedError');
            v.src = '';
            check(source.readyState === 'closed');
            v.src = url;
            """#)
        host.pump()
        host.run("check(source.readyState === 'open' && sourceEvents.join() === 'open,close,open'); v.src = '/replacement.mp4'; check(source.readyState === 'closed')")
        host.pump()
        host.run("check(sourceEvents.join() === 'open,close,open,close')")
        XCTAssertEqual(host.requests.map { $0.1 }, ["https://example.test/replacement.mp4"])
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertTrue(host.opened.isEmpty)
    }

    func testMediaSourceStaleOpenIsCancelled() {
        let host = Host()
        host.run("var source = new MediaSource(), seen = []; source.onsourceopen = () => seen.push('open'); v.src = URL.createObjectURL(source); v.src = ''")
        host.pump()
        host.run("check(source.readyState === 'closed' && seen.length === 0)")
        XCTAssertTrue(host.requests.isEmpty)
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testMediaSourceDuplicateAttachmentPreservesOwner() {
        let host = Host()
        host.run("var source = new MediaSource(), url = URL.createObjectURL(source), other = document.createElement('video'), opens = 0; source.onsourceopen = () => opens++; v.src = url; other.src = url")
        host.pump()
        host.run("check(source.readyState === 'open' && opens === 1 && v.error === null); check(other.error.code === 4); v.src = ''; other.src = url")
        host.pump()
        host.run("check(source.readyState === 'open' && opens === 2 && other.error === null)")
        XCTAssertTrue(host.requests.isEmpty)
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testMediaSourceRevocationBeforeAndAfterAttachment() {
        let host = Host()
        host.run("var source = new MediaSource(), url = URL.createObjectURL(source); v.src = url; URL.revokeObjectURL({ toString() { return url; } })")
        host.pump()
        host.run("check(source.readyState === 'open' && v.error === null); v.src = ''; v.src = url")
        host.pump()
        host.run("check(source.readyState === 'closed' && v.error !== null); var fresh = new MediaSource(), gone = URL.createObjectURL(fresh); URL.revokeObjectURL(gone); v.src = gone")
        host.pump()
        host.run("check(fresh.readyState === 'closed' && v.error !== null)")
        XCTAssertTrue(host.requests.isEmpty)
    }

    func testMediaSourceMissingHostDoesNotAttach() {
        let host = Host(supported: false)
        host.run("var source = new MediaSource(), opens = 0; source.onsourceopen = () => opens++; v.src = URL.createObjectURL(source); v.play().catch(e => results.push(e.name))")
        host.pump()
        host.run("check(source.readyState === 'closed' && opens === 0 && v.error.code === 4); check(results.join() === 'NotSupportedError')")
        XCTAssertTrue(host.requests.isEmpty)
    }

    func testMediaSourceURLsAreNotBlobPayloads() {
        let host = Host()
        host.run(#"""
            var sourceURL = URL.createObjectURL(new MediaSource()), blobURL = URL.createObjectURL(new Blob(['fixture'], {type:'text/plain'}));
            var invalid = 0;
            for (const value of [null, undefined, {}, 'text']) { try { URL.createObjectURL(value); } catch (e) { if (e.name === 'TypeError') invalid++; } }
            check(invalid === 4);
            fetch(blobURL).then(r => r.text()).then(text => results.push(text));
            fetch(sourceURL).then(() => results.push('wrong'), e => results.push(e.name));
            var image = new Image(); image.src = sourceURL; check(image.src === sourceURL);
            image.src = blobURL; check(image.src.startsWith('data:text/plain;base64,'));
            var workerURL = URL.createObjectURL(new Blob([`onmessage = e => {
                var answer = [];
                for (const url of e.data) { try { importScripts(url); answer.push('loaded'); } catch (e) { answer.push(e.name); } }
                postMessage(answer.join());
            }`]));
            var worker = new Worker(workerURL);
            worker.onmessage = e => results.push(e.data);
            var scriptURL = URL.createObjectURL(new Blob(['self.fixture = 1'])), revoked = URL.createObjectURL(new Blob(['self.fixture = 2']));
            URL.revokeObjectURL(revoked);
            worker.postMessage([scriptURL, sourceURL, revoked]);
            """#)
        host.pump()
        host.run("check(results.includes('fixture') && results.includes('TypeError')); check(results.includes('loaded,NetworkError,NetworkError')); worker.terminate()")
        XCTAssertTrue(host.requests.isEmpty)
    }

    func testMissingHostRejectsWithoutFetching() {
        let host = Host(supported: false)
        host.run("check(v.paused && v.readyState === 0 && Number.isNaN(v.duration)); check(v.canPlayType('video/mp4') === ''); v.play().then(() => results.push('wrong'), e => results.push(e.name))")
        host.pump()
        host.run("check(results.join() === 'NotSupportedError'); check(v.error.code === 4 && v.paused && events.includes('error'))")
        XCTAssertTrue(host.requests.isEmpty)
    }
    func testVideoCapabilitiesAreConservativeAndDoNotStartPlayback() {
        let host = Host()
        host.run(#"""
            for (const type of ['video/mp4', ' VIDEO/MP4 ', 'video/mp4; codecs="avc1"',
                'video/mp4; codecs="avc1.42E01E"', 'video/mp4;codecs=avc1.640028',
                'video/mp4; CODECS = " hvc1.1.6.L93.B0 "', 'video/mp4;codecs=hvc1',
                'video/mp4; codecs="avc1.42001E, mp4a.40.2"',
                'video/mp4; codecs=" mp4a.40.2 , hvc1.1.6.L93.B0 "']) {
                check(v.canPlayType(type) === 'maybe');
            }
            for (const type of ['', 'video/webm', 'audio/mp4', 'application/octet-stream',
                'video/mp4x', 'video/mp4; codecs=""', 'video/mp4; codecs="avc1.bad"',
                'video/mp4; codecs="avc1.42E01E, mp4a.40.5"', 'video/mp4; codecs="mp4a.40.2"',
                'video/mp4; codecs="avc1.42E01E, opus"', 'video/mp4; codecs="avc1.42E01E,"',
                'video/mp4; codecs=",avc1.42E01E"', 'video/mp4; codecs="avc1.42E01E, ,mp4a.40.2"',
                'video/mp4; codecs="vp09.00.10.08"', 'video/mp4; codecs="av01.0.04M.08"',
                'video/mp4; codecs="avc3.42E01E"', 'video/mp4; codecs="hev1.1.6.L93.B0"',
                'video/mp4; codecs="AVC1.42E01E"', 'video/mp4; codecs="avc1',
                'video/mp4; codecs="avc1"; codecs="mp4a.40.2"']) {
                check(v.canPlayType(type) === '');
            }
            check(v.canPlayType({ toString() { return 'video/mp4'; } }) === 'maybe');
            check(v.paused && v.networkState === 0 && v.readyState === 0 && v.currentSrc === '');
            check(events.length === 0);
            """#)
        XCTAssertTrue(host.requests.isEmpty)
        XCTAssertTrue(host.operations.isEmpty)
        XCTAssertTrue(host.jobs.isEmpty)
        host.run(#"""
            const choices = [['video/webm; codecs="vp9"', '/unsupported.webm'],
                ['video/mp4; codecs="avc1.640028"', '/selected.mp4']];
            const choice = choices.find(one => v.canPlayType(one[0]));
            check(choice[1] === '/selected.mp4'); v.src = choice[1];
            v.play().catch(e => results.push(e.name));
            """#)
        XCTAssertEqual(host.requests.count, 1)
        XCTAssertEqual(host.requests.first?.1, "https://example.test/selected.mp4")
        host.state.ready = 3
        host.answer(0)
        host.pump()
        host.run("check(v.readyState === 3 && events.includes('playing'))")
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testVideoCapabilitiesWithoutHostStayUnavailable() {
        let host = Host(supported: false)
        host.run(#"""
            for (const type of ['video/mp4', 'video/mp4;codecs=avc1.42E01E',
                'video/mp4;codecs=hvc1.1.6.L93.B0']) check(v.canPlayType(type) === '');
            check(v.paused && v.networkState === 0 && v.readyState === 0 && v.error === null);
            check(events.length === 0);
            """#)
        XCTAssertTrue(host.requests.isEmpty)
        XCTAssertTrue(host.operations.isEmpty)
        XCTAssertTrue(host.jobs.isEmpty)
    }



    func testTimeUpdatesAreCoalescedAndKeepCurrentPosition() {
        let host = Host()
        host.state.ready = 3
        host.run("var updates = []; v.ontimeupdate = () => updates.push([performance.now(), v.currentTime]); v.play().catch(() => {})")
        host.answer(0)
        host.pump()
        for tick in 1...20 {
            host.state.position = Double(tick) / 60
            host.run("v.play().catch(() => {})")
        }
        host.run("check(v.currentTime === 20 / 60); check(updates.length === 0)")
        host.pump()
        host.run("check(updates.length === 1 && updates[0][1] === 20 / 60)")
        for tick in 1...60 {
            host.state.position = Double(tick + 20) / 60
            host.run("v.play().catch(() => {})")
            host.pump()
        }
        host.run("check(updates.length > 1 && updates.length < 61); check(v.currentTime === 80 / 60); check(updates.every((one, i) => !i || one[0] - updates[i - 1][0] >= 200)); updates.length = 0; v.pause()")
        host.pump()
        host.run("check(updates.length === 1 && events.at(-1) === 'pause'); updates.length = 0; v.play().catch(() => {})")
        host.state.position = 2; host.state.ended = 1; host.state.paused = 1
        host.pump()
        host.run("check(updates.length === 1 && updates[0][1] === 2 && v.ended); check(events.at(-1) === 'ended')")
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testQueuedTimeUpdateDoesNotSurviveSourceReplacement() {
        let host = Host()
        host.state.ready = 3
        host.run("var updates = 0; v.ontimeupdate = () => updates++; v.play().catch(() => {})")
        host.answer(0)
        host.pump()
        host.state.position = 0.5
        host.run("v.play().catch(() => {}); v.src = '/replacement.mp4'; v.play().catch(() => {})")
        host.pump()
        host.run("check(updates === 0 && v.currentTime === 0)")
        host.state.position = 0.25
        host.answer(1)
        host.pump()
        host.run("check(updates === 1 && v.currentTime === 0.25)")
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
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
    // Routing boxes only; the guest integration test supplies valid encoded H.264/HEVC.
    private func fragmentedInput(_ payload: Int = 24) -> [UInt8] {
        [0, 0, 0, 8, 109, 111, 111, 118, 0, 0, 0, 8, 109, 111, 111, 102] +
            (0..<payload).map { UInt8(truncatingIfNeeded: $0) }
    }

    func testFragmentInputRetriesExactSuffixAndFinishesOnce() {
        let host = Host(), bytes = fragmentedInput(140000)
        host.appendLimit = 0
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, bytes: bytes)
        host.pump()
        XCTAssertEqual(host.operations.filter { $0 == ScriptVideoOpenStream }.count, 1)
        XCTAssertTrue(host.opened.isEmpty)
        XCTAssertGreaterThan(host.appended.count, 1)
        XCTAssertTrue(host.appended.allSatisfy { $0 == Array(bytes.prefix(65536)) })
        XCTAssertTrue(host.accepted.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        let retried = host.appended.count
        host.appendLimit = 10000
        for _ in 0..<8 { host.pump() }
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertEqual(host.finishedInputs, [bytes])
        var offset = 0
        for part in host.appended.dropFirst(retried) {
            XCTAssertLessThanOrEqual(part.count, 65536)
            XCTAssertEqual(part, Array(bytes[offset..<min(bytes.count, offset + 65536)]))
            offset += min(part.count, 10000)
        }
        XCTAssertEqual(offset, bytes.count)
        host.pump()
        XCTAssertEqual(host.finishedInputs.count, 1)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testBufferedFragmentInputUsesBoundedBurstsAndStopsOnBackpressure() {
        for limit in [65536, 10000, 0] {
            let host = Host(), bytes = fragmentedInput(300000)
            host.appendLimit = limit
            host.run("v.play().catch(e => results.push(e.name))")
            host.answer(0, bytes: bytes)
            host.pump()
            let polls = host.operations.indices.filter { host.operations[$0] == ScriptVideoPoll }
            XCTAssertGreaterThan(polls.count, 1)
            if polls.count > 1 {
                let first = host.operations[(polls[0] + 1)..<polls[1]]
                XCTAssertEqual(first.filter { $0 == ScriptVideoAppend }.count, limit == 65536 ? 4 : 1)
            }
            for (start, end) in zip(polls, polls.dropFirst()) {
                XCTAssertLessThanOrEqual(host.operations[(start + 1)..<end].filter { $0 == ScriptVideoAppend }.count, 4)
            }
            if limit == 0 {
                XCTAssertTrue(host.accepted.isEmpty)
                XCTAssertTrue(host.finishedInputs.isEmpty)
                XCTAssertTrue(host.appended.allSatisfy { $0 == Array(bytes.prefix(65536)) })
                host.run("v.pause()")
                let writes = host.appended.count
                host.pump()
                XCTAssertEqual(host.appended.count, writes)
                host.appendLimit = 65536
                host.run("v.play().catch(() => {})")
            }
            for _ in 0..<10 { host.pump() }
            XCTAssertEqual(host.accepted, bytes)
            XCTAssertEqual(host.finishedInputs, [bytes])
            XCTAssertTrue(host.appended.allSatisfy { $0.count <= 65536 })
            host.finish()
            XCTAssertTrue(host.jobs.isEmpty)
        }
    }

    func testFragmentInputPauseReplacementAndTeardown() {
        let host = Host(), bytes = fragmentedInput()
        host.appendLimit = 0; host.state.ready = 3
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, bytes: bytes)
        host.pump()
        host.run("v.pause()")
        let writes = host.appended.count
        host.pump()
        XCTAssertEqual(host.appended.count, writes)
        host.appendLimit = 65536
        host.run("v.play().catch(() => {})")
        host.pump()
        XCTAssertEqual(host.finishedInputs, [bytes])
        host.appendLimit = 0
        host.run("v.src = '/next.mp4'; v.play().catch(() => {})")
        host.answer(1, bytes: bytes)
        host.pump()
        host.run("v.src = '/replacement.mp4'; v.play().catch(() => {})")
        let stoppedWrites = host.appended.count
        host.answer(2, bytes: [4, 5, 6])
        host.pump()
        XCTAssertEqual(host.appended.count, stoppedWrites)
        XCTAssertEqual(host.opened, [[4, 5, 6]])
        XCTAssertEqual(host.finishedInputs.count, 1)
        host.run("v.src = '/last.mp4'; v.play().catch(() => {})")
        host.answer(3, bytes: bytes)
        host.pump()
        XCTAssertEqual(host.jobs.count, 1)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testFragmentInputFailureAndInvalidConsumptionClose() {
        let host = Host(), bytes = fragmentedInput()
        host.invalidConsumption = true
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, bytes: bytes)
        host.pump()
        host.run("check(v.error.code === 3 && results.join() === 'NotSupportedError')")
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.invalidConsumption = false; host.failsAppend = true
        host.run("v.load(); v.play().catch(() => {})")
        host.answer(1, bytes: bytes)
        host.pump()
        XCTAssertTrue(host.jobs.isEmpty)
        host.failsAppend = false; host.failsFinish = true
        host.run("v.load(); v.play().catch(() => {})")
        host.answer(2, bytes: bytes)
        host.pump()
        XCTAssertTrue(host.jobs.isEmpty)
        host.run("check(v.error.code === 3 && v.paused)")
        XCTAssertTrue(host.finishedInputs.isEmpty)
    }
    func testPhasedFragmentOpensBeforeEOFAndBackpressuresReads() {
        let host = Host(streaming: true), bytes = fragmentedInput(80)
        host.appendLimit = 0
        host.run("v.play().catch(e => results.push(e.name))")
        XCTAssertEqual(host.streamingRequests, [true])
        XCTAssertTrue(host.pulls.isEmpty)
        host.answer(0, phase: ScriptFetchHeaders)
        XCTAssertEqual(host.pulls.count, 1)
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes.prefix(11)))
        XCTAssertFalse(host.operations.contains(ScriptVideoOpenStream))
        XCTAssertEqual(host.pulls.count, 2)
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes[11..<32]))
        XCTAssertEqual(host.operations.filter { $0 == ScriptVideoOpenStream }.count, 1)
        XCTAssertTrue(host.opened.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        XCTAssertTrue(host.accepted.isEmpty)
        XCTAssertFalse(host.appended.isEmpty)
        XCTAssertTrue(host.appended.allSatisfy { $0 == Array(bytes.prefix(32)) })
        XCTAssertEqual(host.pulls.count, 2)
        host.appendLimit = 7
        for _ in 0..<3 { host.pump() }
        XCTAssertEqual(host.accepted, Array(bytes.prefix(32)))
        XCTAssertEqual(host.pulls.count, 3)
        host.pump()
        XCTAssertEqual(host.pulls.count, 3)
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes.dropFirst(32)))
        for _ in 0..<4 { host.pump() }
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertEqual(host.pulls.count, 4)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.answer(0, phase: ScriptFetchEnd)
        host.pump()
        XCTAssertEqual(host.finishedInputs, [bytes])
        XCTAssertEqual(host.pulls.count, 4)
    }
    func testPhasedFragmentProbeCrossingLimitOpensBeforeEOF() {
        let host = Host(streaming: true)
        var bytes = [UInt8](repeating: 0, count: 230000)
        var size = UInt32(bytes.count).bigEndian
        withUnsafeBytes(of: &size) { bytes.replaceSubrange(0..<4, with: $0) }
        bytes.replaceSubrange(4..<8, with: [102, 114, 101, 101]) // free
        bytes += fragmentedInput(100000)
        host.appendLimit = 0
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, phase: ScriptFetchHeaders)
        for start in stride(from: 0, to: 200000, by: 65536) {
            host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes[start..<min(start + 65536, 200000)]))
        }
        XCTAssertFalse(host.operations.contains(ScriptVideoOpenStream))
        let end = 200000 + 65536
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes[200000..<end]))
        XCTAssertEqual(host.operations.filter { $0 == ScriptVideoOpenStream }.count, 1)
        XCTAssertTrue(host.opened.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        XCTAssertTrue(host.accepted.isEmpty)
        let pulls = host.pulls.count
        host.pump()
        XCTAssertEqual(host.pulls.count, pulls)
        host.appendLimit = 65536
        for _ in 0..<3 { host.pump() }
        XCTAssertEqual(host.accepted, Array(bytes.prefix(end)))
        XCTAssertEqual(host.pulls.count, pulls + 1)
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes.dropFirst(end)))
        host.pump()
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.answer(0, phase: ScriptFetchEnd)
        XCTAssertEqual(host.finishedInputs, [bytes])
        XCTAssertTrue(host.opened.isEmpty)
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testPhasedProbeReusesCapacityAcrossSmallChunks() {
        let host = Host(streaming: true)
        var bytes = [UInt8](repeating: 0, count: 131072)
        var size = UInt32(bytes.count).bigEndian
        withUnsafeBytes(of: &size) { bytes.replaceSubrange(0..<4, with: $0) }
        bytes.replaceSubrange(4..<8, with: [102, 114, 101, 101]) // free
        bytes += fragmentedInput(80)
        host.run("var OriginalBytes = Uint8Array, probeAllocations = 0; globalThis.Uint8Array = class extends OriginalBytes { constructor(...args) { super(...args); if (typeof args[0] === 'number' && args[0] > 4096) probeAllocations++; } }; v.play().catch(e => results.push(e.name))")
        host.answer(0, phase: ScriptFetchHeaders)
        for start in stride(from: 0, to: bytes.count, by: 4096) {
            host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes[start..<min(start + 4096, bytes.count)]))
            if start < 131072 { XCTAssertFalse(host.operations.contains(ScriptVideoOpenStream)) }
        }
        XCTAssertEqual(host.operations.filter { $0 == ScriptVideoOpenStream }.count, 1)
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.run("check(probeAllocations <= 8); globalThis.Uint8Array = OriginalBytes")
        host.answer(0, phase: ScriptFetchEnd)
        XCTAssertEqual(host.finishedInputs, [bytes])
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
    }

    func testLongPhasedVideoInputUnderScriptMemoryLimit() {
        let host = Host(streaming: true)
        host.state.ready = 3
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, phase: ScriptFetchHeaders)
        let request = host.requests[0].0
        var delivered = 0
        for chunk in 0..<640 {
            var bytes = (0..<65536).map { UInt8(truncatingIfNeeded: $0 + chunk) }
            if chunk == 0 { bytes.replaceSubrange(0..<16, with: fragmentedInput(0)) }
            let pulls = host.pulls.count
            XCTAssertEqual(pulls, chunk + 1)
            XCTAssertEqual(host.pulls.last, request)
            let paused = chunk % 64 == 63, blocked = chunk % 32 == 31
            if paused { host.run("v.pause()") }
            host.appendLimit = blocked ? 0 : 65536
            host.answer(0, phase: ScriptFetchPart, bytes: bytes)
            if blocked {
                XCTAssertTrue(host.accepted.isEmpty)
                XCTAssertEqual(host.pulls.count, pulls)
                if paused { XCTAssertTrue(host.appended.isEmpty) }
                else {
                    XCTAssertFalse(host.appended.isEmpty)
                    XCTAssertTrue(host.appended.allSatisfy { $0 == bytes })
                }
                host.appendLimit = 65536
                if paused { host.run("v.play().catch(e => results.push(e.name))") }
                host.pump()
            }
            XCTAssertEqual(host.accepted, bytes, "chunk \(chunk)")
            XCTAssertEqual(host.pulls.count, pulls + 1)
            XCTAssertTrue(host.finishedInputs.isEmpty)
            XCTAssertTrue(host.opened.isEmpty)
            XCTAssertEqual(host.jobs.count, 1)
            delivered += host.accepted.count
            // The recorder must not retain the stream whose script-side lifetime is under test.
            host.accepted.removeAll(keepingCapacity: true)
            host.appended.removeAll(keepingCapacity: true)
            host.operations.removeAll(keepingCapacity: true)
            host.notes.removeAll(keepingCapacity: true)
        }
        XCTAssertEqual(delivered, 40 << 20)
        host.answer(0, phase: ScriptFetchEnd)
        host.pump()
        XCTAssertEqual(host.finishedInputs, [[]])
        XCTAssertEqual(host.pulls.count, 641)
        host.run("check(!v.error && results.length === 0)")
        let closes = host.closes
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertEqual(host.closes, closes + 1)
        print("LONG_VIDEO_SCRIPT delivered_bytes=\(delivered) chunks=640 script_memory_limit=33554432 backpressure_pause_eof_cleanup=OK")
    }


    func testPhasedFragmentPausePendingReadReplacementAndTeardown() {
        let host = Host(streaming: true), bytes = fragmentedInput()
        host.state.ready = 3
        host.run("v.play().catch(() => {})")
        host.answer(0, phase: ScriptFetchHeaders)
        host.answer(0, phase: ScriptFetchPart, bytes: bytes)
        XCTAssertEqual(host.accepted, bytes)
        XCTAssertEqual(host.pulls.count, 2)
        host.run("v.pause()")
        let writes = host.appended.count
        host.answer(0, phase: ScriptFetchPart, bytes: [41, 42, 43])
        XCTAssertEqual(host.appended.count, writes)
        XCTAssertEqual(host.pulls.count, 2)
        host.run("v.play().catch(() => {})")
        host.pump()
        XCTAssertEqual(host.accepted, bytes + [41, 42, 43])
        XCTAssertEqual(host.pulls.count, 3)
        host.run("v.src = '/replacement.mp4'; v.play().catch(() => {})")
        XCTAssertTrue(host.cancelled.contains(host.requests[0].0))
        let replacedWrites = host.appended.count
        host.answer(0, phase: ScriptFetchPart, bytes: [99])
        host.answer(0, phase: ScriptFetchEnd)
        XCTAssertEqual(host.appended.count, replacedWrites)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.answer(1, phase: ScriptFetchHeaders)
        host.answer(1, phase: ScriptFetchPart, bytes: bytes)
        XCTAssertEqual(host.accepted, bytes)
        let closes = host.closes, cancellations = host.cancelled
        host.finish()
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertEqual(host.closes, closes + 1)
        // Main.c ends native requests before endScripts; this host exercises only script teardown.
        XCTAssertEqual(host.cancelled, cancellations)
    }

    func testPhasedProbePauseAndOrdinaryFallbackWaitForEOF() {
        let host = Host(streaming: true), bytes = fragmentedInput()
        host.run("v.play().catch(() => {})")
        host.answer(0, phase: ScriptFetchHeaders)
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes.prefix(5)))
        host.run("v.pause()")
        host.answer(0, phase: ScriptFetchPart, bytes: Array(bytes.dropFirst(5)))
        XCTAssertFalse(host.operations.contains(ScriptVideoOpenStream))
        XCTAssertEqual(host.pulls.count, 2)
        host.run("v.play().catch(() => {})")
        host.pump()
        XCTAssertEqual(host.accepted, bytes)
        host.answer(0, phase: ScriptFetchEnd)
        XCTAssertEqual(host.finishedInputs, [bytes])
        host.run("v.src = '/ordinary.mp4'; v.play().catch(() => {})")
        host.answer(1, phase: ScriptFetchHeaders)
        let ordinary: [UInt8] = [0, 0, 0, 8, 109, 100, 97, 116, 1, 2, 3]
        host.answer(1, phase: ScriptFetchPart, bytes: Array(ordinary.prefix(8)))
        host.answer(1, phase: ScriptFetchPart, bytes: Array(ordinary.dropFirst(8)))
        XCTAssertTrue(host.opened.isEmpty)
        host.answer(1, phase: ScriptFetchEnd)
        XCTAssertEqual(host.opened, [ordinary])
    }

    func testPhasedTransportAndAppendFailuresCancelInput() {
        let host = Host(streaming: true), bytes = fragmentedInput()
        host.run("v.play().catch(e => results.push(e.name))")
        host.answer(0, phase: ScriptFetchHeaders)
        host.answer(0, phase: ScriptFetchPart, bytes: bytes)
        host.answer(0, phase: ScriptFetchEnd, status: -1)
        host.run("check(v.error.code === 2 && v.paused && results.join() === 'NotSupportedError')")
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertTrue(host.finishedInputs.isEmpty)
        host.failsAppend = true
        host.run("v.load(); v.play().catch(() => {})")
        host.answer(1, phase: ScriptFetchHeaders)
        host.answer(1, phase: ScriptFetchPart, bytes: bytes)
        host.run("check(v.error.code === 3 && v.paused)")
        XCTAssertTrue(host.jobs.isEmpty)
        XCTAssertTrue(host.cancelled.contains(host.requests[1].0))
        let writes = host.appended.count
        host.answer(1, phase: ScriptFetchPart, bytes: [99])
        host.answer(1, phase: ScriptFetchEnd)
        XCTAssertEqual(host.appended.count, writes)
        XCTAssertTrue(host.finishedInputs.isEmpty)
    }



    func testFragmentDetectionSkipsPayloadAndChecksBoxBounds() {
        let host = Host()
        let ordinary: [[UInt8]] = [
            [0, 0, 0, 16, 102, 114, 101, 101, 0, 0, 0, 8, 109, 111, 111, 102],
            [0, 0, 0, 32, 109, 111, 111, 102],
            [0, 0, 0, 1, 109, 111, 111, 102],
            [0, 0, 0, 8, 109, 100, 97, 116] + fragmentedInput()
        ]
        for (index, bytes) in ordinary.enumerated() {
            host.run("v.load()")
            host.answer(index, bytes: bytes)
            host.pump()
        }
        XCTAssertEqual(host.opened, ordinary)
        XCTAssertFalse(host.operations.contains(ScriptVideoOpenStream))
        let extended: [UInt8] = [0, 0, 0, 1, 102, 114, 101, 101, 0, 0, 0, 0, 0, 0, 0, 16] + fragmentedInput()
        host.run("v.load()")
        host.answer(ordinary.count, bytes: extended)
        host.pump()
        XCTAssertEqual(host.finishedInputs, [extended])
    }
}
