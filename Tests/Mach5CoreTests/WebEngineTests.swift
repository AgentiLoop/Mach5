import XCTest
@testable import Mach5Core
@testable import Mach5Network
import WebEngine

/// X51's own web engine: alone, compiled for this Mac, and as the program behind the Browser.
final class WebEngineTests: DesktopTestCase {
    // MARK: The engine alone

    /// A page laid out at a width, with what is in it by name and place.
    private final class LaidOut {
        let document: UnsafeMutablePointer<Document>
        var page = Page()
        let width: Int

        init(_ html: String, width: Int = 600, charset: String? = "utf-8", bytes: [UInt8]? = nil) {
            let bytes = bytes ?? Array(html.utf8)
            self.width = width
            document = bytes.withUnsafeBufferPointer { buffer in
                buffer.withMemoryRebound(to: CChar.self) { readDocument($0.baseAddress, $0.count, charset) }
            }
            styleDocument(document, Double(width), 600)
            layOutDocument(document, Double(width), &page)
        }
        deinit { freePage(&page); freeDocument(document) }

        var items: [Item] { (0..<Int(page.count)).map { page.items[$0] } }
        func text(_ item: Item) -> String { String(decoding: UnsafeRawBufferPointer(start: item.text, count: Int(item.length)), as: UTF8.self) }
        var words: [Item] { items.filter { $0.kind == ItemText } }
        /// The words of each line, from the top.
        var lines: [String] {
            var lines: [(y: Double, words: [String])] = []
            for word in words {
                if let last = lines.last, abs(last.y - word.y) < 1 { lines[lines.count - 1].words.append(text(word)) } else { lines.append((word.y, [text(word)])) }
            }
            return lines.map { $0.words.joined(separator: " ") }
        }
        func word(_ wanted: String, file: StaticString = #filePath, line: UInt = #line) throws -> Item {
            try XCTUnwrap(words.first { text($0) == wanted }, "there is no \(wanted) in \(lines)", file: file, line: line)
        }
        func style(_ wanted: String, file: StaticString = #filePath, line: UInt = #line) throws -> Style { try word(wanted, file: file, line: line).style.pointee }
        func box(_ identity: String) throws -> Item { try XCTUnwrap(items.first { $0.kind == ItemBox && $0.node.pointee.identity.map { String(cString: $0) } == identity }, "no box \(identity)") }
        func link(x: Double, y: Double) -> String? { linkAround(nodeAt(&page, x, y)).flatMap { attributeOf($0, "href") }.map { String(cString: $0) } }

        func picture(height: Int, scale: Int = 1, scroll: Double = 0) -> [UInt32] {
            var pixels = [UInt32](repeating: 0, count: width * scale * height * scale)
            pixels.withUnsafeMutableBytes { memory in
                var picture = Picture(pixels: memory.baseAddress, bytesPerRow: UInt32(width * scale * 4), width: Int32(width * scale), height: Int32(height * scale), scale: Int32(scale))
                paintPage(&page, scroll, &picture)
            }
            return pixels.map { UInt32(bigEndian: $0) }
        }
    }

    func testTagsThatWereNeverClosed() {
        XCTAssertEqual(LaidOut("<p>one<p>two<ul><li>a<li>b<ul><li>c</ul><li>d</ul>three").lines, ["one", "two", "a \u{2022}", "b \u{2022}", "c \u{25CB}", "d \u{2022}", "three"])   // the mark comes after its line
        XCTAssertEqual(LaidOut("<b>x</p></i>y</b><br>z</div><!-- <p>no --><script>if (a<b) '<p>no'</script><style>p{}</style>w").lines, ["x y", "z w"])
        XCTAssertEqual(LaidOut("<title>T &amp; U</title>a < b &lt; c &copy;&#8212;&#x41; &nosuch; AT&T").lines, ["a < b < c \u{A9}\u{2014}A &nosuch; AT&T"])
    }

    func testCharacterSets() {
        XCTAssertEqual(LaidOut("", charset: "iso-8859-1", bytes: [0x63, 0x61, 0x66, 0xE9, 0x93, 0x94]).lines, ["caf\u{E9}\u{201C}\u{201D}"])
        XCTAssertEqual(LaidOut("", charset: nil, bytes: [0x63, 0x61, 0x66, 0xE9, 0x20, 0x61, 0x62, 0x63]).lines, ["caf\u{E9} abc"])
        XCTAssertEqual(LaidOut("caf\u{E9}", charset: nil).lines, ["caf\u{E9}"])
    }

