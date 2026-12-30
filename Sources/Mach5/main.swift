import Foundation
import AppKit
import Mach5Core
import Mach5Network
import Mach5Web

/// `Mach5`: makes volumes, and runs the computer with a window or without one.
struct CommandLineOptions {
    private var remaining: [String]
    init(_ arguments: [String]) { remaining = arguments }

    mutating func next() -> String? { remaining.isEmpty ? nil : remaining.removeFirst() }
    mutating func flag(_ name: String) -> Bool {
        guard let index = remaining.firstIndex(of: name) else { return false }
        remaining.remove(at: index)
        return true
    }
    mutating func value(_ name: String) -> String? {
        guard let index = remaining.firstIndex(of: name), index + 1 < remaining.count else { return nil }
        defer { remaining.removeSubrange(index...(index + 1)) }
        return remaining[index + 1]
    }
    func finish() throws { if let extra = remaining.first { throw EmulationError.configuration("Unknown argument \(extra)") } }
}

let usage = """
Mach5 create-volume --from FOLDER --image FILE [--name NAME] [--megabytes N | --fit]
    --fit: only as large as what is in it needs.
Mach5 update-volume --image FILE --system FILE
    Gives a volume the system of another; everything else on it stays.
Mach5 verify-volume --image FILE
Mach5 create-card --boot FOLDER --volume FILE --image FILE [--exact]
    Makes an SD card for a Raspberry Pi: the folder's files for its firmware, and the volume.
    --exact: the image ends with the volume; otherwise its size is a power of two, as QEMU wants.
Mach5 window --rom FILE --disk FILE [--processors N] [--measure N]
    Runs in a window, with this Mac's keyboard and mouse.
    --measure: the window stays behind the others, X51 has 30 seconds to start, and what its page
    then costs this Mac is printed: as it stands, scrolled down and up, and with the pointer
    moving over it, N seconds each. Then the window closes by itself.
Mach5 run --rom FILE --disk FILE [--type TEXT] [--seconds N] [--until TEXT] [--interpret]
          [--keys TEXT] [--drag X,Y,X,Y] [--screenshot FILE] [--hold N] [--processors N]
    Runs without a window; the serial console is this terminal. --type types TEXT at the
    console once it asks for something, --until stops when TEXT has been printed.
    One second in, --keys types TEXT on the keyboard and --drag then drags the pointer;
    An open web page, or a question to the network, slows the machine to the speed of the
    clock on the wall. --real-time always paces guest time against the Mac's monotonic clock,
    including X51's own webpage process; it cannot make a slow guest run faster.
    --screenshot saves what the display shows at the end as a PNG.
    --hold makes X51 wait N seconds before the desktop, as in a window, with what it said while
    it started on the display; Cmd-S or control-S in that time gives a shell alone.
    --processors gives an Arm64 Mach5 that many: 1, 2 or 4. Without it there is one.
"""

/// How many processors were asked for with --processors.
func processorCount(_ options: inout CommandLineOptions) throws -> Int {
    guard let text = options.value("--processors") else { return 1 }
    guard let count = Int(text), Mach5Computer.arm64ProcessorCounts.contains(count) else { throw EmulationError.configuration("--processors takes 1, 2 or 4") }
    return count
}

func createVolume(_ options: inout CommandLineOptions) throws {
    guard let folder = options.value("--from"), let image = options.value("--image") else { throw EmulationError.configuration(usage) }
    let name = options.value("--name") ?? "Mach5", megabytes = options.flag("--fit") ? nil : options.value("--megabytes").flatMap(Int.init) ?? 256
    try options.finish()
    try SystemVolume.create(at: URL(fileURLWithPath: image), from: URL(fileURLWithPath: folder), name: name, megabytes: megabytes)
}

func updateVolume(_ options: inout CommandLineOptions) throws {
    guard let image = options.value("--image"), let system = options.value("--system") else { throw EmulationError.configuration(usage) }
    try options.finish()
    let changed = try SystemVolume.update(URL(fileURLWithPath: image), from: URL(fileURLWithPath: system))
    print(changed ? "Updated" : "Already up to date")
}

func verifyVolume(_ options: inout CommandLineOptions) throws -> Bool {
    guard let image = options.value("--image") else { throw EmulationError.configuration(usage) }
    try options.finish()
    let volume = try VolumeImage(mounting: FileVolumeMedium(url: URL(fileURLWithPath: image)))
    let result = try volume.verify()
    print("\(result.nodesChecked) nodes, \(result.blocksChecked) blocks checked: \(result.damagedBlocks) damaged blocks, \(result.wrongLinkCounts) wrong link counts, \(result.badDirectoryEntries) bad directory entries")
    return result.damagedBlocks + result.wrongLinkCounts + result.badDirectoryEntries == 0
}

func createCard(_ options: inout CommandLineOptions) throws {
    guard let folder = options.value("--boot"), let volume = options.value("--volume"), let image = options.value("--image") else { throw EmulationError.configuration(usage) }
    let exact = options.flag("--exact")
    try options.finish()
    let files = try FileManager.default.contentsOfDirectory(at: URL(fileURLWithPath: folder), includingPropertiesForKeys: nil, options: .skipsHiddenFiles).sorted { $0.path < $1.path }
    try CardImage.create(at: URL(fileURLWithPath: image), files: files.map { ($0.lastPathComponent, try Data(contentsOf: $0)) }, volume: URL(fileURLWithPath: volume), exact: exact)
}

