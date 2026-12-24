import Foundation
import Mach5Core

/// X51's desktop at 5120 x 2880, used as a person would, and what its draw lists cost this Mac meanwhile.
final class DesktopMeasurement {
    struct ListedWindow {
        var x: Int, y: Int, width: Int, height: Int, title: String
        var handle: (x: Int, y: Int) { (x + width / 2, y + 16) }
    }

    let computer: Mach5Computer
    private let second = Mach5Computer.coreFrequency
    private let copiedByTheGlass = PrismDisplay.CopiedPicture()

    init(rom: URL, disk: URL) throws {
        computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)))
        try computer.storage.attach(image: disk)
        computer.compilesBlocks = true
        computer.display.pointerIsSeparate = true       // as in the window
    }

    /// Frame by frame; after each, what the glass would have to copy of the picture.
    func run(seconds: Double) throws {
        for _ in 0..<Int((seconds * 60).rounded()) {
            try computer.run(second / 60)
            _ = computer.display.changedPart(since: copiedByTheGlass)
        }
    }

    func output(of command: String) throws -> String {
        let start = computer.console.transcriptText.utf8.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<800 {
            try computer.run(second / 100)
            let text = String(decoding: Array(computer.console.transcriptText.utf8.dropFirst(start)), as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
        }
        throw EmulationError.configuration("\(command) did not finish:\n\(computer.console.transcriptText.suffix(1500))")
    }

    func windows() throws -> [ListedWindow] {
        try output(of: "windows").split(separator: "\n").compactMap { line in
            let fields = line.dropFirst().split(separator: " ", maxSplits: 4).map(String.init)
            let numbers = fields.prefix(4).flatMap { $0.split(whereSeparator: { ",x".contains($0) }) }.compactMap { Int($0) }
            guard numbers.count == 6, fields.count == 5 else { return nil }
            return ListedWindow(x: numbers[2], y: numbers[3], width: numbers[4], height: numbers[5], title: fields[4].trimmingCharacters(in: .whitespaces))
        }
    }

    func window(_ title: String) throws -> ListedWindow {
        guard let found = try windows().first(where: { $0.title == title }) else { throw EmulationError.configuration("there is no window \(title)") }
        return found
    }

    func listWindows() throws { print(try windows().map { "    \($0.title): \($0.width) x \($0.height) at \($0.x), \($0.y)" }.joined(separator: "\n")) }

    /// With the button down from one place to another, in points, a step every frame; and back if wanted.
    func drag(from start: (x: Int, y: Int), to end: (x: Int, y: Int), steps: Int, andBack: Bool = false) throws {
        let scale = computer.display.scale
        func place(_ step: Int) -> (x: Int, y: Int) { ((start.x + (end.x - start.x) * step / steps) * scale, (start.y + (end.y - start.y) * step / steps) * scale) }
        computer.input.movePointer(x: place(0).x, y: place(0).y)
        try run(seconds: 0.05)
        computer.input.button(0, down: true)
        try run(seconds: 0.05)
        for step in 1...steps { computer.input.movePointer(x: place(step).x, y: place(step).y); try run(seconds: 1.0 / 60) }
        if andBack { for step in (0..<steps).reversed() { computer.input.movePointer(x: place(step).x, y: place(step).y); try run(seconds: 1.0 / 60) } }
        computer.input.button(0, down: false)
        try run(seconds: 0.3)
    }

    func phase(_ name: String, _ work: () throws -> Void) rethrows {
        computer.display.measure.largestGlassPixels = 0
        let before = computer.display.measure
        let wallStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), processorStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)
        try work()
        let wall = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wallStart) / 1e9, processor = Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processorStart) / 1e9
        let after = computer.display.measure, frames = after.frames - before.frames
        print("\n== \(name)")
        print(String(format: "   %d guest frames (%.2f s of the guest) in %.2f s of this Mac; the whole process used %.2f s of its processors", frames, Double(frames) / 60, wall, processor))
        for line in after.lines(since: before, picturePixels: computer.display.width * computer.display.height) { print("   " + line) }
    }

    func measure() throws {
        try computer.run(second * 3 / 2)
        _ = try output(of: "mkdir -p /Home/.desktop; touch /Home/.desktop/System; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/System; attr /Home/.desktop/System displaySize '5120 2880'; sync")
        computer.console.type("shutdown -r\n")
        for _ in 0..<300 where computer.restartCount == 0 { try computer.run(second / 100) }
        try computer.run(second * 3)
        print("The display: \(computer.display.width) x \(computer.display.height), \(computer.display.scale) pixels to a point; processor \(computer.processorKind)")
        try listWindows()

        try phase("Nothing happens for 5 seconds (Clock, Monitor and Terminal are open)") { try run(seconds: 5) }
        try phase("The pointer alone moves across the screen for 2 seconds") {
            for step in 0..<120 { computer.input.movePointer(x: 200 + step * 40, y: 300 + step * 18); try run(seconds: 1.0 / 60) }
        }
        var terminal = try window("Terminal")
        try phase("The Terminal at its first size (\(terminal.width) x \(terminal.height) points) is dragged 900 points and back, 2 seconds") {
            try drag(from: terminal.handle, to: (terminal.handle.x + 900, terminal.handle.y + 500), steps: 60, andBack: true)
        }
        terminal = try window("Terminal")
        try drag(from: terminal.handle, to: (terminal.handle.x - terminal.x, terminal.handle.y - terminal.y), steps: 20)
        terminal = try window("Terminal")
        try phase("The Terminal is made as large as the screen by its corner, 1 second") {
            try drag(from: (terminal.x + terminal.width - 6, terminal.y + terminal.height - 6), to: (2555, 1350), steps: 60)
        }
        terminal = try window("Terminal")
        try phase("The Terminal, now \(terminal.width) x \(terminal.height) points, is dragged 300 points and back, 2 seconds") {
            try drag(from: terminal.handle, to: (terminal.handle.x + 300, terminal.handle.y + 200), steps: 60, andBack: true)
        }
        try phase("Text runs through the large Terminal for 4 seconds (find /System)") {
            try computer.typeOnKeyboard("find /System\n")
            try run(seconds: 4)
        }
        try listWindows()
        let total = computer.display.measure
        print(String(format: "\nAll together: %d lists, %.1f ms in them, %.1f ms of processor time; %d commands made no sense", total.lists, total.seconds * 1000, total.processorSeconds * 1000, total.commands[0]))
    }
}
