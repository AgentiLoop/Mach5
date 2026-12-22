import Foundation
import Mach5Core

/// `Mach5` from a terminal: makes volumes and runs the computer without a window.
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
Mach5 create-volume --from FOLDER --image FILE [--name NAME] [--megabytes N]
Mach5 verify-volume --image FILE
Mach5 run --rom FILE --disk FILE [--type TEXT] [--seconds N] [--until TEXT] [--interpret]
    Runs without a window; the serial console is this terminal. --type types TEXT at the
    console once it asks for something, --until stops when TEXT has been printed.
"""

func createVolume(_ options: inout CommandLineOptions) throws {
    guard let folder = options.value("--from"), let image = options.value("--image") else { throw EmulationError.configuration(usage) }
    let name = options.value("--name") ?? "Mach5", megabytes = options.value("--megabytes").flatMap(Int.init) ?? 256
    try options.finish()
    try SystemVolume.create(at: URL(fileURLWithPath: image), from: URL(fileURLWithPath: folder), name: name, megabytes: megabytes)
}

func verifyVolume(_ options: inout CommandLineOptions) throws -> Bool {
    guard let image = options.value("--image") else { throw EmulationError.configuration(usage) }
    try options.finish()
    let volume = try VolumeImage(mounting: FileVolumeMedium(url: URL(fileURLWithPath: image)))
    let result = try volume.verify()
    print("\(result.nodesChecked) nodes, \(result.blocksChecked) blocks checked: \(result.damagedBlocks) damaged blocks, \(result.wrongLinkCounts) wrong link counts, \(result.badDirectoryEntries) bad directory entries")
    return result.damagedBlocks + result.wrongLinkCounts + result.badDirectoryEntries == 0
}

func runComputer(_ options: inout CommandLineOptions) throws {
    guard let rom = options.value("--rom"), let disk = options.value("--disk") else { throw EmulationError.configuration(usage) }
    let typed = options.value("--type"), seconds = options.value("--seconds").flatMap(Double.init) ?? .infinity
    let stopText = options.value("--until"), interprets = options.flag("--interpret")
    try options.finish()
    let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: URL(fileURLWithPath: rom))))
    try computer.storage.attach(image: URL(fileURLWithPath: disk))
    computer.compilesBlocks = !interprets
    computer.console.onTransmit = { byte in FileHandle.standardOutput.write(Data([byte])) }
    if let typed { computer.console.type(typed.replacingOccurrences(of: "\\n", with: "\n")) }
    let started = ProcessInfo.processInfo.systemUptime
    let slice = Mach5Computer.coreFrequency / 100
    var guestSeconds = 0.0
    while !computer.isPoweredOff && guestSeconds < seconds {
        try computer.run(slice)
        guestSeconds += 0.01
        if let stopText, computer.console.transcriptText.contains(stopText) { break }
    }
    let elapsed = ProcessInfo.processInfo.systemUptime - started
    FileHandle.standardError.write(Data("\n\(computer.processorSummary)\n\(String(format: "%.2f guest seconds in %.2f, %.0f million instructions a second", guestSeconds, elapsed, Double(computer.cpu.retired) / elapsed / 1e6))\n".utf8))
}

var options = CommandLineOptions(Array(CommandLine.arguments.dropFirst()))
do {
    switch options.next() {
    case "create-volume": try createVolume(&options)
    case "verify-volume": if !(try verifyVolume(&options)) { exit(1) }
    case "run": try runComputer(&options)
    default: print(usage)
    }
} catch {
    FileHandle.standardError.write(Data("Mach5: \(error)\n".utf8))
    exit(1)
}