func runComputer(_ options: inout CommandLineOptions) throws {
    guard let rom = options.value("--rom"), let disk = options.value("--disk") else { throw EmulationError.configuration(usage) }
    let typed = options.value("--type"), seconds = options.value("--seconds").flatMap(Double.init) ?? .infinity
    let keys = options.value("--keys")?.replacingOccurrences(of: "\\n", with: "\n"), screenshot = options.value("--screenshot")
    let drag = options.value("--drag").map { $0.split(separator: ",").compactMap { Int($0) } }
    if let drag, drag.count != 4 { throw EmulationError.configuration("--drag takes four numbers: from x,y to x,y") }
    let stopText = options.value("--until"), interprets = options.flag("--interpret"), realTime = options.flag("--real-time")
    let hold = options.value("--hold").flatMap(Double.init) ?? 0
    let processorCount = try processorCount(&options)
    try options.finish()
    let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: URL(fileURLWithPath: rom))), processorCount: processorCount)
    try computer.storage.attach(image: URL(fileURLWithPath: disk))
    computer.compilesBlocks = !interprets
    computer.startHoldMilliseconds = UInt32(max(0, min(hold, 3600)) * 1000)
    computer.console.onTransmit = { byte in FileHandle.standardOutput.write(Data([byte])) }
    NSApplication.shared.setActivationPolicy(.accessory)       // no window, so no icon that bounces in the Dock
    WebPages.attach(to: computer.porthole, remembersVisits: false)
    let gateway = Gateway()
    computer.causeway.cable = gateway
    if let typed { computer.console.type(typed.replacingOccurrences(of: "\\n", with: "\n")) }
    let started = ProcessInfo.processInfo.systemUptime
    let slice = Mach5Computer.coreFrequency / 100
    var guestSeconds = 0.0
    func pace() {
        let deadline = started + guestSeconds
        repeat {
            let remaining = max(0, deadline - ProcessInfo.processInfo.systemUptime)
            let end = Date(timeIntervalSinceNow: remaining)
            if !RunLoop.main.run(mode: .default, before: end) && remaining > 0 {
                Thread.sleep(forTimeInterval: max(0, deadline - ProcessInfo.processInfo.systemUptime))
            }
        } while ProcessInfo.processInfo.systemUptime < deadline
    }
    if keys != nil || drag != nil {
        if realTime {
            for _ in 0..<100 {
                try computer.run(slice)
                guestSeconds += 0.01
                pace()
            }
        } else {
            try computer.run(Mach5Computer.coreFrequency)
            guestSeconds = 1
        }
        if let keys { try computer.typeOnKeyboard(keys) }
        if let drag { try computer.dragPointer(from: (drag[0], drag[1]), to: (drag[2], drag[3])) }
    }
    while !computer.isPoweredOff && guestSeconds < seconds {
        try computer.run(slice)
        guestSeconds += 0.01
        if realTime { pace() }
        else {
            // Pages live on this Mac's time, and on this thread; so does the network.
            let end = Date(timeIntervalSinceNow: MainActor.assumeIsolated { WebPages.openCount } > 0 || gateway.awaitsAnswer ? 0.01 : 0)
            repeat { _ = RunLoop.main.run(mode: .default, before: end) } while Date() < end
        }
        if let stopText, computer.console.transcriptText.contains(stopText) { break }
    }
    if let screenshot { try savePicture(computer.display, to: URL(fileURLWithPath: screenshot)) }
    let elapsed = ProcessInfo.processInfo.systemUptime - started
    let instructions = computer.powerPC.map { String(format: ", %.0f million instructions a second", Double($0.retired) / elapsed / 1e6) } ?? ""
    FileHandle.standardError.write(Data("\n\(computer.processorSummary)\n\(String(format: "%.2f guest seconds in %.2f", guestSeconds, elapsed))\(instructions)\n".utf8))
    if computer.facet.drawCount + computer.facet.failureCount > 0 { print("\(computer.facet.drawCount) draws in space, \(computer.facet.failureCount) commands not done, \(String(format: "%.2f s in %d runs", computer.facet.secondsWaited, computer.facet.runCount))") }
}

func runInWindow(_ options: inout CommandLineOptions) throws {
    guard let rom = options.value("--rom"), let disk = options.value("--disk") else { throw EmulationError.configuration(usage) }
    let measuredSeconds = options.value("--measure").flatMap(Double.init)
    let processorCount = try processorCount(&options)
    try options.finish()
    try showComputer(rom: URL(fileURLWithPath: rom), disk: URL(fileURLWithPath: disk), processorCount: processorCount, measuredSeconds: measuredSeconds)
}

var options = CommandLineOptions(Array(CommandLine.arguments.dropFirst()))
do {
    switch options.next() {
    case "create-volume": try createVolume(&options)
    case "update-volume": try updateVolume(&options)
    case "verify-volume": if !(try verifyVolume(&options)) { exit(1) }
    case "create-card": try createCard(&options)
    case "run": try runComputer(&options)
    case "window": try runInWindow(&options)
    case nil:
        // Opened as an application.
        let choice = ProcessorChoice.chosen
        guard let parts = choice.parts ?? ProcessorChoice.powerPC.parts else { print(usage); break }
        do { try showComputer(rom: parts.rom, disk: parts.disk, system: parts.system, processorCount: ProcessorChoice.chosenCount) } catch {
            if choice != .powerPC { ProcessorChoice.chosen = .powerPC }     // or the app could not be opened any more
            throw error
        }
    default: print(usage)
    }
} catch {
    FileHandle.standardError.write(Data("Mach5: \(error)\n".utf8))
    exit(1)
}
