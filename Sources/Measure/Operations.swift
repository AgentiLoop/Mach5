import Foundation
import Mach5Raster
import Metal

/// Prism's operations on a picture of 5120 x 2880: by this Mac's processors (Mach5Raster.c, as X51 uses it now), and the
/// same work by its GPU, which takes the pictures from the same memory without copying them.
final class OperationsMeasurement {
    static let wide = 5120, high = 2880, rowBytes = wide * 4, pictureBytes = rowBytes * high
    static let megabyte = 1 << 20
    // Where the pictures are in the memory.
    static let glass = 0, windowPicture = 64 * megabyte, desktopPicture = 128 * megabyte, halfPicture = 192 * megabyte, glyphs = 224 * megabyte
    static let clearPicture = 256 * megabyte, glassOfTheGPU = 320 * megabyte, memorySize = 512 * megabyte
    static let glyphWidth = 18, glyphHeight = 28, glyphRowBytes = 2048

    let memory: UnsafeMutablePointer<UInt8>
    let device: MTLDevice, queue: MTLCommandQueue, ram: MTLBuffer
    let target: MTLTexture
    var pipelines: [String: MTLRenderPipelineState] = [:]
    let smooth: MTLSamplerState

    struct Quad {
        var destination = SIMD4<Float>(0, 0, 0, 0), source = SIMD4<Float>(0, 0, 0, 0), color = SIMD4<Float>(0, 0, 0, 0)
        /// Opacity, corner radius or softness.
        var other = SIMD4<Float>(1, 0, 0, 0), target = SIMD4<Float>(Float(OperationsMeasurement.wide), Float(OperationsMeasurement.high), 0, 0)
    }

    /// A pixel is kept as alpha, red, green, blue. Read as blue, green, red, alpha, alpha is what is called blue.
    static let shaderSource = """
    #include <metal_stdlib>
    using namespace metal;
    struct Quad { float4 destination, source, color, other, target; };
    struct Corner { float4 position [[position]]; float2 place; float2 inside; };
    struct Glyph { float2 destination; float2 source; };
    static Corner corner(Quad quad, float2 unit, float2 origin, float2 sourceOrigin) {
        float2 pixel = origin + unit * quad.destination.zw;
        Corner result;
        result.position = float4(pixel.x / quad.target.x * 2.0 - 1.0, 1.0 - pixel.y / quad.target.y * 2.0, 0.0, 1.0);
        result.place = sourceOrigin + unit * quad.source.zw;
        result.inside = unit * quad.destination.zw;
        return result;
    }
    vertex Corner quadCorner(uint number [[vertex_id]], constant Quad &quad [[buffer(0)]]) {
        return corner(quad, float2(number & 1, number >> 1), quad.destination.xy, quad.source.xy);
    }
    vertex Corner glyphCorner(uint number [[vertex_id]], uint instance [[instance_id]], constant Quad &quad [[buffer(0)]], const device Glyph *glyphs [[buffer(1)]]) {
        return corner(quad, float2(number & 1, number >> 1), glyphs[instance].destination, glyphs[instance].source);
    }
    static float roundedCoverage(float2 inside, float2 size, float radius) {
        float2 missing = float2(radius) - min(inside, size - inside);
        if (missing.x <= 0.0 || missing.y <= 0.0) return 1.0;
        return clamp(radius - length(missing) + 0.5, 0.0, 1.0);
    }
    fragment float4 fill(Corner in [[stage_in]], constant Quad &quad [[buffer(0)]]) { return quad.color; }
    fragment float4 copy(Corner in [[stage_in]], texture2d<float, access::read> picture [[texture(0)]]) { return picture.read(uint2(in.place)); }
    fragment float4 blend(Corner in [[stage_in]], float4 below [[color(0)]], constant Quad &quad [[buffer(0)]], texture2d<float, access::read> picture [[texture(0)]]) {
        float4 above = picture.read(uint2(in.place));
        return above + below * (1.0 - above.b);
    }
    fragment float4 blendRounded(Corner in [[stage_in]], float4 below [[color(0)]], constant Quad &quad [[buffer(0)]], texture2d<float, access::read> picture [[texture(0)]]) {
        float4 above = picture.read(uint2(in.place)) * (quad.other.x * roundedCoverage(in.inside, quad.destination.zw, quad.other.y));
        return above + below * (1.0 - above.b);
    }
    fragment float4 scaleBlend(Corner in [[stage_in]], float4 below [[color(0)]], constant Quad &quad [[buffer(0)]], texture2d<float> picture [[texture(0)]], sampler smooth [[sampler(0)]]) {
        float4 above = picture.sample(smooth, in.place / float2(picture.get_width(), picture.get_height())) * quad.other.x;
        return above + below * (1.0 - above.b);
    }
    fragment float4 gradient(Corner in [[stage_in]], constant Quad &quad [[buffer(0)]]) {
        return mix(quad.color, quad.source, in.inside.y / quad.destination.w);
    }
    fragment float4 shadow(Corner in [[stage_in]], float4 below [[color(0)]], constant Quad &quad [[buffer(0)]]) {
        float2 size = quad.destination.zw, missing = max(float2(0.0), float2(quad.other.y) - min(in.inside, size - in.inside));
        float strength = clamp(1.0 - length(missing) / quad.other.y, 0.0, 1.0);
        float4 above = quad.color * (strength * strength * (3.0 - 2.0 * strength));
        return above + below * (1.0 - above.b);
    }
    fragment float4 glyph(Corner in [[stage_in]], float4 below [[color(0)]], constant Quad &quad [[buffer(0)]], texture2d<float, access::read> coverage [[texture(0)]]) {
        float4 above = quad.color * coverage.read(uint2(in.place)).r;
        return above + below * (1.0 - above.b);
    }
    """

