import Foundation
import Mach5Raster

/// Facet: draws in space for the guest with this Mac's GPU. The guest leaves a block of commands
/// in memory (X51/Shared/Facet.h) and names a context, which has textures, buffers and programs
/// of its own. FacetContext does them; here are only the registers.
public final class Facet: RegisterDevice {
    static let contextCount = 32

    /// Without it the board has no Facet, and X51 draws in space by itself.
    public var isEnabled = true
    /// For reports: draws done so far, and commands that made no sense or could not be done.
    public private(set) var drawCount = 0, failureCount = 0
    /// How often the guest had it do something, and the seconds of this Mac it waited for that.
    public private(set) var runCount = 0, secondsWaited = 0.0

    private let bus: MemoryBus
    private static let sharedRenderer = FacetRenderer()
    private var renderer: FacetRenderer? { Self.sharedRenderer }
    private var contexts: [UInt32: FacetContext] = [:]
    private var address = 0, byteCount = 0, commandBytes = 0, failed: UInt32 = 0

    init(bus: MemoryBus) { self.bus = bus }

    /// The GPU's programs may have to be compiled, which takes half a second; so that nobody waits for it later.
    public static func prepare() { DispatchQueue.global(qos: .utility).async { _ = sharedRenderer?.kernel("showLayers") } }

    func reset() { contexts = [:]; address = 0; byteCount = 0; commandBytes = 0; failed = 0 }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return isEnabled && bus.isLittleEndian && renderer != nil ? 1 : 0
        case 0x14: return failed
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x04: address = Int(value)
        case 0x08: byteCount = Int(value)
        case 0x0C: commandBytes = Int(value)
        case 0x10: run(value)
        case 0x18: contexts[value] = nil
        default: break
        }
    }

    private func run(_ number: UInt32) {
        failed = 1
        let started = ProcessInfo.processInfo.systemUptime
        defer { runCount += 1; secondsWaited += ProcessInfo.processInfo.systemUptime - started }
        guard number < Self.contextCount, isEnabled, bus.isLittleEndian, let renderer, address & 4095 == 0, byteCount > 0, byteCount <= Int(FACET_LONGEST_WORK),
              commandBytes <= byteCount, address + byteCount <= bus.ramSize else { failureCount += 1; return }
        let context = contexts[number] ?? FacetContext(renderer)
        contexts[number] = context
        let result = autoreleasepool { context.run(UnsafeMutableRawBufferPointer(start: bus.ramPointer + address, count: byteCount), commandBytes: commandBytes) }
        failed = UInt32(result.failed)
        failureCount += result.failed
        drawCount += result.draws
        if result.hasWritten { bus.touched(address, byteCount) }
    }
}
