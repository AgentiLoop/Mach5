import Foundation
import Mach5Core

setvbuf(stdout, nil, _IOLBF, 0)
let arguments = Array(CommandLine.arguments.dropFirst())
do {
    switch arguments.first {
    case "desktop" where arguments.count == 3:
        try DesktopMeasurement(rom: URL(fileURLWithPath: arguments[1]), disk: URL(fileURLWithPath: arguments[2])).measure()
    case "operations":
        try OperationsMeasurement().measure()
    case "process" where arguments.count == 3:
        // What another process, such as the Mach5 in its window, uses of this Mac while nothing is asked of it.
        guard let process = pid_t(arguments[1]), let seconds = Double(arguments[2]), seconds > 0, let before = ProcessUse(of: process) else { throw EmulationError.configuration("there is no such process to look at") }
        let started = ProcessInfo.processInfo.systemUptime
        Thread.sleep(forTimeInterval: seconds)
        guard let after = ProcessUse(of: process) else { throw EmulationError.configuration("the process ended meanwhile") }
        print("Process \(process): " + after.line(since: before, seconds: ProcessInfo.processInfo.systemUptime - started))
    default:
        print("Measure desktop ROM DISK | Measure operations | Measure process NUMBER SECONDS")
    }
} catch {
    print("Measure: \(error)")
    exit(1)
}
