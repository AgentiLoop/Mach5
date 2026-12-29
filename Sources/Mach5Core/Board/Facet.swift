import CoreVideo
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
    private var contexts: [UInt32: FacetContext] = [:]
    private var videoCache: CVMetalTextureCache?
    private var address = 0, byteCount = 0, aimAddress = 0, aimBytes = 0
    private var runAddress = 0          // where the guest has what it asks for, and reads how it went

    /// The work is done on a thread of its own while the guest sleeps; whatever contexts and the renderer have is only touched there.
    private static let queue = DispatchQueue(label: "Mach5 Facet", qos: .userInteractive)
    private static let copyQueue = DispatchQueue(label: "Mach5 Facet copies", qos: .userInteractive)
    private struct Outcome { let failed: Int, draws: Int, hasWritten: Bool }
    private let lock = NSLock()
    /// Told, on a thread of its own, when something is done.
    var onDone: () -> Void = {}
    private var outcome: Outcome?       // under the lock, until the computer's thread has taken it
    private var laterFailed = 0, laterDraws = 0     // under it too: of work the guest did not wait for
    private(set) var isBusy = false
    private(set) var raisesInterrupt = false
    private var started = 0.0

    init(bus: MemoryBus) { self.bus = bus }

    /// The GPU's programs may have to be compiled, which takes half a second; so that nobody waits for it later.
    public static func prepare() { queue.async { _ = sharedRenderer?.kernel("showLayers") } }

    func reset() {
        Self.queue.sync { for context in contexts.values { context.finish() }; contexts = [:]; videoCache = nil }
        settle()
        address = 0; byteCount = 0; aimAddress = 0; aimBytes = 0; runAddress = 0; isBusy = false; raisesInterrupt = false
    }

    override func readRegister(_ offset: UInt32) -> UInt32 { offset == 0 && isEnabled && bus.isLittleEndian && renderer != nil ? 1 : 0 }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x10: run(Int(value))
        case 0x18: Self.queue.sync { contexts[value]?.finish(); contexts[value] = nil }     // the memory it draws in is somebody else's soon
        case 0x1C: raisesInterrupt = false
        default: break
        }
    }

    private func word(_ number: Int) -> Int { Int(UInt32(littleEndian: UnsafeRawPointer(bus.ramPointer + runAddress).loadUnaligned(fromByteOffset: number * 4, as: UInt32.self))) }
    private func answer(failed: Int) {
        let words = UnsafeMutableRawPointer(bus.ramPointer + runAddress)
        words.storeBytes(of: UInt32(failed).littleEndian, toByteOffset: 28, as: UInt32.self)
        words.storeBytes(of: 0, toByteOffset: 24, as: UInt32.self)
        bus.touched(runAddress, 32)
    }

    /// A FacetRun (Mach5Board.h) at that address says what is to be done. Its isBusy falls when it is, and the line goes up.
    private func run(_ place: Int) {
        guard !isBusy, place & 3 == 0, place + 44 <= bus.memorySize else { failureCount += 1; return }
        runAddress = place
        (address, byteCount, aimAddress, aimBytes) = (word(0), word(1), word(3), word(4))
        let commandBytes = word(2), number = UInt32(word(5)), isLater = word(8) != 0, over = word(9)..<word(9) + word(10)
        guard number < Self.contextCount, isEnabled, bus.isLittleEndian, let renderer, address & 4095 == 0, byteCount > 0, byteCount <= Int(FACET_LONGEST_WORK),
              commandBytes <= byteCount, address + byteCount <= bus.memorySize, aimAddress & 4095 == 0, aimAddress + aimBytes <= bus.memorySize,
              over.lowerBound & 4095 == 0, over.upperBound <= bus.memorySize else { failureCount += 1; answer(failed: 1); raisesInterrupt = true; return }
        isBusy = true
        started = ProcessInfo.processInfo.systemUptime
        let memory = UnsafeMutableRawBufferPointer(start: bus.ramPointer + address, count: byteCount), address = address, ram = bus.gpuMemory?.buffer, aim = aimAddress..<aimAddress + aimBytes
        func tell(_ failed: Int, _ draws: Int, _ hasWritten: Bool) {
            lock.withLock { outcome = Outcome(failed: failed + laterFailed, draws: draws + laterDraws, hasWritten: hasWritten); laterFailed = 0; laterDraws = 0 }
            onDone()
        }
        func work(_ copy: MTLBuffer?) {
            Self.queue.async { [self] in
                let context = contexts[number] ?? FacetContext(renderer)
                contexts[number] = context
                let result = autoreleasepool { context.run(memory, commandBytes: commandBytes, ram: ram, ramPlace: address, aim: aim, over: over, isLater: isLater, copy: copy) }
                if copy != nil { lock.withLock { laterFailed += result.failed; laterDraws += result.draws } } else { tell(result.failed, result.draws, result.hasWritten) }
            }
        }
        guard isLater else { work(nil); return }
        // What came before may still be worked on, but the guest need not wait for that.
        Self.copyQueue.async {
            let copy = autoreleasepool { FacetContext.taken(memory, commandBytes: commandBytes, renderer) }
            work(copy)
            if copy != nil { tell(0, 0, false) }
        }
    }

    /// On the computer's thread between requests. True means submitted; an empty batch drains the work.
    /// Only an existing context can receive video, so a closed context is never recreated by a late frame.
    func importVideo(_ frame: VideoDecoder.Frame, context number: UInt32, name: UInt32, matrix: FacetContext.VideoMatrix) -> Bool {
        guard !isBusy, isEnabled, bus.isLittleEndian, number < Self.contextCount, name != 0 else { return false }
        return Self.queue.sync {
            guard let renderer, let context = contexts[number] else { return false }
            if videoCache == nil {
                guard CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &videoCache) == kCVReturnSuccess else { return false }
            }
            guard let videoCache, let textures = try? VideoFrameTextures(frame: frame, cache: videoCache) else { return false }
            return context.importVideo(textures, name: name, matrix: matrix)
        }
    }

    /// On the computer's thread, as often as the devices are looked at: takes note of work that is done.
    func settle() {
        guard isBusy, let result = lock.withLock({ () -> Outcome? in defer { outcome = nil }; return outcome }) else { return }
        isBusy = false
        raisesInterrupt = true
        answer(failed: result.failed)
        failureCount += result.failed
        drawCount += result.draws
        runCount += 1
        secondsWaited += ProcessInfo.processInfo.systemUptime - started
        if result.hasWritten { bus.touched(address, byteCount); bus.touched(aimAddress, aimBytes) }
    }
}
