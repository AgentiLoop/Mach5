import XCTest
@testable import Mach5Core

/// The console on the display: what X51 says while it starts, for somebody who looks at the computer, and the
/// single-user mode for whoever presses Cmd-S then.
final class ConsoleOnGlassTests: DesktopTestCase {
    private static let waiting = "Starting the desktop. Hold Cmd-S for single-user mode "

    /// A computer that somebody looks at, a second after it was switched on.
    private func watchedComputer(_ changeVolume: ((VolumeImage) throws -> Void)? = nil, seconds: Int = 1, using use: ((Mach5Computer) throws -> Void)? = nil) throws -> Mach5Computer {
        let copy = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString).img")
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("X51.img"), to: copy)
        disk = copy
        if let changeVolume {
            let volume = try VolumeImage(mounting: FileVolumeMedium(url: copy))
            try changeVolume(volume)
            try volume.commit()
        }
        let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: Self.buildFolder.appendingPathComponent("BootROM.bin"))), processorCount: Self.processorCount)
        try computer.storage.attach(image: copy)
        computer.compilesBlocks = true
        computer.startHoldMilliseconds = 3000
        try use?(computer)
        if seconds > 0 { try computer.run(Mach5Computer.coreFrequency * seconds) }
        return computer
    }

    /// The lines of text on the display, read letter by letter against the font they are drawn in, with "█" for
    /// the cursor. Nil if anything is there that is no letter: then it is not the console.
    private func linesOnGlass(_ computer: Mach5Computer) throws -> [String]? {
        let font = [UInt8](try Data(contentsOf: Self.buildFolder.appendingPathComponent("Fonts/Meridian")))
        func word(_ index: Int) -> Int { font[index * 4..<index * 4 + 4].reduce(0) { $0 << 8 | Int($1) } }
        let letterWidth = word(1), letterHeight = word(2), letterBytes = letterWidth * letterHeight, margin = 16
        var letters: [[UInt8]: Character] = [:]
        for code in 33..<127 { letters[Array(font[20 + (code - 32) * letterBytes..<20 + (code - 31) * letterBytes])] = Character(UnicodeScalar(UInt8(code))) }
        let shown = picture(computer), width = computer.display.width, height = computer.display.height
        var lines: [String] = []
        for row in 0..<(height - 2 * margin) / letterHeight {
            var line = ""
            for column in 0..<(width - 2 * margin) / letterWidth {
                var ink: [UInt8] = []
                for y in 0..<letterHeight {
                    let start = ((margin + row * letterHeight + y) * width + margin + column * letterWidth) * 4
                    for x in 0..<letterWidth { ink.append(shown[start + x * 4 + 1]) }
                }
                if ink.allSatisfy({ $0 == 0 }) { line.append(" ") }
                else if let letter = letters[ink] { line.append(letter) }
                else if ink.allSatisfy({ $0 == 255 }) || letters[ink.map { 255 - $0 }] != nil { line.append("█") }
                else { return nil }
            }
            while line.hasSuffix(" ") { line.removeLast() }
            lines.append(line)
        }
        while lines.last == "" { lines.removeLast() }
        return lines
    }

    func testWhatX51SaysWhileItStartsStaysToBeRead() throws {
        let computer = try watchedComputer()
        XCTAssertEqual(computer.display.width, 1280)
        // All that the serial console got, with the boot ROM's line: X51 says that one again.
        let said = computer.console.transcriptText.split(separator: "\n").map(String.init)
        let lines = try XCTUnwrap(linesOnGlass(computer))
        XCTAssertEqual(lines.map { $0.replacingOccurrences(of: "█", with: "") }, said)
        XCTAssertEqual(lines.count, 4, "\(lines)")
        XCTAssertTrue(lines[0].hasPrefix("Mach5 ") && lines[0].hasSuffix(", \((Mach5Computer.defaultMemorySize(computer.processorKind) + (computer.processorKind == .arm64 ? Mach5Computer.defaultVideoMemorySize(.arm64) : 0)) >> 20) MB"), lines[0])
        XCTAssertEqual(lines[1], "X51 1.0")
        XCTAssertTrue(lines[2].hasPrefix("Volume \"Mach5\", generation "), lines[2])
        XCTAssertTrue(lines[3].hasPrefix(Self.waiting) && lines[3].hasSuffix(".█"), lines[3])

        // A dot for every quarter of a second, and after three seconds the desktop.
        try computer.run(Mach5Computer.coreFrequency)
        let later = try XCTUnwrap(linesOnGlass(computer))
        XCTAssertTrue((3...5).contains(later[3].count - lines[3].count), "\(later)")
        XCTAssertEqual(later[3].dropFirst(Self.waiting.count).filter { $0 != "." }, "█")
        try computer.run(Mach5Computer.coreFrequency * 5 / 2)
        XCTAssertNil(try linesOnGlass(computer))
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor", "Terminal"])
        XCTAssertTrue(computer.console.transcriptText.contains(Self.waiting + "............\n"), computer.console.transcriptText)
    }

    /// Neither letters nor other keys with Cmd, and all of them are gone by the time the shell reads.
    func testOtherKeysDoNotHoldUpTheDesktop() throws {
        let computer = try watchedComputer()
        try computer.typeOnKeyboard("s x\n")
        try press(0x04, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency * 4)
        XCTAssertNil(try linesOnGlass(computer))
        XCTAssertTrue(try output(of: "ps", computer).contains("windowserver"))
        XCTAssertTrue(computer.console.transcriptText.contains(Self.waiting + "............\n"), computer.console.transcriptText)
        XCTAssertFalse(computer.console.transcriptText.contains("s x"), computer.console.transcriptText)
    }

    /// A serial console has no Cmd.
    func testControlSIsAsGood() throws {
        let computer = try watchedComputer()
        computer.console.type("\u{13}")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try XCTUnwrap(linesOnGlass(computer)).suffix(2), ["Single-user mode. Type exit to start the desktop.", "~ # █"])
    }

    /// Held down from the start, as a keyboard repeats it, and still when the shell is there.
    func testCommandSGivesAShellAloneUntilItEnds() throws {
        let computer = try watchedComputer(seconds: 0, using: { computer in
            for _ in 0..<60 { computer.input.key(usage: 0x16, down: true, modifiers: 8); try computer.run(Mach5Computer.coreFrequency / 30) }
            computer.input.key(usage: 0x16, down: false, modifiers: 8)
        })
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try XCTUnwrap(linesOnGlass(computer)).suffix(2), ["Single-user mode. Type exit to start the desktop.", "~ # █"])

        // The keyboard types at the console, and what the shell answers is on the display.
        try computer.typeOnKeyboard("echo $((6 * 7)) and 'So On'\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try XCTUnwrap(linesOnGlass(computer)).suffix(4), ["~ # echo $((6 * 7)) and 'So On'", "42 and So On", "", "~ # █"])
        XCTAssertTrue(computer.console.transcriptText.contains("42 and So On\n"))

        // The shell's line can be changed: back by two with the arrow, a letter put in, one erased.
        try computer.typeOnKeyboard("echo abdxe")
        try press(0x50, computer)
        try press(0x50, computer)
        try press(0x2A, computer)
        try computer.typeOnKeyboard("c")
        try computer.run(Mach5Computer.coreFrequency / 10)
        XCTAssertEqual(try XCTUnwrap(linesOnGlass(computer)).last, "~ # echo abc█e")
        try computer.typeOnKeyboard("\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try XCTUnwrap(linesOnGlass(computer)).suffix(4), ["~ # echo abcxe", "abcxe", "", "~ # █"])

        // More lines than there is room for move up, and a cleared screen is empty.
        try computer.typeOnKeyboard("seq 1 50\n")
        try computer.run(Mach5Computer.coreFrequency)
        let full = try XCTUnwrap(linesOnGlass(computer))
        XCTAssertEqual(full.count, 33)
        XCTAssertEqual(full, (20...50).map(String.init) + ["", "~ # █"])
        try computer.typeOnKeyboard("clear\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertEqual(try linesOnGlass(computer), ["~ # █"])

        // No desktop comes by itself; when the shell ends, it does, and the keyboard is its own again.
        try computer.run(Mach5Computer.coreFrequency * 5)
        XCTAssertFalse(try output(of: "ps", computer).contains("windowserver"))
        try computer.typeOnKeyboard("exit\n")
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertNil(try linesOnGlass(computer))
        XCTAssertEqual(Set(try windows(computer).map(\.title)), ["Clock", "Monitor", "Terminal"])
        try computer.typeOnKeyboard("echo for the window\n")
        try computer.run(Mach5Computer.coreFrequency / 2)
        XCTAssertFalse(computer.console.transcriptText.contains("for the window"))
        XCTAssertEqual(try computer.bus.read(BoardAddress.prism + 0x48), 0, "Prism could not draw something")
    }

    /// The kernel cannot go on without its first program: the display tells why it stopped, as the serial console does.
    func testWhyTheKernelStoppedIsOnTheGlass() throws {
        let computer = try watchedComputer { volume in try volume.remove("init", from: volume.node(at: "System/Programs")) }
        let lines = try XCTUnwrap(linesOnGlass(computer)).map { $0.replacingOccurrences(of: "█", with: "") }.filter { !$0.isEmpty }
        XCTAssertEqual(lines, computer.console.transcriptText.split(separator: "\n").map(String.init))
        XCTAssertEqual(lines.filter { $0.hasPrefix("X51 kernel panic: ") }.count, 1, "\(lines)")
        XCTAssertTrue(lines.contains { $0.hasPrefix("X51 kernel panic: cannot run /System/Programs/init: error ") }, "\(lines)")
        XCTAssertTrue(lines.contains("while running starting (1)"), "\(lines)")
    }
}
