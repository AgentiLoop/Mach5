import AppKit
import Network
import XCTest
@testable import Mach5Core
@testable import Mach5Web

/// The Browser: with a page made up by the test, and with a real one from a small web server.
final class BrowserTests: DesktopTestCase {
    /// The window's address and page, from the window's corner.
    private let toolbar = 32 + 44

    private func startBrowser(_ address: String, _ computer: Mach5Computer) throws {
        try computer.typeOnKeyboard("/Apps/Browser '\(address)' &\n")
        try computer.run(Mach5Computer.coreFrequency)
    }

    /// The topmost window that is not one of the first three programs'.
    private func browser(_ computer: Mach5Computer) throws -> ListedWindow {
        try XCTUnwrap(try windows(computer).first { !["Clock", "Monitor", "Terminal"].contains($0.title) }, "there is no Browser")
    }

    // MARK: A page made up by the test

    func testThePictureKeysAndClicksGoThroughThePorthole() throws {
        let computer = try startedComputer()
        var views: [PortholeView] = [], heard: [PortholeMessage] = [], closed = 0
        computer.porthole.onOpen = { view in
            views.append(view)
            view.onMessage = { heard.append($0) }
            view.onClose = { closed += 1 }
        }
        try startBrowser("example.org", computer)
        let window = try browser(computer), width = window.width, height = window.height - toolbar
        XCTAssertEqual(views.count, 1)
        XCTAssertEqual(heard.first?.kind, .setSize)
        XCTAssertEqual([heard.last { $0.kind == .setSize }?.width, heard.last { $0.kind == .setSize }?.height], [width, height])
        XCTAssertEqual(heard.first { $0.kind == .go }?.text, "example.org")

        // A picture where every pixel tells its place, then a change of a few of them.
        var pixels: [UInt8] = []
        for y in 0..<height { for x in 0..<width { pixels += [0xFF, UInt8(x & 255), UInt8(y & 255), 77] as [UInt8] } }
        func shown() -> [UInt8] { part(picture(computer), x: window.x + 40, y: window.y + toolbar + 60, width: 500, height: 300) }
        func wanted() -> [UInt8] {
            var result: [UInt8] = []
            for row in 60..<360 { result += pixels[(row * width + 40) * 4 ..< (row * width + 540) * 4] }
            return result
        }
        /// The first few places, in the page, where the colors are not the same.
        func differences(_ one: [UInt8], _ other: [UInt8]) -> [String] {
            guard one.count == other.count else { return ["\(one.count) bytes, not \(other.count)"] }
            let places = (0..<one.count / 4).filter { index in (1...3).contains { one[index * 4 + $0] != other[index * 4 + $0] } }
            return places.prefix(4).map { "\(40 + $0 % 500),\(60 + $0 / 500): \(one[$0 * 4 + 1 ..< $0 * 4 + 4]) not \(other[$0 * 4 + 1 ..< $0 * 4 + 4])" } + (places.count > 4 ? ["\(places.count) in all"] : [])
        }
        computer.input.movePointer(x: 2, y: 790) // out of the picture
        XCTAssertTrue(views[0].show(pixels, width: width, height: height))
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertEqual(differences(shown(), wanted()), [])
        for place in [(100, 100), (101, 100), (300, 222)] { let index = (place.1 * width + place.0) * 4 + 1; pixels[index] ^= 0xFF }
        XCTAssertTrue(views[0].show(pixels, width: width, height: height))
        XCTAssertFalse(views[0].show(pixels, width: width, height: height), "the same picture was news")
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertEqual(differences(shown(), wanted()), [])

        views[0].post(PortholeMessage(.title, body: Data("A page".utf8)))
        views[0].post(PortholeMessage(.address, body: Data("https://example.org/first".utf8)))
        try computer.run(Mach5Computer.coreFrequency / 5)
        XCTAssertEqual(try browser(computer).title, "A page")

        heard.removeAll()
        try doubleClick((window.x + 200, window.y + toolbar + 90), computer)
        XCTAssertEqual(heard.filter { $0.kind == .buttonDown }.map { [$0.x, $0.y, Int($0.value)] }, [[200, 90, 1], [200, 90, 2]])
        XCTAssertEqual(heard.filter { $0.kind == .buttonUp }.count, 2)
        try computer.typeOnKeyboard("aB")
        XCTAssertEqual(heard.filter { $0.kind == .key }.map(\.text), ["a", "B"])
        computer.input.scroll(lines: 5)
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(heard.last?.kind, .scroll)
        XCTAssertEqual(heard.last?.value, 5)

        // The address: the first letter replaces it, Escape brings it back.
        heard.removeAll()
        func lightPixels() -> Int {
            let field = part(picture(computer), x: window.x + 160, y: window.y + 32 + 10, width: 300, height: 24)
            return (0..<field.count / 4).filter { field[$0 * 4 + 1] > 200 && field[$0 * 4 + 2] > 200 && field[$0 * 4 + 3] > 200 }.count
        }
        let lightBefore = lightPixels()
        try press(0x0F, command: true, computer)
        XCTAssertGreaterThan(lightBefore, 50)
        XCTAssertGreaterThan(lightPixels(), lightBefore / 2, "the selection covers the address")
        try computer.typeOnKeyboard("mach5.test/x\n")
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(heard.map(\.kind), [.go])
        XCTAssertEqual(heard.first?.text, "mach5.test/x")

        // A double click takes the whole address, also while it is being typed.
        for typedBefore in ["", "more"] {
            heard.removeAll()
            if !typedBefore.isEmpty {
                try press(0x0F, command: true, computer)
                try computer.typeOnKeyboard(typedBefore)
                try computer.run(Mach5Computer.coreFrequency)
            }
            try doubleClick((window.x + 200, window.y + 32 + 20), computer)
            try computer.typeOnKeyboard("mach5.test/y\n")
            try computer.run(Mach5Computer.coreFrequency / 10)
            XCTAssertEqual(heard.filter { $0.kind == .go }.map(\.text), ["mach5.test/y"])
        }

        // Text both ways, longer than one message.
        let long = String(repeating: "0123456789", count: 1000)
        views[0].post(.copiedText, parts: Data(long.utf8))
        try computer.run(Mach5Computer.coreFrequency / 2)
        heard.removeAll()
        try press(0x19, command: true, computer)
        XCTAssertEqual(heard.filter { $0.kind == .insertText }.map(\.text).joined(), long)

        // A program that is killed takes its page along, and so does a restart.
        XCTAssertEqual(closed, 0)
        try press(0x1A, command: true, computer)
        XCTAssertEqual(closed, 1)
        try click(self.window("Terminal", computer).handle, computer)
        try startBrowser("again", computer)
        XCTAssertEqual(views.count, 2)
        let line = try output(of: "ps | grep Browser", computer).split(separator: "\n").first { $0.contains("asleep") }
        _ = try output(of: "kill -9 \(try XCTUnwrap(line?.split(separator: " ").first))", computer)
        XCTAssertEqual(closed, 2)
    }

