import Mach5Core
import Metal
import QuartzCore

/// Brings the Mach5's picture onto this Mac's screen with the GPU. What has
/// changed of the picture is copied once, and that is the GPU's work like all the rest, colours and scaling included.
final class MetalGlass: @unchecked Sendable {
    let layer = CAMetalLayer()
    private let device: MTLDevice, commandQueue: MTLCommandQueue, pipeline: MTLRenderPipelineState
    /// Where drawables are waited for, so that the computer never has to.
    private let presentingQueue = DispatchQueue(label: "Mach5 glass", qos: .userInteractive)

    private struct Frame { let texture: MTLTexture, width: Int, height: Int, copied = PrismDisplay.CopiedPicture() }
    private static let frameLimit = 3
    private let event: MTLEvent?
    private var value: UInt64 = 0       // of the last frame that is being filled
    private let lock = NSLock()
    private var freeFrames: [Frame] = []
    private var framesInUse = 0
    private var hasMissedFrame = false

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
        guard let device = MTLCreateSystemDefaultDevice(), let commandQueue = device.makeCommandQueue() else {
            throw EmulationError.configuration("This Mac has no Metal device to show the Mach5's screen with")
        }
        self.device = device
        self.commandQueue = commandQueue
        event = device.makeEvent()
        let library = try device.makeLibrary(source: Self.shaderSource, options: nil), description = MTLRenderPipelineDescriptor()
        description.vertexFunction = library.makeFunction(name: "coverGlass")
        description.fragmentFunction = library.makeFunction(name: "showPicture")
        description.colorAttachments[0].pixelFormat = .bgra8Unorm
        pipeline = try device.makeRenderPipelineState(descriptor: description)
        layer.device = device
        layer.pixelFormat = .bgra8Unorm
        layer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
        layer.isOpaque = true
        layer.backgroundColor = CGColor(gray: 0, alpha: 1)
        // One drawable pixel for one of the Mach5's; the layer is scaled to the window.
        layer.contentsGravity = .resize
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
        guard let texture = device.makeTexture(descriptor: description) else { return nil }
        return Frame(texture: texture, width: width, height: height)
    }

    private func giveBack(_ frame: Frame, wasShown: Bool) {
        lock.withLock { freeFrames.append(frame); framesInUse -= 1; if !wasShown { hasMissedFrame = true } }
    }

    /// Hands the display's picture to the GPU. False when it still has as many as it may; the
    /// caller then tries again with the next picture. Never waits.
    func show(_ display: PrismDisplay) -> Bool {
        guard let frame = takeFrame(width: display.width, height: display.height) else { return false }
        guard take(display, into: frame) else { giveBack(frame, wasShown: false); return false }
        let value = value
        presentingQueue.async { self.present(frame, after: value) }
        return true
    }

    /// Brings what has changed of the picture into the frame. The GPU takes it from the Mach5's own memory, in which
    /// nothing is drawn until it has.
    private func take(_ display: PrismDisplay, into frame: Frame) -> Bool {
        autoreleasepool {
            let queue = display.copier?.queue ?? commandQueue, part = display.changedPart(since: frame.copied)
            if let part, part.width == 0 { return true }
            guard let commands = queue.makeCommandBuffer(), let blit = commands.makeBlitCommandEncoder() else { return false }
            func copy(from buffer: MTLBuffer, _ offset: Int, _ x: Int, _ y: Int, _ width: Int, _ height: Int) {
                blit.copy(from: buffer, sourceOffset: offset, sourceBytesPerRow: frame.width * 4, sourceBytesPerImage: frame.width * 4 * height, sourceSize: MTLSize(width: width, height: height, depth: 1),
                          to: frame.texture, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: x, y: y, z: 0))
            }
            if let part, let copier = display.copier {
                copy(from: copier.ram, part.address + part.y * part.bytesPerRow + part.x * 4, part.x, part.y, part.width, part.height)
            } else {
                guard let whole = device.makeBuffer(length: frame.width * frame.height * 4, options: .storageModeShared) else { blit.endEncoding(); return false }
                display.copyPicture(into: whole.contents().assumingMemoryBound(to: UInt8.self))
                copy(from: whole, 0, 0, 0, frame.width, frame.height)
            }
            blit.endEncoding()
            if let event { value += 1; commands.encodeSignalEvent(event, value: value) }
            commands.commit()
            if part != nil { display.copier?.reads(commands) }
            return true
        }
    }

    private func present(_ frame: Frame, after value: UInt64) {
        autoreleasepool {
            let size = CGSize(width: frame.width, height: frame.height)
            if layer.drawableSize != size { layer.drawableSize = size }
            guard let drawable = layer.nextDrawable(), let commands = commandQueue.makeCommandBuffer() else { giveBack(frame, wasShown: false); return }
            if let event { commands.encodeWaitForEvent(event, value: value) }     // the frame is filled on another queue
            let pass = MTLRenderPassDescriptor()
            pass.colorAttachments[0].texture = drawable.texture
            pass.colorAttachments[0].loadAction = .dontCare
            pass.colorAttachments[0].storeAction = .store
            guard let encoder = commands.makeRenderCommandEncoder(descriptor: pass) else { giveBack(frame, wasShown: false); return }
            encoder.setRenderPipelineState(pipeline)
            encoder.setFragmentTexture(frame.texture, index: 0)
            encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            encoder.endEncoding()
            commands.addCompletedHandler { self.giveBack(frame, wasShown: $0.status == .completed) }
            commands.present(drawable)
            commands.commit()
        }
    }
}