    func testTheRuleThatCountsMost() throws {
        let page = LaidOut("""
            <style>p{color:red} .a{color:#00f} #i{color:lime} p.a{color:rgb(1,2,3)} .w{color:red!important} div>p+p{color:navy} ul li:nth-child(2n+1){color:teal} [data-x^="ab"]{color:hsl(0,100%,50%)}
            p:not(.a):not(#i)::before{color:red} em:hover{color:red} @media (max-width:500px){em{color:red}} @media screen and (min-width:500px){em{color:#123456}} a.q, b::after, i{color:gold}</style>
            <p class=a>one</p><p class=a id=i>two</p><p class="a w" id=j style="color:blue">three</p><div><p class=z>four</p><p>five</p></div>
            <ul><li>six<li>seven<li>eight</ul><span data-x=abc>nine</span> <em>ten</em> <i>eleven</i>
            """)
        for (word, color) in [("one", 0xFF010203), ("two", 0xFF00FF00), ("three", 0xFFFF0000), ("four", 0xFFFF0000), ("five", 0xFF000080), ("six", 0xFF008080), ("seven", 0xFF000000), ("eight", 0xFF008080),
                              ("nine", 0xFFFF0000), ("ten", 0xFF123456), ("eleven", 0xFFFFD700)] as [(String, UInt32)] {
            XCTAssertEqual(String(try page.style(word).color, radix: 16), String(color, radix: 16), word)
        }
    }

    func testLengthsAndVariables() throws {
        let page = LaidOut("""
            <style>:root{--w:50%;--loop:var(--loop)} body{margin:0} div{background:#eee} #a{width:calc(var(--w) - 2 * 10px);padding:5px} #b{width:var(--none, 120px);box-sizing:border-box;padding:0 1em}
            #c{width:min(90%,200px);margin:0 auto} #d{width:var(--loop)} #e{max-width:10em;font-size:20px} #f{height:40px;margin:10px 0 20px}</style>
            <div id=a>a</div><div id=b>b</div><div id=c>c</div><div id=d>d</div><div id=e>e</div><div id=f>f</div><div id=g>g</div>
            """)
        XCTAssertEqual(try page.box("a").width, 290)
        XCTAssertEqual(try page.box("b").width, 120)
        XCTAssertEqual([try page.box("c").x, try page.box("c").width], [200, 200])
        XCTAssertEqual(try page.box("d").width, 600)
        XCTAssertEqual(try page.box("e").width, 200)
        XCTAssertEqual(try page.box("f").y - page.box("e").y - page.box("e").height, 10)
        XCTAssertEqual(try page.box("f").height, 40)
        XCTAssertEqual(try page.box("g").y - page.box("f").y, 60)
    }

    func testMarginsThatMeetAreOne() throws {
        let page = LaidOut("<style>body{margin:0}div{background:#eee}</style><div id=a style='margin-bottom:30px'>a</div><section style='margin-top:20px'><div id=b style='margin-top:10px'>b</div></section><div id=c style='margin-top:-5px'>c</div>")
        XCTAssertEqual(try page.box("a").y, 0)
        XCTAssertEqual(try page.box("b").y - page.box("a").height, 30)
        XCTAssertEqual(try page.box("c").y, try page.box("b").y + page.box("b").height - 5)
    }

    func testLinesBreakAtSpacesOnly() throws {
        let page = LaidOut("<body style='margin:0;width:120px'>aaaa bbbb<b>cc</b><i>dd</i> <span style='background:#ff0;padding:0 2px'>eeee ffff gggg hhhh</span>&nbsp;x")
        for (index, line) in page.lines.enumerated() { XCTAssertFalse(line.isEmpty, "\(index)") }
        XCTAssertEqual(try page.word("bbbb").y, try page.word("cc").y)
        XCTAssertEqual(try page.word("cc").y, try page.word("dd").y)
        XCTAssertGreaterThan(try page.word("bbbb").y, try page.word("aaaa").y)
        XCTAssertLessThanOrEqual(try XCTUnwrap(page.words.map { $0.x + $0.width }.max()), 120)
        // Every line the element is in has its background.
        let parts = page.items.filter { $0.kind == ItemInline }
        XCTAssertGreaterThan(parts.count, 1)
        for word in ["eeee", "ffff", "gggg"].compactMap({ try? page.word($0) }) { XCTAssertTrue(parts.contains { $0.x <= word.x && $0.x + $0.width >= word.x + word.width && $0.y < word.y && $0.y + $0.height > word.y }) }
        XCTAssertEqual(LaidOut("<pre>a  b\n\n c</pre>").lines, ["a  b", " c"])
    }

    func testLinksAreFoundWhereTheyAreDrawn() throws {
        let page = LaidOut("<p>before <a href='/one'><b>one</b> more</a> after<p><a href=two style='display:inline-block;padding:10px;background:navy'>two</a>")
        let one = try page.word("one"), two = try page.word("two")
        XCTAssertEqual(page.link(x: one.x + 3, y: one.y - 3), "/one")
        XCTAssertNil(page.link(x: try page.word("before").x + 3, y: one.y - 3))
        XCTAssertEqual(page.link(x: two.x - 6, y: two.y - 3), "two")
    }

