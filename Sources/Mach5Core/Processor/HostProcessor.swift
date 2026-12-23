import Foundation
import IOKit

/// What the Mac says about its own processor.
enum HostProcessor {
    /// The highest speed of the performance cores; 0 if the Mac does not say. There is no sysctl
    /// for it on Apple silicon, but the power manager lists the speeds: pairs of 32-bit words,
    /// speed and voltage. Up to the M3 the speeds are in hertz, from the M4 on in kilohertz.
    static let topMegahertz: Int = {
        var iterator: io_iterator_t = 0
        guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceNameMatching("pmgr"), &iterator) == KERN_SUCCESS else { return 0 }
        defer { IOObjectRelease(iterator) }
        var top = 0
        while case let service = IOIteratorNext(iterator), service != 0 {
            defer { IOObjectRelease(service) }
            guard let states = IORegistryEntryCreateCFProperty(service, "voltage-states5-sram" as CFString, nil, 0)?.takeRetainedValue() as? Data else { continue }
            let bytes = [UInt8](states)
            for start in stride(from: 0, to: bytes.count - 7, by: 8) {
                top = max(top, (0..<4).reduce(0) { $0 | Int(bytes[start + $1]) << (8 * $1) })
            }
        }
        let megahertz = top >= 100_000_000 ? top / 1_000_000 : top / 1000
        return (500...10_000).contains(megahertz) ? megahertz : 0
    }()
}