    init() throws {
        guard let block = mmap(nil, Self.memorySize, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0), block != MAP_FAILED,
              let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue(),
              let ram = device.makeBuffer(bytesNoCopy: block, length: Self.memorySize, options: .storageModeShared, deallocator: nil) else { throw MeasureError.failed("no memory, or no GPU") }
        memory = block.assumingMemoryBound(to: UInt8.self)
        self.device = device; self.queue = queue; self.ram = ram
        let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: Self.wide, height: Self.high, mipmapped: false)
        description.storageMode = .private
        description.usage = [.renderTarget, .shaderRead]
        guard let target = device.makeTexture(descriptor: description) else { throw MeasureError.failed("no texture") }
        self.target = target
        let sampling = MTLSamplerDescriptor()
        sampling.minFilter = .linear; sampling.magFilter = .linear
        smooth = device.makeSamplerState(descriptor: sampling)!
        let library = try device.makeLibrary(source: Self.shaderSource, options: nil)
        for (name, vertex) in [("fill", "quadCorner"), ("copy", "quadCorner"), ("blend", "quadCorner"), ("blendRounded", "quadCorner"), ("scaleBlend", "quadCorner"), ("gradient", "quadCorner"), ("shadow", "quadCorner"), ("glyph", "quadCorner"), ("glyphs", "glyphCorner")] {
            let pipeline = MTLRenderPipelineDescriptor()
            pipeline.vertexFunction = library.makeFunction(name: vertex)
            pipeline.fragmentFunction = library.makeFunction(name: name == "glyphs" ? "glyph" : name)
            pipeline.colorAttachments[0].pixelFormat = .bgra8Unorm
            pipelines[name] = try device.makeRenderPipelineState(descriptor: pipeline)
        }
        paintPictures()
    }

    // MARK: The pictures

    private func store(_ pixel: UInt32, at place: Int) { (memory + place).withMemoryRebound(to: UInt32.self, capacity: 1) { $0.pointee = pixel.bigEndian } }

    private func paintPictures() {
        let wide = Self.wide, high = Self.high
        DispatchQueue.concurrentPerform(iterations: high) { y in
            for x in 0..<wide {
                let offset = y * Self.rowBytes + x * 4
                let desktop = 0xFF000000 | UInt32(x * 255 / wide) << 16 | UInt32(y * 255 / high) << 8 | UInt32((x ^ y) & 255)
                store(desktop, at: Self.desktopPicture + offset)
                store(desktop, at: Self.glass + offset)
                // A window: solid, but for a title bar that lets a little through and the four corners, which are clear.
                let isCorner = (x < 16 || x >= wide - 16) && (y < 16 || y >= high - 16)
                let level = UInt32((x / 3 + y / 5) & 255)
                var window = 0xFF000000 | level << 16 | (255 - level) << 8 | UInt32(x & 255)
                if y < 56 { window = 0xD0000000 | (level * 208 / 255) << 16 | 0x6000 | UInt32(x & 127) }
                store(isCorner ? 0 : window, at: Self.windowPicture + offset)
                // One that lets half through everywhere.
                store(0x80000000 | (level / 2) << 16 | UInt32(y & 127) << 8 | UInt32(x & 127), at: Self.clearPicture + offset)
                if x < wide / 2 && y < high / 2 { store(0xFF000000 | level << 16 | UInt32((x * 7) & 255) << 8 | UInt32((y * 3) & 255), at: Self.halfPicture + y * (Self.rowBytes / 2) + x * 4) }
            }
        }
        // A row of 100 letters' coverage: about a third of each is ink, with soft edges.
        for y in 0..<Self.glyphHeight {
            for x in 0..<100 * Self.glyphWidth {
                let column = x % Self.glyphWidth, isInk = (column > 3 && column < 8) || (y > 10 && y < 15 && column > 2 && column < 15)
                let isEdge = column == 3 || column == 8 || y == 10 || y == 15
                memory[Self.glyphs + y * Self.glyphRowBytes + x] = isInk ? 255 : isEdge && column > 2 && column < 15 ? 96 : 0
            }
        }
    }

    private func restoreGlass() { (memory + Self.glass).update(from: memory + Self.desktopPicture, count: Self.pictureBytes) }

    // MARK: By the processors

    private func command(_ operation: PrismOperation, x: Int = 0, y: Int = 0, width: Int = OperationsMeasurement.wide, height: Int = OperationsMeasurement.high,
                         source: Int = 0, sourceRowBytes: Int = OperationsMeasurement.rowBytes, sourceX: Int = 0, sourceY: Int = 0, sourceWidth: Int = 0, sourceHeight: Int = 0,
                         first: UInt32 = 0, second: UInt32 = 0, opacity: UInt32 = 255, radius: UInt32 = 0) -> PrismCommand {
        var command = PrismCommand()
        command.operation = operation.rawValue
        command.destinationAddress = UInt32(Self.glass); command.destinationBytesPerRow = UInt32(Self.rowBytes)
        command.destinationX = Int32(x); command.destinationY = Int32(y); command.destinationWidth = Int32(width); command.destinationHeight = Int32(height)
        command.sourceAddress = UInt32(source); command.sourceBytesPerRow = UInt32(sourceRowBytes)
        command.sourceX = Int32(sourceX); command.sourceY = Int32(sourceY); command.sourceWidth = Int32(sourceWidth); command.sourceHeight = Int32(sourceHeight)
        command.firstColor = first; command.secondColor = second; command.opacity = opacity; command.cornerRadius = radius
        command.clipX = 0; command.clipY = 0; command.clipWidth = Int32(Self.wide); command.clipHeight = Int32(Self.high)
        return command
    }

    private func execute(_ commands: [PrismCommand]) {
        var first = 0, count = 0
        for index in commands.indices {
            var command = commands[index]
            if prismExecute(memory, Self.memorySize, &command, &first, &count) == 0 { fatalError("a command was refused") }
        }
    }

    private func median(_ values: [Double]) -> Double { values.sorted()[values.count / 2] }

    /// Milliseconds until it is done, and of all processors together: the middle one of several runs.
    private func timeProcessors(runs: Int = 15, _ work: () -> Void) -> (wall: Double, processors: Double) {
        var walls: [Double] = [], processors: [Double] = []
        for run in 0..<runs + 3 {
            let wallStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), processorStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)
            work()
            let wall = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wallStart) / 1e6, processor = Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processorStart) / 1e6
            if run >= 3 { walls.append(wall); processors.append(processor) }
        }
        return (median(walls), median(processors))
    }

    // MARK: By the GPU

    private func surface(at place: Int, width: Int, height: Int, rowBytes: Int, format: MTLPixelFormat = .bgra8Unorm, usage: MTLTextureUsage = .shaderRead) -> MTLTexture? {
        let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: width, height: height, mipmapped: false)
        description.storageMode = .shared
        description.usage = usage
        return ram.makeTexture(descriptor: description, offset: place, bytesPerRow: rowBytes)
    }

    private static func color(_ pixel: UInt32) -> SIMD4<Float> {
        SIMD4<Float>(Float(pixel >> 8 & 255), Float(pixel >> 16 & 255), Float(pixel >> 24), Float(pixel & 255)) / 255
    }

    struct GPUTime { var roundTrip = 0.0, gpu = 0.0, encoding = 0.0 }

    /// One render pass a run, waited for: milliseconds from asking to having it, of the GPU's own work, and of this thread's
    /// processor to say what is wanted.
    private func timeGPU(runs: Int = 15, into picture: MTLTexture? = nil, load: MTLLoadAction = .load, _ encode: (MTLRenderCommandEncoder) -> Void) -> GPUTime {
        var roundTrips: [Double] = [], gpus: [Double] = [], encodings: [Double] = []
        for run in 0..<runs + 3 {
            autoreleasepool {
                let wallStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), threadStart = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)
                let commands = queue.makeCommandBuffer()!, pass = MTLRenderPassDescriptor()
                pass.colorAttachments[0].texture = picture ?? target
                pass.colorAttachments[0].loadAction = load
                pass.colorAttachments[0].storeAction = .store
                let encoder = commands.makeRenderCommandEncoder(descriptor: pass)!
                encode(encoder)
                encoder.endEncoding()
                commands.commit()
                let encoding = Double(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - threadStart) / 1e6
                commands.waitUntilCompleted()
                let roundTrip = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wallStart) / 1e6
                if commands.status != .completed { fatalError("the GPU did not do it: \(String(describing: commands.error))") }
                if run >= 3 { roundTrips.append(roundTrip); gpus.append((commands.gpuEndTime - commands.gpuStartTime) * 1000); encodings.append(encoding) }
            }
        }
        return GPUTime(roundTrip: median(roundTrips), gpu: median(gpus), encoding: median(encodings))
    }

    private func drawOnce(into picture: MTLTexture? = nil, load: MTLLoadAction = .load, _ encode: (MTLRenderCommandEncoder) -> Void) {
        autoreleasepool {
            let commands = queue.makeCommandBuffer()!, pass = MTLRenderPassDescriptor()
            pass.colorAttachments[0].texture = picture ?? target
            pass.colorAttachments[0].loadAction = load
            pass.colorAttachments[0].storeAction = .store
            let encoder = commands.makeRenderCommandEncoder(descriptor: pass)!
            encode(encoder)
            encoder.endEncoding()
            commands.commit()
            commands.waitUntilCompleted()
        }
    }

    private func timeBlit(runs: Int = 15, _ encode: (MTLBlitCommandEncoder) -> Void) -> GPUTime {
        var roundTrips: [Double] = [], gpus: [Double] = [], encodings: [Double] = []
        for run in 0..<runs + 3 {
            autoreleasepool {
                let wallStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), threadStart = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)
                let commands = queue.makeCommandBuffer()!, blit = commands.makeBlitCommandEncoder()!
                encode(blit)
                blit.endEncoding()
                commands.commit()
                let encoding = Double(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - threadStart) / 1e6
                commands.waitUntilCompleted()
                let roundTrip = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wallStart) / 1e6
                if run >= 3 { roundTrips.append(roundTrip); gpus.append((commands.gpuEndTime - commands.gpuStartTime) * 1000); encodings.append(encoding) }
            }
        }
        return GPUTime(roundTrip: median(roundTrips), gpu: median(gpus), encoding: median(encodings))
    }

    private func draw(_ encoder: MTLRenderCommandEncoder, _ pipeline: String, _ quad: Quad, _ picture: MTLTexture? = nil) {
        var quad = quad
        encoder.setRenderPipelineState(pipelines[pipeline]!)
        encoder.setVertexBytes(&quad, length: MemoryLayout<Quad>.stride, index: 0)
        encoder.setFragmentBytes(&quad, length: MemoryLayout<Quad>.stride, index: 0)
        if let picture { encoder.setFragmentTexture(picture, index: 0) }
        if pipeline == "scaleBlend" { encoder.setFragmentSamplerState(smooth, index: 0) }
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
    }

    private func rectangle(_ x: Int, _ y: Int, _ width: Int, _ height: Int) -> SIMD4<Float> { SIMD4<Float>(Float(x), Float(y), Float(width), Float(height)) }

    private func fillTarget(from place: Int, _ picture: MTLTexture? = nil) {
        let commands = queue.makeCommandBuffer()!, blit = commands.makeBlitCommandEncoder()!
        blit.copy(from: ram, sourceOffset: place, sourceBytesPerRow: Self.rowBytes, sourceBytesPerImage: Self.pictureBytes, sourceSize: MTLSize(width: Self.wide, height: Self.high, depth: 1),
                  to: picture ?? target, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0))
        blit.endEncoding()
        commands.commit()
        commands.waitUntilCompleted()
    }

    /// The GPU's picture, as bytes, to compare with the processors'.
    private func readTarget() -> [UInt8] {
        let commands = queue.makeCommandBuffer()!, blit = commands.makeBlitCommandEncoder()!
        blit.copy(from: target, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0), sourceSize: MTLSize(width: Self.wide, height: Self.high, depth: 1),
                  to: ram, destinationOffset: Self.glassOfTheGPU, destinationBytesPerRow: Self.rowBytes, destinationBytesPerImage: Self.pictureBytes)
        blit.endEncoding()
        commands.commit()
        commands.waitUntilCompleted()
        return Array(UnsafeBufferPointer(start: memory + Self.glassOfTheGPU, count: Self.pictureBytes))
    }

    private func compare(_ name: String) {
        let fromGPU = readTarget()
        var different = 0, largest = 0
        for index in 0..<Self.pictureBytes {
            let distance = abs(Int(fromGPU[index]) - Int(memory[Self.glass + index]))
            if distance > 0 { different += 1; largest = max(largest, distance) }
        }
        print(String(format: "      the same picture? %@: %d of %d bytes differ, by %d at most", name, different, Self.pictureBytes, largest))
    }

    private func report(_ name: String, megapixels: Double, _ processors: (wall: Double, processors: Double), _ gpu: GPUTime?) {
        let left = String(format: "%@ %6.1f Mpx | processors: %7.2f ms, %7.2f ms of their time", name.padding(toLength: 44, withPad: " ", startingAt: 0), megapixels, processors.wall, processors.processors)
        guard let gpu else { print(left); return }
        print(left + String(format: " | GPU: %6.2f ms there and back, %6.2f ms of its own work, %5.2f ms of a processor to ask", gpu.roundTrip, gpu.gpu, gpu.encoding))
    }

    func measure() {
        let wide = Self.wide, high = Self.high, whole = Double(wide * high) / 1e6
        var hasMetal4 = false
        if #available(macOS 26.0, *) { hasMetal4 = device.supportsFamily(.metal4) }
        print("GPU: \(device.name); Metal 4: \(hasMetal4); the memory the pictures are in is \(Self.memorySize >> 20) MB, shared with it")
        for name in ["newMTL4CommandQueue", "newCommandAllocator", "newCommandBuffer", "newCompilerWithDescriptor:error:", "newArgumentTableWithDescriptor:error:", "newPipelineDataSetSerializerWithDescriptor:", "newTextureViewPoolWithDescriptor:error:"] {
            print("   the device answers to \(name): \((device as AnyObject).responds(to: NSSelectorFromString(name)))")
        }
        guard let window = surface(at: Self.windowPicture, width: wide, height: high, rowBytes: Self.rowBytes),
              let clear = surface(at: Self.clearPicture, width: wide, height: high, rowBytes: Self.rowBytes),
              let half = surface(at: Self.halfPicture, width: wide / 2, height: high / 2, rowBytes: Self.rowBytes / 2),
              let letters = surface(at: Self.glyphs, width: Self.glyphRowBytes, height: Self.glyphHeight, rowBytes: Self.glyphRowBytes, format: .r8Unorm) else { fatalError("the GPU cannot see the pictures in the memory") }
        let glassInMemory = surface(at: Self.glass, width: wide, height: high, rowBytes: Self.rowBytes, usage: [.renderTarget, .shaderRead])
        print("   a picture in the shared memory can be what the GPU draws into: \(glassInMemory != nil)")
        print("\nOne operation on the whole picture of \(wide) x \(high). The GPU draws into a picture of its own unless it says otherwise.\n")

        // Fill
        var quad = Quad(); quad.destination = rectangle(0, 0, wide, high); quad.source = rectangle(0, 0, wide, high)
        quad.color = Self.color(0xFF204060)
        report("Fill, solid", megapixels: whole, timeProcessors { execute([command(PrismOperationFill, first: 0xFF204060)]) }, timeGPU(load: .dontCare) { draw($0, "fill", quad) })

        // Copy
        let copyCommand = command(PrismOperationCopy, source: Self.windowPicture)
        report("Copy", megapixels: whole, timeProcessors { execute([copyCommand]) }, timeGPU(load: .dontCare) { draw($0, "copy", quad, window) })
        let blitToOwn = timeBlit { $0.copy(from: ram, sourceOffset: Self.windowPicture, sourceBytesPerRow: Self.rowBytes, sourceBytesPerImage: Self.pictureBytes, sourceSize: MTLSize(width: wide, height: high, depth: 1), to: target, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0)) }
        print(String(format: "      the same as a blit from the memory into the GPU's own picture (what the glass does now): %.2f ms there and back, %.2f ms of the GPU's work, %.2f ms to ask", blitToOwn.roundTrip, blitToOwn.gpu, blitToOwn.encoding))
        if let glassInMemory {
            let blitInMemory = timeBlit { $0.copy(from: ram, sourceOffset: Self.windowPicture, sourceBytesPerRow: Self.rowBytes, sourceBytesPerImage: Self.pictureBytes, sourceSize: MTLSize(width: wide, height: high, depth: 1), to: glassInMemory, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0)) }
            print(String(format: "      as a blit from the memory to the memory (what a large copy is now): %.2f ms there and back, %.2f ms of the GPU's work, %.2f ms to ask", blitInMemory.roundTrip, blitInMemory.gpu, blitInMemory.encoding))
        }

        // Blend: a window
        restoreGlass(); fillTarget(from: Self.desktopPicture)
        let blendCommand = command(PrismOperationBlend, source: Self.windowPicture)
        execute([blendCommand])
        drawOnce { draw($0, "blend", quad, window) }
        compare("a window blended once")
        let blendProcessors = timeProcessors { execute([blendCommand]) }
        report("Blend, a window (solid but for its title)", megapixels: whole, blendProcessors, timeGPU { draw($0, "blend", quad, window) })
        if let glassInMemory {
            let inMemory = timeGPU(into: glassInMemory) { draw($0, "blend", quad, window) }
            print(String(format: "      the GPU drawing it into the picture in the shared memory instead: %.2f ms there and back, %.2f ms of its work", inMemory.roundTrip, inMemory.gpu))
        }

        // Blend: half clear everywhere
        restoreGlass(); fillTarget(from: Self.desktopPicture)
        let clearCommand = command(PrismOperationBlend, source: Self.clearPicture)
        execute([clearCommand])
        drawOnce { draw($0, "blend", quad, clear) }
        compare("a half clear picture blended once")
        report("Blend, half clear everywhere", megapixels: whole, timeProcessors { execute([clearCommand]) }, timeGPU { draw($0, "blend", quad, clear) })

        // Blend with rounded corners and less than full strength
        var faded = quad; faded.other = SIMD4<Float>(200.0 / 255, 24, 0, 0)
        report("Blend, opacity 200, corners of 24", megapixels: whole, timeProcessors { execute([command(PrismOperationBlend, source: Self.windowPicture, opacity: 200, radius: 24)]) }, timeGPU { draw($0, "blendRounded", faded, window) })

        // ScaleBlend
        var scaled = quad; scaled.source = rectangle(0, 0, wide / 2, high / 2)
        report("ScaleBlend, 2560 x 1440 to twice that", megapixels: whole, timeProcessors { execute([command(PrismOperationScaleBlend, source: Self.halfPicture, sourceRowBytes: Self.rowBytes / 2, sourceWidth: wide / 2, sourceHeight: high / 2)]) },
               timeGPU { draw($0, "scaleBlend", scaled, half) })

        // Gradients
        var shaded = quad; shaded.color = Self.color(0xFF103050); shaded.source = Self.color(0xFF80A0C0)
        report("GradientBlend", megapixels: whole, timeProcessors { execute([command(PrismOperationGradientBlend, first: 0xFF103050, second: 0xFF80A0C0)]) }, timeGPU(load: .dontCare) { draw($0, "gradient", shaded) })
        report("GradientBlend with a light on it", megapixels: whole, timeProcessors { execute([command(PrismOperationGradientBlend, sourceX: 2000, sourceY: 1000, sourceWidth: 3000, first: 0xFF103050, second: 0xFF80A0C0, opacity: 120)]) }, nil)

        // Shadow
        var soft = quad; soft.color = Self.color(0x60000000); soft.other = SIMD4<Float>(1, 60, 0, 0)
        report("SoftShadow, softness 60", megapixels: whole, timeProcessors { execute([command(PrismOperationSoftShadow, first: 0x60000000, radius: 60)]) }, timeGPU { draw($0, "shadow", soft) })

        // Letters: a page of them
        let glyphCount = 22_000, columns = wide / Self.glyphWidth
        let glyphCommands = (0..<glyphCount).map { number in
            command(PrismOperationTintCoverage, x: number % columns * Self.glyphWidth, y: number / columns * Self.glyphHeight, width: Self.glyphWidth, height: Self.glyphHeight,
                    source: Self.glyphs, sourceRowBytes: Self.glyphRowBytes, sourceX: number % 100 * Self.glyphWidth, first: 0xFF101010)
        }
        var letter = Quad(); letter.color = Self.color(0xFF101010)
        letter.destination = rectangle(0, 0, Self.glyphWidth, Self.glyphHeight); letter.source = rectangle(0, 0, Self.glyphWidth, Self.glyphHeight)
        let oneByOne = timeGPU { encoder in
            for number in 0..<glyphCount {
                var one = letter
                one.destination = rectangle(number % columns * Self.glyphWidth, number / columns * Self.glyphHeight, Self.glyphWidth, Self.glyphHeight)
                one.source = rectangle(number % 100 * Self.glyphWidth, 0, Self.glyphWidth, Self.glyphHeight)
                draw(encoder, "glyph", one, letters)
            }
        }
        let glyphProcessors = timeProcessors { execute(glyphCommands) }, glyphMegapixels = Double(glyphCount * Self.glyphWidth * Self.glyphHeight) / 1e6
        report("TintCoverage, \(glyphCount) letters, a draw each", megapixels: glyphMegapixels, glyphProcessors, oneByOne)
        let places = device.makeBuffer(length: glyphCount * 16, options: .storageModeShared)!
        let floats = places.contents().bindMemory(to: Float.self, capacity: glyphCount * 4)
        for number in 0..<glyphCount {
            floats[number * 4] = Float(number % columns * Self.glyphWidth); floats[number * 4 + 1] = Float(number / columns * Self.glyphHeight)
            floats[number * 4 + 2] = Float(number % 100 * Self.glyphWidth); floats[number * 4 + 3] = 0
        }
        func drawLetters(_ encoder: MTLRenderCommandEncoder, count: Int) {
            var all = letter
            encoder.setRenderPipelineState(pipelines["glyphs"]!)
            encoder.setVertexBytes(&all, length: MemoryLayout<Quad>.stride, index: 0)
            encoder.setFragmentBytes(&all, length: MemoryLayout<Quad>.stride, index: 0)
            encoder.setVertexBuffer(places, offset: 0, index: 1)
            encoder.setFragmentTexture(letters, index: 0)
            encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4, instanceCount: count)
        }
        report("TintCoverage, the same letters in one draw", megapixels: glyphMegapixels, glyphProcessors, timeGPU { drawLetters($0, count: glyphCount) })

        // A whole picture of the screen, put together from nothing.
        let windowPlaces = [(300, 200), (1500, 500), (2500, 1100)], windowWidth = 2400, windowHeight = 1600, margin = 48
        var frame: [PrismCommand] = [command(PrismOperationCopy, source: Self.desktopPicture)]
        for (x, y) in windowPlaces {
            frame.append(command(PrismOperationSoftShadow, x: x - margin, y: y - margin + 16, width: windowWidth + 2 * margin, height: windowHeight + 2 * margin, first: 0x60000000, radius: UInt32(margin)))
            frame.append(command(PrismOperationBlend, x: x, y: y, width: windowWidth, height: windowHeight, source: Self.windowPicture, radius: 20))
        }
        frame.append(command(PrismOperationBlend, x: 1760, y: 2700, width: 1600, height: 160, source: Self.clearPicture, radius: 30))
        frame += glyphCommands.prefix(5000)
        let frameMegapixels = frame.reduce(0.0) { $0 + Double($1.destinationWidth) * Double($1.destinationHeight) } / 1e6
        let desktop = surface(at: Self.desktopPicture, width: wide, height: high, rowBytes: Self.rowBytes)!
        func drawFrame(_ encoder: MTLRenderCommandEncoder) {
            draw(encoder, "copy", quad, desktop)
            for (x, y) in windowPlaces {
                var shadow = soft
                shadow.destination = rectangle(x - margin, y - margin + 16, windowWidth + 2 * margin, windowHeight + 2 * margin); shadow.other = SIMD4<Float>(1, Float(margin), 0, 0)
                draw(encoder, "shadow", shadow)
                var body = Quad(); body.destination = rectangle(x, y, windowWidth, windowHeight); body.source = rectangle(0, 0, windowWidth, windowHeight); body.other = SIMD4<Float>(1, 20, 0, 0)
                draw(encoder, "blendRounded", body, window)
            }
            var dock = Quad(); dock.destination = rectangle(1760, 2700, 1600, 160); dock.source = rectangle(0, 0, 1600, 160); dock.other = SIMD4<Float>(1, 30, 0, 0)
            draw(encoder, "blendRounded", dock, clear)
            drawLetters(encoder, count: 5000)
        }
        print("\nThe whole screen put together anew: the desktop's picture, three windows of \(windowWidth) x \(windowHeight) with their shadows, a dock, 5000 letters.\n")
        restoreGlass()
        let frameProcessors = timeProcessors { execute(frame) }, frameGPU = timeGPU(load: .dontCare) { drawFrame($0) }
        report("The whole screen, \(frame.count) commands", megapixels: frameMegapixels, frameProcessors, frameGPU)
        compare("the whole screen")
        if let glassInMemory {
            let inMemory = timeGPU(into: glassInMemory, load: .dontCare) { drawFrame($0) }
            print(String(format: "      the GPU drawing it into the picture in the shared memory instead: %.2f ms there and back, %.2f ms of its work", inMemory.roundTrip, inMemory.gpu))
        }
        // Sixty of them one after another, none waited for but the last.
        let wallStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), processorStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)
        var last: MTLCommandBuffer?
        for _ in 0..<60 {
            autoreleasepool {
                let commands = queue.makeCommandBuffer()!, pass = MTLRenderPassDescriptor()
                pass.colorAttachments[0].texture = target; pass.colorAttachments[0].loadAction = .dontCare; pass.colorAttachments[0].storeAction = .store
                let encoder = commands.makeRenderCommandEncoder(descriptor: pass)!
                drawFrame(encoder)
                encoder.endEncoding()
                commands.commit()
                last = commands
            }
        }
        last?.waitUntilCompleted()
        let wall = Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wallStart) / 1e6, processor = Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processorStart) / 1e6
        print(String(format: "      60 of them without waiting for each: %.2f ms a picture (%.0f a second), %.3f ms of processor time a picture", wall / 60, 60000 / wall, processor / 60))
    }
}

enum MeasureError: Error { case failed(String) }
