import Foundation
import Metal

/// The guest's memory as the GPU sees it: the same bytes, nothing is copied for it.
public final class GuestMemory {
    public let buffer: MTLBuffer
    init?(_ start: UnsafeMutableRawPointer, _ byteCount: Int) {
        guard let board = SharedGPU.board, let buffer = board.device.makeBuffer(bytesNoCopy: start, length: byteCount, options: .storageModeShared, deallocator: nil) else { return nil }
        self.buffer = buffer
        board.add(buffer)
    }
    deinit { SharedGPU.board?.remove(buffer) }
}

/// Copies large parts of pictures with the GPU, which sees all of the guest's memory: the
/// processor would do nothing but wait for memory meanwhile.
public final class PictureCopier {
    private let bus: MemoryBus, board: SharedGPU
    public let ram: MTLBuffer
    private struct Surface: Hashable { let address: Int, bytesPerRow: Int, height: Int }
    private var surfaces: [Surface: MTLTexture] = [:]
    private struct Pending { let work: GPUWork, reads: Range<Int>, writes: Range<Int> }
    private var pending: [Pending] = []    // that reads or writes the guest's pictures and may not be done yet
    private let lock = NSLock()            // lists are drawn on two threads

    init?(_ bus: MemoryBus) {
        guard let board = SharedGPU.board, let memory = bus.gpuMemory else { return nil }
        self.bus = bus; self.board = board; ram = memory.buffer
    }
    deinit { finish() }     // the memory is there until then

    /// Something reads the guest's pictures: nothing is drawn by the processor before that is done.
    public func reads(_ work: GPUWork, _ part: Range<Int>) { lock.withLock { pending.append(Pending(work: work, reads: part, writes: 0..<0)) } }
    /// Before the processor draws in them, or reads them.
    func finish() { finish { _ in true } }
    /// The same, only for what is about to be read and written.
    func finish(reading: Range<Int>, writing: Range<Int>) { finish { $0.writes.overlaps(reading) || $0.writes.overlaps(writing) || $0.reads.overlaps(writing) } }
    private func finish(_ matters: (Pending) -> Bool) {
        let some = lock.withLock { pending.filter(matters) }
        for one in some { one.work.wait() }
        lock.withLock { pending.removeAll { $0.work.isOver } }
    }

    /// A rectangle from one place to another that it does not overlap. Nobody waits for it: what the GPU does later comes after it anyway, and the processor calls `finish`. False: it cannot be done here.
    func copy(from source: Int, bytesPerRow sourceBytes: Int, to address: Int, bytesPerRow: Int, x: Int, y: Int, width: Int, height: Int) -> Bool {
        let key = Surface(address: address, bytesPerRow: bytesPerRow, height: y + height)
        guard address & 255 == 0, bytesPerRow & 255 == 0, source & 3 == 0, sourceBytes & 3 == 0, bytesPerRow / 4 <= 16384, y + height <= 16384, address + bytesPerRow * (y + height) <= ram.length else { return false }
        if surfaces[key] == nil {
            let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: bytesPerRow / 4, height: y + height, mipmapped: false)
            description.storageMode = .shared
            if surfaces.count > 16 { surfaces = [:] }
            surfaces[key] = ram.makeTexture(descriptor: description, offset: address, bytesPerRow: bytesPerRow)
        }
        guard let surface = surfaces[key], let work = board.makeWork(isPicture: true), let blit = work.compute() else { return false }
        work.keep(surface)
        blit.copy(sourceBuffer: ram, sourceOffset: source, sourceBytesPerRow: sourceBytes, sourceBytesPerImage: sourceBytes * height, sourceSize: MTLSize(width: width, height: height, depth: 1),
                  destinationTexture: surface, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: x, y: y, z: 0))
        blit.endEncoding()
        work.commit()
        lock.withLock { pending.append(Pending(work: work, reads: source..<source + (height - 1) * sourceBytes + width * 4, writes: address + y * bytesPerRow..<address + (y + height) * bytesPerRow)) }
        return true
    }
}
