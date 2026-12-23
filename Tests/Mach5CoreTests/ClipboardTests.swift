import AppKit
import XCTest
@testable import Mach5Core
@testable import Mach5Web

/// One clipboard for X51 and the Mac. The Mac's is a pasteboard of the test's own.
final class ClipboardTests: DesktopTestCase {
    private let pasteboard = NSPasteboard.withUniqueName()
    override func tearDown() { pasteboard.releaseGlobally(); super.tearDown() }

    private func put(_ text: String) { pasteboard.clearContents(); pasteboard.setString(text, forType: .string) }
    private var text: String? { pasteboard.string(forType: .string) }

    func testTheEditorCopiesToTheMacAndPastesFromIt() throws {
        let computer = try startedComputer { MacClipboard.attach(to: $0.satchel, self.pasteboard) }
        try computer.typeOnKeyboard("/Apps/Editor &\n")
        try computer.run(Mach5Computer.coreFrequency)
        // From the Mac, with its several ends of lines, and longer than a block.
        let lines = (0..<9000).map { "line \($0) {}" }.joined(separator: "\n")
        put("let a = 1;\r\nlet b = \"\u{E9}\";\r" + lines)
        try press(0x19, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        // Back again, as X51 has it.
        put("something else")
        try press(0x04, command: true, computer)
        try press(0x06, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        let wanted = "let a = 1;\nlet b = \"\u{E9}\";\n" + lines
        XCTAssertTrue(text == wanted, "\(text?.count ?? 0) letters, not \(wanted.count): \(text?.prefix(60) ?? "")")
    }

    func testTheTerminalPastesFromTheMac() throws {
        let computer = try startedComputer { MacClipboard.attach(to: $0.satchel, self.pasteboard) }
        put("echo pasted > /Temporary/pasted\n")
        try press(0x19, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try output(of: "cat /Temporary/pasted", computer).contains("\npasted\n"))
    }

    func testTheDevice() throws {
        let computer = try startedComputer { MacClipboard.attach(to: $0.satchel, self.pasteboard) }
        _ = try output(of: "(echo one; echo two) > /dev/clipboard", computer)
        XCTAssertEqual(text, "one\ntwo\n")
        put("from the Mac")
        XCTAssertTrue(try output(of: "cat /dev/clipboard; echo", computer).contains("\nfrom the Mac\n"))
        // A picture is no text.
        pasteboard.clearContents()
        pasteboard.setData(Data([1, 2, 3]), forType: .png)
        XCTAssertTrue(try output(of: "cat /dev/clipboard | wc -c", computer).split(separator: "\n").last?.contains("0") == true)
        // Text that is too long leaves what there is.
        put("still here")
        XCTAssertTrue(try output(of: "cat /dev/zero > /dev/clipboard", computer).contains("space"))
        XCTAssertEqual(text, "still here")
    }

    /// Without a clipboard underneath X51 has its own.
    func testABoardWithoutASatchel() throws {
        let computer = try startedComputer()
        XCTAssertTrue(try output(of: "cat /dev/clipboard", computer).contains("Device error"))
        _ = try output(of: "mkdir -p /Home/.desktop; echo 'echo own > /Temporary/own' > /Home/.desktop/Clipboard; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/Clipboard", computer)
        try press(0x19, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertTrue(try output(of: "cat /Temporary/own", computer).contains("\nown\n"))
    }
}
