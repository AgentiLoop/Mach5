import Foundation
import Mach5Core

setvbuf(stdout, nil, _IOLBF, 0)
let arguments = Array(CommandLine.arguments.dropFirst())
do {
    switch arguments.first {
    case "page" where (3...5).contains(arguments.count):
        let address = arguments.count > 3 ? arguments[3] : PageMeasurement.usualAddress
        try PageMeasurement(rom: URL(fileURLWithPath: arguments[1]), disk: URL(fileURLWithPath: arguments[2]), address: address).measure(pictureFile: arguments.count > 4 ? URL(fileURLWithPath: arguments[4]) : nil)
    case "operations":
        try OperationsMeasurement().measure()
    default:
        print("""
        Measure page ROM DISK [ADDRESS [PICTURE.png]]
            StrataSphere fills a display of 5120 x 2880 with the page at ADDRESS (\(PageMeasurement.usualAddress) if none is given):
            what that costs this Mac. The volume is left with that desktop; the picture is what the display showed at the end.
        Measure operations
            Each of Prism's operations over the same display, by this Mac's processors and by its GPU.
        """)
    }
} catch {
    print("Measure: \(error)")
    exit(1)
}
