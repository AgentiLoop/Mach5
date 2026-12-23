import Foundation
import Mach5Raster
import Metal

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
    /// The guest's memory as the GPU sees it: the same bytes, nothing is copied.
    private lazy var ram: MTLBuffer? = renderer?.device.makeBuffer(bytesNoCopy: bus.ramPointer, length: bus.ramSize, options: .storageModeShared, deallocator: nil)
    private var contexts: [UInt32: FacetContext] = [:]
    private var address = 0, byteCount = 0, commandBytes = 0, failed: UInt32 = 0, aimAddress = 0, aimBytes = 0

    /// The work is done on a thread of its own while the guest sleeps; whatever contexts and the renderer have is only touched there.
    private static let queue = DispatchQueue(label: "Mach5 Facet", qos: .userInteractive)
    private struct Outcome { let failed: Int, draws: Int, hasWritten: Bool }
    private let lock = NSLock(), done = DispatchSemaphore(value: 0)
    private var outcome: Outcome?       // under the lock, until the computer's thread has taken it
    private(set) var isBusy = false
    private(set) var raisesInterrupt = false
    private var started = 0.0

    init(bus: MemoryBus) { self.bus = bus }

    /// The GPU's programs may have to be compiled, which takes half a second; so that nobody waits for it later.
    public static func prepare() { queue.async { _ = sharedRenderer?.kernel("showLayers") } }

    func reset() {
        Self.queue.sync { contexts = [:] }
        settle()
        address = 0; byteCount = 0; commandBytes = 0; failed = 0; aimAddress = 0; aimBytes = 0; raisesInterrupt = false
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return isEnabled && bus.isLittleEndian && renderer != nil ? 1 : 0
        case 0x14: return failed
        case 0x1C: settle(); return isBusy ? 1 : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x04: address = Int(value)
        case 0x08: byteCount = Int(value)
        case 0x0C: commandBytes = Int(value)
        case 0x10: run(value)
        case 0x18: Self.queue.async { self.contexts[value] = nil }
        case 0x1C: raisesInterrupt = false
        case 0x20: aimAddress = Int(value)
        case 0x24: aimBytes = Int(value)
        default: break
        }
    }

    private func run(_ number: UInt32) {
        failed = 1
        guard !isBusy, number < Self.contextCount, isEnabled, bus.isLittleEndian, let renderer, address & 4095 == 0, byteCount > 0, byteCount <= Int(FACET_LONGEST_WORK),
              commandBytes <= byteCount, address + byteCount <= bus.ramSize, aimAddress & 4095 == 0, aimAddress + aimBytes <= bus.ramSize else { failureCount += 1; return }
        isBusy = true
        started = ProcessInfo.processInfo.systemUptime
        let memory = UnsafeMutableRawBufferPointer(start: bus.ramPointer + address, count: byteCount), commandBytes = commandBytes, address = address, ram = ram, aim = aimAddress..<aimAddress + aimBytes
        Self.queue.async { [self] in
            let context = contexts[number] ?? FacetContext(renderer)
            contexts[number] = context
            let result = autoreleasepool { context.run(memory, commandBytes: commandBytes, ram: ram, ramPlace: address, aim: aim) }
            lock.withLock { outcome = Outcome(failed: result.failed, draws: result.draws, hasWritten: result.hasWritten) }
            done.signal()
        }
    }

    /// On the computer's thread, as often as the devices are looked at: takes note of work that is done.
    func settle() {
        guard isBusy, let result = lock.withLock({ () -> Outcome? in defer { outcome = nil }; return outcome }) else { return }
        isBusy = false
        raisesInterrupt = true
        failed = UInt32(result.failed)
        failureCount += result.failed
        drawCount += result.draws
        runCount += 1
        secondsWaited += ProcessInfo.processInfo.systemUptime - started
        if result.hasWritten { bus.touched(address, byteCount); bus.touched(aimAddress, aimBytes) }
    }

    /// The processor has nothing to do: until the work is done, or so many seconds.
    func wait(atMost seconds: Double) {
        while done.wait(timeout: .now() + seconds) == .success { if lock.withLock({ outcome != nil }) { return } }     // the others were for work that is settled
    }
}