    func testAPictureIsTheSamePartByPart() throws {
        let page = LaidOut("<body style='margin:0;background:#102030'><div style='height:50px;background:red'></div><p style='color:white'>Letters \u{E9} \u{416}</p><div style='height:900px;border:3px solid lime;border-radius:9px'>x</div>")
        let whole = page.picture(height: 400)
        XCTAssertEqual(whole[0], 0xFFFF0000)
        XCTAssertEqual(whole[600 * 390 + 300], 0xFF102030)
        XCTAssertGreaterThan(Set(whole[600 * 50 ..< 600 * 100]).count, 20, "no letters")
        XCTAssertTrue(whole == Array(page.picture(height: 300)) + page.picture(height: 100, scroll: 300))
        let fine = page.picture(height: 400, scale: 2)
        XCTAssertEqual(fine[1200 * 2 * 20 + 40], 0xFFFF0000)
        XCTAssertEqual(page.page.background, 0xFF102030)
    }

    func testAddresses() {
        func leads(_ base: String, _ reference: String) -> String? {
            var address = [CChar](repeating: 0, count: 500)
            return resolveAddress(base, reference, &address, 500) != 0 ? String(cString: address) : nil
        }
        let base = "http://a.test/b/c/d?q#f"
        for (reference, address) in [("g", "http://a.test/b/c/g"), ("./g/.", "http://a.test/b/c/g/"), ("/g", "http://a.test/g"), ("//h/x", "http://h/x"), ("?y", "http://a.test/b/c/d?y"), ("#s", "http://a.test/b/c/d?q#s"),
                                     ("../../../g", "http://a.test/g"), ("..", "http://a.test/b/"), ("HTTPS://x/", "https://x/"), (" a b ", "http://a.test/b/c/a%20b"), ("", "http://a.test/b/c/d?q"), ("mailto:x@y", "mailto:x@y")] {
            XCTAssertEqual(leads(base, reference), address, reference)
        }
        XCTAssertEqual(leads("http://a.test", "x"), "http://a.test/x")
        XCTAssertEqual(leads("file:///Home/a.html", "b.html"), "file:///Home/b.html")
        XCTAssertNil(leads("about:start", "x"))
    }

    /// Whatever a page consists of, it is laid out and drawn, and soon.
    func testDamagedPages() {
        var random = SystemRandomNumberGenerator()
        let pieces = ["<p>", "</p>", "<div style='", "'>", "<b>", "</b>", "<table><tr><td>", "</table>", "<li>", "<ul>", "</ul>", "<style>", "</style>", "{", "}", "(", "calc(1px + ", "var(--a)", "--a:var(--a);", "display:inline-block;", "width:1e9px;",
                      "font-size:9999px;", "white-space:pre;", "background:red;", "padding:3px;", "<br>", "&#x", "\"", "'", "<!--", "-->", "text ", "more words here ", "\u{E9}", "<select><option>x", "</select>", "<img alt='a b'>", "@media (", ":not(", "\\", "<a href=x>", "</a>"]
        for _ in 0..<400 { _ = LaidOut((0..<60).map { _ in pieces.randomElement(using: &random)! }.joined(), width: [64, 300, 900].randomElement(using: &random)!).picture(height: 60) }
        let start = Date()
        _ = LaidOut(String(repeating: "<span style='display:inline-block;padding:1px'>x ", count: 60))
        _ = LaidOut(String(repeating: "<div>", count: 5000) + "x" + String(repeating: "<b style='background:red'>", count: 3000) + "y")
        XCTAssertLessThan(Date().timeIntervalSince(start), 3)
    }

    // MARK: In X51

    /// X51 with the gateway, whose Browser uses X51's own engine.
    private func browsingComputer() throws -> Mach5Computer {
        let computer = try startedComputer { $0.causeway.cable = Gateway() }
        _ = try output(of: "network wait; mkdir -p /Home/.desktop; touch /Home/.desktop/Browser; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/Browser; attr /Home/.desktop/Browser engine own", computer)
        return computer
    }

    private func waitForWindow(_ title: String, _ computer: Mach5Computer) throws -> ListedWindow {
        for _ in 0..<100 {
            for _ in 0..<10 { try step(computer) }
            if let window = try windows(computer).first(where: { $0.title == title }) { return window }
        }
        XCTFail("no window \(title): \(try windows(computer).map(\.title))")
        throw EmulationError.configuration("no window")
    }

