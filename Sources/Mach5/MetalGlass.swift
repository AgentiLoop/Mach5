import Mach5Core
import Metal
import QuartzCore

/// Brings the Mach5's picture onto this Mac's screen with the GPU. What has
/// changed of the picture is copied once, and that is the GPU's work like all the rest, colours and scaling included.
final class MetalGlass: @unchecked Sendable {
    let layer = CAMetalLayer()
    private let board: SharedGPU, pipeline: MTLRenderPipelineState
    /// Where drawables are waited for, so that the computer never has to.
    private let presentingQueue = DispatchQueue(label: "Mach5 glass", qos: .userInteractive)

    private struct Frame { let texture: MTLTexture, width: Int, height: Int, copied = PrismDisplay.CopiedPicture() }
    private static let frameLimit = 3
    private let lock = NSLock()
    private var freeFrames: [Frame] = []
    private var framesInUse = 0
    private var hasMissedFrame = false
    private var shownCount = 0, missedCount = 0
    /// For measuring: how many pictures have reached the screen, and how many were handed over and did not.
    var counts: (shown: Int, missed: Int) { lock.withLock { (shownCount, missedCount) } }

    /// The Mach5 keeps a pixel as the bytes x, red, green, blue. Read as blue, green, red,
    /// alpha they come out in other places, which this puts right.
    private static let shaderSource = """
    #include <metal_stdlib>
    using namespace metal;
    vertex float4 coverGlass(uint corner [[vertex_id]]) {
        return float4(corner == 1 ? 3.0 : -1.0, corner == 2 ? 3.0 : -1.0, 0.0, 1.0);
    }
    fragment float4 showPicture(float4 position [[position]], texture2d<float, access::read> picture [[texture(0)]]) {
        float4 stored = picture.read(uint2(position.xy));
        return float4(stored.g, stored.r, stored.a, 1.0);
    }
    """

    init() throws {
        guard let board = SharedGPU.board else {
            throw EmulationError.configuration("The Mach5's screen needs a Mac with Metal 4")
        }
        self.board = board
        let library = try board.device.makeLibrary(source: Self.shaderSource, options: nil), description = MTL4RenderPipelineDescriptor()
        description.vertexFunctionDescriptor = MTL4LibraryFunctionDescriptor("coverGlass", in: library)
        description.fragmentFunctionDescriptor = MTL4LibraryFunctionDescriptor("showPicture", in: library)
        description.colorAttachments[0].pixelFormat = .bgra8Unorm
        guard let pipeline = board.pipelines.render(description) else { throw EmulationError.configuration("The GPU does not take the program for the Mach5's screen") }
        self.pipeline = pipeline
        layer.device = board.device
        layer.pixelFormat = .bgra8Unorm
        layer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
        layer.isOpaque = true
        layer.backgroundColor = CGColor(gray: 0, alpha: 1)
        // One drawable pixel for one of the Mach5's; the layer is scaled to the window.
        layer.contentsGravity = .resize
        board.add(layer.residencySet)
    }

    /// Whether a frame that was handed over never got to the screen; asking forgets it.
    func takeMissedFrame() -> Bool { lock.withLock { defer { hasMissedFrame = false }; return hasMissedFrame } }

    private func takeFrame(width: Int, height: Int) -> Frame? {
        lock.lock()
        defer { lock.unlock() }
        if framesInUse == Self.frameLimit { return nil }
        freeFrames.removeAll { $0.width != width || $0.height != height }
        guard let frame = freeFrames.popLast() ?? makeFrame(width: width, height: height) else { return nil }
        framesInUse += 1
        return frame
    }

    private func makeFrame(width: Int, height: Int) -> Frame? {
        let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: width, height: height, mipmapped: false)
        description.storageMode = .private
        description.usage = .shaderRead
        guard let texture = board.device.makeTexture(descriptor: description) else { return nil }
        return Frame(texture: texture, width: width, height: height)
    }

    private func giveBack(_ frame: Frame, wasShown: Bool) {
        lock.withLock { freeFrames.append(frame); framesInUse -= 1; if wasShown { shownCount += 1 } else { hasMissedFrame = true; missedCount += 1 } }
    }

    /// Hands the display's picture to the GPU. False when it still has as many as it may; the
    /// caller then tries again with the next picture. Never waits.
    func show(_ display: PrismDisplay) -> Bool {
        guard let frame = takeFrame(width: display.width, height: display.height) else { return false }
        guard take(display, into: frame) else { giveBack(frame, wasShown: false); return false }
        presentingQueue.async { self.present(frame) }
        return true
    }

    /// Brings what has changed of the picture into the frame. The GPU takes it from the Mach5's own memory, in which
    /// nothing is drawn until it has.
    private func take(_ display: PrismDisplay, into frame: Frame) -> Bool {
        autoreleasepool {
            let part = display.changedPart(since: frame.copied)
            if let part, part.width == 0 { return true }
            guard let work = board.makeWork(isPicture: true), let blit = work.compute() else { return false }
            work.use(frame.texture)
            func copy(from buffer: MTLBuffer, _ offset: Int, _ x: Int, _ y: Int, _ width: Int, _ height: Int) {
                blit.copy(sourceBuffer: buffer, sourceOffset: offset, sourceBytesPerRow: frame.width * 4, sourceBytesPerImage: frame.width * 4 * height, sourceSize: MTLSize(width: width, height: height, depth: 1),
                          destinationTexture: frame.texture, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: x, y: y, z: 0))
            }
            if let part, let copier = display.copier {
                copy(from: copier.ram, part.address + part.y * part.bytesPerRow + part.x * 4, part.x, part.y, part.width, part.height)
            } else {
                guard let whole = board.device.makeBuffer(length: frame.width * frame.height * 4, options: .storageModeShared) else { blit.endEncoding(); return false }
                work.use(whole)
                display.copyPicture(into: whole.contents().assumingMemoryBound(to: UInt8.self))
                copy(from: whole, 0, 0, 0, frame.width, frame.height)
            }
            blit.endEncoding()
            work.commit()
            if let part { display.copier?.reads(work, part.address + part.y * part.bytesPerRow..<part.address + (part.y + part.height) * part.bytesPerRow) }
            return true
        }
    }

    private func present(_ frame: Frame) {
        autoreleasepool {
            let size = CGSize(width: frame.width, height: frame.height)
            if layer.drawableSize != size { layer.drawableSize = size }
            guard let drawable = layer.nextDrawable(), let work = board.makeWork(isPicture: true) else { giveBack(frame, wasShown: false); return }
            let pass = MTL4RenderPassDescriptor()
            pass.colorAttachments[0].texture = drawable.texture
            pass.colorAttachments[0].loadAction = .dontCare
            pass.colorAttachments[0].storeAction = .store
            guard let encoder = work.render(pass) else { giveBack(frame, wasShown: false); return }
            work.use(frame.texture); work.keep(drawable)
            encoder.setRenderPipelineState(pipeline)
            work.pixels.setTexture(frame.texture.gpuResourceID, index: 0)
            encoder.drawPrimitives(primitiveType: .triangle, vertexStart: 0, vertexCount: 3)
            encoder.endEncoding()
            work.commit(showing: drawable) { self.giveBack(frame, wasShown: $0) }
        }
    }
}