    /// The signs on Back, Forward and Reload are in the middle of their buttons, and so is the one of Stop.
    func testTheSignsAreInTheMiddleOfTheirButtons() throws {
        for scale in [1, 2] {
            let computer = try startedComputer()
            var views: [PortholeView] = []
            computer.porthole.onOpen = { views.append($0) }
            if scale == 2 {
                _ = try output(of: "mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System displaySize '5120 2880'; sync", computer)
                computer.console.type("shutdown -r\n")
                for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
                try computer.run(Mach5Computer.coreFrequency * 3)
                try click(self.window("Terminal", computer).handle, computer)
            }
            XCTAssertEqual(computer.display.scale, scale)
            try startBrowser("example.org", computer)
            let window = try browser(computer)
            func check(_ name: String, _ left: Int) {
                let pixels = picture(computer), row = computer.display.width, width = 32 * scale, height = 28 * scale
                var columns: [Int] = [], rows: [Int] = [], look = ""
                for y in 0..<height {
                    for x in 0..<width {
                        let light = pixels[(((window.y + 32 + 8) * scale + y) * row + (window.x + left) * scale + x) * 4 + 1]
                        if light > 150 { columns.append(x); rows.append(y) }
                        look += light > 200 ? "#" : light > 150 ? "+" : light > 100 ? "." : " "
                    }
                    look += "\n"
                }
                let across = (columns.min() ?? 0) + (columns.max() ?? 0) + 1, down = (rows.min() ?? 0) + (rows.max() ?? 0) + 1
                XCTAssertGreaterThan(columns.count, 10 * scale, name)
                XCTAssertLessThanOrEqual(abs(across - width), scale, "\(name) at \(scale):\n\(look)")
                XCTAssertLessThanOrEqual(abs(down - height), scale, "\(name) at \(scale):\n\(look)")
            }
            for percent in [100, 50] {
                views.last?.post(PortholeMessage(.progress, value: UInt32(percent)))
                try computer.run(Mach5Computer.coreFrequency / 5)
                check("Back", 10)
                check("Forward", 46)
                check(percent == 100 ? "Reload" : "Stop", 82)
            }
            computer.discardProcessor()
        }
    }

    /// The bar goes to a new place in small steps, disappears at the end and starts at the left again.
    func testTheProgressBarGlides() throws {
        let computer = try startedComputer()
        var views: [PortholeView] = []
        computer.porthole.onOpen = { views.append($0) }
        try startBrowser("example.org", computer)
        let window = try browser(computer)
        func bar() -> Int {
            let row = part(picture(computer), x: window.x, y: window.y + 32 + 41, width: window.width, height: 1)
            return (0..<window.width).filter { Array(row[$0 * 4 + 1 ..< $0 * 4 + 4]) == [0x7B, 0x68, 0xEE] }.count
        }
        func places(after percent: UInt32) throws -> [Int] {
            views[0].post(PortholeMessage(.progress, value: percent))
            return try (0..<100).map { _ in try computer.run(Mach5Computer.coreFrequency / 100); return bar() }
        }
        XCTAssertEqual(bar(), 0)
        let first = try places(after: 80)
        XCTAssertEqual(first, first.sorted())
        XCTAssertGreaterThan(Set(first).count, 15, "\(first)")
        XCTAssertLessThan(zip(first, first.dropFirst()).map { $1 - $0 }.max() ?? 0, window.width / 4, "\(first)")
        XCTAssertEqual(first.last, window.width * 80 / 100)
        let end = try places(after: 100)
        XCTAssertGreaterThan(end.max() ?? 0, window.width * 98 / 100, "\(end)")
        XCTAssertEqual(end.last, 0)
        let next = try places(after: 10)
        XCTAssertLessThanOrEqual(next.max() ?? 0, window.width * 10 / 100, "\(next)")
        XCTAssertEqual(next.last, window.width * 10 / 100)
    }

