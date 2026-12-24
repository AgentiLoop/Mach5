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
    default:
        print("Measure desktop ROM DISK | Measure operations")
    }
} catch {
    print("Measure: \(error)")
    exit(1)
}
