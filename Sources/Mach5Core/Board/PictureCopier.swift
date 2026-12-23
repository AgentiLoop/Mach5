import Metal

/// Copies large parts of pictures with the GPU, which sees all of the guest's memory: the
/// processor would do nothing but wait for memory meanwhile.
public final class PictureCopier {
    public let device: MTLDevice, queue: MTLCommandQueue
    /// The guest's memory: the same bytes, nothing is copied for it.
    public let ram: MTLBuffer
    private struct Surface: Hashable { let address: Int, bytesPerRow: Int, height: Int }
    private var surfaces: [Surface: MTLTexture] = [:]
    private var pending: MTLCommandBuffer?

    init?(_ bus: MemoryBus) {
        guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue(),
              let ram = device.makeBuffer(bytesNoCopy: bus.ramPointer, length: bus.ramSize, options: .storageModeShared, deallocator: nil) else { return nil }
        self.device = device; self.queue = queue; self.ram = ram
    }

    /// Something reads the guest's pictures: nothing is drawn before that is done.
    public func reads(_ commands: MTLCommandBuffer) { pending = commands }
    func finishReading() { pending?.waitUntilCompleted(); pending = nil }

    /// A rectangle from one place to another that it does not overlap; back when it is done. False: it cannot be done here.
    func copy(from source: Int, bytesPerRow sourceBytes: Int, to address: Int, bytesPerRow: Int, x: Int, y: Int, width: Int, height: Int) -> Bool {
        let key = Surface(address: address, bytesPerRow: bytesPerRow, height: y + height)
        guard address & 255 == 0, bytesPerRow & 255 == 0, source & 3 == 0, sourceBytes & 3 == 0, bytesPerRow / 4 <= 16384, y + height <= 16384, address + bytesPerRow * (y + height) <= ram.length else { return false }
        if surfaces[key] == nil {
            let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: bytesPerRow / 4, height: y + height, mipmapped: false)
            description.storageMode = .shared
            if surfaces.count > 16 { surfaces = [:] }
            surfaces[key] = ram.makeTexture(descriptor: description, offset: address, bytesPerRow: bytesPerRow)
        }
        guard let surface = surfaces[key], let commands = queue.makeCommandBuffer(), let blit = commands.makeBlitCommandEncoder() else { return false }
        blit.copy(from: ram, sourceOffset: source, sourceBytesPerRow: sourceBytes, sourceBytesPerImage: sourceBytes * height, sourceSize: MTLSize(width: width, height: height, depth: 1),
                  to: surface, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: x, y: y, z: 0))
        blit.endEncoding()
        commands.commit()
        commands.waitUntilCompleted()
        return commands.status == .completed
    }
}