    func testABoardWithoutAPortholeHasStrataSphere() throws {
        let computer = try startedComputer()
        let said = try output(of: "cat /dev/web", computer)
        XCTAssertTrue(said.contains("/dev/web: Device error"), said)
        _ = try output(of: "echo '<title>Mine</title>x' > /Home/a.html; chmod 644 /Home/a.html", computer)
        try startBrowser("/Home/a.html", computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try browser(computer).title, "Mine")
        XCTAssertTrue(try menuTitles(computer).contains("StrataSphere"))
        let running = try output(of: "ps", computer)
        XCTAssertFalse(running.split(separator: "\n").contains { $0.contains("Browser") && !$0.contains(" ended ") }, running)
    }

    func testAddresses() {
        func text(_ typed: String) -> String? { WebPages.address(typed)?.absoluteString }
        XCTAssertEqual(text("example.org/a"), "https://example.org/a")
        XCTAssertEqual(text(" http://example.org "), "http://example.org")
        XCTAssertEqual(text("power pc 750"), "https://duckduckgo.com/?q=power%20pc%20750")
        XCTAssertEqual(text("powerpc"), "https://duckduckgo.com/?q=powerpc")
        XCTAssertEqual(text(""), WebPages.home)
        // This Mac's files are out of reach.
        for typed in ["file:///etc/passwd", "FILE:///etc/passwd", "/etc/passwd"] { XCTAssertTrue(text(typed)?.hasPrefix("https://duckduckgo.com/?q=") == true, typed) }
        XCTAssertEqual(WebPages.plain("Caf\u{E9} \u{201C}x\u{201D}\n\u{2014}"), "Cafe \"x\" -")
    }

    // MARK: A real page

    private static let page = """
        <!DOCTYPE html><title>Start</title>
        <style>body { margin: 0; font: 16px sans-serif; height: 5000px } body > * { position: absolute; left: 20px; width: 200px; height: 30px; box-sizing: border-box }</style>
        <button style="top: 20px" onclick="document.title = 'Clicked'">Button</button>
        <input style="top: 70px" id="line" oninput="document.title = 'Typed ' + value">
        <select style="top: 120px" onchange="document.title = 'Chose ' + value"><option>one<option>two<option>three</select>
        <button style="top: 170px" onclick="document.title = confirm('Really?') ? 'Yes' : 'No'">Question</button>
        <a style="top: 220px" href="/file" download>File</a>
        <a style="top: 270px" href="/other" target="_blank">Other</a>
        <div style="top: 320px" onmouseenter="document.title = 'Over'">Hover</div>
        <a style="top: 370px" href="file:///etc/passwd">Secret</a>
        <script>addEventListener('scroll', () => document.title = 'Scrolled ' + scrollY)</script>
        """
    /// The ways pages have of copying.
    private static let copyPage = """
        <!DOCTYPE html><title>Start</title>
        <style>body { margin: 0; font: 16px sans-serif } body > * { position: absolute; left: 20px; width: 200px; height: 30px; box-sizing: border-box }</style>
        <button style="top: 20px" onclick="navigator.clipboard.writeText('from writeText').then(() => document.title = 'One', e => document.title = e.name)">1</button>
        <button style="top: 70px" onclick="navigator.clipboard.write([new ClipboardItem({ 'text/plain': new Blob(['from write'], { type: 'text/plain' }) })]).then(() => document.title = 'Two', e => document.title = e.name)">2</button>
        <button style="top: 120px" onclick="const t = document.createElement('textarea'); t.value = 'from a field'; document.body.append(t); t.select(); document.title = document.execCommand('copy') ? 'Three' : 'Failed'; t.remove()">3</button>
        <button style="top: 170px" onclick="getSelection().selectAllChildren(words); document.title = document.execCommand('copy') ? 'Four' : 'Failed'">4</button>
        <button style="top: 220px" onclick="document.addEventListener('copy', e => { e.clipboardData.setData('text/plain', 'from a listener'); e.preventDefault() }, { once: true }); document.title = document.execCommand('copy') ? 'Five' : 'Failed'">5</button>
        <div style="top: 270px" id="words">from a selection</div>
        <script>
        (async () => {
          let refused = document.execCommand('copy') ? 0 : 1;
          await navigator.clipboard.writeText('unasked').catch(e => refused += e.name === 'NotAllowedError');
          await webkit.messageHandlers.mach5Clipboard.postMessage('unasked').catch(() => refused++);
          document.title = 'Refused ' + refused;
        })();
        </script>
        """
    private static let file = Data((0..<20_000).map { UInt8(truncatingIfNeeded: $0 * 7 + $0 >> 8) })

