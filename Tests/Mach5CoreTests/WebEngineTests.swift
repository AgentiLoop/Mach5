import ImageIO
import UniformTypeIdentifiers
import Metal
import Pads
import XCTest
@testable import Mach5Core
@testable import Mach5Network
import Mach5Raster
import WebEngine

/// X51's own web engine: alone, compiled for this Mac, and as the program behind StrataSphere.
final class WebEngineTests: DesktopTestCase {
    /// Without fonts, whatever is set outside, but where a test asks for them.
    override class func setUp() { super.setUp(); useFontFolder("/none") }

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

    /// Rows of large areas are shared out among threads; every pixel is the same as when one does them all.
    func testThreadsPaintTheSamePicture() throws {
        let html = try String(contentsOf: URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/painting.html"), encoding: .utf8)
        var bitmap = Bitmap(), noise = (0..<900 * 700).map { UInt32(truncatingIfNeeded: $0 &* 2654435761) | 0xFF000000 }
        defer { workersWanted = 0 }
        var pictures: [[UInt32]] = [], resized: [[UInt32]] = [], jpegs: [[UInt32]] = []
        let jpeg = try XCTUnwrap(noisyJPEG(width: 1500, height: 1100))
        for _ in 0..<2 { _ = LaidOut(html, width: 1280).picture(height: 800) }      // shadows seen before are kept, a little rounded
        for count: Int32 in [1, 2, 8] {
            workersWanted = count
            pictures.append(LaidOut(html, width: 1280).picture(height: 800))
            noise.withUnsafeMutableBufferPointer { pixels in
                let picture = Bitmap(width: 900, height: 700, columns: 900, rows: 700, isOpaque: 1, pixels: pixels.baseAddress)
                let made = withUnsafePointer(to: picture) { resizedPixels($0, 611, 433) }
                resized.append(Array(UnsafeBufferPointer(start: made, count: 611 * 433)))
                free(made)
            }
            XCTAssertEqual(jpeg.withUnsafeBufferPointer { readBitmap($0.baseAddress, $0.count, &bitmap) }, 1)
            jpegs.append(Array(UnsafeBufferPointer(start: bitmap.pixels, count: Int(bitmap.columns * bitmap.rows))))
            freeBitmap(&bitmap)
        }
        for (name, results) in [("page", pictures), ("resized", resized), ("JPEG", jpegs)] {
            XCTAssertGreaterThan(Set(results[0]).count, 1000, name)
            for index in 1...2 { XCTAssertTrue(results[index] == results[0], "\(name), \(index)") }
        }
    }
    private func noisyJPEG(width: Int, height: Int) -> [UInt8]? {
        var pixels = (0..<width * height).map { UInt32(truncatingIfNeeded: ($0 / 5) &* 2654435761) | 0xFF }
        let data = NSMutableData()
        guard let context = CGContext(data: &pixels, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue),
              let image = context.makeImage(), let destination = CGImageDestinationCreateWithData(data, UTType.jpeg.identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(destination, image, nil)
        return CGImageDestinationFinalize(destination) ? [UInt8](data as Data) : nil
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
    func testAttributeRuleCandidatesPreserveMatchingAndCascade() throws {
        let page = LaidOut("""
            <style>
            [data-key="Aa"]{color:#123456} [data-key="B@"]{color:#abcdef}
            [data-empty=""]{color:#112233} [type="button"]{color:#223344}
            [data-case="Yes"]{color:#334455}
            [data-key="Aa"][data-extra="yes"]{color:#445566}
            [data-order="yes"]{color:red}.chosen{color:blue}[data-order="yes"]{color:lime}
            [data-force="yes"]{color:teal!important}
            [data-list="one"],[data-list="two"]{color:#556677}
            [data-parent="yes"]>[data-child="yes"]{color:#667788}
            [data-before="yes"]+[data-after="yes"]{color:#778899}
            [data-key="Aa"]::before{content:'prefix';color:#8899aa}
            :is([data-nested="yes"]){color:#99aabb}
            [data-token~="two"]{color:#aabbcc}
            @media(min-width:500px){[data-media="yes"]{color:#bbccdd}}
            @media(max-width:500px){[data-media="yes"]{color:red}}
            </style>
            <p data-key="Aa">first</p><p data-key="B@">collision</p>
            <p data-key="none">miss</p><p data-other="Aa">other</p>
            <p data-empty="">empty</p><p>absent</p><p type="BUTTON">type</p>
            <p data-case="yes">lower</p><p data-case="Yes">upper</p>
            <p data-key="Aa" data-extra="yes">compound</p>
            <p class="chosen" data-order="yes">order</p>
            <p data-force="yes" style="color:red">important</p>
            <p data-list="one">listone</p><p data-list="two">listtwo</p>
            <section data-parent="yes"><p data-child="yes">child</p></section>
            <div data-before="yes"></div><p data-after="yes">sibling</p>
            <p data-nested="yes">nested</p><p data-token="one two">token</p>
            <p data-media="yes">media</p>
            """)
        // Aa and B@ collide in the value hash; the full selector must still be checked.
        for (word, color) in [("first", 0xFF123456), ("collision", 0xFFABCDEF), ("miss", 0xFF000000), ("other", 0xFF000000),
                              ("empty", 0xFF112233), ("absent", 0xFF000000), ("type", 0xFF223344), ("lower", 0xFF000000),
                              ("upper", 0xFF334455), ("compound", 0xFF445566), ("order", 0xFF00FF00), ("important", 0xFF008080),
                              ("listone", 0xFF556677), ("listtwo", 0xFF556677), ("child", 0xFF667788), ("sibling", 0xFF778899),
                              ("prefix", 0xFF8899AA), ("nested", 0xFF99AABB), ("token", 0xFFAABBCC), ("media", 0xFFBBCCDD)] as [(String, UInt32)] {
            XCTAssertEqual(try page.style(word).color, color, word)
        }
    }

    func testAttributeRuleMutationsAgreeWithFullRestyling() throws {
        let page = LaidOut("""
            <style>
            [data-key="Aa"]{color:#123456}[data-key="B@"]{color:#abcdef}
            [data-key="Aa"][data-extra="yes"]{color:#445566}
            [data-parent="yes"]>[data-child="yes"]{color:#667788}
            [data-before="yes"]+[data-after="yes"]{color:#778899}
            [data-key="Aa"]::before{content:'prefix';color:#8899aa}
            </style>
            <p id="own">own</p><section id="parent"><p id="child" data-child="yes">child</p></section>
            <div id="before"></div><p id="after" data-after="yes">after</p>
            """)
        func change(_ identity: String, _ attribute: String, _ value: String?, word: String, color: UInt32, prefix: Bool = false) throws {
            var candidate = page.document.pointee.body
            while let node = candidate, node.pointee.identity.map({ String(cString: $0) }) != identity {
                candidate = nodeAfter(node, page.document.pointee.body)
            }
            let node = try XCTUnwrap(candidate, "no element \(identity)")
            if let value { changeAttribute(page.document, node, attribute, value) }
            else { changeAttribute(page.document, node, attribute, nil) }
            _ = updateStyles(page.document, 600, 600)
            layOutDocument(page.document, 600, 600, &page.page)
            XCTAssertEqual(try page.style(word).color, color, "\(identity) \(attribute)=\(value ?? "absent")")
            XCTAssertEqual(page.words.contains { page.text($0) == "prefix" }, prefix)
            let incremental = page.words.map { "\(page.text($0)):\($0.style.pointee.color)" }
            styleDocument(page.document, 600, 600)
            layOutDocument(page.document, 600, 600, &page.page)
            XCTAssertEqual(page.words.map { "\(page.text($0)):\($0.style.pointee.color)" }, incremental)
        }
        try change("own", "data-key", "Aa", word: "own", color: 0xFF123456, prefix: true)
        try change("own", "data-extra", "yes", word: "own", color: 0xFF445566, prefix: true)
        try change("own", "data-extra", nil, word: "own", color: 0xFF123456, prefix: true)
        try change("own", "data-key", "B@", word: "own", color: 0xFFABCDEF)
        try change("own", "data-key", nil, word: "own", color: 0xFF000000)
        try change("parent", "data-parent", "yes", word: "child", color: 0xFF667788)
        try change("parent", "data-parent", nil, word: "child", color: 0xFF000000)
        try change("before", "data-before", "yes", word: "after", color: 0xFF778899)
        try change("before", "data-before", nil, word: "after", color: 0xFF000000)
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

    /// The words of GitHub's buttons are in such a column: the button is as wide as they are.
    func testAButtonIsAsWideAsItsColumnOfAtLeastNothing() throws {
        try check("", """
            <div style="display:flex"><div id=a style="display:flex;padding:0 10px"><span id=c style="flex:1 0 auto;display:grid;grid-template-columns:min-content minmax(0,auto) min-content"><i style="display:block;width:16px;height:16px"></i><div id=w class=b></div></span></div><div id=n class=b></div></div>
            """, ["a": [0, 0, 86, 30], "c": [10, 0, 66, 30], "w": [26, 0, 50, 30], "n": [86, 0, 50, 30]])
    }

    /// GitHub makes its tables blocks that scroll: the rows in them are still those of a table.
    func testRowsInABlockAreATable() throws {
        try check("table{display:block;width:max-content;max-width:100%;overflow:auto;border-spacing:0;border-collapse:collapse}td,th{padding:0}", """
            <table id=t><thead><tr><th id=a><div class=b></div><th id=b><div class=b></div></thead><tbody><tr><td id=c><div class=b></div><td id=d><div class=b></div></tbody></table>
            <div id=u style="height:50px"><span id=e style="display:table-cell"><div class=b></div></span><span id=f style="display:table-cell"><div class=b></div></span></div>
            """, ["t": [0, 0, 100, 60], "a": [0, 0, 50, 30], "b": [50, 0, 50, 30], "c": [0, 30, 50, 30], "d": [50, 30, 50, 30], "u": [0, 60, 800, 50], "e": [0, 60, 50, 30], "f": [50, 60, 50, 30]])
        XCTAssertEqual(LaidOut("<table style='display:block'><thead><tr><th>one<th>two</thead><tr><td>three<td>four</table>").lines, ["one two", "three four"])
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
        // But what has a higher level, or the same and comes later, is above what is fixed.
        let levels = LaidOut("""
            <body style='margin:0'><style>p{margin:0;width:50px;height:50px;position:absolute;top:0;background:#00ff00}.f{position:fixed;background:#0000ff}</style>
            <p class=f style='left:0'></p><p style='left:0;z-index:5'></p><p class=f style='left:100px'></p><p style='left:100px'></p>
            <p class=f style='left:200px;z-index:-1'></p><p style='left:200px'></p><p class=f style='left:300px;z-index:9'></p><p style='left:300px;z-index:7'></p>
            """).picture(height: 100)
        XCTAssertEqual([levels[600 * 20 + 9], levels[600 * 20 + 109], levels[600 * 20 + 209], levels[600 * 20 + 309]], [0xFF00FF00, 0xFF00FF00, 0xFF00FF00, 0xFF0000FF])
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

    // MARK: Pictures

    /// A picture with soft and hard changes, a part of it hardly to be seen.
    private static func testPicture(width: Int, height: Int, hasAlpha: Bool) -> CGImage {
        var pixels: [UInt8] = []
        for y in 0..<height { for x in 0..<width {
            let alpha = hasAlpha ? min(255, x * 512 / width) : 255
            pixels += [x * 255 / width, y * 255 / height, x > width / 2 && y > height / 2 ? 200 : 40].map { UInt8($0 * alpha / 255) } + [UInt8(alpha)]
        } }
        let context = pixels.withUnsafeMutableBytes { CGContext(data: $0.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!.makeImage()! }
        return context
    }

    /// This Mac's own way of writing it.
    private static func written(_ image: CGImage, as type: UTType, _ options: [CFString: Any] = [:]) throws -> Data {
        let data = NSMutableData(), destination = try XCTUnwrap(CGImageDestinationCreateWithData(data, type.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(destination, image, options as CFDictionary)
        XCTAssertTrue(CGImageDestinationFinalize(destination))
        return data as Data
    }

    /// Red, green, blue and alpha of what the engine reads, the colors weakened by alpha.
    private func read(_ data: Data) throws -> (width: Int, height: Int, pixels: [[Int]]) {
        var bitmap = Bitmap()
        let isRead = data.withUnsafeBytes { readBitmap($0.bindMemory(to: UInt8.self).baseAddress, data.count, &bitmap) }
        defer { freeBitmap(&bitmap) }
        guard isRead != 0 else { throw EmulationError.configuration("not read") }
        XCTAssertEqual([bitmap.columns, bitmap.rows], [bitmap.width, bitmap.height])
        return (Int(bitmap.width), Int(bitmap.height), (0..<Int(bitmap.columns * bitmap.rows)).map { let pixel = bitmap.pixels[$0]; return [16, 8, 0, 24].map { Int(pixel >> $0 & 255) } })
    }

    func testPicturesAreReadAsByThisMac() throws {
        let plain = Self.testPicture(width: 67, height: 45, hasAlpha: false), clear = Self.testPicture(width: 67, height: 45, hasAlpha: true)
        let progressive = [kCGImagePropertyJFIFDictionary: [kCGImagePropertyJFIFIsProgressive: true], kCGImageDestinationLossyCompressionQuality: 0.9] as [CFString: Any]
        for (name, image, type, options, tolerance) in [("png", plain, UTType.png, [:], 1), ("png with alpha", clear, .png, [:], 2), ("interlaced", clear, .png, [kCGImagePropertyPNGDictionary: [kCGImagePropertyPNGInterlaceType: 1]], 2),
                                                        ("jpeg", plain, .jpeg, [kCGImageDestinationLossyCompressionQuality: 0.9], 40), ("progressive", plain, .jpeg, progressive, 40), ("gif", plain, .gif, [:], 40)] as [(String, CGImage, UTType, [CFString: Any], Int)] {
            let data = try Self.written(image, as: type, options), result = try read(data)
            XCTAssertEqual([result.width, result.height], [67, 45], name)
            // What the Mac makes of the same file.
            let source = try XCTUnwrap(CGImageSourceCreateWithData(data as CFData, nil)), again = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
            var pixels = [UInt8](repeating: 0, count: 67 * 45 * 4)
            pixels.withUnsafeMutableBytes { CGContext(data: $0.baseAddress, width: 67, height: 45, bitsPerComponent: 8, bytesPerRow: 67 * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!.draw(again, in: CGRect(x: 0, y: 0, width: 67, height: 45)) }
            let differences = result.pixels.enumerated().map { index, pixel in (0..<4).map { abs(pixel[$0] - Int(pixels[index * 4 + $0])) }.max()! }
            XCTAssertLessThanOrEqual(differences.max()!, type == .png ? tolerance : 6, name)
        }
    }

    /// Made with cwebp from one picture: with less detail, lossless, and with alpha. The colors are those dwebp gives.
    func testWebP() throws {
        let files = [
            ("UklGRsgAAABXRUJQVlA4ILwAAAAwBACdASoYABAAPm0skkWkIqGYBABABsSzgF+c7gW+QoX91dmyAkuYMlgA/s4HH7amSZVqRYDMBB8tC0prJylPRS+9YAv+Hxz7LFXRzih/MuS9j0++/HOcWQXhAi2qmkp7QJRiu9mRvwVmYQ81HUUho+Jzi65qx4ODY7TeSQiMwlIk9dSJBJpxVptQqWQ73rZ17y2a/+3M5Irr2yZ3f/gswZBFN+Mn+i0ITWQsaELNjGOVRASyCOkgMEkAAA==",
             [[156, 160, 149, 255], [94, 97, 89, 255], [124, 123, 144, 255]]),
            ("UklGRuIDAABXRUJQVlA4TNUDAAAvF8ADEE2ISVPMvI3ofxAvFKRtwKLsEGnbJpfBoys4evQ/TKj/0citrU2RnL/+qmrurellEjOjia4CkC8XbbI2DqWgDPYoAmZmZm4sGs6hdBSCAllXJsRGkiQpWdWzx49L2H4W8cMyzHRBsm23kfK+ZBc5Z2aM2ATbZys5Z6iyJNm2bZt21I9j27aTsm3btut/7afYnACAwDnn2hCch3gfR9kKHvMZ5D+F3EVI9sLWRVj7ePri5ttcaGCxeLlaWbhebwBsucFLRyFLoEywNOy4eGvcNNWLaiGKF0Vmbcxkuc48DfL/T4mT8no9dO5bVacgWxpwBCL2RWn+OHrC7ju4Yywr2nOyCrcK1sjTz7EwFliz8WnnKrfNyeazj72ffuDaFAwfg5IFCJ1zhyAW/NbavbLXOk8TmAhltZbKU1QM7QERuEyGaSWp4DtsatW2D4zzP9DzR+LZ94qDL6Dqj/t3l+8q2/2Ett+S5LjXlGgpZkgbqEhbhiMh0IAkUEtOJK+J0psePQXjrIzufWbep/koAQiuQg5l7IWOF1p2qE0VQzK0OLTBlHYXbldjfEkZIIlQJOJZpEnkoKok96jKs2T0nsOQTvBT0iYeYOtptVtL4CX8Safk2jjmVHVqVwNpRLkqpe7ElIjEWkghKIXZUJmyjSeHDbeevgoVf8WkVz60O65LqtQ78LtX4JZtM/z/4UkV4ferNkz5hjy+zFpb0CJGSsH8LivPOcpmVu59j5YNn71Az7XQG3wC6SprirkWnzOxIKvCYxrDxhTVxJHfuJiZxyCE7D/8pmksdU3BD5o2hCls5c99bo6/p3bao+DIetUK3nc34jBeA435rA5G+vlxwbt7JNu1ssCFdEyeaVPAkMdh2eb2fM5dYmMxWm9Fp8/TKXqpY/kerxl9p+2Rh1GgJVxOBUUMxKCMnwK4dlxDMAxM+zgJ8C0dm+c6/FWs3Q1+e573jqfFmpMmXHGZwHUGfZWUx0wInTShrYBpwN3XIMQ1kfEgJzVd2rA5KZ9H4tvP//zrnV7/nLcQYOMDZPNzt02Fk41WT1FFf1FZZpRpGg+jNkbNMzArF6nUO7zRiiS1KTSthM3kx4wvb4jfm0IlfbxMADh3D9Lf51GtNONf6XsFNVKZJhlKIsixsfhLMigQX75ZwbrvWqLxmV8a/0r8J4r5bbVdr7hJAPRfgOg7ewX+X9VNjKnDrOwiWHNUWW23F31jTpmcwJdrYrZC/61zBttX7UVFPB8Fs3yEbujfDDL7PRX6hxXjyhJqK5BHpWYZWtOKyZiLuk2buZTy18j9gkcA+gEA",
             [[0, 0, 0, 0], [96, 94, 89, 255], [49, 50, 56, 103]]),
            ("UklGRvYBAABXRUJQVlA4WAoAAAAQAAAAFwAADwAAQUxQSBMBAAABuTJE9D8AQbbttM2TFGZmZt7/MsrMzK0ZJZXbJURMwAQgAAAREBYXFxUkeUwGk4OT4HsiLKuiJi8hhCI4l+bRjTsKl/SFyegaKqFsBosHgmLiIny3DpxTCQABJXM9nMIjAQAwIXEFVRXSoR3POCpnpemJD36mmISygawzmxQRIx2vBPh9UNZQ1pETGX2cAH+lMrp8J9IyVPB3JifuCUUJ/0AAJWk0SQnEnwSNKeXVuaimKOIPku4SF2Pad6elI4r6laA7daOO4u6tUbV1ZYRQPwiOF8euFAUBOK6se5DVUpESEUCA4LMobl3Q1QUBALge7Duhi0hLiwkCl0mhcKUkUPAtp7t36dYbhwBAEBFZUQx8BQBWUDggvAAAAJAEAJ0BKhgAEAA+nT6ZSCWjIqEwCACwE4llAMT4iQOCEe1ixlDp6A2t9E1fiAD+22oQ78/mRcq0c8cIyW70Tam33+SN0yZvYGhRXftBpWEmZXI5JtyUanXk9zC91EyiH2S7/zT5X4ylmxkR/pgo7TOK+ZiA8bhBD5/8Mrdy82P5Tm9oeMgr6XgMErOfd3dVoLo5UjUK5oYKb0kP91syAj9hBNx2V2W82WsVXfUQA8MI5gGNDWJw/C6KJAAA",
             [[0, 0, 0, 0], [83, 85, 69, 255], [48, 48, 61, 103]])
        ]
        for (index, (text, wanted)) in files.enumerated() {
            let result = try read(try XCTUnwrap(Data(base64Encoded: text)))
            XCTAssertEqual([result.width, result.height], [24, 16], "\(index)")
            for (place, color) in zip([0, 8 * 24 + 12, 12 * 24 + 20], wanted) { for part in 0..<4 { XCTAssertEqual(Double(result.pixels[place][part]), Double(color[part]), accuracy: 3, "\(index) at \(place)") } }
        }
    }

    func testDamagedPictures() throws {
        let image = Self.testPicture(width: 90, height: 60, hasAlpha: true), files = try [UTType.png, .jpeg, .gif].map { try Self.written(image, as: $0) }
        var random = SystemRandomNumberGenerator()
        for round in 0..<600 {
            var data = files[round % 3]
            for _ in 0..<Int.random(in: 1...12, using: &random) { data[Int.random(in: 8..<data.count, using: &random)] = UInt8.random(in: 0...255, using: &random) }
            if round % 4 == 0 { data = data.prefix(Int.random(in: 8..<data.count, using: &random)) }
            var bitmap = Bitmap()
            _ = data.withUnsafeBytes { readBitmap($0.bindMemory(to: UInt8.self).baseAddress, data.count, &bitmap) }
            freeBitmap(&bitmap)
        }
    }

    func testGradients() {
        let page = LaidOut("<body style='margin:0'><div style='height:100px;background:linear-gradient(to right,#ff0000,#0000ff)'></div><div style='height:100px;background:linear-gradient(#000,transparent) #ffffff'></div>"), picture = page.picture(height: 200)
        func parts(_ x: Int, _ y: Int) -> [Double] { [16, 8, 0].map { Double(picture[y * 600 + x] >> $0 & 255) } }
        for (place, color) in [(parts(2, 50), [254, 0, 1]), (parts(300, 50), [127, 0, 128]), (parts(598, 50), [1, 0, 254]), (parts(300, 101), [3, 3, 3]), (parts(300, 175), [191, 191, 191])] as [([Double], [Double])] {
            for part in 0..<3 { XCTAssertEqual(place[part], color[part], accuracy: 3) }
        }
    }

    /// What does not fit into a box of fixed height reaches out of it, or can be scrolled there.
    // MARK: Drawings

    /// Checks single pixels of a page that is 600 wide.
    private func check(_ html: String, _ expected: [(x: Int, y: Int, color: UInt32)], line: UInt = #line) {
        let picture = LaidOut("<!DOCTYPE html><style>body{margin:0}svg{display:block}</style>" + html).picture(height: 300)
        for (x, y, color) in expected {
            let found = picture[y * 600 + x]
            let isAlike = [16, 8, 0].allSatisfy { abs(Int(found >> $0 & 255) - Int(color >> $0 & 255)) <= 3 }
            XCTAssertTrue(isAlike, "\(x), \(y): \(String(found & 0xFFFFFF, radix: 16)), not \(String(color, radix: 16))", line: line)
        }
    }

    func testShapesOfDrawings() {
        let white: UInt32 = 0xFFFFFF, red: UInt32 = 0xFF0000, blue: UInt32 = 0x0000FF, green: UInt32 = 0x008000
        // The basic ones, with lines, and what is cut out by going round the other way or by even and odd.
        check("""
            <svg width=600 height=100><rect x=10 y=10 width=80 height=80 fill=red rx=20 /><circle cx=150 cy=50 r=40 fill=none stroke=blue stroke-width=10 /><path d="M200 10h80v80h-80zm20 20v40h40v-40z" style="fill:green"/>
            <path fill-rule=evenodd d="M300 10h80v80h-80zM320 30h40v40h-40z"/><polyline points="410,10 410,90 490,90" fill=none stroke=red stroke-width=20 stroke-linejoin=round /><line x1=520 y1=50 x2=580 y2=50 stroke=blue stroke-width=20 stroke-linecap=round stroke-dasharray="0 30"/></svg>
            """, [(50, 50, red), (12, 12, white), (30, 12, red), (150, 50, white), (150, 10, blue), (110, 50, blue), (210, 50, green), (240, 50, white), (310, 50, 0), (340, 50, white), (410, 50, red), (450, 90, red), (430, 60, white), (402, 98, white), (520, 50, blue), (535, 50, white), (550, 50, blue)])
        // Arcs with their flags written together, curves, and everything beside the last place.
        check("<svg width=600 height=100><path d='M10 50a40 40 0 1180 0z' fill=red /><path d='M110 90C110-10 190-10 190 90' fill=blue /><path d='m210 10 80 0 0 80-80 0zm20 20 40 0 0 40-40 0z' fill=green fill-rule=evenodd /></svg>",
              [(50, 30, red), (50, 70, white), (50, 12, red), (150, 30, blue), (115, 20, white), (150, 10, white), (220, 50, green), (250, 50, white)])
        // Moves, views, and what lets the drawing keep its shape.
        check("<svg width=100 height=50 viewBox='0 0 10 10'><rect width=10 height=10 fill=red /></svg><svg width=100 height=50 viewBox='0 0 10 10' preserveAspectRatio=none><rect width=10 height=10 fill=blue /></svg><svg width=100 height=100 viewBox='-50 -50 100 100'><g transform='rotate(45) scale(2)'><rect x=-15 y=-15 width=30 height=30 fill=green /></g></svg>",
              [(10, 25, white), (50, 25, red), (90, 25, white), (3, 75, blue), (50, 110, green), (15, 115, white), (50, 105, white)])
        // One seen through as a whole is not the same as its parts.
        check("<svg width=200 height=100><g opacity=.5><rect width=60 height=60 fill=red /><rect x=30 width=60 height=60 fill=blue /></g><g fill=red><rect x=100 width=60 height=60 fill-opacity=.5 /></g></svg>", [(10, 10, 0xFF7F7F), (45, 10, 0x7F7FFF), (80, 10, 0x7F7FFF), (120, 10, 0xFF7F7F)])
    }

    func testPaintOfDrawings() {
        let white: UInt32 = 0xFFFFFF, red: UInt32 = 0xFF0000, blue: UInt32 = 0x0000FF, green: UInt32 = 0x008000
        let definitions = """
            <linearGradient id=g><stop offset=0 stop-color=red /><stop offset=1 stop-color=blue /></linearGradient><linearGradient id=h xlink:href="#g" x2=0 y2=1 /><radialGradient id=r><stop offset=0 stop-color=red /><stop offset=1 stop-color=blue /></radialGradient>
            <clipPath id=c><circle cx=50 cy=50 r=40 /></clipPath><mask id=m><rect width=50 height=100 fill=white /></mask><pattern id=p width=20 height=20 patternUnits=userSpaceOnUse><rect width=10 height=20 fill=red /></pattern><symbol id=s viewBox="0 0 2 2"><path d="M0 0h1v2h-1z"/><path d="M1 0h1v2h-1z" fill=blue /></symbol>
            <filter id=f><feOffset dx=50 /></filter><filter id=b><feGaussianBlur stdDeviation=5 /></filter>
            """
        check("<svg width=600 height=100><defs>\(definitions)</defs><rect width=100 height=100 fill='url(#g)'/><rect x=100 width=100 height=100 fill='url(#h)'/><circle cx=250 cy=50 r=50 fill='url(#r)'/><rect x=300 width=100 height=100 fill='url(#nothing) green'/><rect x=400 width=100 height=100 fill='url(#p)'/></svg>",
              [(2, 50, 0xFA0005), (50, 50, 0x7F0080), (98, 50, 0x0500FA), (150, 2, 0xFA0005), (150, 98, 0x0500FA), (250, 50, 0xFD0002), (275, 50, 0x7F0080), (350, 50, green), (405, 50, red), (415, 50, white), (425, 50, red)])
        // What is seen elsewhere gets its color there, but for what it says itself.
        check("<style>.k{fill:currentColor}</style><svg width=600 height=100><defs>\(definitions)</defs><g clip-path='url(#c)'><rect width=100 height=100 fill=red /></g><g transform='translate(100)'><rect width=100 height=100 fill=red mask='url(#m)'/></g><use href='#s' x=200 width=100 height=100 class=k style='color:green'/><rect x=300 width=50 height=50 fill=red filter='url(#f)'/><rect x=420 y=20 width=60 height=60 filter='url(#b)'/></svg>",
              [(50, 50, red), (12, 12, white), (120, 50, red), (180, 50, white), (220, 50, green), (280, 50, blue), (320, 20, white), (450, 50, 0), (420, 50, 0x757575), (400, 50, white)])
        // An icon as a mask, and a drawing behind an element.
        let icon = "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 10'%3E%3Cpath d='M0 0h5v10h-5z' fill='red'/%3E%3C/svg%3E"
        let address = strdup("http://a.test/")!
        defer { free(address) }
        let html = Array("<!DOCTYPE html><style>body{margin:0}div{width:40px;height:40px}</style><div style=\"background:green;-webkit-mask:url(&quot;\(icon)&quot;)\"></div><div style=\"background:blue url(&quot;\(icon)&quot;)\"></div>".utf8)
        let laid = LaidOut("", bytes: html)
        laid.document.pointee.address = UnsafePointer(address)
        layOutDocument(laid.document, 600, 600, &laid.page)
        let picture = laid.picture(height: 200)
        for (x, y, color) in [(10, 20, green), (30, 20, white), (10, 60, red), (30, 60, blue)] { XCTAssertEqual(picture[y * 600 + x] & 0xFFFFFF, color, "\(x), \(y)") }
    }

    func testRoomOfDrawings() throws {
        // WebKit's places.
        let page = LaidOut("<!DOCTYPE html><style>body{margin:0}svg{border:0 solid red;background:#eee}</style><div style='width:300px'><svg id=a viewBox='0 0 40 20'></svg></div><div style='display:flex;width:400px'><svg id=b viewBox='0 0 100 50'></svg><b style='width:100px'></b></div><div style='display:flex'><svg id=c viewBox='0 0 24 24' width=24 height=24></svg><svg id=d viewBox='0 0 24 24' height=30></svg></div><svg id=e width=100 height=40 viewBox='0 0 100 40' style='height:auto;width:50px;display:block'></svg><svg id=f style='display:block'></svg>")
        for (name, width, height) in [("a", 300, 150), ("b", 320, 160), ("c", 24, 24), ("d", 30, 30), ("e", 50, 20), ("f", 300, 150)] as [(String, Double, Double)] {
            let box = try page.box(name)
            XCTAssertEqual(box.width, width, accuracy: 0.6, name)
            XCTAssertEqual(box.height, height, accuracy: 0.6, name)
        }
        // What is written in one is not text of the page, and an element that cannot be in one ends it.
        XCTAssertEqual(LaidOut("a <svg width=10><title>no</title><text>nor this</text><g><path /></svg> b<p>c <svg><g><p>d").lines, ["a b", "c", "d"])
        let drawn = LaidOut("<svg VIEWBOX='0 0 1 1'><LINEARGRADIENT id=x /></svg>"), node = try XCTUnwrap(nodeWithIdentity(drawn.document, "x"))
        XCTAssertEqual(String(cString: node.pointee.name), "linearGradient")
        XCTAssertNotNil(attributeOf(node.pointee.parent, "viewBox"))
    }

    func testDamagedDrawings() {
        let start = Date()
        for html in ["<svg><use href='#a' id=a /><g id=b><use href='#b'/><use href='#b'/></g><use href='#b'/></svg>", "<svg><path d='M0 0L1e999 5 NaN 3' stroke=red /><path d='M1' /><rect width=1e30 height=1e30 stroke=red stroke-width=1e30 /></svg>",
                     "<svg><defs><pattern id=p width=1 height=1><rect width=9 height=9 fill='url(#p)'/></pattern><clipPath id=c><g clip-path='url(#c)'><rect width=9 height=9 /></g></clipPath><mask id=m><rect mask='url(#m)' width=9 height=9 /></mask></defs><rect width=99 height=99 fill='url(#p)' clip-path='url(#c)' mask='url(#m)'/></svg>",
                     "<svg viewBox='0 0 0 0'><rect width=9 height=9 /></svg><svg viewBox='1 2 3'><circle r=-5 /></svg><svg width=1e9 height=1e9><circle r=5 /></svg>", "<svg><path d='M0 0H1e6' stroke=red stroke-dasharray='.0001 .0001'/><g transform='scale(1e9) rotate(NaN)'><text textLength=1e9>abc</text></g></svg>",
                     "<svg>" + String(repeating: "<g opacity=.9>", count: 300) + "<rect width=9 height=9 />"] { _ = LaidOut(html).picture(height: 100) }
        XCTAssertLessThan(Date().timeIntervalSince(start), 5)
    }

    func testBoxesThatScroll() throws {
        let page = LaidOut("<body style='margin:0'><div id=s style='height:100px;overflow:auto;background:#eee'><div style='height:60px;background:#ff0000'></div><div style='height:300px;background:#0000ff'></div></div><div id=a style='height:20px;background:#00ff00'></div>")
        XCTAssertEqual(try page.box("a").y, 100)
        let node = try page.box("s").node!
        XCTAssertEqual(node.pointee.scrollRange, 260)
        var picture = page.picture(height: 130)
        XCTAssertEqual([picture[600 * 50 + 9], picture[600 * 99 + 9], picture[600 * 101 + 9]], [0xFFFF0000, 0xFF0000FF, 0xFF00FF00])
        node.pointee.scrolled = 100
        layOutDocument(page.document, 600, 600, &page.page)
        picture = page.picture(height: 130)
        XCTAssertEqual([picture[600 * 50 + 9], picture[600 * 101 + 9]], [0xFF0000FF, 0xFF00FF00])
    }

    // MARK: Forms

    private func control(_ identity: String, _ page: LaidOut) throws -> UnsafeMutablePointer<Control> { try XCTUnwrap(nodeWithIdentity(page.document, identity)?.pointee.control, "no control \(identity)") }
    private func value(_ control: UnsafeMutablePointer<Control>) -> String { String(cString: control.pointee.value.bytes) }
    private func type(_ text: String, _ control: UnsafeMutablePointer<Control>) { typeText(control, text, text.utf8.count) }

    /// Where the form `f` goes, and with what, if that button is pressed.
    private func sent(_ page: LaidOut, button: String? = nil, from address: String = "http://a.test/dir/page?old=1#x") throws -> (address: String, kind: String, body: String)? {
        var submission = Submission()
        page.document.pointee.address = UnsafePointer(strdup(address))
        defer { freeBuffer(&submission.body) }
        guard submitForm(page.document, nodeWithIdentity(page.document, "f"), try button.map { try control($0, page) }, 3, 4, address, &submission) != 0 else { return nil }
        let text = withUnsafeBytes(of: submission.address) { String(cString: $0.bindMemory(to: CChar.self).baseAddress!) }, kind = withUnsafeBytes(of: submission.kind) { String(cString: $0.bindMemory(to: CChar.self).baseAddress!) }
        return (text, submission.isPost != 0 ? kind : "", submission.isPost != 0 ? String(cString: submission.body.bytes) : "")
    }

    func testWhatFormsSend() throws {
        let fields = """
            <input name=a value="x y&z=\u{E9}"><input type=hidden name=h value=1><input type=checkbox name=c><input type=checkbox name=d checked><input type=radio name=r value=1><input type=radio name=r value=2 checked>
            <select name=s><option>One<option value=2 selected>Two</select><select name=m multiple><option selected>p<option>q<option selected>r</select><textarea name=t>\nl1\nl2</textarea><input name=off value=no disabled>
            <fieldset disabled><input name=off2 value=no></fieldset><input value=unnamed><input type=submit id=b1 name=go value=First><button id=b2 name=go value=second>Second</button><input type=image id=b3 name=pic>
            """
        let body = "a=x+y%26z%3D%C3%A9&h=1&d=on&r=2&s=2&m=p&m=r&t=l1%0D%0Al2"
        let get = LaidOut("<form id=f action='../go?gone'>\(fields)</form><input name=outside value=1><input form=f name=far value=2>")
        XCTAssertEqual(try sent(get)?.address, "http://a.test/go?\(body)&far=2")
        XCTAssertEqual(try sent(get, button: "b2")?.address, "http://a.test/go?\(body)&go=second&far=2")
        XCTAssertEqual(try sent(get, button: "b3")?.address, "http://a.test/go?\(body)&pic.x=3&pic.y=4&far=2")
        let post = LaidOut("<form id=f method=POST>\(fields)</form>"), result = try XCTUnwrap(try sent(post, button: "b1"))
        XCTAssertEqual([result.address, result.kind, result.body], ["http://a.test/dir/page?old=1", "application/x-www-form-urlencoded", body + "&go=First"])
        let parts = try XCTUnwrap(try sent(LaidOut("<form id=f method=post enctype=multipart/form-data action=/up><input name='a\"b' value='v \u{E9}'><input type=file name=u></form>")))
        let border = try XCTUnwrap(parts.kind.components(separatedBy: "boundary=").last)
        XCTAssertEqual(parts.body, "--\(border)\r\nContent-Disposition: form-data; name=\"a%22b\"\r\n\r\nv \u{E9}\r\n--\(border)\r\nContent-Disposition: form-data; name=\"u\"; filename=\"\"\r\nContent-Type: application/octet-stream\r\n\r\n\r\n--\(border)--\r\n")
        // A form that is spread over a table belongs together; one in another is none.
        XCTAssertEqual(try sent(LaidOut("<table><form id=f action=/t><tr><td><input name=a value=1><tr><td><form id=g><input name=b value=2></table></form><input name=c value=3>"))?.address, "http://a.test/t?a=1&b=2")
        XCTAssertNil(try sent(LaidOut("<form id=f action='http://[' method=dialog></form>")))
    }

    func testTypingInFields() throws {
        let page = LaidOut("<input id=a value=abc maxlength=6><input id=p type=password><textarea id=t>one two</textarea><input id=l readonly value=fixed><input type=radio id=r1 name=r checked><input type=radio id=r2 name=r><select id=s><option disabled>x<option id=o1>y<option id=o2>z</select>")
        let field = try control("a", page), secret = try control("p", page), area = try control("t", page), locked = try control("l", page)
        type("d", field); type("\u{E9}", field)
        XCTAssertEqual(value(field), "abcd\u{E9}")
        type("more\nlines", field)
        XCTAssertEqual(value(field), "abcd\u{E9}m", "it holds six letters")
        eraseText(field, 0, 0); eraseText(field, 0, 0)
        XCTAssertEqual(value(field), "abcd", "a letter with a mark goes at once")
        field.pointee.anchor = 1; field.pointee.caret = 3
        type("X", field)
        XCTAssertEqual(value(field), "aXd")
        undoTyping(field)
        XCTAssertEqual(value(field), "abcd")
        undoTyping(field)
        XCTAssertEqual(value(field), "aXd")
        type("s\u{E9}crets", secret)
        eraseText(secret, 0, 1)
        XCTAssertEqual(value(secret), "", "where a word ends must not be seen")
        type("\nthree", area)
        eraseText(area, 0, 1)
        XCTAssertEqual(value(area), "one two\n")
        type("x", locked); eraseText(locked, 0, 0)
        XCTAssertEqual(value(locked), "fixed")
        XCTAssertEqual(WebEngine.check(page.document, try control("r2", page)), try control("r1", page))
        XCTAssertEqual([try control("r1", page).pointee.isOn, try control("r2", page).pointee.isOn], [0, 1])
        XCTAssertEqual(try control("o1", page).pointee.isOn, 1, "the first that can be chosen is")
        chooseOption(try control("o2", page))
        XCTAssertEqual(String(cString: chosenLabel(try control("s", page))), "z")
    }

    /// Menus made of a hidden box and its label: only what can look different is styled again, with the same result as all of it.
    func testStylesThatDependOnABox() throws {
        let page = LaidOut("<style>#m{display:none}#k:checked~#m{display:block;color:red}#k:checked+i{color:lime}details[open] b{color:blue}</style><p><input type=checkbox id=k><i>i</i><div></div><input type=checkbox id=k2><div id=n>x</div></p><section><input type=checkbox id=k3></section><div><input id=k type=checkbox><i>j</i><span id=m>menu</span></div><details id=d><summary>s</summary><b>inside</b></details>".replacingOccurrences(of: "<p><input type=checkbox id=k>", with: "<p><input type=checkbox>"))
        XCTAssertFalse(page.lines.joined().contains("menu"))
        let box = try control("k", page)
        WebEngine.check(page.document, box)
        restyleFrom(page.document, box.pointee.node, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        XCTAssertEqual(try page.style("menu").color, 0xFFFF0000)
        XCTAssertEqual(try page.style("j").color, 0xFF00FF00)
        XCTAssertEqual(try page.style("i").color, 0xFF000000)
        let details = nodeWithIdentity(page.document, "d")
        setAttribute(page.document, details, "open", "")
        restyleFrom(page.document, details, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        XCTAssertEqual(try page.style("inside").color, 0xFF0000FF)
        let before = page.lines
        styleDocument(page.document, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        XCTAssertEqual(page.lines, before)
    }

    func testLinesOfAField() throws {
        let page = LaidOut("<style>textarea{width:120px;height:60px;padding:0;border:0;font:16px sans-serif}</style><textarea id=t>aaaa bbbb cccc dddd eeee\n\nx</textarea>")
        let item = try XCTUnwrap(page.items.first { $0.kind == ItemField })
        XCTAssertEqual([item.width, item.height], [120, 60])
        var here = item, line = FieldLine(), lines: [String] = []
        let text = Array(value(try control("t", page)).utf8)
        fieldLineAt(&here, 0, &line)
        while true {
            lines.append(String(decoding: text[Int(line.start)..<Int(line.end)], as: UTF8.self))
            if line.next < 0 { break }
            fieldLineAt(&here, line.next, &line)
        }
        XCTAssertGreaterThan(lines.count, 3)
        XCTAssertEqual(lines.suffix(2), ["", "x"])
        XCTAssertEqual(lines.dropLast(2).joined(), "aaaa bbbb cccc dddd eeee")
        XCTAssertEqual(fieldPlaceAt(&here, 0, 2), 0)
        XCTAssertEqual(fieldPlaceAt(&here, 500, 500), Int32(text.count))
        let area = try control("t", page)
        area.pointee.caret = Int32(text.count)
        showCaret(&here)
        XCTAssertEqual(area.pointee.scrolledDown, Double(lines.count) * fieldLineHeight(item.style) - 60)
        moveCaretDown(&here, -2, 0)
        XCTAssertLessThan(area.pointee.caret, Int32(text.count - 2))
    }

    func testTheTextThatIsSelected() throws {
        let page = LaidOut("<p>First <b>bold</b>, words</p><ul><li>one<li>two<br>three</ul><table><tr><td>a<td>b</table><pre>x  y\n  z</pre>", width: 120)
        selectAll(&page.page)
        func selected() -> String { var text = Buffer(); defer { freeBuffer(&text) }; selectedText(&page.page, &text); return String(cString: text.bytes) }
        XCTAssertEqual(selected(), "First bold, words\none\ntwo\nthree\na\tb\nx  y\n  z")
        let word = try page.word("bold"), place = textPlaceAt(&page.page, word.x + word.width / 2, word.y - 4, 0)
        XCTAssertEqual(place.number, word.number)
        selectAround(&page.page, place, 0)
        XCTAssertEqual(selected(), "bold,")
        selectAround(&page.page, place, 1)
        XCTAssertEqual(selected(), "First bold, words")
        page.page.selection.0 = TextPlace(number: word.number, byte: 3)
        page.page.selection.1 = TextPlace(number: 0, byte: 2)
        XCTAssertEqual(selected(), "rst bol")
        XCTAssertTrue(page.picture(height: 60).contains(0xFFB4D5FE), "it is not seen")
    }

    // MARK: Cookies

    func testCookiesGoWhereTheyCameFrom() {
        var jar = Jar()
        defer { freeJar(&jar) }
        let now: UInt32 = 1_790_000_000
        func take(_ address: String, _ lines: String...) { for line in lines { takeCookie(&jar, address, line, now) } }
        func given(_ address: String, _ reach: Reach = ReachSame, at time: UInt32 = now) -> String {
            var header = Buffer()
            defer { freeBuffer(&header) }
            addToBuffer(&header, "", 0)
            addCookies(&jar, address, reach, time, &header)
            return String(cString: header.bytes)
        }
        take("https://www.shop.test/account/login?x", "sid=1; Path=/; Secure; HttpOnly", "own=2", "wide=3; Domain=.SHOP.test; path=/", "strict=4; Path=/; SameSite=Strict", "all=5; Path=/; Secure; SameSite=None")
        XCTAssertEqual(given("https://www.shop.test/account/x"), "own=2; all=5; sid=1; strict=4; wide=3")
        XCTAssertEqual(given("https://www.shop.test/accounts"), "all=5; sid=1; strict=4; wide=3")
        XCTAssertEqual(given("http://www.shop.test/"), "strict=4; wide=3", "what is secure stays so")
        XCTAssertEqual(given("https://shop.test/"), "wide=3")
        XCTAssertEqual(given("https://evilshop.test/"), "")
        XCTAssertEqual(given("https://www.shop.test/", ReachFollowed), "all=5; sid=1; wide=3")
        XCTAssertEqual(given("https://www.shop.test/", ReachSent), "all=5", "another site's form must not act for the user")
        // Not for others, not for everybody below .com or .co.uk, and nothing secure from where anyone listens.
        take("https://www.shop.test/", "x=1; Domain=other.test", "x=1; Domain=test", "__Host-x=1; Secure; Path=/a", "__Secure-x=1", "noname")
        take("https://a.shop.co.uk/", "x=1; Domain=co.uk", "ok=1; Domain=shop.co.uk")
        take("http://www.shop.test/", "sid=stolen; Path=/", "y=1; Secure")
        XCTAssertEqual(given("https://b.shop.co.uk/"), "ok=1")
        XCTAssertFalse(given("https://www.shop.test/").contains("x="))
        XCTAssertTrue(given("https://www.shop.test/").contains("sid=1"))
        // Time: an end, none, and one that has passed.
        take("http://t.test/", "a=1; Max-Age=100", "b=1; Expires=Wed, 21 Oct 2026 07:28:00 GMT", "c=1", "d=1; Expires=Thu, 01-Jan-70 00:00:01 GMT", "e=1; Max-Age=0")
        XCTAssertEqual(given("http://t.test/"), "a=1; b=1; c=1")
        XCTAssertEqual(given("http://t.test/", at: now + 200), "b=1; c=1")
        XCTAssertEqual(given("http://t.test/", at: 1_792_567_679), "b=1")
        XCTAssertEqual(given("http://t.test/", at: 1_792_567_680), "")
        take("http://t.test/", "a=; Max-Age=0", "b=2; Expires=Wed, 21 Oct 2026 07:28:00 GMT")
        XCTAssertEqual(given("http://t.test/"), "b=2; c=1")
        // Kept in a file and read again.
        var text = Buffer(), again = Jar()
        defer { freeBuffer(&text); freeJar(&again) }
        let before = given("https://www.shop.test/account/")
        writeJar(&jar, &text)
        readJar(&again, text.bytes, now)
        swap(&jar, &again)
        XCTAssertEqual(given("https://www.shop.test/account/"), before)
        XCTAssertNotEqual(isSameSite("https://a.shop.co.uk/x", "https://shop.co.uk"), 0)
        XCTAssertEqual(isSameSite("https://a.co.uk/x", "https://b.co.uk"), 0)
        XCTAssertEqual(isSameSite("https://me.github.io", "https://you.github.io"), 0)
        XCTAssertEqual(isSameSite("http://a.test", "https://a.test"), 0)
        XCTAssertNotEqual(isSameSite("http://10.0.51.1:80/", "http://10.0.51.1:81/"), 0)
        for _ in 0..<200 { take("http://many.test/", "n\(Int.random(in: 0...9999))=1") }
        XCTAssertLessThanOrEqual(given("http://many.test/").components(separatedBy: ";").count, 60)
    }

    /// Whatever a page consists of, it is laid out and drawn, and soon.
    /// Lines and widths that are kept from one layout to the next: after any change everything is where a layout of all of it anew has it, to the last bit.
    func testWhatIsKeptOfALayoutIsRight() throws {
        struct Dice: RandomNumberGenerator { var state: UInt64; mutating func next() -> UInt64 { state = state &* 6364136223846793005 &+ 1442695040888963407; return (state >> 32) | (state << 32) } }
        let looks = ["", "padding:3px", "margin:0 auto;width:133px", "float:left;width:70px", "float:right", "clear:both", "display:flex", "display:flex;flex-direction:column", "display:grid;grid-template-columns:1fr 2fr", "display:inline-block", "display:none", "display:contents", "position:relative;left:10%", "position:absolute;right:3px", "position:fixed;top:0", "position:sticky;top:0", "overflow:hidden;height:30px", "overflow:auto;height:44px", "height:50%", "width:40%", "text-align:center", "text-indent:10%", "direction:rtl", "white-space:pre-wrap", "text-transform:uppercase", "text-wrap:balance", "overflow-wrap:anywhere", "font-size:1.37em", "line-height:0", "vertical-align:super", "border:1px solid", "transform:rotate(8deg)", "container-type:inline-size", "opacity:.5", "z-index:-1;position:relative"]
        let words = ["river", "the", "of", "a", "long-winded", "settlement", "AVATAR", "\u{5E9}\u{5DC}\u{5D5}\u{5DD}", "\u{8BE5}\u{57DF}\u{540D}", "\u{1F600}", "3.5", "Donaudampfschifffahrtsgesellschaft"]
        // Every state of a page while it is changed, and how many blocks had the lines of the state before.
        func states(_ seed: UInt64, isAnew: Bool) -> (states: [[Double]], kept: Int) {
            var dice = Dice(state: seed &* 977), kept = 0
            func text(_ count: Int) -> String { (0..<count).map { _ in words.randomElement(using: &dice)! }.joined(separator: " ") }
            func block(_ depth: Int) -> String {
                let tag = ["div", "p", "span", "b", "li", "section", "button", "blockquote"].randomElement(using: &dice)!, look = Int.random(in: 0..<3, using: &dice) == 0 ? looks.randomElement(using: &dice)! : ""
                let inside = (0..<3).map { _ in depth > 0 && Bool.random(using: &dice) ? block(depth - 1) : text(9) }.joined(separator: " ")
                return Int.random(in: 0..<8, using: &dice) == 0 ? "<table><tr><td>\(inside)<td>\(text(3))</table>" : "<\(tag) style='\(look)'>\(inside)</\(tag)>"
            }
            let sheet = "body{font-family:Helvetica}.a{padding:0 1.3em}.b b{letter-spacing:1px}.c+*{margin:10%}.d>*{float:left}li:first-child{color:red}@container (min-width:300px){.a{font-size:21px}}"
            let page = LaidOut("<!DOCTYPE html><style>\(sheet)</style>" + (0..<6).map { _ in "<p>\(text(30)) <b>\(text(2))</b> \(text(9))</p>\(block(2))" }.joined()), document = page.document
            var states: [[Double]] = [], width = 600.0, loose: [UnsafeMutablePointer<Node>] = []
            for _ in 0..<12 {
                var nodes: [UnsafeMutablePointer<Node>] = [], node: UnsafeMutablePointer<Node>? = document.pointee.body
                while let one = node { nodes.append(one); node = nodeAfter(one, document.pointee.body) }
                let elements = nodes.filter { $0.pointee.kind == NodeElement }, element = elements.randomElement(using: &dice)!
                switch Int.random(in: 0..<8, using: &dice) {
                case 0, 1, 2: if let one = nodes.filter({ $0.pointee.kind == NodeText }).randomElement(using: &dice) { let new = text(Int.random(in: 0..<12, using: &dice)); changeText(document, one, new, new.utf8.count) }
                case 3: changeAttribute(document, element, "style", looks.randomElement(using: &dice)!)
                case 4: changeAttribute(document, element, "class", ["a", "b", "c", "d"].randomElement(using: &dice)!)
                case 5: if element != document.pointee.body { removeNode(document, element); loose.append(element) }
                case 6: insertNode(document, element, loose.popLast() ?? makeText(document, text(4)), element.pointee.first)
                default: width = Double.random(in: 300...600, using: &dice).rounded()
                }
                var lines: [UnsafeMutablePointer<Node>: OpaquePointer] = [:]
                for one in nodes { lines[one] = one.pointee.lines }
                let round = document.pointee.linesRound
                if isAnew { document.pointee.laidRound += 1 }
                _ = updateStyles(document, width, 600)
                layOutDocument(document, width, 600, &page.page)
                if document.pointee.linesRound == round { kept += lines.filter { $0.key.pointee.lines == $0.value }.count }     // in another round others can be in the same place
                var numbers: [UnsafeMutablePointer<Node>: Double] = [:], state = [Double(page.page.count), page.page.width, page.page.height, Double(page.page.veilCount)]
                node = document.pointee.root
                while let one = node { numbers[one] = Double(numbers.count); state += [one.pointee.top, one.pointee.scrollRange, Double(one.pointee.layer)]; node = nodeAfter(one, document.pointee.root) }
                for item in page.items {
                    state += [Double(item.kind.rawValue), item.x, item.y, item.width, item.height, item.lead, numbers[item.node] ?? -1, item.style.pointee.font.size]
                    state += [item.length, item.span, item.isCutLeft, item.isCutRight, item.isFixed, item.isMarker, item.number, item.laid].map(Double.init)
                    if item.text != nil { state.append(Double(page.text(item).utf8.reduce(0) { ($0 &* 31 &+ Int($1)) & 0xFFFFFFFF })) }
                    if let clip = item.clip?.pointee { state += [clip.left, clip.top, clip.right, clip.bottom] }
                    if let stick = item.stick?.pointee { state += [stick.top, stick.y, stick.room] }
                    if let turned = item.turned?.pointee { state += [turned.forth.v.0, turned.forth.v.2, turned.forth.v.5] }
                }
                states.append(state)
            }
            return (states, kept)
        }
        withFonts {
            var kept = 0
            for seed in 1...150 as ClosedRange<UInt64> {
                let part = states(seed, isAnew: false), all = states(seed, isAnew: true)
                for (index, state) in part.states.enumerated() where state != all.states[index] { XCTFail("seed \(seed), change \(index): number \(zip(state, all.states[index]).enumerated().first { $0.element.0 != $0.element.1 }?.offset ?? -1) of \(state.count) is another"); return }
                kept += part.kept
                XCTAssertEqual(all.kept, 0)
            }
            XCTAssertGreaterThan(kept, 1000)
        }
    }

    func testDamagedPages() {
        var random = SystemRandomNumberGenerator()
        let pieces = ["<p>", "</p>", "<div style='", "'>", "<b>", "</b>", "<table><tr><td>", "</table>", "<td rowspan=3 colspan=2>", "float:left;", "float:right;", "clear:both;", "display:flex;", "display:grid;", "flex-direction:column;", "position:absolute;", "position:relative;", "overflow:hidden;height:20px;", "height:100%;", "bottom:0;", "grid-template-columns:repeat(auto-fit,minmax(50px,1fr));", "z-index:-1;", "<li>", "<ul>", "</ul>", "<style>", "</style>", "{", "}", "(", "calc(1px + ", "var(--a)", "--a:var(--a);", "display:inline-block;", "width:1e9px;",
                      "font-size:9999px;", "white-space:pre;", "background:red;", "padding:3px;", "<br>", "&#x", "\"", "'", "<!--", "-->", "text ", "more words here ", "\u{E9}", "<select><option>x", "</select>", "<form>", "</form>", "<input value='a b'>", "<input type=checkbox checked>", "<textarea>x\n", "</textarea>", "<button>", "</button>", "<select multiple><optgroup label=g><option selected>", "<label for=x>", "<details open><summary>", "<img alt='a b'>", "@media (", ":not(", "\\", "<a href=x>", "</a>"]
        for _ in 0..<400 { _ = LaidOut((0..<60).map { _ in pieces.randomElement(using: &random)! }.joined(), width: [64, 300, 900].randomElement(using: &random)!).picture(height: 60) }
        let start = Date()
        _ = LaidOut(String(repeating: "<span style='display:inline-block;padding:1px'>x ", count: 60))
        for box in ["<table><tr><td>", "<div style='display:flex'><div>", "<div style='display:grid;height:900px'>", "<div style='float:left'>", "<div style='position:absolute;top:0;bottom:0'>"] { _ = LaidOut(String(repeating: box, count: 60) + "x") }
        _ = LaidOut(String(repeating: "<div>", count: 5000) + "x" + String(repeating: "<b style='background:red'>", count: 3000) + "y")
        XCTAssertLessThan(Date().timeIntervalSince(start), 3)
    }

    // MARK: Fonts and pictures behind things

    /// With the fonts X51 has for web pages. Everything here is what WebKit says or shows.
    private func withFonts(_ body: () throws -> Void) rethrows {
        useFontFolder(URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("X51/Files/System/Fonts").path)
        defer { useFontFolder("/none") }
        try body()
    }

    func testTextIsAsWideAsInOtherBrowsers() throws {
        let text = "The quick brown fox jumps over the lazy dog 0123456789"
        withFonts {
            for (family, weight, width, height) in [("Helvetica", 400, 410.0, 18.0), ("Helvetica", 700, 435.7, 18), ("Times", 400, 376.4, 18), ("Georgia", 400, 406.3, 19), ("Georgia", 700, 468.9, 19), ("monospace", 400, 518.5, 18), ("system-ui", 400, 421.0, 18), ("system-ui", 700, 447.8, 18)] {
                var font = FontChoice(size: 16, weight: Int32(weight), isItalic: 0, family: familyNumber(family), scale: 0)
                XCTAssertEqual(widthOfText(&font, 0, text, Int32(text.utf8.count)), width, accuracy: 2.5, "\(family) \(weight)")
                XCTAssertEqual(usualLineHeight(&font), height, family)
            }
        }
    }

    func testPicturesAreOneLetterAndOtherScriptsAreThere() throws {
        try withFonts {
            var font = FontChoice(size: 16, weight: 400, isItalic: 0, family: 0, scale: 0)
            for (text, width) in [("\u{1F600}", 21.0), ("\u{1F468}\u{200D}\u{1F469}\u{200D}\u{1F467}", 21), ("\u{1F1FA}\u{1F1F8}", 21), ("\u{1F44D}\u{1F3FD}", 21), ("1\u{FE0F}\u{20E3}", 21), ("\u{8BE5}\u{57DF}", 32)] {
                XCTAssertEqual(widthOfText(&font, 0, text, Int32(text.utf8.count)), width, accuracy: 0.6, text)
            }
            // A face is yellow, whatever the color of the text; and a line can end between any two signs.
            let page = LaidOut("<body style='margin:0;font-size:40px'><p style='margin:0;color:#00f'>\u{1F600}</p><p style='margin:0;font-size:16px;width:50px'>\u{8BE5}\u{57DF}\u{540D}\u{4EC5}\u{3002}</p>")
            let middle = try XCTUnwrap(page.picture(height: 200)[600 * 14 + 20 ..< 600 * 14 + 21].first)
            XCTAssertGreaterThan(middle >> 16 & 255, 200); XCTAssertGreaterThan(middle >> 8 & 255, 130); XCTAssertLessThan(middle & 255, 120)
            XCTAssertEqual(page.lines, ["\u{1F600}", "\u{8BE5} \u{57DF} \u{540D}", "\u{4EC5}\u{3002}"].map { $0 }, "\(page.lines)")
        }
    }

    func testGradientsMasksAndShapes() {
        let page = LaidOut("""
            <body style='margin:0;background:#fff'><style>div{position:absolute;top:0;width:100px;height:100px}.g{background:linear-gradient(#f00,#f00)}</style>
            <div style='left:0;background:#0000ff;mask-image:linear-gradient(90deg,#000 50%,transparent 50%)'></div>
            <div class=g style='left:100px;clip-path:circle(30px)'></div>
            <div style='left:200px;border-radius:50%;overflow:hidden;box-shadow:0 0 0 5px #0f0'></div>
            <div style='left:300px;background:radial-gradient(#00f 20px,transparent 20px) 0 0/50px 50px,#ff0'></div>
            <div style='left:400px;width:0;height:0;border:50px solid transparent;border-bottom-color:#f0f'></div>
            <div style='left:500px;background:linear-gradient(#fff,#fff) padding-box,linear-gradient(#f00,#00f) border-box;border:10px solid transparent;box-sizing:border-box'></div>
            """)
        let picture = page.picture(height: 200)
        func at(_ x: Int, _ y: Int) -> UInt32 { picture[600 * y + x] & 0xFFFFFF }
        XCTAssertEqual([at(20, 50), at(80, 50)], [0x0000FF, 0xFFFFFF])
        XCTAssertEqual([at(150, 50), at(105, 5), at(125, 50), at(115, 50)], [0xFF0000, 0xFFFFFF, 0xFF0000, 0xFFFFFF])
        XCTAssertEqual([at(203, 3), at(250, 102), at(250, 50)], [0xFFFFFF, 0x00FF00, 0xFFFFFF])
        XCTAssertEqual([at(325, 25), at(375, 75), at(301, 1), at(350, 50)], [0x0000FF, 0x0000FF, 0xFFFF00, 0xFFFF00])
        XCTAssertEqual([at(450, 80), at(450, 20), at(405, 60)], [0xFF00FF, 0xFFFFFF, 0xFFFFFF])
        XCTAssertEqual(at(550, 50), 0xFFFFFF); XCTAssertGreaterThan(at(550, 2) >> 16, 0xF0); XCTAssertGreaterThan(at(550, 97) & 255, 0xF0)
    }

    /// Scrolling moves what is drawn already; the result has to be what drawing all of it gives, also
    /// with a bar that stays in sight, something fixed and something blurred.
    func testScrollingGivesTheSamePicture() {
        let page = LaidOut("""
            <body style='margin:0;background:#fff'><style>p{height:70px;margin:0;border-bottom:3px solid #888}p:nth-child(odd){background:#fc8}</style><div style='height:50px;background:#8cf'></div>
            <div style='position:sticky;top:10px;height:30px;background:#f00;z-index:2'>bar</div><div style='position:fixed;right:5px;bottom:5px;width:40px;height:40px;background:#00f'></div>
            """ + String(repeating: "<p>Some text here</p>", count: 40) + "<div style='height:90px;backdrop-filter:blur(4px)'>x</div>")
        let width = 600, height = 300
        var moved = [UInt32](repeating: 0, count: width * height), whole = moved
        func draw(_ pixels: inout [UInt32], _ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 1); body(&picture) }
        }
        var before = 0.0
        draw(&moved) { paintPage(&page.page, 0, $0) }
        for step in [40.0, 25, 300, -7, 90, -200, 2000, 60, -30, 0] {
            let place = max(0, min(before + step, Double(Int(page.page.height)) - Double(height)))
            draw(&moved) { paintScrolled(&page.page, before, place, $0); paintScroller(scrollerOf(&page.page, place, Double(height)), $0) }
            draw(&whole) { paintPage(&page.page, place, $0); paintScroller(scrollerOf(&page.page, place, Double(height)), $0) }
            XCTAssertEqual(zip(moved, whole).filter { $0 != $1 }.count, 0, "at \(place)")
            if place > 40 { XCTAssertEqual(UInt32(bigEndian: whole[600 * 20 + 300]) & 0xFFFFFF, 0xFF0000, "the bar is not there at \(place)") }
            before = place
        }
    }

    /// The same with parts drawn before they are in sight, also after something in one of them has changed.
    func testWhatIsDrawnAheadIsTheSame() {
        let page = LaidOut("""
            <body style='margin:0;background:#fff'><style>p{height:70px;margin:0;border-bottom:3px solid #888}p:nth-child(odd){background:#fc8}</style>
            <div style='position:sticky;top:0;height:30px;background:rgba(255,0,0,.5);backdrop-filter:blur(3px);z-index:2'>bar</div><div style='position:fixed;right:5px;bottom:5px;width:40px;height:40px;background:#00f'></div>
            """ + String(repeating: "<p>Some text here</p>", count: 40))
        let width = 600, height = 300
        var moved = [UInt32](repeating: 0, count: width * height), whole = moved
        func draw(_ pixels: inout [UInt32], _ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 1); body(&picture) }
        }
        forgetAhead()
        defer { forgetAhead() }
        var before = 0.0, ahead = 0
        draw(&moved) { paintPage(&page.page, 0, $0) }
        for (index, step) in [40.0, 25, 180, -7, 90, -200, 170, 60, -30, 190, 190].enumerated() {
            let place = before + step
            draw(&moved) { while paintAhead(&page.page, before - step, before, $0) != 0 { ahead += 1 } }
            if index % 3 == 1 { forgetAheadAt(100, before, 300, before + 900) }
            draw(&moved) { paintScrolled(&page.page, before, place, $0); paintScroller(scrollerOf(&page.page, place, Double(height)), $0) }
            draw(&whole) { paintPage(&page.page, place, $0); paintScroller(scrollerOf(&page.page, place, Double(height)), $0) }
            XCTAssertEqual(zip(moved, whole).filter { pair in (0..<4).contains { abs(Int(pair.0 >> ($0 * 8) & 255) - Int(pair.1 >> ($0 * 8) & 255)) > 3 } }.count, 0, "at \(place)")
            before = place
        }
        XCTAssertGreaterThan(ahead, 3)
    }

    /// A page that fills the largest screen, 5120 pixels wide: there is room for few parts beside those in sight. Drawing
    /// ahead ends, and does not throw away one part for another that is as far away, on and on.
    func testDrawingAheadEndsOnTheLargestScreen() {
        let page = LaidOut("<body style='margin:0;background:#fff'><style>p{height:70px;margin:0;border-bottom:3px solid #888}p:nth-child(odd){background:#fc8}</style>" + String(repeating: "<p>Some text here</p>", count: 200), width: 2560)
        let width = 5120, height = 2816
        var moved = [UInt32](repeating: 0, count: width * height), whole = moved
        func draw(_ pixels: inout [UInt32], _ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 2); body(&picture) }
        }
        page.document.pointee.scale = 2
        forgetAhead()
        defer { forgetAhead() }
        var before = 1000.0
        draw(&moved) { paintPage(&page.page, before, $0) }
        for step in [Double](repeating: 100, count: 24) + [37, -500, -100, -100, 300] {
            let place = before + step
            var ahead = 0
            draw(&moved) { while ahead < 60 && paintAhead(&page.page, before - step, before, $0) != 0 { ahead += 1 } }
            XCTAssertLessThan(ahead, 60, "at \(before)")
            draw(&moved) { paintScrolled(&page.page, before, place, $0) }
            draw(&whole) { paintPage(&page.page, place, $0) }
            XCTAssertTrue(moved == whole, "at \(place)")
            before = place
        }
    }


    /// Text right in a flexible box is above the box around it that blurs what is behind it, and
    /// what is on a button is in its middle also when the button is made higher.
    func testTextInFlexibleBoxesAndOnHigherButtons() {
        func rows(_ page: LaidOut, _ height: Int, _ columns: Range<Int>) -> [Int] {
            let picture = page.picture(height: height)
            return (0..<height).filter { row in columns.contains { picture[600 * row + $0] & 0xFFFFFF == 0x0000FF } }
        }
        let blurred = LaidOut("<body style='margin:0;background:linear-gradient(#fff,#eee)'><div style='backdrop-filter:blur(14px)'><h3 style='display:flex;margin:0;color:#00f;font-size:40px;line-height:60px'><span style='display:flex'>\u{25A0}</span>\u{25A0}</h3></div>")
        XCTAssertGreaterThan(rows(blurred, 60, 0..<600).count, 10)
        XCTAssertGreaterThan(rows(blurred, 60, 22..<600).count, 10)
        let button = LaidOut("<body style='margin:0;background:#fff'><div style='display:flex'><button style='border:0;padding:0;background:#fff;color:#00f;font-size:40px;line-height:40px'>\u{25A0}</button><i style='height:140px;width:10px'></i></div>")
        let low = LaidOut("<body style='margin:0;background:#fff'><div style='display:flex'><button style='border:0;padding:0;background:#fff;color:#00f;font-size:40px;line-height:40px'>\u{25A0}</button></div>")
        XCTAssertEqual(rows(button, 140, 0..<100), rows(low, 140, 0..<100).map { $0 + 50 })
        XCTAssertFalse(rows(low, 140, 0..<100).isEmpty)
    }

    func testSizesByContainersAndFixedTables() throws {
        try check("*{margin:0;padding:0;box-sizing:border-box}td{padding:5px}", """
            <div style="width:300px;container-type:inline-size"><div id=a class=half style="height:10cqw"></div><style>.half{width:50cqw}@container (max-width:400px){#b{width:77px}}@container (min-width:400px){#b{width:99px}}#b,#c{height:9px}#c{width:max-content}</style><div id=b></div></div>
            <div style="display:flex"><div id=d style="margin:0 auto"><div style="display:grid;grid-template-columns:repeat(2,1fr);max-width:900px"><i style="width:100px;height:5px;display:block"></i><i style="width:40px;height:5px;display:block"></i></div></div></div>
            <table style="table-layout:fixed;width:400px;border-collapse:collapse"><tr><td id=e style="width:100px;height:20px"><td id=f style="width:30%"><td id=g></table>
            """, ["a": [0, 0, 150, 30], "b": [0, 30, 77, 9], "d": [300, 39, 200, 5], "e": [0, 44, 100, 20], "f": [100, 44, 120, 20], "g": [220, 44, 180, 20]])
        let page = LaidOut("<p style='color:#f00;-webkit-text-fill-color:#00ff00;font-size:60px;margin:0'>\u{25A0}</p>")
        XCTAssertTrue(page.picture(height: 100).contains(0xFF00FF00)); XCTAssertFalse(page.picture(height: 100).contains(0xFFFF0000))
    }

    /// A word right in a flexible button is above the background of the bar the button is in.
    func testTheWordOnAButtonInABarIsSeen() {
        for bar in ["position:relative;z-index:1", "position:sticky;top:0;z-index:9", "opacity:.99", "backdrop-filter:blur(16px)"] {
            let page = LaidOut("""
                <body style='margin:0;background:#fff'><style>button{display:inline-flex;align-items:center;gap:7px;border:0;padding:0;background:transparent;color:#00f;font-size:40px;line-height:60px}
                button::before{content:"";width:10px;height:10px;background:#f00}</style><div style='background:#eee;\(bar)'><button>\u{25A0}</button></div>
                """)
            let blue = page.picture(height: 60).filter { $0 & 255 > 200 && $0 >> 8 & 255 < 60 && $0 >> 16 & 255 < 60 }.count
            XCTAssertGreaterThan(blue, 50, bar)
        }
    }

    func testThingsAreTurnedAndCanBeClickedThere() throws {
        let page = LaidOut("""
            <body style='margin:0;background:#fff'><style>a{position:absolute;display:block;width:100px;height:40px;background:#00f}</style>
            <a href=turned style='left:50px;top:80px;transform:rotate(90deg)'></a><a href=larger style='left:250px;top:80px;transform:scale(2)'></a>
            <a href=origin style='left:400px;top:20px;transform:rotate(90deg);transform-origin:0 0'></a><a href=moved style='left:450px;top:150px;transform:translate(10px,50%)'></a>
            """)
        let picture = page.picture(height: 300)
        func isBlue(_ x: Int, _ y: Int) -> Bool { picture[600 * y + x] & 0xFFFFFF == 0x0000FF }
        XCTAssertEqual([isBlue(100, 55), isBlue(100, 145), isBlue(55, 100), isBlue(145, 100)], [true, true, false, false])
        XCTAssertEqual([isBlue(205, 65), isBlue(395, 135), isBlue(195, 100)], [true, true, false])
        XCTAssertEqual([isBlue(365, 115), isBlue(410, 30)], [true, false])
        XCTAssertEqual([isBlue(465, 175), isBlue(455, 175), isBlue(465, 165)], [true, false, false])
        XCTAssertEqual(page.link(x: 100, y: 55), "turned"); XCTAssertNil(page.link(x: 55, y: 100))
        XCTAssertEqual(page.link(x: 205, y: 65), "larger"); XCTAssertEqual(page.link(x: 365, y: 115), "origin"); XCTAssertEqual(page.link(x: 465, y: 175), "moved")
    }

    /// What is under the pointer looks different after a while, step by step, and only that is drawn again.
    func testLooksChangeOnTheWay() throws {
        let page = LaidOut("""
            <body style='margin:0;background:#fff'><style>p{margin:20px;width:200px;height:60px;background:#f00;transition:background-color .2s linear}p:hover{background:#00f}p:hover+p{opacity:.5}
            @keyframes go{from{transform:translateX(0)}to{transform:translateX(300px)}}i{display:block;width:40px;height:40px;background:#0f0;animation:go 1s linear infinite}</style><p id=a></p><p id=b></p><i></i>
            """)
        page.document.pointee.hasMovement = 1
        styleDocument(page.document, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        let width = 600, height = 300
        var pixels = [UInt32](repeating: 0, count: width * height), patches = Patches()
        func draw(_ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 1); body(&picture) }
        }
        func at(_ x: Int, _ y: Int) -> UInt32 { UInt32(bigEndian: pixels[width * y + x]) & 0xFFFFFF }
        func move(to time: Double) -> Int32 { let next = moveThings(page.document, &page.page, time, 0, Double(height), &patches, nil); draw { paintPatches(&page.page, 0, $0, &patches) }; patches.count = 0; return next }
        draw { paintPage(&page.page, 0, $0) }
        XCTAssertEqual(move(to: 1000), 0)
        XCTAssertEqual([at(100, 50), at(10, 200)], [0xFF0000, 0x00FF00])
        let first = nodeWithIdentity(page.document, "a")
        page.document.pointee.hovered = UnsafePointer(first)
        noteState(page.document, ":hover", nil, first)
        XCTAssertEqual(updateLooks(page.document, 600, 600), 1, "it was to be laid out again")
        showLooks(page.document, &page.page, 0, Double(height), &patches)
        XCTAssertEqual(move(to: 1100), 0)
        XCTAssertEqual(at(100, 130), 0xFF7F7F, "what is beside it")
        XCTAssertEqual(at(100, 50), 0xFF0000)               // that begins with this picture
        _ = move(to: 1200)
        XCTAssertEqual(at(100, 50), 0x800080)
        XCTAssertEqual([at(70, 200), at(10, 200)], [0x00FF00, 0xFFFFFF])
        _ = move(to: 1400)
        XCTAssertEqual(at(100, 50), 0x0000FF)
        page.document.pointee.hovered = nil
        noteState(page.document, ":hover", first, nil)
        XCTAssertEqual(updateLooks(page.document, 600, 600), 1)
        showLooks(page.document, &page.page, 0, Double(height), &patches)
        _ = move(to: 1500); _ = move(to: 1750)
        XCTAssertEqual([at(100, 50), at(100, 130)], [0xFF0000, 0xFF0000])
        let moved = pixels
        draw { paintPage(&page.page, 0, $0) }
        XCTAssertEqual(moved, pixels)
    }

    /// What only moves, turns or fades is drawn once and then shown elsewhere; that must look as if all were drawn again.
    func testWhatIsKeptOfThingsOnTheirWayIsRight() throws {
        let page = LaidOut("""
            <body style='margin:0;background:linear-gradient(#fff,#ccf)'><style>div{position:absolute;top:40px;width:80px;height:80px;background:#f00;box-shadow:0 0 10px #000}
            @keyframes turn{to{transform:rotate(360deg)}}@keyframes fade{50%{opacity:0}}@keyframes slide{to{transform:translateX(200px)}}@keyframes color{to{background:#00f}}
            #a{left:40px;animation:turn 4s linear infinite}#b{left:180px;animation:fade 4s linear infinite}#c{left:300px;top:160px;overflow:hidden;animation:slide 4s linear infinite}
            #c i{display:block;width:40px;height:40px;background:#0f0;animation:color 4s linear infinite}#c b{display:block;margin:20px 0 0 60px;width:60px;height:60px;background:#00f}</style>
            <div id=a><b>Ab</b></div><div id=b>Ab</div><div id=c><i></i><b></b></div>
            """)
        page.document.pointee.hasMovement = 1
        styleDocument(page.document, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        let width = 600, height = 300
        var pixels = [UInt32](repeating: 0, count: width * height), patches = Patches()
        func draw(_ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 1); body(&picture) }
        }
        func at(_ x: Int, _ y: Int) -> UInt32 { UInt32(bigEndian: pixels[width * y + x]) & 0xFFFFFF }
        draw { paintPage(&page.page, 0, $0) }
        for time in stride(from: 1000.0, through: 6000, by: 100) {
            XCTAssertEqual(moveThings(page.document, &page.page, time, 0, Double(height), &patches, nil), 0)
            draw { paintPatches(&page.page, 0, $0, &patches) }
            patches.count = 0
            let shown = pixels
            forgetKept()
            draw { paintPage(&page.page, 0, $0) }
            XCTAssertTrue(shown == pixels, "at \(time)")
            if time == 1500 { XCTAssertEqual(at(132, 80), 0xFF0000, "a corner that is turned to the side") }
            if time == 3000 {
                XCTAssertNotEqual(at(220, 80), 0xFF0000)
                XCTAssertEqual([at(410, 170), at(470, 230)], [0x008080, 0x0000FF], "what moves in what moves")
                XCTAssertNotEqual(at(490, 230), 0x0000FF, "it is cut off")
            }
        }
    }

    /// A tilted thing that lands flat, with a shadow that changes, on a card that rises: only its shadow is drawn for every picture, and that must look as if all of it were.
    func testAThingLandsWithItsShadow() throws {
        let page = LaidOut("""
            <body style='margin:0;background:linear-gradient(#fff,#ccf)'><style>#card{position:absolute;left:40px;top:40px;width:400px;height:300px;background:#224;border-radius:20px;transform:translateY(0);transition:transform .1s}
            #card:hover{transform:translateY(-3px)}#room{perspective:900px;padding:60px}#thing{height:180px;background:#fa0;border-radius:14px;transform:rotateX(20deg) scale(.95);transform-origin:50% 100%;
            box-shadow:0 20px 40px #f00,0 5px 20px #000;transition:transform .5s,box-shadow .5s}#card:hover #thing{transform:rotateX(0) scale(1.01);box-shadow:0 30px 60px #00f,0 9px 30px #000}</style>
            <div id=card><div id=room><div id=thing>Some words</div></div></div>
            """)
        page.document.pointee.hasMovement = 1
        styleDocument(page.document, 600, 600)
        layOutDocument(page.document, 600, 600, &page.page)
        let width = 500, height = 400, thing = try XCTUnwrap(nodeWithIdentity(page.document, "thing"))
        var pixels = [UInt32](repeating: 0, count: width * height), patches = Patches()
        func draw(_ body: (UnsafePointer<WebEngine.Picture>) -> Void) {
            pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 1); body(&picture) }
        }
        draw { paintPage(&page.page, 0, $0) }
        noteState(page.document, ":hover", nil, thing)
        page.document.pointee.hovered = UnsafePointer(thing)
        XCTAssertEqual(updateLooks(page.document, 600, 600), 1)
        showLooks(page.document, &page.page, 0, Double(height), &patches)
        XCTAssertEqual(hasTransitions(page.document), 1)
        for time in stride(from: 1000.0, through: 1480, by: 40) {
            XCTAssertEqual(moveThings(page.document, &page.page, time, 0, Double(height), &patches, nil), 0)
            draw { paintPatches(&page.page, 0, $0, &patches) }
            patches.count = 0
            XCTAssertEqual(thing.pointee.style.pointee.isKept, 1)
            XCTAssertEqual(thing.pointee.style.pointee.hasOtherShadow, 1)
            let shown = pixels
            draw { paintPage(&page.page, 0, $0) }
            XCTAssertTrue(shown == pixels, "nothing is left of the picture before, at \(time)")
            if time > 1000 && time < 1140 { continue }     // the card is between two pixels, where what is drawn anew has other edges
            thing.pointee.style.pointee.isKept = 0
            draw { paintPage(&page.page, 0, $0) }
            thing.pointee.style.pointee.isKept = 1
            var most = 0
            for (one, other) in zip(shown, pixels) where one != other { for shift in [8, 16, 24] { most = max(most, abs(Int(one >> UInt32(shift) & 255) - Int(other >> UInt32(shift) & 255))) } }
            XCTAssertLessThan(most, 32, "at \(time)")
        }
        _ = moveThings(page.document, &page.page, 1600, 0, Double(height), &patches, nil)
        XCTAssertEqual(hasTransitions(page.document), 0)
    }

    private static var facetContext: FacetContext?
    private static let facetMemory = UnsafeMutableRawPointer.allocate(byteCount: Int(FACET_LONGEST_WORK), alignment: 4096)
    private static var facetRuns = 0, facetFailures = 0

    private static var windowMemory: MTLBuffer?

    /// Letters that go up and down, each with shadows, over a blurred picture (gokart.games): each is drawn once, only where they are is drawn
    /// again, and Facet puts them into the window itself. All of the page was painted for every picture, with half of the letters.
    func testLettersThatBobAreDrawnOnce() throws {
        let width = 1600, height = 1200, work = Int(FACET_LONGEST_WORK)
        let text = "<body style='margin:0;background:#0a0e24'><style>.hero{position:relative;height:600px;overflow:hidden}.bg{position:absolute;inset:-20px;background:linear-gradient(90deg,#26c,#2a6);filter:blur(3px)}.logo{position:relative;z-index:1;margin:0;padding-top:170px;font-size:120px;line-height:1;display:flex;justify-content:center}"
            + ".logo span{display:inline-block;color:#fc3;filter:drop-shadow(0 .05em 0 #2b1260) drop-shadow(0 .09em 0 #1a0b3d) drop-shadow(0 .14em .12em rgba(0,0,0,.5));animation:bob 2.6s ease-in-out infinite;transform:rotate(-3deg)}.logo span:nth-child(2n){animation-delay:.3s;transform:rotate(4deg)}@keyframes bob{50%{translate:0 -.05em}}</style>"
            + "<div class=hero><div class=bg></div><h1 class=logo><span>G</span><span>O</span><span>K</span><span>A</span><span>R</span><span>T</span></h1></div>"
        func pictures(into memory: UnsafeMutableRawPointer) throws -> [[UInt32]] {
            let page = LaidOut(text)
            page.document.pointee.hasMovement = 1
            page.document.pointee.scale = 2
            styleDocument(page.document, 800, 600)
            layOutDocument(page.document, 800, 600, &page.page)
            var picture = WebEngine.Picture(pixels: memory, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 2), patches = Patches(), made: [[UInt32]] = []
            func shown() -> [UInt32] { Array(UnsafeBufferPointer(start: memory.assumingMemoryBound(to: UInt32.self), count: width * height)) }
            func most(_ one: [UInt32], _ other: [UInt32]) -> Int {
                var most = 0
                for place in 0..<one.count where one[place] != other[place] { for shift in [8, 16, 24] as [UInt32] { most = max(most, abs(Int(one[place] >> shift & 255) - Int(other[place] >> shift & 255))) } }
                return most
            }
            _ = moveThings(page.document, &page.page, 1000, 0, 600, &patches, nil)
            paintPage(&page.page, 0, &picture)
            for time in stride(from: 1100.0, through: 1900, by: 100) {
                patches.count = 0
                _ = moveThings(page.document, &page.page, time, 0, 600, &patches, nil)
                let drawn = paintPatches(&page.page, 0, &picture, &patches)
                XCTAssertGreaterThan(drawn.top, 150, "more is drawn than the letters")
                XCTAssertLessThan(drawn.bottom, 850, "more is drawn than the letters")
                made.append(shown())
            }
            paintPage(&page.page, 0, &picture)
            XCTAssertLessThan(most(shown(), made.last!), 5, "it is not what a page drawn anew has")
            return made
        }
        let here = UnsafeMutableRawPointer.allocate(byteCount: width * height * 4, alignment: 16)
        defer { here.deallocate() }
        cardHost = nil
        let expected = try pictures(into: here)
        for index in 1..<expected.count { XCTAssertNotEqual(expected[index - 1] == expected[index], true, "they jump from place to place, and do not move at \(index)") }

        guard let renderer = FacetRenderer(), let memory = renderer.device.makeBuffer(length: work + width * height * 4, options: .storageModeShared) else { throw XCTSkip("no GPU") }
        Self.facetContext = FacetContext(renderer)
        renderer.board.add(memory)      // as the computer's own memory is
        Self.windowMemory = memory
        defer { Self.windowMemory = nil; renderer.board.remove(memory) }
        let window = memory.contents() + work
        var host = CardHost(memory: memory.contents().assumingMemoryBound(to: UInt8.self), size: work, open: { 1 }, run: { bytes, commands in
            let memory = WebEngineTests.windowMemory!, work = Int(FACET_LONGEST_WORK)
            let result = WebEngineTests.facetContext!.run(UnsafeMutableRawBufferPointer(start: memory.contents(), count: Int(bytes)), commandBytes: Int(commands), ram: memory, ramPlace: 0, aim: work..<memory.length)
            WebEngineTests.facetRuns += 1; WebEngineTests.facetFailures += result.failed
            return result.failed == 0 ? 1 : 0
        }, forget: nil, aim: window.assumingMemoryBound(to: UInt8.self), aimBytes: width * height * 4, isDirect: 0, canCopy: 0, canCount: 1, showsLater: 0, awaitCanvas: nil, makeOver: nil, over: nil, overCells: nil, putOver: nil, beginCanvas: nil, canDraw: nil, name: nil, moveRows: nil)
        let runs = Self.facetRuns, failures = Self.facetFailures
        let made = try withUnsafePointer(to: &host) { cardHost = $0; defer { cardHost = nil }; return try pictures(into: window) }
        XCTAssertGreaterThan(Self.facetRuns, runs + 5, "Facet had nothing to do")
        XCTAssertEqual(Self.facetFailures, failures)
        for (index, (one, other)) in zip(expected, made).enumerated() {
            var most = 0
            for place in 0..<one.count where one[place] != other[place] { for shift in [8, 16, 24] as [UInt32] { most = max(most, abs(Int(one[place] >> shift & 255) - Int(other[place] >> shift & 255))) } }
            XCTAssertLessThan(most, 5, "picture \(index)")
        }
    }

    /// What Facet puts together of something that moves is what the processor makes of it.
    func testFacetShowsWhatMovesAsTheProcessorDoes() throws {
        Self.facetContext = FacetRenderer().map(FacetContext.init)
        guard Self.facetContext != nil else { throw XCTSkip("no GPU") }
        var host = CardHost(memory: Self.facetMemory.assumingMemoryBound(to: UInt8.self), size: Int(FACET_LONGEST_WORK), open: { 1 }, run: { bytes, commands in
            let result = WebEngineTests.facetContext!.run(UnsafeMutableRawBufferPointer(start: WebEngineTests.facetMemory, count: Int(bytes)), commandBytes: Int(commands), ram: nil, ramPlace: 0)
            WebEngineTests.facetRuns += 1; WebEngineTests.facetFailures += result.failed
            return result.failed == 0 ? 1 : 0
        }, forget: nil, aim: nil, aimBytes: 0, isDirect: 0, canCopy: 0, canCount: 1, showsLater: 0, awaitCanvas: nil, makeOver: nil, over: nil, overCells: nil, putOver: nil, beginCanvas: nil, canDraw: nil, name: nil, moveRows: nil)
        let width = 1600, height = 1200
        /// Every picture of a page that moves, and what of it is new.
        func pictures(_ body: String, times: [Double]) throws -> [[UInt32]] {
            let page = LaidOut(body)
            page.document.pointee.hasMovement = 1
            page.document.pointee.scale = 2
            styleDocument(page.document, 800, 600)
            layOutDocument(page.document, 800, 600, &page.page)
            var pixels = [UInt32](repeating: 0, count: width * height), patches = Patches(), made: [[UInt32]] = []
            func draw(_ body: (UnsafePointer<WebEngine.Picture>) -> Void) { pixels.withUnsafeMutableBytes { var picture = WebEngine.Picture(pixels: $0.baseAddress, bytesPerRow: UInt32(width * 4), width: Int32(width), height: Int32(height), scale: 2); body(&picture) } }
            draw { paintPage(&page.page, 0, $0) }
            for time in times {
                _ = moveThings(page.document, &page.page, time, 0, 600, &patches, nil)
                draw { paintPatches(&page.page, 0, $0, &patches) }
                patches.count = 0
                made.append(pixels)
            }
            return made
        }
        let times = stride(from: 1000.0, through: 1900, by: 100).map { $0 }
        let start = "<body style='margin:0;height:600px;background:linear-gradient(#fff,#88f)'><style>#thing{position:absolute;left:150px;top:100px;width:500px;height:400px;border-radius:30px 5px 60px 0;background:linear-gradient(90deg,#f00,rgba(0,255,0,.5));animation:go 2s linear infinite}#over{position:absolute;left:0;top:0;width:800px;height:140px;background:rgba(255,255,255,.5);backdrop-filter:blur(8px)}"
        let end = "</style><h1>What is behind it</h1><div id=thing>Some words</div><div id=over>Above</div>"
        for frames in ["to{transform:rotate(90deg)}", "from{transform:perspective(900px) rotateX(30deg)}to{transform:none}", "to{transform:translate(103px,57px);opacity:.3}",
                       "from{transform:perspective(900px) rotateY(20deg);box-shadow:0 30px 60px #f0f,0 5px 20px #000}to{transform:scale(1.1);box-shadow:0 50px 90px #00f,0 20px 30px #000}"] {
            let text = start + "@keyframes go{\(frames)}" + end
            cardHost = nil
            let expected = try pictures(text, times: times)
            let runs = Self.facetRuns
            let made = try withUnsafePointer(to: &host) { cardHost = $0; defer { cardHost = nil }; return try pictures(text, times: times) }
            XCTAssertGreaterThan(Self.facetRuns, runs + 5, frames)
            for (index, (one, other)) in zip(expected, made).enumerated() {
                var most = 0
                for place in 0..<one.count where one[place] != other[place] { for shift in [8, 16, 24] as [UInt32] { most = max(most, abs(Int(one[place] >> shift & 255) - Int(other[place] >> shift & 255))) } }
                XCTAssertLessThan(most, 5, "\(frames), picture \(index)")
            }
            XCTAssertNotEqual(made[3] == made[6], true, "it did not move")
        }
        XCTAssertEqual(Self.facetFailures, 0)
    }

    /// Letters filled by what is behind them (background-clip: text) are there until the next layout, though a script has put others
    /// in their place already. The place in the race of mk64js.gokart.games flickered.
    func testLettersThatAreReplacedStayUntilTheNextLayout() throws {
        let page = LaidOut("<body style='margin:0;background:#fff'><div id=t style='font-size:60px;height:80px;background:linear-gradient(#f00,#f00);-webkit-background-clip:text;-webkit-text-fill-color:transparent'>HH</div>")
        let before = page.picture(height: 80)
        XCTAssertGreaterThan(before.filter { $0 & 0xFFFFFF == 0xFF0000 }.count, 100)
        removeNode(page.document, try page.box("t").node.pointee.first)
        XCTAssertTrue(page.picture(height: 80) == before, "the letters are gone")
    }

    /// A strip of frames is shifted through a box that cuts off the rest, however far. The drivers of mk64js.gokart.games
    /// covered each other, and the one whose strip was shifted most was not there.
    func testAFrameOfAStripIsSeenInItsBox() throws {
        func page(_ holder: String, _ top: Int) -> LaidOut {
            LaidOut("<body style='margin:0;background:#fff'><div style='position:absolute;left:0;top:50px;width:60px;height:60px;overflow:hidden;\(holder)'><div style='position:absolute;left:0;top:\(top)px;width:60px;height:1020px;background:linear-gradient(#f00 960px,#00f 960px)'></div></div>")
        }
        func colors(_ page: LaidOut) -> [UInt32] { let all = page.picture(height: 300); return [40, 80, 105, 130].map { all[$0 * page.width + 30] & 0xFFFFFF } }
        XCTAssertEqual(colors(page("", 0)), [0xFFFFFF, 0xFF0000, 0xFF0000, 0xFFFFFF])
        XCTAssertEqual(colors(page("", -960)), [0xFFFFFF, 0x0000FF, 0x0000FF, 0xFFFFFF])
        // A box that is not what it is placed in cuts nothing off.
        XCTAssertEqual(colors(page("position:static", 70)), [0xFFFFFF, 0xFF0000, 0xFF0000, 0xFF0000])
        // What is put aside for those who listen to a page is still not laid out.
        XCTAssertEqual(LaidOut("<p>seen</p><p style='position:absolute;left:-9999px'>aside</p>").lines, ["seen"])
    }

    // MARK: In X51

    /// X51 with the gateway, for StrataSphere.
    private func browsingComputer() throws -> Mach5Computer {
        let computer = try startedComputer { $0.causeway.cable = Gateway() }
        _ = try output(of: "network wait", computer)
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

    func testResultLinksNavigateThroughAHiddenFrame() throws {
        let server = try WebServer { path, _, send in
            let text: String
            switch path {
            case "/": text = """
                <title>Results</title><body style='margin:0'>
                <a id=result href='/destination' style='display:block;height:100px'>Open result</a>
                <script>
                document.getElementById('result').addEventListener('click', event => {
                    event.preventDefault();
                    const frame = document.createElement('iframe');
                    frame.style.display = 'none';
                    const target = event.currentTarget.href;
                    frame.onload = () => frame.contentWindow.postMessage('ddg:' + target, location.origin);
                    frame.src = '/redirect';
                    document.body.appendChild(frame);
                });
                </script>
                """
            case "/redirect": text = """
                <script>addEventListener('message', event => {
                    if (event.source === parent && event.origin === location.origin && typeof event.data === 'string' && event.data.startsWith('ddg:'))
                        parent.window.location.href = event.data.slice(4);
                });</script>
                """
            case "/destination": text = "<title>Result opened</title><body>Destination loaded</body>"
            default: text = "<title>Unexpected address</title>"
            }
            send(WebServer.head("200 OK", "Content-Type: text/html; charset=utf-8", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Results", computer)
        for _ in 0..<40 { try step(computer) }
        try click((window.x + 100, window.y + 32 + 44 + 40), computer)
        _ = try waitForWindow("Result opened", computer)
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
        try computer.typeOnKeyboard("/Apps/StrataSphere \(address) &\n")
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
        _ = try waitForWindow("StrataSphere", computer)
        XCTAssertEqual(try output(of: "wc -c /Home/Downloads/data.bin", computer).split(separator: "\n").last?.split(separator: " ").first, "20000")
        try press(0x29, computer)

        // Its program ends with the window.
        XCTAssertTrue(try output(of: "ps", computer).contains("webpage"))
        try press(0x1A, command: true, computer)
        XCTAssertFalse(try output(of: "ps", computer).split(separator: "\n").contains { $0.contains("webpage") && !$0.contains("grep") })
    }

    /// The game and who is to be thanked for its processor; a click on an address opens it.
    func testTheAboutWindowHasLinks() throws {
        let server = try WebServer { _, _, send in
            let text = "<title>Here</title>"
            send(WebServer.head("200 OK", "Content-Type: text/html", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        _ = try waitForWindow("Here", computer)
        try click(item(0, of: try menu("StrataSphere", computer)), computer)
        try click(item(0, of: try menu("Info", computer)), computer)
        let about = try waitForWindow("About StrataSphere", computer)
        for _ in 0..<20 { try step(computer) }
        if let path = ProcessInfo.processInfo.environment["MACH5_SCREENSHOT"] { try Data(picture(computer)).write(to: URL(fileURLWithPath: path)) }
        func browsers() throws -> Int { try output(of: "ps", computer).split(separator: "\n").filter { $0.contains("StrataSphere") }.count }
        XCTAssertEqual(try browsers(), 1)
        try click((about.x + 150, about.y + 32 + 106), computer)      // the text over it is no link
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(try browsers(), 1)
        for (count, y) in [(2, 126), (3, 170)] {
            let about = try window("About StrataSphere", computer)     // it may have snapped to another
            try click((about.x + 110, about.y + 32 + y), computer)
            for _ in 0..<40 { try step(computer) }
            XCTAssertEqual(try browsers(), count)
            try click((about.x + 60, about.y + 16), computer)         // in front again
        }
    }

    func testWhatIsUnderThePointerChanges() throws {
        let server = try WebServer { path, _, send in
            let text = "<title>Hover</title><style>body{margin:0;background:#fff}div{width:300px;height:200px;background:#f00;transition:background-color .5s linear}div:hover{background:#00f}div:active{background:#0f0;transition:none}</style><div></div>"
            send(WebServer.head("200 OK", "Content-Type: text/html", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Hover", computer), x = window.x + 150, y = window.y + 32 + 44 + 100
        computer.input.movePointer(x: window.x + 500, y: y)
        for _ in 0..<60 { try step(computer) }
        XCTAssertEqual(color(window, x: 100, y: 60, computer), [0xFF, 0, 0])
        computer.input.movePointer(x: x, y: y)
        var seen = Set<[UInt8]>()
        for _ in 0..<40 { try computer.run(Mach5Computer.coreFrequency / 30); seen.insert(color(window, x: 100, y: 60, computer)) }
        XCTAssertEqual(color(window, x: 100, y: 60, computer), [0, 0, 0xFF])
        XCTAssertGreaterThan(seen.count, 3, "it did not change little by little: \(seen)")
        computer.input.button(0, down: true)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(color(window, x: 100, y: 60, computer), [0, 0xFF, 0])
        computer.input.button(0, down: false)
        computer.input.movePointer(x: window.x + 500, y: y)
        try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(color(window, x: 100, y: 60, computer), [0xFF, 0, 0])
        // And when it leaves the window.
        computer.input.movePointer(x: x, y: y); try computer.run(Mach5Computer.coreFrequency)
        computer.input.movePointer(x: 5, y: 60); try computer.run(Mach5Computer.coreFrequency * 3 / 2)
        XCTAssertEqual(color(window, x: 100, y: 60, computer), [0xFF, 0, 0])
    }

    /// While its window changes size the page is there all the time, never the bare paper under it.
    func testThePageStaysWhileTheWindowChangesSize() throws {
        let server = try WebServer { _, _, send in
            let text = "<title>Dark</title><body style='margin:0;background:#143c78;color:#a0a0a0'>" + String(repeating: "<p>Some words of a page that has a few lines.</p>", count: 200)
            send(WebServer.head("200 OK", "Content-Type: text/html", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let before = try waitForWindow("Dark", computer)
        for _ in 0..<40 { try step(computer) }
        func barePaper() -> Int {
            let pixels = picture(computer)
            return stride(from: 0, to: pixels.count, by: 4).count { pixels[$0 + 1] == 0xF6 && pixels[$0 + 2] == 0xF8 && pixels[$0 + 3] == 0xFB }
        }
        let usual = barePaper()
        for change in [-20, 20] {
            let shown = try window("Dark", computer)
            var corner = (x: shown.right - 6, y: shown.bottom - 6), worst = 0, flashes = 0
            computer.input.movePointer(x: corner.x, y: corner.y)
            computer.input.button(0, down: true)
            for turn in 0..<160 {
                if turn % 8 == 0, turn < 96 {
                    corner = (corner.x + change, corner.y + change / 2)
                    computer.input.movePointer(x: corner.x, y: corner.y)
                }
                try computer.run(Mach5Computer.coreFrequency / 250)
                let bare = barePaper() - usual
                worst = max(worst, bare)
                if bare > 20 { flashes += 1 }
            }
            computer.input.button(0, down: false)
            try computer.run(Mach5Computer.coreFrequency)
            XCTAssertEqual(flashes, 0, "looks with bare paper of 160, by \(change); at most \(worst) pixels")
            let after = try window("Dark", computer)
            XCTAssertEqual((after.width - shown.width).signum(), change.signum(), "the window has its old size")
            XCTAssertEqual(color(after, x: after.width - 40, y: after.height - 120, computer), [0x14, 0x3C, 0x78])
        }
        XCTAssertEqual(try window("Dark", computer).x, before.x)
    }

    /// Signing in: typing, Tab, Return, a cookie that comes with being sent on, and going back to a page that wanted a form.
    func testAFormIsFilledInAndSent() throws {
        let form = """
            <title>Sign in</title><style>body{margin:0}form *{position:absolute;margin:0}#u,#p{left:20px;width:200px;height:30px}#u{top:20px}#p{top:60px}#k{left:20px;top:100px;width:20px;height:20px}#c{left:20px;top:130px;width:200px;height:30px}#b{left:20px;top:170px;width:100px;height:30px}</style>
            <form method=post action=/login><input id=u name=user autofocus><input id=p type=password name=secret required><input id=k type=checkbox name=keep><select id=c name=color><option>red<option>green<option>blue</select><button id=b name=go value=1>Go</button></form>
            """
        var heads: [String] = []
        let lock = NSLock()
        let server = try WebServer(givesHeads: true) { head, body, send in
            lock.withLock { heads.append(head) }
            func answer(_ status: String, _ lines: [String], _ text: String) {
                send(Data(("HTTP/1.1 \(status)\r\n" + (lines + ["Content-Type: text/html", "Content-Length: \(text.utf8.count)"]).joined(separator: "\r\n") + "\r\n\r\n" + text).utf8))
            }
            let isKnown = head.contains("\r\nCookie: session=abc"), first = head.components(separatedBy: " HTTP")[0]
            switch first {
            case "GET /": answer("200 OK", [], form)
            case "POST /login":
                let text = String(decoding: body, as: UTF8.self)
                answer("302 Found", ["Location: /home?" + text.replacingOccurrences(of: "&", with: "."), "Set-Cookie: session=abc; Path=/; HttpOnly"], "")
            case "POST /echo": answer("200 OK", [], "<title>\(isKnown ? "Echo" : "Stranger")</title>\(String(decoding: body, as: UTF8.self))")
            case "GET /end": answer("200 OK", [], "<title>End</title>")
            case "GET /hop": answer("200 OK", [], "<title>Hop</title><meta http-equiv=refresh content='0; url=/end'>")
            default: answer("200 OK", [], "<title>\(isKnown ? "Welcome" : "Stranger")</title><style>body{margin:0}</style><form method=post action=/echo><input name=q value='1 2' style='display:block;height:40px'></form><a href=/hop style='display:block;height:40px;background:#ddd'>on</a>")
            }
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Sign in", computer), top = window.y + 32 + 44
        for _ in 0..<60 { try step(computer) }
        /// Without the password it is not sent, and the field that lacks it gets the keys.
        try computer.typeOnKeyboard("me & you\n")
        for _ in 0..<60 { try step(computer) }
        let notice = try XCTUnwrap(try windows(computer).first { $0.y == 250 }, "nothing was said")
        XCTAssertFalse(heads.contains { $0.hasPrefix("POST") })
        try press(0x29, computer)
        XCTAssertFalse(try windows(computer).contains { $0.number == notice.number })
        try computer.typeOnKeyboard("Pa55+")
        try press(0x2B, computer)           // Tab, and Space checks the box
        try press(0x2C, computer)
        try click((window.x + 60, top + 145), computer)     // the choice, and the last of the list below it
        try click((window.x + 60, top + 163 + 4 + 2 * 22 + 11), computer)
        try click((window.x + 60, top + 185), computer)
        _ = try waitForWindow("Welcome", computer)
        XCTAssertTrue(heads.contains { $0.hasPrefix("GET /home?user=me+%26+you.secret=Pa55%2B.keep=on.color=blue.go=1 ") }, "\(heads.map { $0.prefix(90) })")
        let sent = try XCTUnwrap(heads.first { $0.hasPrefix("POST /login") })
        for line in ["Referer: http://10.0.51.1:\(server.port)/\r\n", "Origin: http://10.0.51.1:\(server.port)\r\n", "Content-Type: application/x-www-form-urlencoded"] { XCTAssertTrue(sent.contains(line), "no \(line)in \(sent)") }
        XCTAssertFalse(sent.contains("Cookie"))
        let kept = try output(of: "cat /Home/.desktop/Cookies; ls -l /Home/.desktop/Cookies", computer)
        XCTAssertTrue(kept.contains("session\tabc") && kept.contains("rw-------"), kept)

        // Text is replaced by what is pasted; the page that came of it asks before it is sent again.
        try click((window.x + 60, top + 20), computer)
        try press(0x04, command: true, computer)
        try press(0x06, command: true, computer)
        try press(0x4D, computer)
        try press(0x19, command: true, computer)
        try press(0x28, computer)
        _ = try waitForWindow("Echo", computer)
        XCTAssertEqual(server.receivedBodies.last, Data("q=1+21+2".utf8))
        let count = heads.count
        try press(0x15, command: true, computer)
        for _ in 0..<60 { try step(computer) }
        XCTAssertEqual(heads.count, count, "it was sent again without asking")
        try press(0x28, computer)
        for _ in 0..<100 where heads.count == count { try step(computer) }
        XCTAssertEqual(heads.last?.hasPrefix("POST /echo"), true)

        // Back, and to a page that leads on by itself: going back skips it.
        try press(0x2F, command: true, computer)
        _ = try waitForWindow("Welcome", computer)
        for _ in 0..<40 { try step(computer) }
        try click((window.x + 60, top + 60), computer)
        _ = try waitForWindow("End", computer)
        try press(0x2F, command: true, computer)
        _ = try waitForWindow("Welcome", computer)

        // Another window is known too.
        try press(0x11, command: true, computer)
        for _ in 0..<60 { try step(computer) }
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard("http://10.0.51.1:\(server.port)/other\n")
        // The window begins with a page from the net; until the PowerPC is done with that, the address waits.
        try wait(until: { lock.withLock { heads.contains { $0.hasPrefix("GET /other") } } }, computer)
        XCTAssertEqual(heads.last { $0.hasPrefix("GET /other") }?.contains("Cookie: session=abc"), true)

        // Until the user has them cleared.
        for _ in 0..<60 { try step(computer) }
        try click(item(1, of: try menu("StrataSphere", computer)), computer)
        try click(item(8, of: try menu("Page", computer)), computer)
        XCTAssertTrue(try output(of: "cat /Home/.desktop/Cookies", computer).contains("No such file"))
    }

    /// Pictures of every kind of source, one that is not there and one that is damaged.
    func testPicturesOfAPage() throws {
        let png = try Self.written(Self.testPicture(width: 40, height: 40, hasAlpha: false), as: .png)
        func plain(_ red: CGFloat, _ green: CGFloat, _ blue: CGFloat, _ type: UTType) throws -> Data {
            let context = CGContext(data: nil, width: 60, height: 30, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            context.setFillColor(red: red, green: green, blue: blue, alpha: 1)
            context.fill(CGRect(x: 0, y: 0, width: 60, height: 30))
            return try Self.written(context.makeImage()!, as: type)
        }
        let red = try plain(1, 0, 0, .png), green = try plain(0, 1, 0, .gif), blue = try plain(0, 0, 1, .jpeg)
        let html = """
            <title>Pictures</title><link rel=stylesheet href=css/a.css><body><img src=red.png width=200 height=100><img src="/green.gif" style="width:200px;height:100px"><br>
            <img src="data:image/png;base64,\(red.base64EncodedString())" style="display:block;width:100px"><div class=back></div><img src=missing.png alt=""><img src=damaged.png alt=""><img src=drawing.svg alt="">
            <div id=low style="background:#ff00ff;height:40px"></div>
            """
        let lock = NSLock()
        var asked: Set<String> = []
        func isFirst(_ path: String) -> Bool { lock.withLock { asked.insert(path).inserted } }
        let server = try WebServer { path, _, send in
            func answer(_ kind: String, _ data: Data) { send(WebServer.head("200 OK", "Content-Type: \(kind)", "Content-Length: \(data.count)") + data) }
            switch path {
            case "/": answer("text/html", Data(html.utf8))
            case "/css/a.css": answer("text/css", Data("@import 'b.css';.back{background:url(../blue.jpg)}".utf8))
            case "/css/b.css" where isFirst(path), "/red.png" where isFirst(path): return      // the server hangs up; the next time it answers
            case "/css/b.css": answer("text/css", Data("body{margin:0;line-height:0}.back{height:60px;background:#ff0000}".utf8))
            case "/red.png": answer("image/png", red)
            case "/green.gif": Thread.sleep(forTimeInterval: 0.3); answer("image/gif", green)
            case "/blue.jpg": answer("image/jpeg", blue)
            case "/damaged.png": answer("image/png", png.prefix(30) + Data(repeating: 7, count: 100))
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let computer = try browsingComputer(), address = "http://10.0.51.1:\(server.port)/"
        try computer.typeOnKeyboard("/Apps/StrataSphere \(address) &\n")
        let window = try waitForWindow("Pictures", computer)
        func isShown(_ x: Int, _ y: Int, _ wanted: [Int]) -> Bool { zip(color(window, x: x, y: y, computer), wanted).allSatisfy { abs(Int($0) - $1) < 12 } }
        for _ in 0..<600 where !(isShown(300, 50, [0, 255, 0]) && isShown(300, 180, [0, 0, 255]) && isShown(300, 230, [255, 0, 255])) { try step(computer) }
        for (x, y, wanted) in [(100, 50, [255, 0, 0]), (300, 50, [0, 255, 0]), (50, 125, [255, 0, 0]), (300, 125, [255, 255, 255]), (300, 180, [0, 0, 255]), (300, 230, [255, 0, 255])] {
            XCTAssertTrue(isShown(x, y, wanted), "\(x), \(y): \(color(window, x: x, y: y, computer)), not \(wanted)")
        }
        // A picture by itself is a page too.
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard(address + "red.png\n")
        _ = try waitForWindow("red.png", computer)
        for _ in 0..<200 where !isShown(window.width / 2, (window.height - 76) / 2, [255, 0, 0]) { try step(computer) }
        XCTAssertTrue(isShown(window.width / 2, (window.height - 76) / 2, [255, 0, 0]))
        XCTAssertTrue(isShown(20, 20, [0x20, 0x26, 0x2F]))
    }

    /// Only the first picture of a GIF that moves is shown, and it is shown when it is here, not when the megabytes behind it are.
    func testAMovingGifIsShownWhenItsFirstPictureIsHere() throws {
        let context = CGContext(data: nil, width: 60, height: 30, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        context.setFillColor(red: 0, green: 1, blue: 0, alpha: 1)
        context.fill(CGRect(x: 0, y: 0, width: 60, height: 30))
        let first = try Self.written(context.makeImage()!, as: .gif).dropLast()     // without the mark of its end
        let isOver = DispatchSemaphore(value: 0)
        defer { isOver.signal() }
        let server = try WebServer { path, _, send in
            guard path == "/moving.gif" else { send(WebServer.head("200 OK", "Content-Type: text/html") + Data("<title>Moving</title><body style='margin:0'><img src=moving.gif width=200 height=100>".utf8)); return }
            send(WebServer.head("200 OK", "Content-Type: image/gif", "Content-Length: \(first.count + 8_000_000)") + first)
            isOver.wait()       // the rest never comes
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Moving", computer)
        func isShown() -> Bool { zip(color(window, x: 100, y: 50, computer), [0, 255, 0]).allSatisfy { abs(Int($0) - $1) < 12 } }
        for _ in 0..<600 where !isShown() { try step(computer) }
        XCTAssertTrue(isShown(), "\(color(window, x: 100, y: 50, computer))")
    }

    /// Pictures far below what is in sight are not fetched before somebody comes near them, if the page says so, and the page is complete without them.
    func testLazyPicturesWaitUntilTheyAreNear() throws {
        let context = CGContext(data: nil, width: 60, height: 30, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        context.setFillColor(red: 0, green: 1, blue: 0, alpha: 1)
        context.fill(CGRect(x: 0, y: 0, width: 60, height: 30))
        let picture = try Self.written(context.makeImage()!, as: .png), lock = NSLock()
        var asked: Set<String> = []
        func isAsked(_ path: String) -> Bool { lock.withLock { asked.contains(path) } }
        let html = """
            <title>Lazy</title><body style="margin:0"><img src=near.png loading=lazy width=200 height=100 style="display:block"><div style="height:6000px"></div>
            <img src=plain.png width=200 height=100 style="display:block"><img src=far.png loading=lazy width=200 height=100 style="display:block"><img src=both.png loading=lazy><img src=both.png>
            <script>addEventListener("load", () => { document.title = "Complete"; setTimeout(() => { document.title = "Below"; scrollTo(0, 6000) }, 2000) })</script>
            """
        let server = try WebServer { path, _, send in
            lock.withLock { _ = asked.insert(path) }
            send(path == "/" ? WebServer.head("200 OK", "Content-Type: text/html") + Data(html.utf8) : WebServer.head("200 OK", "Content-Type: image/png", "Content-Length: \(picture.count)") + picture)
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        _ = try waitForWindow("Complete", computer)
        XCTAssertEqual(["/near.png", "/plain.png", "/both.png", "/far.png"].map(isAsked), [true, true, true, false])
        _ = try waitForWindow("Below", computer)
        for _ in 0..<600 where !isAsked("/far.png") { try step(computer) }
        XCTAssertTrue(isAsked("/far.png"))
    }

    func testDrawingsOfAPage() throws {
        let html = """
            <title>Drawings</title><style>body{margin:0;line-height:0}*{display:block}head,title,style,script{display:none}#back{height:50px;background:url(half.svg) 0 0/100px 50px no-repeat}#mask{height:50px;background:#00ff00;mask:url(half.svg) 0 0/100px 50px no-repeat}</style>
            <img src=half.svg width=100 height=50><div id=back></div><div id=mask></div><svg width=100 height=50 style="color:#ff00ff"><use href="icons.svg#two"/></svg><svg width=100 height=50 id=own><rect width=100 height=50 fill="#00ffff"/></svg>
            <script>addEventListener("load", () => { own.firstChild.setAttribute("fill", "#0000ff"); own.innerHTML += '<circle cx="75" cy="25" r="20" fill="#ff0000"/>'; document.title = own.lastChild.namespaceURI.slice(-3) + own.viewBox })</script>
            """.replacingOccurrences(of: "own.", with: "document.getElementById('own').").replacingOccurrences(of: "+ document.getElementById('own').viewBox", with: "+ ' ' + document.getElementById('own').tagName")
        let server = try WebServer { path, _, send in
            func answer(_ kind: String, _ text: String) { send(WebServer.head("200 OK", "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
            switch path {
            case "/": answer("text/html", html)
            case "/half.svg": answer("image/svg+xml", "<?xml version='1.0'?><!DOCTYPE svg [<!ENTITY c 'fill:#ff0000'>]><svg xmlns='http://www.w3.org/2000/svg' width='20' height='10'><style><![CDATA[.a{stroke:none}]]></style><rect class='a' width='10' height='10' style='&c;'/></svg>")
            case "/icons.svg": answer("image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'><symbol id='one'><rect width='9' height='9'/></symbol><symbol id='two' viewBox='0 0 10 5'><rect width='5' height='5' fill='currentColor'/></symbol></svg>")
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let computer = try browsingComputer(), address = "http://10.0.51.1:\(server.port)/"
        try computer.typeOnKeyboard("/Apps/StrataSphere \(address) &\n")
        let window = try waitForWindow("svg svg", computer)
        let wanted: [(Int, Int, [Int])] = [(25, 25, [255, 0, 0]), (75, 25, [255, 255, 255]), (25, 75, [255, 0, 0]), (75, 75, [255, 255, 255]), (25, 125, [0, 255, 0]), (75, 125, [255, 255, 255]), (25, 175, [255, 0, 255]), (75, 175, [255, 255, 255]), (25, 225, [0, 0, 255]), (75, 225, [255, 0, 0])]
        func isShown(_ place: (Int, Int, [Int])) -> Bool { zip(color(window, x: place.0, y: place.1, computer), place.2).allSatisfy { abs(Int($0) - $1) < 12 } }
        for _ in 0..<600 where !wanted.allSatisfy(isShown) { try step(computer) }
        for place in wanted { XCTAssertTrue(isShown(place), "\(place): \(color(window, x: place.0, y: place.1, computer))") }
        // One by itself is a page too.
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard(address + "half.svg\n")
        _ = try waitForWindow("half.svg", computer)
        for _ in 0..<200 where !isShown((window.width / 2 - 5, (window.height - 76) / 2, [255, 0, 0])) { try step(computer) }
        XCTAssertTrue(isShown((window.width / 2 - 5, (window.height - 76) / 2, [255, 0, 0])))
        XCTAssertTrue(isShown((20, 20, [0x20, 0x26, 0x2F])))
    }

    func testAPageThatFailsLeavesTheBrowser() throws {
        let computer = try browsingComputer()
        _ = try output(of: "echo '<title>A file</title><body style=\"margin:0;background:#00ff00\">' > /Home/a.html; chmod 644 /Home/a.html", computer)
        try computer.typeOnKeyboard("/Apps/StrataSphere /Home/a.html &\n")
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

    // MARK: Scripts

    private func page(_ text: String, _ kind: String = "text/html", _ lines: String...) -> Data {
        Data((["HTTP/1.1 200 OK", "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)"] + lines + ["", ""]).joined(separator: "\r\n").utf8) + Data(text.utf8)
    }

    func testJavaScriptInTheTerminal() throws {
        let computer = try startedComputer()
        for (text, value) in [("[3, 1, 2].map(x => x * 2).sort().join()", "2,4,6"), ("0.1 + 0.2", "0.30000000000000004"), ("2 ** 0.5", "1.414213562373095"), ("Math.sin(1e5).toFixed(12)", "0.035748797972"), ("1e21 + 5e-324", "1e+21"),
                              ("12345678901234567890n * 98765432109876543210n", "1219326311370217952237463801111263526900"), ("(1e10 + 0.5) % 7", "4.5"), ("-7.5 % 2", "-1.5"), ("Math.round(2.5) + Math.trunc(-2.5)", "1"), ("(1.005).toFixed(20)", "1.00499999999999989342"),
                              ("JSON.stringify({ a: [1, { b: null }], c: \\\"x\\\" })", "{\"a\":[1,{\"b\":null}],\"c\":\"x\"}"), ("/(\\\\d+)-(?<n>\\\\w+)/.exec(\\\"12-ab\\\").groups.n", "ab"), ("parseFloat(\\\"9007199254740993\\\")", "9007199254740992"), ("(255.5).toString(2)", "11111111.1")] {
            let shown = try output(of: "js -e \"\(text)\"", computer)
            XCTAssertTrue(shown.hasSuffix("\n" + value + "\n"), "\(shown) is not \(value)")
        }
        _ = try output(of: "echo 'setTimeout(() => print(\"last\"), 30); Promise.resolve().then(() => print(\"second\")); print(\"first\", scriptArgs[1]); null.x' > /Home/a.js", computer)
        let shown = try output(of: "js /Home/a.js word", computer)
        XCTAssertTrue(shown.contains("\nfirst word\n") && shown.contains("TypeError: cannot read property 'x' of null") && shown.hasSuffix("second\nlast\n"), shown)
    }

    /// What Tests/jit.sh compares on this Mac, with X51's own compiler and memory: with machine code scripts do what they do without.
    func testMachineCodeOfScriptsDoesTheSame() throws {
        let folder = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Jit")
        let script = try String(contentsOf: folder.appendingPathComponent("each.js"), encoding: .utf8), expected = try String(contentsOf: folder.appendingPathComponent("each.expected"), encoding: .utf8)
        let server = try WebServer { [self] _, _, send in send(page(script, "text/javascript")) }
        let computer = try browsingComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("the PowerPC has no machine code of its own for scripts") }
        let said = try outputInTime(of: "fetch -o /Temporary/each.js http://10.0.51.1:\(server.port)/ && js /Temporary/each.js > /Temporary/said; echo \"status $?\"; wc /Temporary/said", computer, seconds: 120)
        XCTAssertTrue(said.contains("status 0"), said)
        let lines = try outputInTime(of: "cat /Temporary/said", computer, seconds: 60).split(separator: "\n").map(String.init), wanted = expected.split(separator: "\n").map(String.init)
        XCTAssertGreaterThan(wanted.count, 1000)
        let heard = Set(lines), missing = wanted.filter { !heard.contains($0) }
        XCTAssertEqual(missing.count, 0, missing.prefix(3).joined(separator: "\n"))
    }

    /// A game's processor in C (X51/Web/Jit/Sh4.h) does what it does as JavaScript: one more space in its source, and it is not known.
    func testAGamesProcessorDoesTheSame() throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Jit/sh4.js"), script = try String(contentsOf: file, encoding: .utf8)
        XCTAssertTrue(script.contains("}call(e,n={}"))
        let server = try WebServer { [self] path, _, send in
            let known = script.replacingOccurrences(of: "SEED", with: String(path.last!))
            send(page(path.hasPrefix("/known") ? known : known.replacingOccurrences(of: "}call(e,n={}", with: "}call(e, n={}"), "text/javascript"))
        }
        let computer = try browsingComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("the PowerPC has no machine code of its own for scripts") }
        for seed in 1...4 {
            let said = try ["known", "other"].map { try outputInTime(of: "fetch -o /Temporary/a.js http://10.0.51.1:\(server.port)/\($0)\(seed) && js /Temporary/a.js", computer, seconds: 120).split(separator: "\n").dropFirst().first.map(String.init) ?? "" }
            XCTAssertTrue(said[0].contains("SH4: "), said[0])
            XCTAssertEqual(said[0], said[1], "program \(seed)")
        }
    }

    /// The page tries what scripts can do and notes what was not as it should be.
    func testWhatScriptsCanDo() throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/scripts.html"), text = try String(contentsOf: file, encoding: .utf8)
        let server = try WebServer { [self] path, _, send in
            switch path {
            case "/numbers.json": send(page("{\"a\":[1,2]}", "application/json"))
            case "/module.js": send(page("export const q = 42;", "text/javascript"))
            case "/external.js": send(page("console.log('external', document.currentScript.src.split('/').pop())", "text/javascript"))
            default: send(page(text, "text/html", "Set-Cookie: seen=1; Path=/", "Set-Cookie: secret=1; Path=/; HttpOnly"))
            }
        }
        let computer = try browsingComputer()
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 20)
        XCTAssertFalse(shown.contains("DIFF"), shown)
        for line in ["sync done 0", "async done 0", "external external.js", "attr click", "module 42", "dcl", "load complete", "written", "my1", "TypeError: cannot read property 'x' of null"] { XCTAssertTrue(shown.contains(line), "no \(line) in\n\(shown)") }
        XCTAssertFalse(shown.contains("\nno\n"), "what is for browsers without scripts is shown")
        XCTAssertFalse(shown.contains("error: Page.js"), "what QuickJS made of Page.js when X51 was built is not used:\n\(shown)")
    }

    func testScriptsDrawOnACanvasAndInSpace() throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/canvas.html"), text = try String(contentsOf: file, encoding: .utf8)
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let computer = try browsingComputer()
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 40)
        XCTAssertFalse(shown.contains("DIFF"), shown)
        XCTAssertTrue(shown.contains("canvas done"), shown)
        // On Arm64 the Mac's GPU did it, and there was nothing that it could not do.
        if computer.processorKind == .arm64 && computer.facet.isEnabled {
            XCTAssertGreaterThan(computer.facet.drawCount, 0)
            XCTAssertEqual(computer.facet.failureCount, 0)
        } else { XCTAssertEqual(computer.facet.drawCount, 0) }
    }

    /// Transform feedback, and what WebGL 2 tells of itself. Chrome has nothing to say against this page either.
    func testCornersGoIntoBuffers() throws { try drawsAsABrowser("feedback") }
    /// The GPU does it, all 36 times and what is drawn between, and the page gets what it made whatever it does with it.
    func testWhatIsCapturedIsUsed() throws { try drawsAsABrowser("capture", least: 36) }
    /// Eight colors at once, and indices that are the largest there can be; the GPU does all 19 draws.
    func testManyColorsAtOnce() throws { try drawsAsABrowser("many", least: 19) }
    func testUniformsComeInBlocks() throws { try drawsAsABrowser("blocks") }
    func testTexturesComePacked() throws { try drawsAsABrowser("packed") }
    /// Corners whose four numbers are in one word; the GPU reads them itself.
    func testCornersComePacked() throws { try drawsAsABrowser("corners", least: 19) }
    /// Occlusion queries: the GPU does what is drawn while one is asked, too, all 9000 of them.
    func testWhetherSomethingIsSeen() throws { try drawsAsABrowser("seen", least: 9000) }

    /// A page that says itself what is wrong, with Facet and without.
    private func drawsAsABrowser(_ name: String, least: Int = 0) throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/\(name).html"), text = try String(contentsOf: file, encoding: .utf8)
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        for hasFacet in [true, false] {
            let computer = try browsingComputer()
            if !hasFacet { computer.facet.isEnabled = false }
            let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 40)
            XCTAssertFalse(shown.contains("DIFF") || shown.contains("Error"), shown)
            XCTAssertTrue(shown.contains("\(name) done"), shown)
            XCTAssertEqual(computer.facet.failureCount, 0)
            if hasFacet && computer.processorKind == .arm64 { XCTAssertGreaterThanOrEqual(computer.facet.drawCount, least) }
        }
    }

    /// Something large that turns, in X51: Facet has a part in it where there is one.
    func testSomethingLargeTurns() throws {
        let text = "<title>Turning</title><style>body{margin:0;background:#0f0}div{position:absolute;left:0;top:0;width:940px;height:550px;background:#f00;animation:go 2s linear infinite}@keyframes go{to{transform:rotate(360deg)}}</style><div></div>"
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Turning", computer)
        for _ in 0..<200 { try step(computer) }
        XCTAssertEqual(color(window, x: 470, y: 275, computer), [0xFF, 0, 0])
        XCTAssertEqual(computer.facet.failureCount, 0)
        if computer.processorKind == .arm64 && computer.facet.isEnabled { XCTAssertGreaterThan(computer.facet.runCount, 10) } else { XCTAssertEqual(computer.facet.runCount, 0) }
    }

    /// A program with a window that draws in space, not a page: the cube among the examples, which cc makes in X51.
    func testAProgramShowsACubeInItsWindow() throws { try showsAndTurns("Cube", at: (180, 160)) }
    /// The same of one with desktop OpenGL and without a shader.
    func testAProgramShowsGearsInItsWindow() throws { try showsAndTurns("Gears", at: (112, 215)) }

    private func showsAndTurns(_ name: String, at place: (x: Int, y: Int)) throws {
        for hasFacet in [true, false] {
            let computer = try browsingComputer()
            guard computer.processorKind == .arm64 else { throw XCTSkip("cc is for the Arm64") }
            if !hasFacet { computer.facet.isEnabled = false }
            try computer.typeOnKeyboard("cd /Home; cc /System/Examples/\(name).c && ./\(name) &\n")
            let window = try waitForWindow(name, computer), ground: [UInt8] = [27, 36, 51]
            for _ in 0..<60 { try step(computer) }
            for (x, y) in [(6, 6), (353, 6), (6, 293), (353, 293)] { for (one, other) in zip(color(window, x: x, y: y - 44, computer), ground) { XCTAssertEqual(Int(one), Int(other), accuracy: 1, "at \(x), \(y)") } }
            var middles = Set<[UInt8]>()
            for _ in 0..<40 {
                for _ in 0..<5 { try step(computer) }
                let middle = color(window, x: place.x, y: place.y - 44, computer)
                XCTAssertGreaterThan(Int(middle.max()!) - Int(middle.min()!), 40, "\(middle) is no side of it")
                middles.insert(part(picture(computer), x: window.x + 40, y: window.y + 32 + place.y - 32, width: 280, height: 1))
            }
            XCTAssertGreaterThan(middles.count, 5, "it does not turn")
            XCTAssertEqual(computer.facet.failureCount, 0)
            if hasFacet && computer.facet.isEnabled { XCTAssertGreaterThan(computer.facet.drawCount, 20) } else { XCTAssertEqual(computer.facet.drawCount, 0) }
        }
    }

    /// A flight between columns by Facet3D: one thread says what is to be seen, another draws it, and the window shows it. A pad steers.
    func testAProgramFliesWithFacet3D() throws {
        let computer = try browsingComputer()
        guard computer.processorKind == .arm64 else { throw XCTSkip("Facet3D is for the Arm64") }
        let pad = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "Pad"))
        try computer.typeOnKeyboard("cd /Home; cc /System/Examples/Columns.c && ./Columns &\n")
        let window = try waitForWindow("Columns", computer)
        for _ in 0..<60 { try step(computer) }
        func row() -> [UInt8] { part(picture(computer), x: window.x + 20, y: window.y + 32 + 200, width: 600, height: 1) }
        XCTAssertGreaterThan(Set(stride(from: 0, to: 2400, by: 4).map { Array(row()[$0..<$0 + 4]) }).count, 10, "there are no columns")
        let one = row()
        for _ in 0..<10 { try step(computer) }
        XCTAssertNotEqual(row(), one, "it stands still")
        let draws = computer.facet.drawCount, runs = computer.facet.runCount
        computer.input.changeController(pad) { $0.axes.0 = 32767 }
        for _ in 0..<30 { try step(computer) }
        XCTAssertLessThanOrEqual(computer.facet.drawCount - draws, computer.facet.runCount - runs, "600 columns are one draw")
        XCTAssertEqual(computer.facet.failureCount, 0)
    }

    /// The sparks among the examples: a compute shader moves them to where the pointer was last.
    func testAProgramCalculatesWhatItShows() throws {
        for hasFacet in [true, false] {
            let computer = try browsingComputer()
            guard computer.processorKind == .arm64 else { throw XCTSkip("cc is for the Arm64") }
            if !hasFacet { computer.facet.isEnabled = false }
            try computer.typeOnKeyboard("cd /Home; cc /System/Examples/Swarm.c && ./Swarm &\n")
            let window = try waitForWindow("Swarm", computer)
            /// How much light there is around the aim, and in the corner that is furthest from it.
            func light() -> (near: Int, far: Int) {
                let all = picture(computer)
                func sum(_ x: Int, _ y: Int) -> Int { part(all, x: window.x + x, y: window.y + 32 + y, width: 60, height: 60).enumerated().reduce(0) { $0 + ($1.offset % 4 == 0 ? 0 : Int($1.element)) } }
                return (sum(228, 98), sum(8, 250))
            }
            for _ in 0..<600 { try step(computer) }
            let first = light()
            XCTAssertGreaterThan(first.near, 100_000, "nothing is there")
            XCTAssertGreaterThan(first.near, first.far * 3 / 2, "they do not gather")
            for _ in 0..<20 { try step(computer) }
            XCTAssertNotEqual(light().near, first.near, "they do not move")
            XCTAssertEqual(computer.facet.failureCount, 0)
            if !hasFacet { XCTAssertEqual(computer.facet.drawCount, 0) }
        }
    }

    /// A board without Facet: X51 draws in space by itself.
    func testDrawingInSpaceWithoutFacet() throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/canvas.html"), text = try String(contentsOf: file, encoding: .utf8)
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let computer = try browsingComputer()
        computer.facet.isEnabled = false
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 40)
        XCTAssertFalse(shown.contains("DIFF"), shown)
        XCTAssertTrue(shown.contains("canvas done"), shown)
        XCTAssertEqual(computer.facet.drawCount, 0)
    }

    /// What is drawn again is seen without anything else changing, and a canvas that is dragged is told where the pointer goes until the button is up.
    func testACanvasIsDraggedAndDrawnAgain() throws {
        let text = """
            <title>Canvas</title><style>body{margin:0}canvas{display:block}</style><canvas width=200 height=100></canvas><p>Some words that could be selected</p><script>
            const canvas = document.querySelector("canvas"), gl = canvas.getContext("webgl2"), pen = gl ? null : canvas.getContext("2d");
            const show = (red, green) => { if (gl) { gl.clearColor(red, green, 0, 1); gl.clear(gl.COLOR_BUFFER_BIT); } else { pen.fillStyle = "rgb(" + red * 255 + "," + green * 255 + ",0)"; pen.fillRect(0, 0, 200, 100); } };
            show(1, 0); let moves = 0;
            canvas.addEventListener("pointerdown", event => { canvas.setPointerCapture(event.pointerId); show(0, 1); });
            canvas.addEventListener("pointermove", event => { if (canvas.hasPointerCapture(event.pointerId)) moves = Math.max(moves, event.clientY); });
            canvas.addEventListener("lostpointercapture", () => { document.title = "Dragged " + moves + (getSelection().toString() && " and selected"); requestAnimationFrame(() => show(1, 1)); });
            </script>
            """
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Canvas", computer), top = window.y + 32 + 44
        for _ in 0..<60 { try step(computer) }
        XCTAssertEqual(color(window, x: 150, y: 30, computer), [0xFF, 0, 0])
        computer.input.movePointer(x: window.x + 50, y: top + 50)
        for _ in 0..<10 { try step(computer) }
        computer.input.button(0, down: true)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 150, y: 30, computer), [0, 0xFF, 0])
        for y in [80, 120, 180] { computer.input.movePointer(x: window.x + 60, y: top + y); for _ in 0..<20 { try step(computer) } }
        computer.input.button(0, down: false)
        _ = try waitForWindow("Dragged 180", computer)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 150, y: 30, computer), [0xFF, 0xFF, 0])
    }

    /// What a canvas shows is over what is behind it at every moment, also while it is drawn again and other things move.
    func testACanvasThatMovesDoesNotFlicker() throws {
        let text = """
            <title>Moving</title><style>body{margin:0;background:#000}div{position:relative;width:600px;height:400px;background:radial-gradient(#3a3a3a,#000)}canvas{position:absolute;inset:0;width:100%;height:100%}p{width:300px;height:20px;background:#00f;animation:go 3s linear infinite}@keyframes go{to{transform:translateX(200px)}}</style>
            <div><canvas width=600 height=400></canvas></div><p></p><script>
            const pen = document.querySelector("canvas").getContext("2d"); let turn = 0;
            const show = () => { pen.clearRect(0, 0, 600, 400); pen.fillStyle = "rgb(200, 200, " + turn++ % 50 + ")"; pen.fillRect(50, 50, 500, 300); requestAnimationFrame(show); }; show();
            </script>
            """
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Moving", computer)
        for _ in 0..<2000 where color(window, x: 500, y: 200, computer)[0] != 200 { try step(computer) }     // the PowerPC takes longer
        for _ in 0..<60 { try step(computer) }
        var wrong = 0, shades = Set<UInt8>()
        for _ in 0..<1500 {
            try computer.run(Mach5Computer.coreFrequency / 700)
            let seen = picture(computer)
            var isWhole = true
            for y in stride(from: 60, to: 340, by: 20) {
                let place = ((window.y + 76 + y) * 1280 + window.x + 500) * 4
                if seen[place + 1] != 200 { isWhole = false }
                shades.insert(seen[place + 3])
            }
            if !isWhole { wrong += 1 }
        }
        XCTAssertEqual(wrong, 0, "times what is behind it was seen")
        XCTAssertGreaterThan(shades.count, 1, "it did not move")
    }

    /// WebAssembly, workers, sound and streams (Tests/Web/games.html). ct.gokart.games did not start without each of these.
    func testWhatGamesNeed() throws {
        let file = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Web/games.html"), text = try String(contentsOf: file, encoding: .utf8)
        let isDone = DispatchSemaphore(value: 0)
        let server = try WebServer { [self] path, _, send in
            switch path {
            case "/held": _ = isDone.wait(timeout: .now() + 60); send(page("", "text/plain"))
            case "/done": isDone.signal(); send(page("", "text/plain"))
            default: send(page(text))
            }
        }
        let computer = try browsingComputer()
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 40)
        XCTAssertFalse(shown.contains("DIFF"), shown)
        XCTAssertTrue(shown.contains("games done"), shown)
        if computer.processorKind == .arm64 { XCTAssertTrue(shown.contains("module done"), shown) }
    }

    /// A page's pictures leave a slow line to its scripts and to what those import, but do not wait for one that never comes.
    func testScriptsComeBeforePictures() throws {
        var asked: [String] = []
        let lock = NSLock()
        let server = try WebServer { [self] path, _, send in
            lock.withLock { asked.append(path) }
            switch path {
            case "/": send(page("<title>Scripts</title><img src=one.png><img src=two.png><script type=module src=main.js></script>"))
            case "/main.js": send(page("import { word } from './part.js'; document.title = word;", "text/javascript"))
            case "/part.js": Thread.sleep(forTimeInterval: 0.3); send(page("export const word = 'Imported';", "text/javascript"))
            case "/stuck": send(page("<title>Stuck</title><img src=three.png><script src=never.js></script>"))
            case "/never.js": Thread.sleep(forTimeInterval: 60)
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        _ = try waitForWindow("Imported", computer)
        try wait(until: { lock.withLock { asked.count } == 5 }, computer)
        XCTAssertEqual(lock.withLock { Array(asked[..<3]) }, ["/", "/main.js", "/part.js"])
        XCTAssertEqual(lock.withLock { Set(asked[3...]) }, ["/one.png", "/two.png"])
        computer.console.type("/Apps/StrataSphere http://10.0.51.1:\(server.port)/stuck &\n")
        try wait(until: { lock.withLock { asked.contains("/three.png") } }, computer)
    }

    /// A page whose own script makes each sample (AudioWorklet) is heard once somebody has clicked: 441 waves a second for one
    /// second, then its processor is over. mk64js.gokart.games stayed at its title without it.
    func testSoundsAPageMakesItselfAreHeard() throws {
        let server = try WebServer { [self] path, _, send in
            if path == "/maker.js" { send(page("registerProcessor('maker', class extends AudioWorkletProcessor { constructor() { super(); this.at = 0; } process(inputs, [[left, right]], { level }) { for (let index = 0; index < left.length; index++, this.at++) left[index] = right[index] = this.at % 100 < 50 ? level[0] : -level[0]; return this.at < sampleRate; } static get parameterDescriptors() { return [{ name: 'level', defaultValue: 1 }]; } });", "text/javascript")); return }
            send(page("<title>Quiet</title><body style='height:900px'><script>const sound = new AudioContext(); onclick = async () => { await sound.audioWorklet.addModule('maker.js'); const maker = new AudioWorkletNode(sound, 'maker', { numberOfInputs: 0, outputChannelCount: [2], parameterData: { level: 0.5 } }); maker.connect(sound.destination); document.title = 'Loud'; }</script>"))
        }
        var heard: [Int16] = []
        let lock = NSLock()
        let computer = try startedComputer { $0.causeway.cable = Gateway(); $0.chime.onGoOn = { more in lock.withLock { heard += more } } }
        _ = try output(of: "network wait", computer)
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        let window = try waitForWindow("Quiet", computer)
        for _ in 0..<20 { try step(computer) }
        XCTAssertTrue(lock.withLock { heard }.allSatisfy { $0 == 0 })
        try click((window.x + 300, window.y + 32 + 44 + 100), computer)
        _ = try waitForWindow("Loud", computer)
        for _ in 0..<(computer.processorKind == .arm64 ? 150 : 600) { try step(computer) }     // a PowerPC makes them more slowly than they are heard
        let all = lock.withLock { heard }, loud = all.filter { abs(Int($0)) > 12000 && abs(Int($0)) < 17000 }.count
        XCTAssertEqual(Double(loud), 22050, accuracy: 700, "of \(all.count) samples")
        XCTAssertEqual(Double(zip(all, all.dropFirst()).filter { $0 <= 0 && $1 > 0 }.count), 441, accuracy: 15)
    }

    /// DuckDuckGo hides a link that has no room, out of the line, and looks again when its size changes: as it had none while it was
    /// hidden, that went on and on, until the page had all the memory there is.
    func testWhatIsHiddenHasItsSize() throws {
        let text = """
            <!doctype html><title>Hidden</title><style>#a{display:inline-block;width:120px;height:30px}.out{visibility:hidden;position:absolute;right:0}</style><p><a id=a>Secret</a></p><script>
            const one = document.getElementById("a"); let count = 0;
            new ResizeObserver(() => { count++; one.classList.toggle("out"); }).observe(one);
            setTimeout(() => { one.className = "out"; const box = one.getBoundingClientRect(); console.log("turns", count, "size", box.width, box.height, "end"); }, 300);
            </script>
            """
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", browsingComputer(), seconds: 40)
        XCTAssertTrue(shown.contains("turns 1 size 120 30 end"), shown)
        XCTAssertFalse(shown.contains("Secret"), "what is hidden is shown")
    }

    /// Scripts in an <iframe> have whatever memory there is, as those of the page do; they had 48 MB.
    func testScriptsInAFrameHaveMoreMemory() throws {
        let inner = "<script>const all = []; for (let i = 0; i < 100; i++) all.push(new Uint8Array(1 << 20).fill(1)); parent.postMessage('inner ' + all.length, '*');</script>"
        let text = "<!doctype html><title>Much</title><iframe src=/inner></iframe><script>onmessage = event => console.log(event.data, 'end');</script>"
        let server = try WebServer { [self] path, _, send in send(page(path == "/inner" ? inner : text)) }
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", browsingComputer(), seconds: 60)
        XCTAssertTrue(shown.contains("inner 100 end"), shown)
    }

    /// `zoom` makes an element larger with all that is in it, and scripts still hear its own sizes. The numbers are WebKit's.
    /// The menus of mk64js.gokart.games were as large as a stamp without it.
    func testZoomMakesAllInAnElementLarger() throws {
        let text = """
            <!doctype html><title>Zoom</title><style>body{margin:0}#s{position:absolute;left:0;top:0;width:320px;height:240px;zoom:2}#s img{position:absolute;left:20px;top:10px;width:64px;height:32px;display:block}#a{zoom:1.5;font-size:20px;line-height:30px;width:10em;border:solid red;padding:1rem}#b{zoom:200%;font-size:.5em;width:50%}</style>
            <div id=a><div id=b>x</div><canvas id=c width=40 height=20></canvas><svg id=v width=30 height=20><rect width=15 height=20 /></svg></div><div id=s><img id=i></div><script>
            const say = name => { const one = document.getElementById(name), box = one.getBoundingClientRect(), style = getComputedStyle(one); console.log([name, box.x, box.y, box.width, box.height, one.offsetWidth, style.fontSize, style.width, style.borderTopWidth, style.paddingTop, "end"].join(" ")); };
            for (const name of "abcvsi") say(name); document.getElementById("s").style.zoom = 2.5; say("i");
            </script>
            """
        let server = try WebServer { [self] _, _, send in send(page(text)) }
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", browsingComputer(), seconds: 40)
        for line in ["a 0 0 357 192 238 20px 200px 3px 16px end", "b 28.5 28.5 150 90 50 10px 50px 0px 0px end", "c 28.5 121 60 30 40 20px 40px 0px 0px end", "v 88.5 121 45 30  20px 30px 0px 0px end", "s 0 0 640 480 320 16px 320px 0px 0px end", "i 40 20 128 64 64 16px 64px 0px 0px end", "i 50 25 160 80 64 16px 64px 0px 0px end"] {
            XCTAssertTrue(shown.contains(line), "no \(line) in \(shown)")
        }
    }

    /// A page is read while it comes, however it is packed: what is in its head is asked for at once, its first words are shown, and its
    /// scripts run when all of it is there. A broken end leaves what there was.
    func testAPageIsReadWhileItComes() throws {
        let start = "<!doctype html><title>Begun</title><link rel=stylesheet href=/a.css><script src=/b.js></script><body><h1>First</h1><a href=#end>x</a><select id=s><option>one"
        let rest = "<option selected>two</select><p id=end>Last</p><title>No title</title><script>document.title = 'All ' + document.querySelectorAll('p').length + document.getElementById('s').value + window.early;</script>"
        // The same in two pieces, each flushed: gzip and Brotli by zlib and brotli.
        let gzip = [try XCTUnwrap(Data(base64Encoded: "H4sIAAAAAAAAEySMQQ4CIQxFr4JxP4370oUL78FAFbTChNZkuL0k7P57yft4SS3aONhl+wqhFROmO79+FWEBSqkf11m82hDWzGwud356CFtUJdTYy2FOe/Swb+9pYCnCvaVBmG/0KF0NYS4Mq75yTXQihHnAwtFcSX627bDSKrXKfwAAAP//")), try XCTUnwrap(Data(base64Encoded: "gzIVINKpKXYl5flAo8E8O5sCkHqQGT6JIJMLYI73y1cAM+Duh7oF6NHS3NS8Ej2wsIKtgrpjTo6CuoK2AlymsDS1qDIYbH5+EVBWQ71AXVMvJzUvvSQDWV16aolrTiqI6VTpmaKhXgxUVZaYU5oKVFSemZeSX66XmliUU2kNDwgAUrPYjmgBAAA="))]
        let brotli = [try XCTUnwrap(Data(base64Encoded: "C04AABwHdsPXL+22vbAJ6cly8afOfEZ40y9zIy5T6A1PJ0caEP+VQBhga97SyII6WUiSaf+3CbAlVu407xDzTmQ0HjgakDyfnOw+6tcDV6USMHPbiMSuQ+Ayubm8bpNsI5U0mWUA")), try XCTUnwrap(Data(base64Encoded: "oQwAQNRtqa7t8lBFsIvFkOyHHRXUzYWcdYwFQdAq3fZQf/r11ER8DodAWO3YMZJA3va+xuiaOV6nx66eOcBMwZCyH2HPZ9jNHgHC4cXOxJLSiTjGZLkBXw558UbieI0JATbg/bsC"))]
        let lock = NSLock(), goOn = DispatchSemaphore(value: 0)
        var asked: [String] = []
        let server = try WebServer { path, _, send in
            lock.withLock { asked.append(path) }
            func pieces(_ packing: String, _ all: [Data]) {
                send(Data("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n\(packing)Connection: close\r\n\r\n".utf8) + all[0])
                _ = goOn.wait(timeout: .now() + 20)
                if all.count > 1 { send(all[1]) }
            }
            func file(_ kind: String, _ text: String) { send(WebServer.head("200 OK", "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
            switch path {
            case "/plain": pieces("", [Data(start.utf8), Data(rest.utf8)])
            case "/cookie": pieces("Set-Cookie: seen=1; Path=/\r\n", [Data(start.utf8), Data(rest.utf8)])     // whose length is not missing from the page
            case "/gzip": pieces("Content-Encoding: gzip\r\n", gzip)
            case "/brotli": pieces("Content-Encoding: br\r\n", brotli)
            case "/cut": pieces("Content-Encoding: gzip\r\n", [gzip[0]])
            case "/a.css": file("text/css", "body{background:#204060}")
            case "/b.js": file("text/javascript", "window.early = document.querySelectorAll('p').length;")
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        for path in ["/plain", "/cookie", "/gzip", "/brotli", "/cut"] {
            let computer = try browsingComputer()
            lock.withLock { asked = [] }
            try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)\(path) &\n")
            let window = try waitForWindow("Begun", computer)
            for _ in 0..<40 { try step(computer) }
            XCTAssertEqual(color(window, x: 300, y: 200, computer), [0x20, 0x40, 0x60], "\(path): nothing is shown before all is here")
            XCTAssertEqual(lock.withLock { Set(asked) }, [path, "/a.css", "/b.js"])
            goOn.signal()
            if path == "/cut" {
                for _ in 0..<60 { try step(computer) }
                XCTAssertEqual(color(window, x: 300, y: 200, computer), [0x20, 0x40, 0x60])
            } else { _ = try waitForWindow("All 1two1", computer) }
            computer.discardProcessor()
        }
        XCTAssertEqual(lock.withLock { asked.filter { $0 == "/b.js" }.count }, 1, "it was asked for once more")
    }

    /// A page can be left while it is only half there: by a link in it, back, and by its scripts once it is stopped.
    func testAPageThatIsHalfThereIsLeft() throws {
        let isOver = DispatchSemaphore(value: 0)
        defer { for _ in 0..<8 { isOver.signal() } }
        let server = try WebServer { [self] path, _, send in
            switch path {
            case "/half", "/half?2":
                send(Data("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 90000\r\nConnection: close\r\n\r\n<!doctype html><meta charset=utf-8><title>Half</title><script>document.title = 'Stopped ' + document.links.length;</script><script src=/late.js></script><body style='margin:0;background:#204060'><a href=/next style='display:block;height:200px;background:#ff8000'>x</a><p>".utf8))
                _ = isOver.wait(timeout: .now() + 60)
            case "/late.js": _ = isOver.wait(timeout: .now() + 60)
            default: send(page("<title>Next</title><body style='margin:0;background:#fff'><script>document.title = 'Next ran'</script>"))
            }
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/half &\n")
        let window = try waitForWindow("Half", computer)
        for _ in 0..<40 { try step(computer) }
        XCTAssertEqual(color(window, x: 300, y: 100, computer), [0xFF, 0x80, 0])
        try click((window.x + 300, window.y + 32 + 44 + 100), computer)
        _ = try waitForWindow("Next ran", computer)
        try press(0x2F, command: true, computer)        // back: it comes anew, and is half there again
        _ = try waitForWindow("Half", computer)
        for _ in 0..<40 { try step(computer) }
        try press(0x30, command: true, computer)
        _ = try waitForWindow("Next ran", computer)
        // Stopped, it stays as it is, and what is there of its scripts runs.
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard("http://10.0.51.1:\(server.port)/half?2\n")
        _ = try waitForWindow("Half", computer)
        try press(0x37, command: true, computer)
        _ = try waitForWindow("Stopped 1", computer)
        XCTAssertEqual(color(window, x: 200, y: 100, computer), [0xFF, 0x80, 0])
    }

    /// What was made of large scripts is there at the next visit, and does the same: functions still say their text, errors their
    /// line. A damaged file, or another user's, is not believed, and modules in a circle fail as they did when one is gone.
    func testCompiledScriptsAreKept() throws {
        let much = (0..<200).map { "function part\($0)(a) { return a + \($0); }\n" }.joined()
        var isGone = false, extra = ""
        let lock = NSLock()
        let server = try WebServer { [self] path, _, send in
            let (gone, more) = lock.withLock { (isGone, extra) }
            switch path {
            case "/plain.js": send(page(much + "class Box { #inside = 3; get inside() { return this.#inside; } }\nfunction told(a, b) { /* kept */ return `${a}-${b}`; }\nlet line = 0; try { null.x; } catch (error) { line = error.stack.match(/plain.js:(\\d+)/)[1]; }\nwindow.plain = [told.toString().length, told(1, 2), new Box().inside, line, part199(1), /k(.)pt/.exec(told)[1]\(more)].join(' ');", "text/javascript"))
            case "/main.js": send(page(much + "import { two } from './two.js'; export const one = 'one'; window.main = two();", "text/javascript"))
            case "/two.js": if gone { send(WebServer.head("404 Not Found", "Content-Length: 0")) } else { send(page(much + "import { one } from './main.js'; import { three } from './three.js'; export const two = () => typeof one + three;", "text/javascript")) }
            case "/three.js": send(page(much + "import * as all from './main.js'; export const three = 'three' + typeof all;", "text/javascript"))
            default: send(page("<p id=x>x<script src=plain.js></script><script type=module src=main.js></script><script>onload = () => { document.getElementById('x').textContent = 'GOT ' + window.plain + ' ' + window.main; }</script>"))
            }
        }
        let computer = try browsingComputer(), visit = "webpage -t http://10.0.51.1:\(server.port)/"
        _ = try output(of: "mkdir -p /Home/.desktop", computer)
        func kept() throws -> [String] { try output(of: "cd /Home/.desktop/Shelf; for f in .[0-9a-f]*; do grep X51c $f > /dev/null && echo kept $f; done; cd /", computer).split(separator: "\n").map(String.init).filter { $0.hasPrefix("kept ") } }
        let right = "GOT 54 1-2 3 203 200 e stringthreeobject"
        let first = try outputInTime(of: visit, computer, seconds: 40)
        XCTAssertTrue(first.contains(right), first)
        let files = try kept(), modules = computer.processorKind == .arm64 ? 3 : 0
        XCTAssertEqual(files.count, 1 + modules)
        let second = try outputInTime(of: visit, computer, seconds: 40)
        XCTAssertTrue(second.contains(right), second)
        XCTAssertEqual(try kept(), files)
        // Another script at the same address is another.
        lock.withLock { extra = ", 'other'" }
        XCTAssertTrue(try outputInTime(of: visit, computer, seconds: 40).contains("200 e other stringthreeobject"))
        XCTAssertEqual(try kept().count, files.count + 1)
        // Damaged ones are made anew.
        _ = try output(of: "cd /Home/.desktop/Shelf; for f in .[0-9a-f]*; do grep X51c $f > /dev/null && echo x >> $f; done; cd /", computer)
        XCTAssertTrue(try outputInTime(of: visit, computer, seconds: 40).contains("200 e other stringthreeobject"))
        // One of the modules is gone, while the others that want each other are kept.
        lock.withLock { isGone = true }
        let last = try outputInTime(of: visit, computer, seconds: 40)
        XCTAssertTrue(last.contains("200 e other undefined") && last.contains("two.js' did not come"), last)
    }

    /// What a server allows to be kept is not asked for again; what is old is, but only whether it is another now; the rest always is.
    func testAnswersAreKeptAsLongAsServersAllow() throws {
        var asked: [String] = []
        let lock = NSLock()
        let server = try WebServer(givesHeads: true) { [self] head, _, send in
            let path = String(head.split(separator: " ")[1]), isKnown = head.contains("If-None-Match: \"one\"")
            lock.withLock { asked.append(path + (isKnown ? " again" : "")) }
            func answer(_ status: String, _ lines: String, _ text: String) { send(Data("HTTP/1.1 \(status)\r\nContent-Type: text/plain\r\nContent-Length: \(text.utf8.count)\r\n\(lines)Connection: close\r\n\r\n\(text)".utf8)) }
            switch path {
            case "/kept": answer("200 OK", "Cache-Control: public, max-age=600\r\nX-Own: yes\r\n", "kept")
            case "/checked": if isKnown { answer("304 Not Modified", "ETag: \"one\"\r\n", "") } else { answer("200 OK", "Cache-Control: max-age=0\r\nETag: \"one\"\r\n", "checked") }
            case "/never": answer("200 OK", "Cache-Control: no-store, max-age=600\r\n", "never")
            case "/person": answer("200 OK", "Cache-Control: max-age=600\r\nVary: Cookie\r\n", "person")
            case "/new": answer("200 OK", "Cache-Control: max-age=600\r\n", "new")
            default: send(page("<p id=x>x<script>(async () => { let all = ''; for (const one of ['kept', 'checked', 'never', 'person']) all += await (await fetch(one)).text() + ' '; all += (await fetch('kept')).headers.get('x-own') + ' ' + await (await fetch('new', { cache: 'reload' })).text(); document.getElementById('x').textContent = 'GOT ' + all; })()</script>"))
            }
        }
        let computer = try browsingComputer()
        for _ in 0..<2 {
            let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 40)
            XCTAssertTrue(shown.contains("GOT kept checked never person yes new"), shown)
        }
        let all = lock.withLock { asked }
        XCTAssertEqual(all, ["/", "/kept", "/checked", "/never", "/person", "/new", "/", "/checked again", "/never", "/person", "/new"])
    }

    /// A game's city is larger than an eighth of the volume: all of it is kept, or each start would fetch all of it again.
    func testLargeThingsAreKeptTogether() throws {
        var asked: [String] = []
        let lock = NSLock(), part = Data(count: 14 << 20)
        let server = try WebServer(givesHeads: true) { [self] head, _, send in
            let path = String(head.split(separator: " ")[1])
            lock.withLock { asked.append(path) }
            if path == "/" { send(page("<p id=x>x<script>(async () => { let all = 0; for (const one of ['a', 'b', 'c', 'd']) all += (await (await fetch(one)).arrayBuffer()).byteLength; document.getElementById('x').textContent = 'GOT ' + all; })()</script>")); return }
            send(Data("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nCache-Control: max-age=600\r\nContent-Length: \(part.count)\r\nConnection: close\r\n\r\n".utf8) + part)
        }
        let computer = try browsingComputer()
        for _ in 0..<2 {
            let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 120)
            XCTAssertTrue(shown.contains("GOT \(4 * part.count)"), shown)
        }
        XCTAssertEqual(lock.withLock { asked }, ["/", "/a", "/b", "/c", "/d", "/"])
    }

    /// When there is too much on the shelf the oldest go, and only as many as have to.
    func testTheOldestLeaveAFullShelf() throws {
        let server = try WebServer(givesHeads: true) { [self] head, _, send in
            if head.hasPrefix("GET / ") { send(page("<p id=x>x<script>(async () => { await (await fetch('new')).text(); document.getElementById('x').textContent = 'GOT IT'; })()</script>")); return }
            send(Data("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: max-age=600\r\nContent-Length: 3\r\nConnection: close\r\n\r\nnew".utf8))
        }
        let computer = try browsingComputer(), shelf = "/Home/.desktop/Shelf"
        let filled = try outputInTime(of: "mkdir -p \(shelf); seq 1 150000 > /Home/part; i=100; while [ $i -lt 230 ]; do cp /Home/part \(shelf)/.0000000000000$i; i=$((i+1)); done; sleep 2; touch \(shelf)/.0000000000000229; ls -a \(shelf) | grep -c 0000", computer, seconds: 120)
        XCTAssertTrue(filled.contains("130"), filled)
        XCTAssertTrue(try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", computer, seconds: 60).contains("GOT IT"))
        let left = try output(of: "ls -a \(shelf) | grep 0000000", computer), count = left.components(separatedBy: ".0000000000000").count - 1
        XCTAssertTrue(left.contains(".0000000000000229"), left)
        XCTAssertTrue(count > 60 && count < 129, "\(count) are left")
    }

    /// What is used stays on a full shelf, however long ago it was fetched; what nobody wanted since goes first.
    func testWhatIsUsedStaysOnAFullShelf() throws {
        var asked: [String] = [], later: UInt32 = 0
        let lock = NSLock(), day: UInt32 = 86400
        let server = try WebServer(givesHeads: true) { [self] head, _, send in
            let path = String(head.split(separator: " ")[1])
            lock.withLock { asked.append(path) }
            func load(_ name: String) -> Data { page("<p id=x>x<script>(async () => { document.getElementById('x').textContent = 'GOT ' + await (await fetch('\(name)')).text(); })()</script>") }
            if path == "/" { send(load("game")); return }
            if path == "/other" { send(load("new")); return }
            send(Data("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: max-age=2592000\r\nContent-Length: 4\r\nConnection: close\r\n\r\nthis".utf8))
        }
        let computer = try browsingComputer(), shelf = "/Home/.desktop/Shelf"
        computer.keystone.wallClockSeconds = { Keystone.localSeconds() + later }
        func open(_ path: String) throws { XCTAssertTrue(try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)\(path)", computer, seconds: 60).contains("GOT this")) }
        try open("/")
        later = 2 * day
        let filled = try outputInTime(of: "seq 1 150000 > /Home/part; i=100; while [ $i -lt 230 ]; do cp /Home/part \(shelf)/.0000000000000$i; i=$((i+1)); done; ls -a \(shelf) | grep -c 0000000", computer, seconds: 120)
        XCTAssertTrue(filled.contains("130"), filled)
        later = 4 * day
        try open("/")
        try open("/other")
        let left = try output(of: "ls -a \(shelf) | grep 0000000", computer).components(separatedBy: ".0000000000000").count - 1
        XCTAssertTrue(left > 60 && left < 129, "\(left) are left")
        try open("/")
        XCTAssertEqual(lock.withLock { asked }, ["/", "/game", "/", "/other", "/new", "/"])
    }

    /// What a server packs for the way reaches the page unpacked, now and when it was kept; what is cut off is an error, not half an answer;
    /// and a part of something is asked for as it is.
    func testPackedAnswersAreUnpacked() throws {
        let gzip = try XCTUnwrap(Data(base64Encoded: "H4sIAAAAAAAC/+3JwQmAQAwAwVZSgE2JBgzIeY987F6xDee5O31kbNV3rGOPfmPmNc+MGlG9fAdjjDHGGGOMMcYYY4wxxhhjjDHGGGOMMcYYY4wxxj/jB+N46tdwMAAA"))
        let brotli = try XCTUnwrap(Data(base64Encoded: "4XiDwW+kqv01CFoanWIpS1GEOS1dcMMhm+1FL6AANAA="))
        var heads: [String: String] = [:]
        let lock = NSLock()
        let server = try WebServer(givesHeads: true) { [self] head, _, send in
            let path = String(head.split(separator: " ")[1])
            lock.withLock { heads[path] = head.lowercased() }
            func answer(_ packing: String, _ body: Data) { send(Data("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: max-age=600\r\n\(packing)Content-Length: \(body.count)\r\nConnection: close\r\n\r\n".utf8) + body) }
            switch path {
            case "/gzip": answer("Content-Encoding: gzip\r\n", gzip)
            case "/brotli": answer("Content-Encoding: br\r\n", brotli)
            case "/cutgzip": answer("Content-Encoding: gzip\r\n", gzip.dropLast(9))
            case "/cutbrotli": answer("Content-Encoding: br\r\n", brotli.dropLast(1))
            case "/part": answer("", Data("part".utf8))
            default: send(page("<p id=x>x<script>(async () => { const right = 'the city and the people in it, '.repeat(400); let all = ''; for (const one of ['gzip', 'brotli', 'gzip', 'brotli', 'cutgzip', 'cutbrotli']) { try { all += (await (await fetch(one)).text() === right ? 'right' : 'wrong') + ' '; } catch (error) { all += 'failed '; } } all += await (await fetch('part', { headers: { Range: 'bytes=0-3' } })).text(); document.getElementById('x').textContent = 'GOT ' + all; })()</script>"))
            }
        }
        let shown = try outputInTime(of: "webpage -t http://10.0.51.1:\(server.port)/", try browsingComputer(), seconds: 40)
        XCTAssertTrue(shown.contains("GOT right right right right failed failed part"), shown)
        let all = lock.withLock { heads }
        XCTAssertTrue(all["/gzip"]?.contains("accept-encoding: gzip") == true, all["/gzip"] ?? "")
        XCTAssertTrue(all["/part"]?.contains("accept-encoding: identity") == true, all["/part"] ?? "")
    }

    /// A page is told when a key is let go, not at once: games look at what is held for every picture. And a picture of another site
    /// may be looked at if that says so, which it is asked for with crossorigin.
    func testKeysAreHeldAndPicturesAskForPermission() throws {
        let dot = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC")!
        let other = try WebServer { path, _, send in
            var answer = Data("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: \(dot.count)\r\n\(path == "/open.png" ? "Access-Control-Allow-Origin: *\r\n" : "")Connection: close\r\n\r\n".utf8)
            answer.append(dot)
            send(answer)
        }
        let html = """
            <title>Wait</title><p>x<script>
            const load = (path, asks) => new Promise(yes => { const image = new Image(); if (asks) image.crossOrigin = "anonymous"; image.onload = () => { const pen = document.createElement("canvas").getContext("2d"); pen.drawImage(image, 0, 0); try { yes("" + pen.getImageData(0, 0, 1, 1).data[3]); } catch (problem) { yes(problem.name); } }; image.onerror = () => yes("nothing"); image.src = "http://10.0.51.1:\(other.port)/" + path; });
            const held = new Set(); let most = 0, pictures = 0, repeats = 0;
            addEventListener("keydown", event => { held.add(event.code); if (event.repeat) repeats++; }); addEventListener("keyup", event => { held.delete(event.code); document.title = "Let go of " + event.code + " " + event.key + (pictures > 5 ? " later" : " at once"); });
            const look = () => { if (held.size) { pictures++; most = Math.max(most, held.size); if (pictures === 20) document.title = "Held " + [...held].sort(); } requestAnimationFrame(look); }; look();
            Promise.all([load("open.png", true), load("open.png", false), load("closed.png", true)]).then(all => { document.title = "Pictures " + all.join(" "); });
            </script>
            """
        let server = try WebServer { [self] _, _, send in send(page(html)) }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        _ = try waitForWindow("Pictures 255 SecurityError nothing", computer)
        computer.input.key(usage: 0x52, down: true, modifiers: 0)
        computer.input.key(usage: 0x1D, down: true, modifiers: 0)
        _ = try waitForWindow("Held ArrowUp,KeyZ", computer)
        computer.input.key(usage: 0x52, down: false, modifiers: 0)
        _ = try waitForWindow("Let go of ArrowUp ArrowUp later", computer)
        computer.input.key(usage: 0x1D, down: false, modifiers: 0)
        _ = try waitForWindow("Let go of KeyZ z later", computer)
    }

    func testAPageThatAnswersTheUser() throws {
        var asked: [String] = []
        let lock = NSLock()
        let other = try WebServer(givesHeads: true) { [self] head, _, send in
            lock.withLock { asked.append(head) }
            if head.hasPrefix("OPTIONS /asked") { send(page("", "text/plain", "Access-Control-Allow-Origin: *", "Access-Control-Allow-Methods: PUT", "Access-Control-Allow-Headers: x-mine")) }
            else if head.contains(" /closed") { send(page("secret", "text/plain")) }
            else if head.hasPrefix("OPTIONS") { send(page("", "text/plain")) }
            else { send(page("open", "text/plain", "Access-Control-Allow-Origin: *")) }
        }
        let html = """
            <title>Ready</title><style>body{margin:0}button,input,a{display:block;position:absolute;left:0;width:200px;height:40px}#b{top:0}#i{top:50px;height:30px}#a{top:100px;background:#ddd}#c{top:150px;width:20px;height:20px;margin:0}</style>
            <button id=b>Count</button><input id=i><a id=a href=/elsewhere>on</a><input type=checkbox id=c>
            <script>
            const [b, i, a, c] = ["b", "i", "a", "c"].map(name => document.getElementById(name)), say = text => { document.title = text }; let count = +(localStorage.count ?? 0);
            b.addEventListener("click", event => { localStorage.count = ++count; b.style.background = "rgb(0, 200, 0)"; say("Clicked " + count + " at " + event.offsetX) });
            i.addEventListener("keydown", event => { if (event.key === "x") event.preventDefault() });
            i.addEventListener("input", () => say("Typed " + i.value));
            a.onclick = () => { history.pushState({ at: 1 }, "", "/pushed?1"); say("Pushed " + location.pathname); return false };
            addEventListener("popstate", event => say("Popped " + location.pathname + " " + JSON.stringify(event.state)));
            c.onclick = event => event.preventDefault(); c.onchange = () => say("Changed");
            addEventListener("load", async () => {
                const other = "http://10.0.51.1:\(other.port)", got = [];
                for (const [path, how] of [["/open"], ["/closed"], ["/asked", { method: "PUT", headers: { "X-Mine": "1" } }], ["/refused", { method: "DELETE" }], ["/closed", { mode: "no-cors" }]])
                    try { const answer = await fetch(other + path, how); got.push(answer.type + answer.status + await answer.text()) } catch (problem) { got.push(problem.name) }
                say(got.join(" "));
            });
            </script>
            """
        let server = try WebServer { [self] path, _, send in
            send(page(path == "/" ? html : path == "/busy" ? "<title>Busy</title><p>x<script>setTimeout(() => { for (;;); }, 50)</script>" : "<title>Elsewhere</title>"))
        }
        let computer = try browsingComputer()
        try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
        // Another site's answers are only for a script if that site says so, and what is more than a form could ask is asked about first.
        let window = try waitForWindow("cors200open TypeError cors200open TypeError opaque0", computer), top = window.y + 32 + 44
        XCTAssertEqual(asked.map { $0.components(separatedBy: " HTTP")[0] }, ["GET /open", "GET /closed", "OPTIONS /asked", "PUT /asked", "OPTIONS /refused", "GET /closed"])
        XCTAssertTrue(asked[2].contains("Access-Control-Request-Method: PUT\r\nAccess-Control-Request-Headers: x-mine") && asked[3].contains("\r\nx-mine: 1") && asked[0].contains("Origin: http://10.0.51.1:\(server.port)"), asked.joined(separator: "\n"))

        try click((window.x + 60, top + 20), computer)
        _ = try waitForWindow("Clicked 1 at 60", computer)
        for _ in 0..<30 { try step(computer) }
        XCTAssertEqual(color(window, x: 10, y: 30, computer), [0, 200, 0])
        try click((window.x + 60, top + 65), computer)
        try computer.typeOnKeyboard("axb")
        _ = try waitForWindow("Typed ab", computer)
        try click((window.x + 10, top + 160), computer)     // it takes that back
        try click((window.x + 60, top + 120), computer)
        _ = try waitForWindow("Pushed /pushed", computer)
        try press(0x2F, command: true, computer)
        _ = try waitForWindow("Popped / null", computer)
        try press(0x30, command: true, computer)
        _ = try waitForWindow("Popped /pushed {\"at\":1}", computer)

        // A script that never ends keeps nobody from going elsewhere, and what a site has kept is there the next time.
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard("http://10.0.51.1:\(server.port)/busy\n")
        _ = try waitForWindow("Busy", computer)
        for _ in 0..<60 { try step(computer) }
        try press(0x0F, command: true, computer)
        try computer.typeOnKeyboard("http://10.0.51.1:\(server.port)/\n")
        _ = try waitForWindow("cors200open TypeError cors200open TypeError opaque0", computer)
        try click((window.x + 60, top + 20), computer)
        _ = try waitForWindow("Clicked 2 at 60", computer)

        // Without scripts it is only what it says.
        try click(item(1, of: try menu("StrataSphere", computer)), computer)
        try click(item(7, of: try menu("Page", computer)), computer)
        _ = try waitForWindow("Ready", computer)
    }

    func testTheTextOfAPage() throws {
        let computer = try startedComputer()
        _ = try output(of: "echo '<h1>Title</h1><p>Some <b>words</b><ul><li>one' > /Home/a.html", computer)
        let shown = try output(of: "webpage -t /Home/a.html", computer)
        for text in ["Title\n", "Some words\n"] { XCTAssertTrue(shown.contains(text), shown) }
    }
}
