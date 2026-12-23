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
            layOutDocument(document, Double(width), 600, &page)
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
        func link(x: Double, y: Double, scroll: Double = 0) -> String? { linkAround(nodeAt(&page, x, y, scroll)).flatMap { attributeOf($0, "href") }.map { String(cString: $0) } }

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

    /// Boxes of known sizes, without text: `expected` are left, top, width and height, which WebKit gives too.
    private func check(_ css: String, _ html: String, _ expected: [String: [Int]], width: Int = 800, line: UInt = #line) throws {
        let page = LaidOut("<!DOCTYPE html><style>*{box-sizing:border-box}body{margin:0;font-size:0;line-height:0}[id]{background:#eee}.b{width:50px;height:30px}\(css)</style>\(html)", width: width)
        for (identity, frame) in expected.sorted(by: { $0.key < $1.key }) {
            let box = try page.box(identity)
            XCTAssertEqual([box.x, box.y, box.width, box.height].map { Int($0.rounded()) }, frame, identity, line: line)
        }
    }

    func testFloatsStandAsideAndTextGoesAroundThem() throws {
        try check(".cf::after{content:'';display:table;clear:both}", """
            <div id=w class=cf><div id=a style="float:left;width:100px;height:50px"></div><div id=b style="float:right;width:80px;height:70px"></div><div id=c style="float:left;width:650px;height:20px"></div></div>
            <div id=x style="height:10px"></div><div id=l style="float:left;width:200px;height:40px"></div><div id=o style="overflow:hidden;height:10px"></div><div id=y style="clear:both;height:5px"></div>
            """, ["w": [0, 0, 800, 70], "a": [0, 0, 100, 50], "b": [720, 0, 80, 70], "c": [0, 50, 650, 20], "x": [0, 70, 800, 10], "l": [0, 80, 200, 40], "o": [200, 80, 600, 10], "y": [0, 120, 800, 5]])
        let page = LaidOut("<body style='margin:0'><div id=f style='float:right;width:200px;height:60px;background:red'></div>" + String(repeating: "word ", count: 120), width: 500)
        for word in page.words { XCTAssertLessThanOrEqual(word.x + word.width, word.y < 60 ? 300 : 500) }
        XCTAssertTrue(page.words.contains { $0.y > 80 && $0.x > 310 }, "no line is under the float")
    }

    func testFlexibleBoxesShareTheRoom() throws {
        try check("", """
            <div id=w style="display:flex;gap:10px"><div id=a class=b></div><div id=b style="flex:1;height:20px"></div><div id=c style="flex:2"></div></div>
            <div style="display:flex;width:300px"><div id=e style="width:200px;height:10px"></div><div id=f style="width:200px;height:10px"></div><div id=g style="width:200px;height:10px;flex-shrink:0"></div></div>
            <div style="display:flex;flex-wrap:wrap;justify-content:space-between;width:500px"><div id=h style="width:200px;height:30px"></div><div id=i style="width:200px;height:50px"></div><div id=j style="width:200px;height:20px"></div></div>
            <div style="display:flex;flex-direction:column;height:200px"><div id=k class=b></div><div id=l style="flex:1"></div><div id=m style="height:30px"></div></div>
            <div style="display:flex;align-items:center;justify-content:center;height:100px"><div id=n class=b></div></div>
            """, ["w": [0, 0, 800, 30], "a": [0, 0, 50, 30], "b": [60, 0, 243, 20], "c": [313, 0, 487, 30], "e": [0, 30, 50, 10], "f": [50, 30, 50, 10], "g": [100, 30, 200, 10],
                  "h": [0, 40, 200, 30], "i": [300, 40, 200, 50], "j": [0, 90, 200, 20], "k": [0, 110, 50, 30], "l": [0, 140, 800, 140], "m": [0, 280, 800, 30], "n": [375, 345, 50, 30]])
    }

    func testGrids() throws {
        try check("", """
            <div style="display:grid;grid-template-columns:200px 1fr 2fr;gap:10px 20px"><div id=a class=b></div><div id=b style="height:40px"></div><div id=c></div><div id=d style="grid-column:span 2;height:15px"></div><div id=e style="height:25px"></div><div id=f style="grid-column:1/-1;height:12px"></div></div>
            <div style="display:grid;grid-template-columns:repeat(auto-fill,minmax(180px,1fr));gap:15px"><div id=g style="height:40px"></div><div id=h></div><div></div><div></div><div id=i style="height:30px"></div></div>
            <div style="display:grid;grid-template-columns:150px 1fr;grid-template-areas:'h h' 's m';grid-template-rows:50px 1fr;height:300px"><div id=j style="grid-area:m"></div><div id=k style="grid-area:h"></div><div id=l style="grid-area:s"></div></div>
            """, ["a": [0, 0, 50, 30], "b": [220, 0, 187, 40], "c": [427, 0, 373, 40], "d": [0, 50, 407, 15], "e": [427, 50, 373, 25], "f": [0, 85, 800, 12],
                  "g": [0, 97, 189, 40], "h": [204, 97, 189, 40], "i": [0, 152, 189, 30], "j": [150, 232, 650, 250], "k": [0, 182, 800, 50], "l": [0, 232, 150, 250]])
    }

    func testTables() throws {
        try check("table{border-spacing:4px}td{padding:0}", """
            <table id=t style="width:500px"><tr><td id=a style="width:100px;height:20px"></td><td id=b><div class=b></div></td><td id=c rowspan=2 style="width:20%"></td></tr><tr><td id=d colspan=2 style="height:44px"></td></tr></table>
            <center><table id=u cellspacing=0><tr><td id=e><div class=b></div></table></center>
            """, ["t": [0, 0, 500, 86], "a": [4, 4, 100, 30], "c": [399, 4, 97, 78], "d": [4, 38, 391, 44], "u": [371, 86, 58, 38], "e": [375, 90, 50, 30]])
        XCTAssertEqual(LaidOut("<table><tr><td>one<td>two<tr><td>three<td>four</table>").lines, ["one two", "three four"])
    }

    func testThingsWithAPlaceOfTheirOwn() throws {
        try check("", """
            <div id=w style="position:relative;height:200px;margin:20px;border:3px solid red"><div id=a class=b style="position:absolute;right:10px;bottom:5px"></div><div id=b style="position:absolute;inset:10px 20px auto 30px;height:20px"></div>
            <div id=c class=b style="position:absolute;top:50%;left:50%;transform:translate(-50%,-50%)"></div><div id=d style="height:10px"></div></div>
            <div id=f class=b style="position:fixed;bottom:0;right:0"></div><div id=g class=b style="position:relative;left:15px;top:-5px"></div><div id=h class=b></div>
            """, ["w": [20, 20, 760, 200], "a": [717, 182, 50, 30], "b": [53, 33, 704, 20], "c": [375, 105, 50, 30], "d": [23, 23, 754, 10], "f": [750, 570, 50, 30], "g": [15, 235, 50, 30], "h": [0, 270, 50, 30]])
        // What is fixed stays while the page scrolls, is above the rest and is clicked where it is seen; what is cut off is not seen.
        let page = LaidOut("""
            <body style='margin:0'><a href=bar style='position:fixed;top:0;left:0;right:0;height:40px;background:#0000ff'></a><div style='height:100px;overflow:hidden'><a href=cut style='display:block;height:300px;background:#00ff00'></a></div>
            <div style='position:relative;z-index:2;height:50px;background:#ff0000'></div><div style='margin-top:-50px;height:2000px;background:#ffff00'></div>
            """)
        let top = page.picture(height: 200), later = page.picture(height: 200, scroll: 500)
        XCTAssertEqual([top[600 * 20 + 9], top[600 * 60 + 9], top[600 * 120 + 9], top[600 * 160 + 9]], [0xFF0000FF, 0xFF00FF00, 0xFFFF0000, 0xFFFFFF00])
        XCTAssertEqual([later[600 * 20 + 9], later[600 * 60 + 9]], [0xFF0000FF, 0xFFFFFF00])
        XCTAssertEqual(page.link(x: 9, y: 520, scroll: 500), "bar")
        XCTAssertEqual(page.link(x: 9, y: 60), "cut")
        XCTAssertNil(page.link(x: 9, y: 160))
        XCTAssertEqual(page.page.height, 2100)
    }

    func testWhatStyleSheetsPutIn() throws {
        let page = LaidOut("<style>p::before{content:'\\201C' attr(title) ' '}p:after{content:' end';color:red}b::before{color:red}i::before{content:none}</style><p title=said>word</p><q>x</q> <b>y</b> <i>z</i>")
        XCTAssertEqual(page.lines, ["\u{201C}said word end", "\u{201C} x \u{201D} y z"])
        XCTAssertEqual(try page.style("end").color, 0xFFFF0000)
        styleDocument(page.document, 600, 600)      // once more, as after a change of size
        layOutDocument(page.document, 600, 600, &page.page)
        XCTAssertEqual(page.lines.first, "\u{201C}said word end")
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
        let pieces = ["<p>", "</p>", "<div style='", "'>", "<b>", "</b>", "<table><tr><td>", "</table>", "<td rowspan=3 colspan=2>", "float:left;", "float:right;", "clear:both;", "display:flex;", "display:grid;", "flex-direction:column;", "position:absolute;", "position:relative;", "overflow:hidden;height:20px;", "height:100%;", "bottom:0;", "grid-template-columns:repeat(auto-fit,minmax(50px,1fr));", "z-index:-1;", "<li>", "<ul>", "</ul>", "<style>", "</style>", "{", "}", "(", "calc(1px + ", "var(--a)", "--a:var(--a);", "display:inline-block;", "width:1e9px;",
                      "font-size:9999px;", "white-space:pre;", "background:red;", "padding:3px;", "<br>", "&#x", "\"", "'", "<!--", "-->", "text ", "more words here ", "\u{E9}", "<select><option>x", "</select>", "<img alt='a b'>", "@media (", ":not(", "\\", "<a href=x>", "</a>"]
        for _ in 0..<400 { _ = LaidOut((0..<60).map { _ in pieces.randomElement(using: &random)! }.joined(), width: [64, 300, 900].randomElement(using: &random)!).picture(height: 60) }
        let start = Date()
        _ = LaidOut(String(repeating: "<span style='display:inline-block;padding:1px'>x ", count: 60))
        for box in ["<table><tr><td>", "<div style='display:flex'><div>", "<div style='display:grid;height:900px'>", "<div style='float:left'>", "<div style='position:absolute;top:0;bottom:0'>"] { _ = LaidOut(String(repeating: box, count: 60) + "x") }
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