    /// Answers every request with one of a few things.
    private func startServer() throws -> (listener: NWListener, address: String) {
        let listener = try NWListener(using: .tcp, on: .any), queue = DispatchQueue(label: "server"), isReady = DispatchSemaphore(value: 0)
        listener.stateUpdateHandler = { if case .ready = $0 { isReady.signal() } }
        listener.newConnectionHandler = { connection in
            connection.start(queue: queue)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 65536) { data, _, _, _ in
                let path = String(decoding: data ?? Data(), as: UTF8.self).split(separator: " ").dropFirst().first ?? "/"
                let (kind, body): (String, Data) = switch path {
                case "/file": ("application/octet-stream\r\nContent-Disposition: attachment; filename=\"some file.bin\"", Self.file)
                case "/copy": ("text/html; charset=utf-8", Data(Self.copyPage.utf8))
                case "/other": ("text/html", Data("<title>Other page</title>".utf8))
                // Takes its time over every new size.
                case "/busy": ("text/html", Data("<title>Busy</title><body style='background: pink'>Words<script>addEventListener('resize', () => { const end = performance.now() + 120; while (performance.now() < end); })</script>".utf8))
                case "/dark": ("text/html", Data("<title>Dark</title><body style='background: #143c78; color: #a0a0a0'>Some words".utf8))
                default: ("text/html; charset=utf-8", Data(Self.page.utf8))
                }
                if path == "/slow" { Thread.sleep(forTimeInterval: 4) }
                let head = Data("HTTP/1.1 200 OK\r\nContent-Type: \(kind)\r\nContent-Length: \(body.count)\r\nConnection: close\r\n\r\n".utf8)
                connection.send(content: head + body, completion: .contentProcessed { _ in connection.cancel() })
            }
        }
        listener.start(queue: queue)
        XCTAssertEqual(isReady.wait(timeout: .now() + 5), .success)
        return (listener, "http://127.0.0.1:\(try XCTUnwrap(listener.port).rawValue)/")
    }

    /// Lets the machine and this Mac's web engine work side by side until something is so.
    private func wait(_ what: String, _ computer: Mach5Computer, seconds: Double = 15, until isSo: () throws -> Bool) throws {
        let end = Date(timeIntervalSinceNow: seconds)
        while Date() < end {
            for _ in 0..<10 {
                try computer.run(Mach5Computer.coreFrequency / 100)
                _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.01))
            }
            if try isSo() { return }
        }
        XCTFail("\(what); the windows: \(try windows(computer).map(\.title))")
    }

    /// Clicks, and gives the page time to notice: the machine alone would be done before this Mac's run loop has turned.
    private func use(_ place: (x: Int, y: Int), _ computer: Mach5Computer) throws {
        try click(place, computer)
        try letPass(0.4, computer)
    }
    private func letPass(_ seconds: Double, _ computer: Mach5Computer) throws {
        let end = Date(timeIntervalSinceNow: seconds)
        while Date() < end {
            try computer.run(Mach5Computer.coreFrequency / 100)
            _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.01))
        }
    }

    /// At two pixels to a point the page has all of them, and what is clicked is where it is seen.
    func testAPageOnAFineScreenIsSharp() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let computer = try startedComputer()
        _ = try output(of: "mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System displaySize '5120 2880'; sync", computer)
        WebPages.attach(to: computer.porthole, remembersVisits: false)
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(Mach5Computer.coreFrequency / 100) }
        try computer.run(Mach5Computer.coreFrequency * 3)
        XCTAssertEqual(computer.display.scale, 2)
        try click(self.window("Terminal", computer).handle, computer)
        try startBrowser(address, computer)
        try wait("no page", computer) { try self.windows(computer).contains { $0.title == "Start" } }
        let window = try self.window("Start", computer), row = computer.display.width
        /// Points of the button's label whose four pixels are not all the same.
        func detail() -> Int {
            let pixels = picture(computer)
            var count = 0
            for y in 20..<50 { for x in 20..<220 {
                let at = ((window.y + toolbar + y) * 2 * row + (window.x + x) * 2) * 4
                if [4, row * 4, row * 4 + 4].contains(where: { pixels[at + 1] != pixels[at + $0 + 1] }) { count += 1 }
            } }
            return count
        }
        try wait("the page is not sharp", computer) { detail() > 60 }
        try use((window.x + 60, window.y + toolbar + 35), computer)
        try wait("the click went elsewhere", computer) { try self.windows(computer).contains { $0.title == "Clicked" } }
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    func testARealPageIsUsedLikeAnyOther() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, remembersVisits: false)
        try startBrowser(address, computer)
        func has(_ title: String) throws -> Bool { try windows(computer).contains { $0.title == title } }
        func waitFor(_ title: String) throws { try wait("no window \(title)", computer) { try has(title) } }
        try waitFor("Start")
        let window = try browser(computer)
        func place(_ y: Int) -> (x: Int, y: Int) { (window.x + 60, window.y + toolbar + y + 15) }
        try wait("the page is blank", computer) { Set(self.part(self.picture(computer), x: window.x + 20, y: window.y + self.toolbar + 20, width: 200, height: 200)).count > 10 }

        try use(place(20), computer)
        try waitFor("Clicked")
        try use(place(70), computer)
        try computer.typeOnKeyboard("ab Cd!")
        try waitFor("Typed ab Cd!")
        try press(0x2A, computer)
        try waitFor("Typed ab Cd")

        // Cut here, paste twice.
        try press(0x04, command: true, computer)
        try press(0x1B, command: true, computer)
        try waitFor("Typed")
        try press(0x19, command: true, computer)
        try press(0x19, command: true, computer)
        try waitFor("Typed ab Cdab Cd")

        computer.input.movePointer(x: place(320).x, y: place(320).y)
        try waitFor("Over")

        // The list opens below the field; the third row.
        try use(place(120), computer)
        try use((place(120).x, place(120).y + 15 + 28), computer)
        try wait("nothing was chosen", computer) { try self.windows(computer).contains { $0.title.hasPrefix("Chose") } }

        for (button, title) in [(0, "Yes"), (1, "No")] {
            try use(place(170), computer)
            try wait("no question", computer) { try self.windows(computer).contains { $0.y == 250 && $0.title == "Browser" } }
            let question = try self.window("Browser", computer)
            try use((question.right - 18 - (2 - button) * 110 + 60, question.y + 32 + 87), computer)
            try waitFor(title)
        }

        try use(place(370), computer)
        try use(place(220), computer)
        try wait("nothing was downloaded", computer) { try has("Browser") }
        XCTAssertEqual(try output(of: "wc -c '/Home/Downloads/some file.bin'", computer).split(separator: "\n").last?.split(separator: " ").first, "20000")
        try press(0x29, computer)
        XCTAssertTrue(try has("No"), "a page of this Mac's files was opened")

        computer.input.movePointer(x: place(320).x, y: place(420).y)
        try wait("nothing before the wheel", computer, seconds: 1) { true }
        computer.input.scroll(lines: 10)
        try wait("nothing scrolled", computer) { try self.windows(computer).contains { $0.title.hasPrefix("Scrolled") } }
        computer.input.scroll(lines: -20)
        try waitFor("Scrolled 0")

        // On to another page and back.
        try use(place(270), computer)
        try waitFor("Other page")
        try press(0x2F, command: true, computer)
        try wait("no way back", computer) { try !has("Other page") && !has("Browser") }
        let first = try browser(computer).title // WebKit may keep the page as it was left

        // The page is as large as the window.
        try computer.dragPointer(from: (window.right - 6, window.bottom - 6), to: (window.right - 206, window.bottom - 106))
        try wait("the smaller page is blank", computer) { Set(self.part(self.picture(computer), x: window.x + 20, y: window.y + self.toolbar + 20, width: 200, height: 200)).count > 10 }
        XCTAssertEqual(try self.window(first, computer).width, window.width - 200)

        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    /// A page's own copy buttons fill X51's clipboard and leave this Mac's alone.
    func testWhatAPageCopiesGoesToX51() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, remembersVisits: false)
        try startBrowser(address + "copy", computer)
        func waitFor(_ title: String) throws { try wait("no window \(title)", computer) { try self.windows(computer).contains { $0.title == title } } }
        try waitFor("Refused 3")
        let window = try browser(computer)
        try wait("the page is blank", computer) { Set(self.part(self.picture(computer), x: window.x + 20, y: window.y + self.toolbar + 20, width: 200, height: 200)).count > 10 }
        XCTAssertFalse(try output(of: "cat /Home/.desktop/Clipboard", computer).contains("unasked"))
        for (row, title, text) in [(0, "One", "from writeText"), (1, "Two", "from write"), (2, "Three", "from a field"), (3, "Four", "from a selection"), (4, "Five", "from a listener")] {
            try use((window.x + 60, window.y + toolbar + 35 + row * 50), computer)
            try waitFor(title)
            try letPass(0.3, computer)
            let kept = try output(of: "cat /Home/.desktop/Clipboard; echo", computer)
            XCTAssertTrue(kept.split(whereSeparator: \.isNewline).contains { $0 == text }, "\(title): \(kept)")
            XCTAssertNotEqual(NSPasteboard.general.string(forType: .string), text)
        }
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    // MARK: A real page in the glass

    private final class Glass: NSView, PageGlass {
        var pictureSize = NSSize(width: 1280, height: 800)
        var keysBack = 0
        func show(_ pane: PagePane) { addSubview(pane) }
        override func hitTest(_ point: NSPoint) -> NSView? { super.hitTest(point) == nil ? nil : self }
        override var acceptsFirstResponder: Bool { true }
        override func keyDown(with event: NSEvent) { keysBack += 1 }
    }

    func testLinksThroughTheMacWindow() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let computer = try startedComputer()
        final class MouseGlass: NSView, PageGlass {
            var pictureSize = NSSize(width: 1280, height: 800)
            let input: TouchInput
            init(_ input: TouchInput) { self.input = input; super.init(frame: NSRect(x: 0, y: 0, width: 960, height: 600)) }
            required init?(coder: NSCoder) { fatalError() }
            func show(_ pane: PagePane) { addSubview(pane) }
            override func hitTest(_ point: NSPoint) -> NSView? { super.hitTest(point) == nil ? nil : self }
            override var acceptsFirstResponder: Bool { !subviews.compactMap { $0 as? PagePane }.contains { $0.hasKeys } }
            override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
            private func position(_ event: NSEvent) {
                let point = convert(event.locationInWindow, from: nil)
                input.movePointer(x: Int(point.x / bounds.width * pictureSize.width), y: Int((1 - point.y / bounds.height) * pictureSize.height))
            }
            override func mouseDown(with event: NSEvent) { position(event); input.button(0, down: true) }
            override func mouseUp(with event: NSEvent) { position(event); input.button(0, down: false) }
            override func mouseDragged(with event: NSEvent) { position(event) }
        }
        let glass = MouseGlass(computer.input)
        let window = NSWindow(contentRect: glass.frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: [.titled, .resizable], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = glass
        window.orderFrontRegardless()
        defer { window.orderOut(nil) }
        WebPages.attach(to: computer.porthole, glass: glass, remembersVisits: false)
        try startBrowser(address, computer)
        try wait("no local page", computer) { try self.browser(computer).title == "Start" }
        let pane = try XCTUnwrap(glass.subviews.first as? PagePane)
        try wait("page not visible", computer) { pane.web.alphaValue == 1 && !pane.inSight.isEmpty }
        for movement in [0, 1, 3] {
            let shown = try browser(computer)
            let point = NSPoint(x: Double(shown.x + 60) * 0.75, y: 600 - Double(shown.y + toolbar + 285) * 0.75)
            for type in [NSEvent.EventType.leftMouseDown, .leftMouseDragged, .leftMouseUp] {
                let location = NSPoint(x: point.x + (type == .leftMouseDown ? 0 : Double(movement)), y: point.y)
                let event = try XCTUnwrap(NSEvent.mouseEvent(with: type, location: location, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber, context: nil, eventNumber: 1, clickCount: 1, pressure: type == .leftMouseUp ? 0 : 1))
                window.sendEvent(event)
            }
            try wait("link ignored with \(movement) points of movement", computer) { try self.browser(computer).title == "Other page" }
            try press(0x2F, command: true, computer)
            try wait("no way back", computer) { try self.browser(computer).title == "Start" }
        }
        try press(0x1A, command: true, computer)
        try wait("page still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    func testWhatIsLeftOfARectangle() {
        let whole = CGRect(x: 0, y: 0, width: 100, height: 80)
        XCTAssertEqual(PagePane.parts(of: whole, without: []), [whole])
        XCTAssertEqual(PagePane.parts(of: whole, without: [whole]), [])
        XCTAssertEqual(PagePane.parts(of: whole, without: [CGRect(x: 200, y: 0, width: 9, height: 9)]), [whole])
        let covers = [CGRect(x: 10, y: 10, width: 30, height: 30), CGRect(x: 30, y: 20, width: 90, height: 30)], parts = PagePane.parts(of: whole, without: covers)
        for y in 0..<80 { for x in 0..<100 {
            let place = CGPoint(x: Double(x) + 0.5, y: Double(y) + 0.5)
            XCTAssertEqual(parts.filter { $0.contains(place) }.count, covers.contains { $0.contains(place) } ? 0 : 1, "\(place)")
        } }
    }

    /// The window opens black; the page comes up once it has something to show.
    func testAPageIsBlackUntilItHasDrawnSomething() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let glass = Glass(frame: NSRect(x: 0, y: 0, width: 640, height: 400))
        let window = NSWindow(contentRect: glass.frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: .borderless, backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = glass
        window.orderFrontRegardless()
        defer { window.orderOut(nil) }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, glass: glass, remembersVisits: false)
        try startBrowser(address + "slow", computer)
        try letPass(1, computer)
        let shown = try browser(computer), pane = try XCTUnwrap(glass.subviews.first as? PagePane)
        func colors() -> Set<UInt8> { Set(part(picture(computer), x: shown.x + 20, y: shown.y + toolbar + 20, width: 200, height: 200).enumerated().filter { $0.offset % 4 != 0 }.map(\.element)) }
        XCTAssertFalse(pane.inSight.isEmpty)
        XCTAssertEqual(pane.web.alphaValue, 0)
        XCTAssertEqual(colors(), [0], "X51's picture is not black")
        try wait("the page did not come up", computer) { pane.web.alphaValue == 1 }
        try wait("X51 has no picture", computer) { colors().count > 1 }
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    /// While its window changes size the page is there all the time, if need be as it was before.
    func testNothingWhiteShowsWhileTheWindowChangesSize() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let glass = Glass(frame: NSRect(x: 0, y: 0, width: 640, height: 400))
        let window = NSWindow(contentRect: glass.frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: .borderless, backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = glass
        window.orderFrontRegardless()
        defer { window.orderOut(nil) }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, glass: glass, remembersVisits: false)
        try startBrowser(address + "dark", computer)
        try wait("no page", computer) { try self.windows(computer).contains { $0.title == "Dark" } }
        let shown = try browser(computer), pane = try XCTUnwrap(glass.subviews.first as? PagePane)
        /// Pixels of X51's own picture, in a part of the page that is there at every size, that are not the page's.
        func strangers() -> Int {
            let pixels = part(picture(computer), x: shown.x + 20, y: shown.y + toolbar + 60, width: 240, height: 120)
            return (0..<pixels.count / 4).filter { abs(Int(pixels[$0 * 4 + 1]) - 0x14) > 12 || abs(Int(pixels[$0 * 4 + 2]) - 0x3C) > 12 || abs(Int(pixels[$0 * 4 + 3]) - 0x78) > 12 }.count
        }
        /// Pixels as light as an empty page, wherever the page can be.
        func blanks() -> Int {
            let pixels = part(picture(computer), x: shown.x, y: shown.y + toolbar, width: shown.width, height: shown.height - toolbar)
            return (0..<pixels.count / 4).filter { pixels[$0 * 4 + 1] == 0xF6 && pixels[$0 * 4 + 2] == 0xF8 && pixels[$0 * 4 + 3] == 0xFB || pixels[$0 * 4 + 1 ..< $0 * 4 + 4].allSatisfy { $0 == 0xFF } }.count
        }
        try wait("X51 has no picture", computer) { pane.web.alphaValue == 1 && strangers() == 0 }
        var corner = (x: shown.right - 6, y: shown.bottom - 6), looks = 0, flashes = 0
        computer.input.movePointer(x: corner.x, y: corner.y)
        computer.input.button(0, down: true)
        for step in 0..<90 {
            let change = step < 30 || step >= 60 ? -9 : 9
            corner = (corner.x + change, corner.y + change / 2)
            computer.input.movePointer(x: corner.x, y: corner.y)
            for _ in 0..<2 {
                try computer.run(Mach5Computer.coreFrequency / 60)
                _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.008))
                looks += 1
                if strangers() > 0 || blanks() > 2000 { flashes += 1 }
            }
        }
        computer.input.button(0, down: false)
        XCTAssertEqual(flashes, 0, "of \(looks) looks")
        try wait("the page did not come back", computer) { !pane.inSight.isEmpty }
        XCTAssertLessThan(try browser(computer).width, shown.width - 200)
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    /// Made larger, by X51 or with the Mac's window, a page is only shown again once it has drawn itself.
    func testALargerPageHasNoBareBackground() throws {
        typealias Capture = @convention(c) (CGRect, UInt32, UInt32, UInt32) -> Unmanaged<CGImage>?
        let capture = unsafeBitCast(try XCTUnwrap(dlsym(UnsafeMutableRawPointer(bitPattern: -2), "CGWindowListCreateImage")), to: Capture.self)
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let glass = Glass(frame: NSRect(x: 0, y: 0, width: 640, height: 400))
        glass.wantsLayer = true
        glass.layer?.backgroundColor = CGColor(red: 0, green: 1, blue: 0, alpha: 1)
        let window = NSWindow(contentRect: glass.frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: .borderless, backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = glass
        window.orderFrontRegardless()
        defer { window.orderOut(nil) }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, glass: glass, remembersVisits: false)
        try startBrowser(address + "busy", computer)
        try wait("no page", computer) { try self.windows(computer).contains { $0.title == "Busy" } }
        let pane = try XCTUnwrap(glass.subviews.first as? PagePane)
        /// What the Mac shows below the page's words: pixels of the page, and of neither the page nor the glass behind it.
        func look() throws -> (page: Int, bare: Int) {
            let image = try XCTUnwrap(capture(.null, 8, UInt32(window.windowNumber), 1)?.takeRetainedValue(), "no picture of the window")
            let width = Int(glass.bounds.width), height = Int(glass.bounds.height), colors = try XCTUnwrap(CGColorSpace(name: CGColorSpace.sRGB))
            var pixels = [UInt8](repeating: 0, count: width * height * 4), result = (page: 0, bare: 0)
            CGContext(data: &pixels, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: colors, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)?
                .draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
            for y in height - Int(pane.frame.maxY) + 60..<height - Int(pane.frame.minY) - 20 { for x in Int(pane.frame.minX) + 4..<Int(pane.frame.maxX) - 20 {
                let at = (y * width + x) * 4, (red, green) = (pixels[at], pixels[at + 1])
                if red > 240 && (170...215).contains(green) { result.page += 1 } else if red > 130 || green < 200 { result.bare += 1 }
            } }
            return result
        }
        try wait("the page did not come up", computer) { try look().page > 1000 && look().bare < 20 }
        func resize(by change: Int) throws {
            let shown = try browser(computer)
            var corner = (x: shown.right - 6, y: shown.bottom - 6)
            computer.input.movePointer(x: corner.x, y: corner.y)
            computer.input.button(0, down: true)
            for _ in 0..<12 {
                corner = (corner.x + change, corner.y + change / 2)
                computer.input.movePointer(x: corner.x, y: corner.y)
                try letPass(0.015, computer)
            }
            computer.input.button(0, down: false)
        }
        func checkUntilShown(_ what: String) throws {
            var looks = 0, worst = 0, page = 0
            let end = Date(timeIntervalSinceNow: 5)
            repeat {
                try letPass(0.002, computer)
                let seen = try look()
                (looks, worst, page) = (looks + 1, max(worst, seen.bare), seen.page)
            } while Date() < end && (pane.isCatchingUp || page == 0)
            for _ in 0..<20 { try letPass(0.002, computer); worst = max(worst, try look().bare) }
            XCTAssertLessThan(worst, 20, "bare background \(what), in \(looks) looks")
            XCTAssertGreaterThan(page, 1000, "the page did not come back \(what)")
        }
        try resize(by: -25)
        try checkUntilShown("in the smaller window")
        try resize(by: 25)
        try checkUntilShown("in the larger window")
        window.setContentSize(NSSize(width: 960, height: 600))
        pane.arrange()
        try checkUntilShown("in the larger window of the Mac")
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
    }

    /// At half the size, so that a mistake in the scale shows.
    func testThePageIsInTheGlassWhereX51HasIt() throws {
        _ = NSApplication.shared
        let (server, address) = try startServer()
        defer { server.cancel() }
        let glass = Glass(frame: NSRect(x: 0, y: 0, width: 640, height: 400))
        let window = NSWindow(contentRect: glass.frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: .borderless, backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = glass
        window.orderFrontRegardless()
        defer { window.orderOut(nil) }
        let computer = try startedComputer()
        WebPages.attach(to: computer.porthole, glass: glass, remembersVisits: false)
        try startBrowser(address, computer)
        func waitFor(_ title: String) throws { try wait("no window \(title)", computer) { try self.windows(computer).contains { $0.title == title } } }
        try waitFor("Start")
        let shown = try browser(computer), pane = try XCTUnwrap(glass.subviews.first as? PagePane)
        try wait("the page did not come up", computer) { pane.web.alphaValue == 1 }
        func wantedFrame(_ window: ListedWindow) -> NSRect {
            NSRect(x: Double(window.x) / 2, y: 400 - Double(window.bottom) / 2, width: Double(window.width) / 2, height: Double(window.height - toolbar) / 2)
        }
        func isSeen(_ x: Int, _ y: Int) -> Bool { pane.isSeen(at: NSPoint(x: Double(x) / 2, y: 400 - Double(y) / 2)) }
        try wait("the page is not in sight", computer) { !pane.inSight.isEmpty }
        XCTAssertEqual(pane.frame, wantedFrame(shown))
        XCTAssertEqual(pane.zoom, 0.5)
        XCTAssertTrue(isSeen(shown.x + 300, shown.y + toolbar + 100))
        XCTAssertFalse(isSeen(shown.x + 300, shown.y + toolbar - 10), "the page is over the address")
        XCTAssertFalse(isSeen(shown.right - 6, shown.bottom - 6), "the page is over the grip")
        XCTAssertFalse(isSeen(shown.x + 6, shown.bottom - 6), "the page is over the left grip")

        // Used like any other, and what it cannot use does not go round in circles.
        try use((shown.x + 60, shown.y + toolbar + 35), computer)
        try waitFor("Clicked")
        try use((shown.x + 60, shown.y + toolbar + 85), computer)
        try computer.typeOnKeyboard("ab Cd!")
        try waitFor("Typed ab Cd!")
        try press(0x29, computer)
        try letPass(0.3, computer)
        XCTAssertEqual(glass.keysBack, 0)
        XCTAssertTrue(pane.hasKeys)

        // X51's own picture of the page goes on, for wherever something is in front of it.
        try wait("X51 has no picture", computer) { Set(self.part(self.picture(computer), x: shown.x + 20, y: shown.y + self.toolbar + 20, width: 200, height: 200)).count > 10 }

        // The trackpad's scrolling goes straight to the page, by less than a line too.
        let wheel = try XCTUnwrap(CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: -7, wheel2: 0, wheel3: 0))
        let middle = window.convertPoint(toScreen: NSPoint(x: pane.frame.midX, y: pane.frame.midY))
        wheel.location = CGPoint(x: middle.x, y: (NSScreen.screens.first?.frame.maxY ?? 0) - middle.y)
        pane.scroll(try XCTUnwrap(NSEvent(cgEvent: wheel)))
        try wait("nothing scrolled", computer) { try self.windows(computer).contains { $0.title.hasPrefix("Scrolled") && $0.title != "Scrolled 0" } }
        let scrolled = try XCTUnwrap(Int(try browser(computer).title.split(separator: " ").last ?? ""))
        try use((shown.x + 60, shown.y + toolbar + 285 - scrolled), computer)
        try waitFor("Other page")
        try press(0x2F, command: true, computer)
        try wait("the link has no way back", computer) { try self.browser(computer).title != "Other page" }


        // While the window is moved X51 shows the page; then it is where the window went.
        computer.input.movePointer(x: shown.handle.x, y: shown.handle.y)
        computer.input.button(0, down: true)
        try letPass(0.2, computer)
        computer.input.movePointer(x: shown.handle.x - 60, y: shown.handle.y + 50)
        try letPass(0.3, computer)
        XCTAssertEqual(pane.inSight, [])
        computer.input.button(0, down: false)
        try wait("the page did not come back", computer) { !pane.inSight.isEmpty }
        let moved = try browser(computer)
        XCTAssertNotEqual(moved.x, shown.x)
        XCTAssertEqual(pane.frame, wantedFrame(moved))

        // Rolled up into its title the window has no page; rolled down it has it again.
        try doubleClick((moved.handle.x, moved.handle.y), computer)
        try wait("the page is still there under the title", computer) { pane.inSight.isEmpty }
        XCTAssertEqual(try browser(computer).height, 32)
        try letPass(0.5, computer)
        XCTAssertEqual(pane.inSight, [])
        try doubleClick((moved.handle.x, moved.handle.y), computer)
        try wait("the page did not come down again", computer) { !pane.inSight.isEmpty }
        XCTAssertEqual(pane.frame, wantedFrame(moved))

        // Another window in front.
        try click(Self.dockSlots[1], computer)
        try letPass(0.5, computer)
        let front = try XCTUnwrap(try windows(computer).first(where: \.isFocused))
        XCTAssertNotEqual(front.title, moved.title)
        for y in stride(from: moved.y + toolbar + 4, to: min(moved.bottom, 620), by: 12) { for x in stride(from: moved.x + 4, to: moved.right, by: 12) where x >= front.x && x < front.right && y >= front.y && y < front.bottom {
            XCTAssertFalse(isSeen(x, y), "the page is over \(front.title) at \(x), \(y)")
        } }

        try click((moved.handle.x, moved.y + 10), computer)
        try press(0x1A, command: true, computer)
        try wait("the page is still open", computer) { MainActor.assumeIsolated { WebPages.openCount } == 0 }
        XCTAssertEqual(glass.subviews, [])
        XCTAssertTrue(window.firstResponder === glass)
    }
}