    private func color(_ window: ListedWindow, x: Int, y: Int, _ computer: Mach5Computer) -> [UInt8] {
        Array(part(picture(computer), x: window.x + x, y: window.y + 32 + 44 + y, width: 1, height: 1)[1...])
    }

    func testPagesAreReadFollowedAndScrolled() throws {
        let server = try WebServer { path, _, send in
            func answer(_ kind: String, _ text: String) { send(WebServer.head("200 OK", "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
            switch path {
            case "/": answer("text/html; charset=utf-8", """
                <title>First</title><link rel=stylesheet href=looks.css><body><a href="moved"><div class=button></div></a><div class=long></div><h1 id=end>End</h1><div class=long></div>
                """)
            case "/looks.css": Thread.sleep(forTimeInterval: 0.2); answer("text/css", "body{margin:0;background:#204060}.button{height:100px;background:#ff8000}.long{height:2000px}")
            case "/moved": send(WebServer.head("302 Found", "Location: /other?x#end", "Content-Length: 0"))
            case "/other?x": answer("text/html", "<title>Second</title><body style='margin:0;background:#fff'><div style='height:1500px;background:#ff0000'></div><div id=end style='height:3000px;background:#0000ff'>x</div><a href='file:///Home/secret.html'>no</a>")
            case "/data.bin": answer("application/octet-stream", String(repeating: "0123456789", count: 2000))
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let computer = try browsingComputer(), address = "http://10.0.51.1:\(server.port)/"
        try computer.typeOnKeyboard("/Apps/Browser \(address) &\n")
        let window = try waitForWindow("First", computer)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 50, computer), [0xFF, 0x80, 0], "the style sheet is not there")
        XCTAssertEqual(color(window, x: 300, y: 200, computer), [0x20, 0x40, 0x60])

        // A link, a server that sends it elsewhere, and a place on that page.
        try click((window.x + 300, window.y + 32 + 44 + 50), computer)
        _ = try waitForWindow("Second", computer)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 300, computer), [0, 0, 0xFF])
        computer.input.scroll(lines: -10)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 100, computer), [0xFF, 0, 0])
        XCTAssertEqual(color(window, x: 300, y: 250, computer), [0, 0, 0xFF])
        try press(0x4A, computer)
        XCTAssertEqual(color(window, x: 300, y: 300, computer), [0xFF, 0, 0])

        // Back, and forward to where it was.
        try press(0x4D, computer)
        try press(0x2F, command: true, computer)
        _ = try waitForWindow("First", computer)
        try press(0x30, command: true, computer)
        _ = try waitForWindow("Second", computer)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 100, computer), [0, 0, 0xFF])

        // What is not there, and what is no page.
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard(address + "nothing\n")
        _ = try waitForWindow("Not found", computer)
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard(address + "data.bin\n")
        _ = try waitForWindow("Browser", computer)
        XCTAssertEqual(try output(of: "wc -c /Home/Downloads/data.bin", computer).split(separator: "\n").last?.split(separator: " ").first, "20000")
        try press(0x29, computer)

        // Its program ends with the window.
        XCTAssertTrue(try output(of: "ps", computer).contains("webpage"))
        try press(0x1A, command: true, computer)
        XCTAssertFalse(try output(of: "ps", computer).split(separator: "\n").contains { $0.contains("webpage") && !$0.contains("grep") })
    }

    func testAPageThatFailsLeavesTheBrowser() throws {
        let computer = try browsingComputer()
        _ = try output(of: "echo '<title>A file</title><body style=\"margin:0;background:#00ff00\">' > /Home/a.html; chmod 644 /Home/a.html", computer)
        try computer.typeOnKeyboard("/Apps/Browser /Home/a.html &\n")
        let window = try waitForWindow("A file", computer)
        for _ in 0..<60 { try step(computer) }     // it has finished opening
        XCTAssertEqual(color(window, x: 300, y: 300, computer), [0, 0xFF, 0])
        let line = try XCTUnwrap(try output(of: "ps", computer).split(separator: "\n").first { $0.contains("webpage") })
        _ = try output(of: "kill -9 \(try XCTUnwrap(line.split(separator: " ").first))", computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertNotEqual(color(window, x: 300, y: 300, computer), [0, 0xFF, 0])
        try press(0x15, command: true, computer)
        for _ in 0..<100 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 300, computer), [0, 0xFF, 0], "it did not come back")
    }

    func testTheTextOfAPage() throws {
        let computer = try startedComputer()
        _ = try output(of: "echo '<h1>Title</h1><p>Some <b>words</b><ul><li>one' > /Home/a.html", computer)
        let shown = try output(of: "webpage -t /Home/a.html", computer)
        for text in ["Title\n", "Some words\n"] { XCTAssertTrue(shown.contains(text), shown) }
    }
}
