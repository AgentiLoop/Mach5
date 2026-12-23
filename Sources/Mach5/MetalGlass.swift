import Mach5Core
import Metal
import QuartzCore

/// Brings the Mach5's picture onto this Mac's screen with the GPU. The picture is copied once
/// into memory the GPU reads; everything after that, colours and scaling included, is its work.
final class MetalGlass: @unchecked Sendable {
    let layer = CAMetalLayer()
    private let device: MTLDevice, commandQueue: MTLCommandQueue, pipeline: MTLRenderPipelineState
    /// Where drawables are waited for, so that the computer never has to.
    private let presentingQueue = DispatchQueue(label: "Mach5 glass", qos: .userInteractive)

    private struct Frame { let buffer: MTLBuffer, texture: MTLTexture, width: Int, height: Int, copied = PrismDisplay.CopiedPicture() }
    private static let frameLimit = 3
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
        description.storageMode = .shared
        description.usage = .shaderRead
        guard let buffer = device.makeBuffer(length: width * height * 4, options: .storageModeShared),
              let texture = buffer.makeTexture(descriptor: description, offset: 0, bytesPerRow: width * 4) else { return nil }
        return Frame(buffer: buffer, texture: texture, width: width, height: height)
    }

    private func giveBack(_ frame: Frame, wasShown: Bool) {
        lock.withLock { freeFrames.append(frame); framesInUse -= 1; if !wasShown { hasMissedFrame = true } }
    }

    /// Hands the display's picture to the GPU. False when it still has as many as it may; the
    /// caller then tries again with the next picture. Never waits.
    func show(_ display: PrismDisplay) -> Bool {
        guard let frame = takeFrame(width: display.width, height: display.height) else { return false }
        display.copyPicture(into: frame.buffer.contents().assumingMemoryBound(to: UInt8.self), since: frame.copied)
        presentingQueue.async { self.present(frame) }
        return true
    }

    private func present(_ frame: Frame) {
        autoreleasepool {
            let size = CGSize(width: frame.width, height: frame.height)
            if layer.drawableSize != size { layer.drawableSize = size }
            guard let drawable = layer.nextDrawable(), let commands = commandQueue.makeCommandBuffer() else { giveBack(frame, wasShown: false); return }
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
