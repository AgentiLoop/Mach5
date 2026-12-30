import Foundation
import Mach5Raster
import Metal

/// One of those who draw in space: what they have on the GPU, and the drawing itself.
final class FacetContext {
    private struct Texture { let texture: MTLTexture, format: UInt32, shape: UInt32, slices: Int, samples: Int; var views: [String: MTLTexture] = [:]; var single: MTLTexture?, isSingleNew = false; var isVideo = false }     // single: its samples together, of a canvas that is shown; isSingleNew: as they are now
    private struct Target: Hashable { var name: UInt32, slice: UInt32, level: UInt32 }
    /// What a pass draws into; another one needs another pass.
    private struct Targets: Equatable { var colors: [Target?], depth: Target?, stencil: Target? = nil }        // stencil: only if that is another picture than depth
    /// Draws of which is asked whether anything was seen: each place has a word that is not 0 if so, once `last` is done.
    private struct Count { var places: [(buffer: MTLBuffer, offset: Int)] = []; var last: GPUWork? }
    private struct Clear { var color: MTLClearColor?, depth: Double?, stencil: UInt32? }

    private let renderer: FacetRenderer
    private var textures: [UInt32: Texture] = [:], buffers: [UInt32: MTLBuffer] = [:], programs: [UInt32: FacetProgram] = [:], kernels: [UInt32: FacetKernel] = [:]
    private var nothing: [String: MTLTexture] = [:]     // for textures that are not there
    private var gpu: GPUWork?, pass: MTL4RenderCommandEncoder?, passTargets: Targets?
    /// What draws have in common, and what the GPU has been told of it already.
    private final class State {
        let draw: FacetDrawCommand
        struct Way: Hashable { var formats: [UInt32], samples: Int }
        var pipelines: [Way: MTLRenderPipelineState] = [:], depths: [Int: MTLDepthStencilState] = [:], samplers: [Int: MTLSamplerState] = [:]
        init(_ draw: FacetDrawCommand) { self.draw = draw }
    }
    private var states: [UInt32: State] = [:], setTargets = FacetTargetsCommand()
    private var clears: [Target: Clear] = [:]           // of whole pictures; done when a pass begins
    private var hasResults = false
    private var counts: [UInt32: Count] = [:], nextCount: UInt32 = 0        // nextCount: of the next draw, 0: none
    private var countBuffer: MTLBuffer?, countPlace = 0, passCounts = false, counting: UInt32 = 0       // whether the pass can count, and for whom it does
    private var asked: [(count: Count, place: Int, isAwaited: Bool)] = []
    private var late: GPUWork?          // it may still draw in the guest's memory, and nobody has waited for it
    private var takes: [(from: MTLBuffer, place: Int, count: Int)] = []     // results that are not in the guest's memory yet
    private var ram: MTLBuffer?, ramPlace = 0, aim = 0..<0, over = 0..<0      // all of the guest's memory, and where the work is in it
    private var work: MTLBuffer!, memory = UnsafeMutableRawBufferPointer(start: nil, count: 0)

    init(_ renderer: FacetRenderer) { self.renderer = renderer }

    // MARK: Work

    func run(_ memory: UnsafeMutableRawBufferPointer, commandBytes: Int, ram: MTLBuffer?, ramPlace: Int, aim: Range<Int> = 0..<0, over: Range<Int> = 0..<0, isLater: Bool = false, copy: MTLBuffer? = nil) -> (failed: Int, draws: Int, hasWritten: Bool) {
        if commandBytes == 0 { return (finish() ? 0 : 1, 0, true) }
        self.memory = memory
        self.ram = ram; self.ramPlace = ramPlace; self.aim = aim; self.over = over
        defer { self.memory = UnsafeMutableRawBufferPointer(start: nil, count: 0); work = nil }
        // The guest uses its memory again at once, so the GPU has a copy: of all but the places at the
        // end that results go to.
        guard let copy = copy ?? renderer.device.makeBuffer(bytes: memory.baseAddress!, length: Self.sentBytes(UnsafeRawBufferPointer(memory), commandBytes), options: .storageModeShared) else { return (1, 0, false) }
        work = copy
        var place = 0, failed = 0, draws = 0
        while place + 8 <= commandBytes {
            let bytes = UnsafeRawBufferPointer(start: copy.contents() + place, count: commandBytes - place)
            let kind = bytes.load(as: UInt32.self), size = Int(bytes.load(fromByteOffset: 4, as: UInt32.self)) * 4
            guard size >= 8, size <= bytes.count else { failed += 1; break }
            let own = UnsafeRawBufferPointer(rebasing: bytes[0..<size])
            if !perform(kind, own) { failed += 1 } else if kind == FacetDraw.rawValue || kind == FacetCapture.rawValue || kind == FacetDrawState.rawValue { draws += 1 }
            place += size
        }
        endPass()
        let hasWritten = hasResults, hasAnswered = !asked.isEmpty
        hasResults = false
        if let gpu {
            renderer.room.wait()
            let room = renderer.room
            gpu.commit { _ in room.signal() }
            if hasWritten && isLater && takes.isEmpty { finish(); late = gpu } else if hasWritten {
                if !gpu.wait() { failed += 1 }
                for take in takes { memcpy(memory.baseAddress! + take.place, take.from.contents(), take.count) }
            }
        }
        for one in asked {
            if let last = one.count.last {
                guard one.isAwaited || last.isOver else { memory.storeBytes(of: 2, toByteOffset: one.place, as: UInt32.self); continue }
                if !last.wait() { failed += 1 }
            }
            let isSeen = one.count.places.contains { $0.buffer.contents().load(fromByteOffset: $0.offset, as: UInt64.self) != 0 }
            memory.storeBytes(of: isSeen ? 1 : 0, toByteOffset: one.place, as: UInt32.self)
        }
        gpu = nil
        if hasWritten && (!isLater || !takes.isEmpty) && !finishVideo() { failed += 1 }
        takes = []; asked = []
        return (failed, draws, hasWritten || hasAnswered)
    }

    /// Until all deferred results and video conversions are done. Whether they went well.
    @discardableResult func finish() -> Bool {
        let good = late?.wait() ?? true
        late = nil
        return finishVideo() && good
    }

    private func finishVideo() -> Bool {
        for conversion in videoWork { if !conversion.wait() { videoFailed = true } }
        videoWork.removeAll()
        return !videoFailed
    }

    /// Where the GPU puts a result: straight into the guest's memory, which is the GPU's as well.
    private func result(_ place: UInt32, _ count: Int) -> (buffer: MTLBuffer, offset: Int)? {
        hasResults = true
        if let ram { return (ram, ramPlace + Int(place)) }
        guard let buffer = renderer.device.makeBuffer(length: count, options: .storageModeShared) else { return nil }
        takes.append((buffer, Int(place), count))
        return (buffer, 0)
    }

    /// All of it, if nothing in it is written any more: then the guest can go on as soon as this is there. On any thread.
    static func taken(_ memory: UnsafeMutableRawBufferPointer, commandBytes: Int, _ renderer: FacetRenderer) -> MTLBuffer? {
        guard commandBytes > 0, sentBytes(UnsafeRawBufferPointer(memory), commandBytes) == memory.count else { return nil }
        return renderer.device.makeBuffer(bytes: memory.baseAddress!, length: memory.count, options: .storageModeShared)
    }

    private static func sentBytes(_ memory: UnsafeRawBufferPointer, _ commandBytes: Int) -> Int {
        var place = 0, end = memory.count
        while place + 8 <= commandBytes {
            let kind = memory.load(fromByteOffset: place, as: UInt32.self), size = Int(memory.load(fromByteOffset: place + 4, as: UInt32.self)) * 4
            guard size >= 8, place + size <= commandBytes else { break }
            if kind == FacetTakeTexels.rawValue || kind == FacetTakePicture.rawValue || kind == FacetTakeBuffer.rawValue || kind == FacetTakeCount.rawValue { end = min(end, Int(memory.load(fromByteOffset: place + size - 4, as: UInt32.self))) }
            if (kind == FacetShowCanvas.rawValue && size == MemoryLayout<FacetCanvasCommand>.size) || (kind == FacetShowLayers.rawValue && size == MemoryLayout<FacetLayersCommand>.size), memory.load(fromByteOffset: place + size - 8, as: UInt32.self) == 0 { end = min(end, Int(memory.load(fromByteOffset: place + size - 4, as: UInt32.self))) }
            place += size
        }
        return max(end, commandBytes)
    }

    private func perform(_ kind: UInt32, _ bytes: UnsafeRawBufferPointer) -> Bool {
        func command<Command>(_ type: Command.Type) -> Command? { bytes.count == MemoryLayout<Command>.size ? bytes.load(as: type) : nil }
        switch FacetCommand(kind) {
        case FacetMakeTexture: return command(FacetTextureCommand.self).map(makeTexture) ?? false
        case FacetForgetTexture: return command(FacetForgetCommand.self).map { textures[$0.name] = nil; let name = $0.name; clears = clears.filter { $0.key.name != name }; return true } ?? false
        case FacetPutTexels: return command(FacetTexelsCommand.self).map(putTexels) ?? false
        case FacetTakeTexels: return command(FacetTexelsCommand.self).map(takeTexels) ?? false
        case FacetPutBuffer: return command(FacetBufferCommand.self).map(putBuffer) ?? false
        case FacetForgetBuffer: return command(FacetForgetCommand.self).map { buffers[$0.name] = nil; return true } ?? false
        case FacetMakeProgram: return command(FacetProgramCommand.self).map { programs[$0.name] = FacetProgram($0, work: UnsafeRawBufferPointer(start: work.contents(), count: work.length)); return programs[$0.name] != nil } ?? false
        case FacetForgetProgram: return command(FacetForgetCommand.self).map { programs[$0.name] = nil; kernels[$0.name] = nil; return true } ?? false
        case FacetTakeBuffer: return command(FacetTakeBufferCommand.self).map(takeBuffer) ?? false
        case FacetMakeKernel: return command(FacetKernelCommand.self).map { kernels[$0.name] = FacetKernel($0, work: UnsafeRawBufferPointer(start: work.contents(), count: work.length), renderer); return kernels[$0.name] != nil } ?? false
        case FacetCompute: return command(FacetComputeCommand.self).map(compute) ?? false
        case FacetMakeState: return command(FacetStateCommand.self).map { states[$0.name] = State($0.draw); return true } ?? false
        case FacetForgetState: return command(FacetForgetCommand.self).map { states[$0.name] = nil; return true } ?? false
        case FacetSetTargets: return command(FacetTargetsCommand.self).map { setTargets = $0; return true } ?? false
        case FacetDrawState: return command(FacetDrawStateCommand.self).map(drawState) ?? false
        case FacetCapture: return command(FacetCaptureCommand.self).map(capture) ?? false
        case FacetClear: return command(FacetClearCommand.self).map(clear) ?? false
        case FacetDraw: defer { nextCount = 0 }; return command(FacetDrawCommand.self).map(draw) ?? false
        case FacetCountNext: return command(FacetForgetCommand.self).map { nextCount = $0.name; if $0.name != 0 && counts[$0.name] == nil { counts[$0.name] = Count() }; return $0.name != 0 } ?? false
        case FacetTakeCount: return command(FacetTakeCountCommand.self).map(takeCount) ?? false
        case FacetForgetCount: return command(FacetForgetCommand.self).map { counts[$0.name] = nil; if counting == $0.name { counting = .max }; return true } ?? false      // the next one with this name is another
        case FacetTakePicture: return command(FacetPictureCommand.self).map(takePicture) ?? false
        case FacetShowCanvas: return command(FacetCanvasCommand.self).map(showCanvas) ?? false
        case FacetShowLayers: return command(FacetLayersCommand.self).map(showLayers) ?? false
        default: return false
        }
    }

    private func gpuWork() -> GPUWork? {
        if gpu == nil { gpu = renderer.board.makeWork(); if let work { gpu?.use(work) } }
        return gpu
    }

    /// The small programs that make a picture's words: what they look at, what they are told, and where it goes.
    private func dispatch(_ name: String, _ from: [MTLTexture], bases: [MTLTexture]? = nil, told: [(index: Int, bytes: UnsafeRawBufferPointer)], reads address: UInt64? = nil, to result: (buffer: MTLBuffer, offset: Int), width: Int, height: Int) -> Bool {
        guard let kernel = renderer.kernel(name), let gpu = gpuWork(), let compute = gpu.compute() else { return false }
        compute.setComputePipelineState(kernel)
        for (index, texture) in from.enumerated() { gpu.keep(texture); gpu.kernels.setTexture(texture.gpuResourceID, index: index) }
        for base in bases ?? from { gpu.use(base) }
        for one in told { gpu.kernels.setAddress(gpu.bytes(one.bytes.baseAddress!, one.bytes.count), index: one.index) }
        if result.buffer !== ram { gpu.use(result.buffer) }
        gpu.kernels.setAddress(result.buffer.gpuAddress + UInt64(result.offset), index: 1)
        if let address { gpu.kernels.setAddress(address, index: 3) }
        compute.dispatchThreads(threadsPerGrid: MTLSize(width: width, height: height, depth: 1), threadsPerThreadgroup: MTLSize(width: 32, height: 8, depth: 1))
        compute.endEncoding()
        return true
    }

    private func isInside(_ place: UInt32, _ count: Int, isTaken: Bool = false) -> Bool { count >= 0 && Int(place) + count <= (isTaken ? memory.count : work.length) }

    // MARK: Buffers

    private func putBuffer(_ command: FacetBufferCommand) -> Bool {
        let count = Int(command.byteCount)
        guard command.name != 0, command.size > 0, command.size <= 1 << 30, isInside(command.place, count), Int(command.offset) + count <= Int(command.size) else { return false }
        // Something may still be drawn with what was there: what comes is always a new one.
        if command.offset == 0 || buffers[command.name]?.length != Int(command.size) { buffers[command.name] = renderer.device.makeBuffer(length: Int(command.size), options: .storageModeShared) }
        guard let buffer = buffers[command.name] else { return false }
        memcpy(buffer.contents() + Int(command.offset), work.contents() + Int(command.place), count)
        return true
    }

    private func takeBuffer(_ command: FacetTakeBufferCommand) -> Bool {
        let count = Int(command.byteCount)
        guard let buffer = buffers[command.name], count > 0, Int(command.offset) + count <= buffer.length, isInside(command.place, count, isTaken: true) else { return false }
        endPass()
        guard let to = result(command.place, count), let gpu = gpuWork(), let encoder = gpu.compute() else { return false }
        gpu.use(buffer)
        if to.buffer !== ram { gpu.use(to.buffer) }
        encoder.copy(sourceBuffer: buffer, sourceOffset: Int(command.offset), destinationBuffer: to.buffer, destinationOffset: to.offset, size: count)
        encoder.endEncoding()
        return true
    }

    // MARK: Whether something is seen

    private func takeCount(_ command: FacetTakeCountCommand) -> Bool {
        guard let count = counts[command.name], command.place & 3 == 0, isInside(command.place, 4, isTaken: true) else { return false }
        asked.append((count, Int(command.place), command.isAwaited != 0))       // answered when all of the run is on its way
        return true
    }

    private static let countBytes = 1 << 16
    /// So that there is a place for one more. The GPU only adds to what is there, so each place is used once.
    private func makeCountPlace() -> Bool {
        if countBuffer != nil && countPlace + 8 <= Self.countBytes { return true }
        if passCounts { endPass() }
        guard let made = renderer.device.makeBuffer(length: Self.countBytes, options: .storageModeShared) else { return false }
        memset(made.contents(), 0, Self.countBytes)
        countBuffer = made; countPlace = 0
        return true
    }

    /// What is drawn from now on in the pass is for this one; 0: for nobody.
    private func count(_ pass: MTL4RenderCommandEncoder, for name: UInt32) {
        if name != counting {
            if name != 0, let countBuffer {
                pass.setVisibilityResultMode(.boolean, offset: countPlace)
                counts[name]?.places.append((countBuffer, countPlace))
                countPlace += 8
            } else { pass.setVisibilityResultMode(.disabled, offset: 0) }
            counting = name
        }
        if name != 0 { counts[name]?.last = gpu }
    }

    // MARK: Calculating

    private func compute(_ command: FacetComputeCommand) -> Bool {
        let counts = [command.counts.0, command.counts.1, command.counts.2]
        guard let kernel = kernels[command.program], counts.allSatisfy({ $0 >= 1 && $0 <= 65535 }), command.uniforms % 4 == 0, command.same % 4 == 0,
              isInside(command.uniforms, kernel.uniformCount * 4), isInside(command.same, kernel.sameCount * 4) else { return false }
        endPass()
        let storages = withUnsafeBytes(of: command.storages) { Array($0.bindMemory(to: FacetStorage.self)) }, textures = withUnsafeBytes(of: command.textures) { Array($0.bindMemory(to: FacetTexture.self)) }
        var told = counts, memories: [(MTLBuffer, Int)?] = []
        for storage in storages.prefix(kernel.storageCount) {
            guard storage.buffer != 0 else { told.append(0); memories.append(nil); continue }
            guard let buffer = buffers[storage.buffer], storage.offset % 4 == 0, Int(storage.offset) + Int(storage.byteCount) <= buffer.length else { return false }
            told.append(storage.byteCount / 4); memories.append((buffer, Int(storage.offset)))
        }
        let images = withUnsafeBytes(of: command.images) { Array($0.bindMemory(to: FacetImage.self)) }
        var looked: [(index: Int, texture: MTLTexture, sampler: MTLSamplerState?)] = []
        for (index, unit) in kernel.units {
            if index >= FacetProgram.firstImage {
                let image = images[index - FacetProgram.firstImage]
                applyClears(of: image.name)
                guard let texture = self.image(image, unit) else { return false }
                looked.append((index, texture, nil))
                continue
            }
            applyClears(of: textures[index].name)
            guard let texture = lookedAt(textures[index], unit), let sampler = renderer.sampler(textures[index], isCompared: unit.isCompared) else { return false }
            looked.append((index, texture, sampler))
        }
        guard let gpu = gpuWork(), let encoder = gpu.compute() else { return false }
        gpu.keep(kernel.pipeline)
        encoder.setComputePipelineState(kernel.pipeline)
        gpu.kernels.setAddress(work.gpuAddress + UInt64(command.uniforms), index: 0)
        gpu.kernels.setAddress(work.gpuAddress + UInt64(command.same), index: 1)
        let numbers = gpu.bytes(told, told.count * 4)
        gpu.kernels.setAddress(numbers, index: 2)
        for (index, memory) in memories.enumerated() {
            guard let (buffer, offset) = memory else { gpu.kernels.setAddress(numbers, index: index + 3); continue }     // it has no words, so nobody goes there
            gpu.use(buffer)
            gpu.kernels.setAddress(buffer.gpuAddress + UInt64(offset), index: index + 3)
        }
        for one in looked {
            gpu.keep(one.texture); gpu.use(one.texture.parent ?? one.texture)
            gpu.kernels.setTexture(one.texture.gpuResourceID, index: one.index)
            if let sampler = one.sampler { gpu.keep(sampler); gpu.kernels.setSamplerState(sampler.gpuResourceID, index: one.index) }
        }
        encoder.dispatchThreadgroups(threadgroupsPerGrid: MTLSize(width: Int(counts[0]), height: Int(counts[1]), depth: Int(counts[2])), threadsPerThreadgroup: kernel.groupSize)
        encoder.endEncoding()
        return true
    }

    /// What corners make goes into buffers.
    private func capture(_ command: FacetCaptureCommand) -> Bool {
        let (count, copies) = (Int(command.count), Int(command.copies))
        guard let program = programs[command.program], count > 0, copies > 0, count <= 1 << 28, copies <= 1 << 28, count * copies <= 1 << 28, command.uniforms % 4 == 0, command.same % 4 == 0,
              isInside(command.uniforms, Int(program.corner.shader.uniformCount) * 4 + 4), isInside(command.same, Int(program.corner.shader.sameCount) * 4 + 4) else { return false }
        let list = withUnsafeBytes(of: command.attributes) { Array($0.bindMemory(to: FacetAttribute.self)) }, textures = withUnsafeBytes(of: command.textures) { Array($0.bindMemory(to: FacetTexture.self)) }
        let parts = withUnsafeBytes(of: command.parts) { Array($0.bindMemory(to: FacetStorage.self)) }, partWords = withUnsafeBytes(of: command.partWords) { $0.bindMemory(to: UInt32.self).map(Int.init) }
        guard let (kept, attributeBuffers) = attributes(list, program), let pipeline = program.capture(list, outputs: withUnsafeBytes(of: command.outputs) { Array($0.bindMemory(to: Int32.self)) }, partWords: partWords, renderer) else { return false }
        var aims: [(index: Int, buffer: MTLBuffer, offset: Int)] = []
        for (index, words) in partWords.enumerated() where words > 0 {
            guard let buffer = buffers[parts[index].buffer], parts[index].offset % 4 == 0, Int(parts[index].byteCount) == count * copies * words * 4, Int(parts[index].offset) + Int(parts[index].byteCount) <= buffer.length else { return false }
            aims.append((index, buffer, Int(parts[index].offset)))
        }
        endPass()
        var looked: [(index: Int, texture: MTLTexture, sampler: MTLSamplerState)] = []
        for (index, unit) in program.units[0] {
            applyClears(of: textures[index].name)
            guard let texture = lookedAt(textures[index], unit), let sampler = renderer.sampler(textures[index], isCompared: unit.isCompared) else { return false }
            looked.append((index, texture, sampler))
        }
        guard let gpu = gpuWork(), let encoder = gpu.compute() else { return false }
        gpu.keep(pipeline)
        encoder.setComputePipelineState(pipeline)
        gpu.kernels.setAddress(work.gpuAddress + UInt64(command.uniforms), index: 0)
        gpu.kernels.setAddress(work.gpuAddress + UInt64(command.same), index: 1)
        gpu.kernels.setAddress(gpu.bytes(kept, kept.count * MemoryLayout<Attribute>.stride), index: 2)
        gpu.kernels.setAddress(gpu.bytes([command.first, command.count], 8), index: 3)
        for (index, buffer) in attributeBuffers { gpu.use(buffer); gpu.kernels.setAddress(buffer.gpuAddress, index: index) }
        for aim in aims { gpu.use(aim.buffer); gpu.kernels.setAddress(aim.buffer.gpuAddress + UInt64(aim.offset), index: FacetProgram.firstPart + aim.index) }
        for one in looked {
            gpu.keep(one.texture); gpu.use(one.texture.parent ?? one.texture); gpu.keep(one.sampler)
            gpu.kernels.setTexture(one.texture.gpuResourceID, index: one.index); gpu.kernels.setSamplerState(one.sampler.gpuResourceID, index: one.index)
        }
        encoder.dispatchThreads(threadsPerGrid: MTLSize(width: count * copies, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: min(64, pipeline.maxTotalThreadsPerThreadgroup), height: 1, depth: 1))
        encoder.endEncoding()
        return true
    }

    // MARK: Textures

    enum VideoMatrix { case bt601, bt709 }
    private var videoPipeline: MTLComputePipelineState?
    private var videoWork: [GPUWork] = []
    private var videoFailed = false
    private static let videoSource = """
    #include <metal_stdlib>
    using namespace metal;
    kernel void go(texture2d<float, access::read> y [[texture(0)]],
                   texture2d<float, access::read> uv [[texture(1)]],
                   texture2d<float, access::write> out [[texture(2)]],
                   constant float2 &weights [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {
        if (at.x >= out.get_width() || at.y >= out.get_height()) return;
        float luma = (y.read(at).r * 255.0 - 16.0) / 219.0;
        float2 chroma = (uv.read(at / 2).rg * 255.0 - 128.0) / 224.0;
        float kr = weights.x, kb = weights.y, kg = 1.0 - kr - kb;
        float red = luma + 2.0 * (1.0 - kr) * chroma.y;
        float blue = luma + 2.0 * (1.0 - kb) * chroma.x;
        float green = luma - 2.0 * kb * (1.0 - kb) / kg * chroma.x
                           - 2.0 * kr * (1.0 - kr) / kg * chroma.y;
        out.write(float4(saturate(float3(red, green, blue)), 1.0), uint2(at.x, out.get_height() - 1 - at.y));
    }
    """

    /// Between command batches, on Facet's queue. SDR video-range NV12 only; the caller resolves the matrix.
    /// Conversion stays on the GPU; normal Facet commands can then scale and composite the named texture.
    /// True means submitted, not completed. Finish drains conversions; a GPU failure requires a new context.
    func importVideo(_ frame: VideoFrameTextures, name: UInt32, matrix: VideoMatrix) -> Bool {
        let width = frame.luma.width, height = frame.luma.height
        guard name != 0, gpu == nil, pass == nil, (1...8192).contains(width), (1...8192).contains(height),
              frame.luma.device.registryID == renderer.device.registryID,
              frame.chroma.device.registryID == renderer.device.registryID else { return false }
        while let first = videoWork.first, first.isOver || videoWork.count >= 8 {
            if !first.wait() { videoFailed = true }
            videoWork.removeFirst()
        }
        guard !videoFailed else { return false }
        if videoPipeline == nil, let function = renderer.function(Self.videoSource) { videoPipeline = renderer.board.pipelines.compute(function) }
        guard let pipeline = videoPipeline else { return false }
        let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: width, height: height, mipmapped: false)
        description.storageMode = .private
        description.usage = [.shaderRead, .shaderWrite, .renderTarget, .pixelFormatView]
        guard let texture = renderer.device.makeTexture(descriptor: description), let conversion = renderer.board.makeWork(),
              let encoder = conversion.compute() else { return false }
        conversion.keep(frame); conversion.keep(pipeline)
        conversion.use(frame.luma); conversion.use(frame.chroma); conversion.use(texture)
        encoder.setComputePipelineState(pipeline)
        conversion.kernels.setTexture(frame.luma.gpuResourceID, index: 0)
        conversion.kernels.setTexture(frame.chroma.gpuResourceID, index: 1)
        conversion.kernels.setTexture(texture.gpuResourceID, index: 2)
        var weights = matrix == .bt709 ? SIMD2<Float>(0.2126, 0.0722) : SIMD2<Float>(0.299, 0.114)
        conversion.kernels.setAddress(conversion.bytes(&weights, MemoryLayout.size(ofValue: weights)), index: 0)
        encoder.dispatchThreads(threadsPerGrid: MTLSize(width: width, height: height, depth: 1), threadsPerThreadgroup: MTLSize(width: 16, height: 16, depth: 1))
        encoder.endEncoding()
        renderer.room.wait()
        let room = renderer.room
        conversion.commit { _ in room.signal() }
        videoWork.append(conversion)
        clears = clears.filter { $0.key.name != name }
        textures[name] = Texture(texture: texture, format: FacetBytes.rawValue, shape: 0, slices: 1, samples: 1, isVideo: true)
        return true
    }

    /// Move a finished video frame, not a shared writable alias. Called only between batches.
    func exportVideo(_ name: UInt32) -> MTLTexture? {
        guard gpu == nil, pass == nil, let texture = textures[name], texture.isVideo,
              !clears.keys.contains(where: { $0.name == name }), finish() else { return nil }
        textures[name] = nil
        return texture.texture
    }

    /// The sender has already waited for conversion. Adoption itself has no GPU wait.
    func adoptVideo(_ texture: MTLTexture, name: UInt32) -> Bool {
        guard name != 0, textures[name] == nil, gpu == nil, pass == nil,
              texture.device.registryID == renderer.device.registryID else { return false }
        textures[name] = Texture(texture: texture, format: FacetBytes.rawValue, shape: 0, slices: 1, samples: 1, isVideo: true)
        return true
    }

    private static func metalFormat(_ format: UInt32) -> MTLPixelFormat? {        switch FacetFormat(format) {
        case FacetBytes: return .rgba8Unorm
        case FacetCurvedBytes: return .rgba8Unorm_srgb
        case FacetFloats: return .rgba32Float
        case FacetWholes: return .rgba32Sint
        case FacetDepth: return .depth32Float
        case FacetDepthStencil: return .depth32Float_stencil8
        default: return nil
        }
    }
    private static func isDepth(_ format: UInt32) -> Bool { format == FacetDepth.rawValue || format == FacetDepthStencil.rawValue }
    private static func texelBytes(_ format: UInt32) -> Int { format == FacetFloats.rawValue || format == FacetWholes.rawValue ? 16 : 4 }

    private func makeTexture(_ command: FacetTextureCommand) -> Bool {
        let (width, height, depth, levels) = (Int(command.width), Int(command.height), Int(command.depth), Int(command.levels))
        guard command.name != 0, let format = Self.metalFormat(command.format), (0...3).contains(command.shape), (1...8192).contains(width), (1...8192).contains(height), (1...2048).contains(depth),
              (1...15).contains(levels), 1 << (levels - 1) <= max(width, height, command.shape == 2 ? depth : 1), command.samples == 1 || (command.samples == 4 && command.shape == 0 && levels == 1),
              command.shape != 0 || depth == 1, command.shape != 1 || (width == height && depth == 1), command.shape != 2 || !Self.isDepth(command.format) else { return false }
        let bytes = width * height * depth * Int(command.samples) * Self.texelBytes(command.format) * (command.shape == 1 ? 6 : 1)
        guard bytes <= 1 << 30 else { return false }
        let description = MTLTextureDescriptor()
        description.pixelFormat = format
        description.textureType = command.samples > 1 ? .type2DMultisample : [.type2D, .typeCube, .type3D, .type2DArray][Int(command.shape)]
        description.width = width; description.height = height
        if command.shape == 2 { description.depth = depth }
        if command.shape == 3 { description.arrayLength = depth }
        description.mipmapLevelCount = levels
        description.sampleCount = Int(command.samples)
        description.storageMode = .private
        description.usage = [.shaderRead, .renderTarget, .pixelFormatView]
        if command.isWritten != 0 { guard !Self.isDepth(command.format), command.samples == 1 else { return false }; description.usage.insert(.shaderWrite) }
        guard let texture = renderer.device.makeTexture(descriptor: description) else { return false }
        clears = clears.filter { $0.key.name != command.name }
        textures[command.name] = Texture(texture: texture, format: command.format, shape: command.shape, slices: command.shape == 1 ? 6 : command.shape == 0 ? 1 : depth, samples: Int(command.samples))
        return true
    }

    /// The rows of a level that a command is about: of all its bytes, where the stencils are.
    private struct Rows { let texture: Texture, width: Int, first: Int, count: Int, bytes: Int, stencilPlace: Int, stencilBytes: Int }
    private func rows(_ command: FacetTexelsCommand, isTaken: Bool = false) -> Rows? {
        guard let texture = textures[command.name], command.level < texture.texture.mipmapLevelCount, command.place & 15 == 0 else { return nil }
        let level = Int(command.level), width = max(1, texture.texture.width >> level), height = max(1, texture.texture.height >> level)
        let slices = texture.shape == 2 ? max(1, texture.slices >> level) : texture.slices
        guard command.slice < slices, command.rowCount > 0, Int(command.firstRow) + Int(command.rowCount) <= height else { return nil }
        let texels = width * Int(command.rowCount) * texture.samples, bytes = texels * Self.texelBytes(texture.format), stencils = texture.format == FacetDepthStencil.rawValue ? texels : 0
        guard isInside(command.place, bytes + stencils, isTaken: isTaken) else { return nil }
        return Rows(texture: texture, width: width, first: Int(command.firstRow), count: Int(command.rowCount), bytes: bytes, stencilPlace: bytes, stencilBytes: stencils)
    }

    private struct Part { var width: UInt32, first: UInt32, samples: UInt32, stencils: UInt32 }

    private func putTexels(_ command: FacetTexelsCommand) -> Bool {
        guard let rows = rows(command) else { return false }
        let texture = rows.texture, target = Target(name: command.name, slice: command.slice, level: command.level)
        if texture.samples > 1 { // only a pass gets at single samples
            guard let pass = beginPass(Self.isDepth(texture.format) ? Targets(colors: [], depth: target) : Targets(colors: [target], depth: nil)), let gpu else { return false }
            let name = [FacetBytes.rawValue: "putBytes", FacetCurvedBytes.rawValue: "putCurved", FacetFloats.rawValue: "putFloats", FacetWholes.rawValue: "putWholes", FacetDepth.rawValue: "putDepths", FacetDepthStencil.rawValue: "putStencils"][texture.format]!
            guard let pipeline = renderer.pipeline(name, format: texture.texture.pixelFormat, samples: texture.samples) else { return false }
            var part = Part(width: UInt32(rows.width), first: command.firstRow, samples: UInt32(texture.samples), stencils: UInt32(rows.stencilPlace)), depth: Float = 0
            let replace = FacetStencil(function: 0x207, reference: 0, reads: 255, writes: 255, fails: 0x1E01, depthFails: 0x1E01, passes: 0x1E01)
            count(pass, for: 0)
            pass.setRenderPipelineState(pipeline)
            setWhole(pass, texture, level: 0)
            pass.setScissorRect(MTLScissorRect(x: 0, y: rows.first, width: rows.width, height: rows.count))
            pass.setCullMode(.none); pass.setDepthBias(0, slopeScale: 0, clamp: 0)
            if Self.isDepth(texture.format), let state = renderer.depthState(function: 0x207, writes: true, stencils: rows.stencilBytes > 0 ? (replace, replace) : nil) { pass.setDepthStencilState(state) }
            gpu.corners.setAddress(gpu.bytes(&depth, 4), index: 0)
            gpu.pixels.setAddress(gpu.bytes(&part, MemoryLayout<Part>.size), index: 0)
            gpu.pixels.setAddress(work.gpuAddress + UInt64(command.place), index: 1)
            pass.drawPrimitives(primitiveType: .triangle, vertexStart: 0, vertexCount: 3)
            return true
        }
        applyClear(target)
        endPass()
        guard let gpu = gpuWork(), let blit = gpu.compute() else { return false }
        gpu.use(texture.texture)
        copy(rows, command, blit, buffer: work, place: Int(command.place), isTaken: false)
        blit.endEncoding()
        return true
    }

    private func copy(_ rows: Rows, _ command: FacetTexelsCommand, _ blit: MTL4ComputeCommandEncoder, buffer: MTLBuffer, place: Int, isTaken: Bool) {
        let texture = rows.texture, isDeep = texture.shape == 2, size = MTLSize(width: rows.width, height: rows.count, depth: 1), slice = isDeep ? 0 : Int(command.slice)
        let origin = MTLOrigin(x: 0, y: rows.first, z: isDeep ? Int(command.slice) : 0), texel = Self.texelBytes(texture.format)
        func one(_ options: MTLBlitOption, _ place: Int, _ texel: Int) {
            if isTaken { blit.copy(sourceTexture: texture.texture, sourceSlice: slice, sourceLevel: Int(command.level), sourceOrigin: origin, sourceSize: size, destinationBuffer: buffer, destinationOffset: place, destinationBytesPerRow: rows.width * texel, destinationBytesPerImage: rows.width * texel * rows.count, options: options) }
            else { blit.copy(sourceBuffer: buffer, sourceOffset: place, sourceBytesPerRow: rows.width * texel, sourceBytesPerImage: rows.width * texel * rows.count, sourceSize: size, destinationTexture: texture.texture, destinationSlice: slice, destinationLevel: Int(command.level), destinationOrigin: origin, options: options) }
        }
        if rows.stencilBytes > 0 { one(.depthFromDepthStencil, place, 4); one(.stencilFromDepthStencil, place + rows.stencilPlace, 1) } else { one([], place, texel) }
    }

    private func takeTexels(_ command: FacetTexelsCommand) -> Bool {
        guard let rows = rows(command, isTaken: true), let result = result(command.place, rows.bytes + rows.stencilBytes) else { return false }
        let texture = rows.texture
        applyClear(Target(name: command.name, slice: command.slice, level: command.level))
        endPass()
        if texture.samples > 1 {
            var part = Part(width: UInt32(rows.width), first: command.firstRow, samples: UInt32(texture.samples), stencils: UInt32(rows.stencilPlace))
            func take(_ name: String, _ from: MTLTexture) -> Bool {
                withUnsafeBytes(of: &part) { dispatch(name, [from], bases: [texture.texture], told: [(0, $0)], to: result, width: rows.width, height: rows.count) }
            }
            if texture.format == FacetCurvedBytes.rawValue { guard let plain = view(command.name, "plain", { $0.makeTextureView(pixelFormat: .rgba8Unorm) }), take("takeBytes", plain) else { return false } }
            else if !take(Self.isDepth(texture.format) ? "takeDepths" : texture.format == FacetFloats.rawValue ? "takeFloats" : texture.format == FacetWholes.rawValue ? "takeWholes" : "takeBytes", texture.texture) { return false }
            if rows.stencilBytes > 0 { guard let stencils = view(command.name, "stencils", { $0.makeTextureView(pixelFormat: .x32_stencil8) }), take("takeStencils", stencils) else { return false } }
        } else {
            guard let gpu = gpuWork(), let blit = gpu.compute() else { return false }
            gpu.use(texture.texture)
            if result.buffer !== ram { gpu.use(result.buffer) }
            copy(rows, command, blit, buffer: result.buffer, place: result.offset, isTaken: true)
            blit.endEncoding()
        }
        return true
    }

    private func view(_ name: UInt32, _ key: String, _ make: (MTLTexture) -> MTLTexture?) -> MTLTexture? {
        if let known = textures[name]?.views[key] { return known }
        guard let texture = textures[name]?.texture, let made = make(texture) else { return nil }
        textures[name]?.views[key] = made
        return made
    }

    private func takePicture(_ command: FacetPictureCommand) -> Bool {
        guard let texture = textures[command.name], texture.shape == 0, texture.format == FacetBytes.rawValue, command.place & 3 == 0, (1...8192).contains(command.width), (1...8192).contains(command.height),
              command.rowCount > 0, Int(command.firstRow) + Int(command.rowCount) <= Int(command.height) else { return false }
        let width = Int(command.width), rowCount = Int(command.rowCount), bytes = width * rowCount * 4
        guard isInside(command.place, bytes, isTaken: true), let result = result(command.place, bytes) else { return false }
        applyClear(Target(name: command.name, slice: 0, level: 0))
        endPass()
        let how: [UInt32] = [UInt32(texture.texture.width), UInt32(texture.texture.height), UInt32(texture.samples), command.hasAlpha, command.isWeakened, command.width, command.height, command.firstRow]
        return how.withUnsafeBytes { dispatch(texture.samples > 1 ? "showSamples" : "showPlain", [texture.texture], told: [(0, $0)], to: result, width: width, height: rowCount) }
    }

    private func showCanvas(_ command: FacetCanvasCommand) -> Bool {
        let (width, height, row) = (Int(command.width), Int(command.height), Int(command.rowPixels))
        guard let texture = textures[command.name], texture.shape == 0, texture.format == FacetBytes.rawValue, (1...8192).contains(width), (1...8192).contains(height), (width...16384).contains(row), (1...8192).contains(command.shownWidth), (1...8192).contains(command.shownHeight), command.place & 3 == 0 else { return false }
        let isWhole = command.ground == 0       // only a color is behind it
        if isWhole {
            guard command.hasAlpha == 0 || command.isWeakened != 0, command.canvasPlace.0 >= 0, command.canvasPlace.1 >= 0, Int(command.canvasPlace.0) + width <= Int(command.shownWidth), Int(command.canvasPlace.1) + height <= Int(command.shownHeight),
                  command.clip.0 <= 0, command.clip.1 <= 0, Int(command.clip.2) >= width, Int(command.clip.3) >= height, texture.texture.width <= Int(command.shownWidth), texture.texture.height <= Int(command.shownHeight) else { return false }
        }
        let ground = isWhole ? texture : textures[command.ground]
        guard let ground, isWhole || (ground.shape == 0 && ground.samples == 1 && ground.format == FacetBytes.rawValue &&
              command.groundPlace.0 >= 0 && command.groundPlace.1 >= 0 && Int(command.groundPlace.0) + width <= ground.texture.width && Int(command.groundPlace.1) + height <= ground.texture.height) else { return false }
        let bytes = (row * (height - 1) + width) * 4, target: (buffer: MTLBuffer, offset: Int)
        if command.isAim != 0 {
            guard let ram, Int(command.place) + bytes <= aim.count else { return false }
            hasResults = true
            target = (ram, aim.lowerBound + Int(command.place))
        } else {
            guard isInside(command.place, bytes, isTaken: true), let result = result(command.place, bytes) else { return false }
            target = result
        }
        let overRow = Int(command.overRow)
        if overRow != 0 { guard let ram, command.isAim != 0, (width...16384).contains(overRow), command.overPlace & 3 == 0, Int(command.overPlace) + (overRow * (height - 1) + width) * 4 <= over.count, ram.length >= over.upperBound else { return false } }
        let overAddress = overRow == 0 ? target.buffer.gpuAddress : target.buffer.gpuAddress + UInt64(over.lowerBound + Int(command.overPlace))
        applyClears(of: command.name); applyClears(of: command.ground)
        if isWhole {
            guard let single = singleColors(command.name, isLast: command.isLast != 0) else { return false }
            return withUnsafeBytes(of: command) { dispatch("showCanvasWhole", [single], told: [(2, $0)], reads: overAddress, to: target, width: width, height: height) }
        }
        if command.hasAlpha == 0 || command.isWeakened != 0, texture.texture.width <= Int(command.shownWidth), texture.texture.height <= Int(command.shownHeight) {
            guard let single = singleColors(command.name, isLast: command.isLast != 0) else { return false }
            return withUnsafeBytes(of: command) { dispatch("showCanvasSmooth", [single, ground.texture], told: [(2, $0)], reads: overAddress, to: target, width: width, height: height) }
        }
        endPass()
        let how: [UInt32] = [UInt32(texture.texture.width), UInt32(texture.texture.height), UInt32(texture.samples), command.hasAlpha, command.isWeakened, command.shownWidth, command.shownHeight, 0]
        return withUnsafeBytes(of: command) { own in how.withUnsafeBytes { dispatch(texture.samples > 1 ? "showCanvasSamples" : "showCanvasPlain", [texture.texture, ground.texture], told: [(0, $0), (2, own)], reads: overAddress, to: target, width: width, height: height) } }
    }

    private func showLayers(_ command: FacetLayersCommand) -> Bool {
        func picture(_ name: UInt32) -> MTLTexture? { textures[name].flatMap { $0.shape == 0 && $0.samples == 1 && $0.format == FacetBytes.rawValue ? $0.texture : nil } }
        let (width, height, row) = (Int(command.width), Int(command.height), Int(command.rowPixels)), count = Int(command.keptCount)
        guard (1...Int(FACET_LAYERS)).contains(count), (1...8192).contains(width), (1...8192).contains(height), (width...16384).contains(row) else { return false }
        let names = withUnsafeBytes(of: command.kept) { Array($0.bindMemory(to: UInt32.self).prefix(count)) }, kept = names.compactMap(picture), bytes = (row * (height - 1) + width) * 4
        guard let ground = picture(command.ground), kept.count == count, let shadow = command.shadow == 0 ? kept[0] : picture(command.shadow),
              command.groundPlace.0 >= 0, command.groundPlace.1 >= 0, Int(command.groundPlace.0) + width <= ground.width, Int(command.groundPlace.1) + height <= ground.height else { return false }
        let target: (buffer: MTLBuffer, offset: Int)
        if command.isAim != 0 {
            guard let ram, command.place & 3 == 0, Int(command.place) + bytes <= aim.count else { return false }
            hasResults = true
            target = (ram, aim.lowerBound + Int(command.place))
        } else {
            guard command.place & 15 == 0, isInside(command.place, bytes, isTaken: true), let result = result(command.place, bytes) else { return false }
            target = result
        }
        for name in [command.ground, command.shadow] + names { applyClears(of: name) }
        endPass()
        return withUnsafeBytes(of: command) { dispatch("showLayers", [ground, shadow] + kept + Array(repeating: kept[0], count: Int(FACET_LAYERS) - count), told: [(0, $0)], to: target, width: width, height: height) }
    }

    // MARK: Passes

    /// `isLast`: nobody looks at the depth again.
    private func endPass(isLast: Bool = false) {
        if let pass, let targets = passTargets {
            for (index, target) in targets.colors.enumerated() {
                guard let target, let single = textures[target.name]?.single else { continue }
                _ = single
                pass.setColorStoreAction(.storeAndMultisampleResolve, index: index)
                textures[target.name]?.isSingleNew = true
            }
            if let target = targets.depth, let texture = textures[target.name] {
                pass.setDepthStoreAction(isLast ? .dontCare : .store)
                if texture.format == FacetDepthStencil.rawValue { pass.setStencilStoreAction(isLast ? .dontCare : .store) }
            }
        }
        pass?.endEncoding(); pass = nil; passTargets = nil; passCounts = false; counting = 0
    }

    /// A canvas with one color for each pixel: the GPU puts its samples together at the end of a pass.
    private func singleColors(_ name: UInt32, isLast: Bool) -> MTLTexture? {
        guard let own = textures[name] else { return nil }
        if own.samples == 1 { endPass(); return own.texture }
        if own.single == nil {
            let description = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: own.texture.pixelFormat, width: own.texture.width, height: own.texture.height, mipmapped: false)
            description.storageMode = .private
            description.usage = [.shaderRead, .renderTarget]
            endPass()
            guard let made = renderer.device.makeTexture(descriptor: description) else { return nil }
            textures[name]?.single = made
        }
        let target = Target(name: name, slice: 0, level: 0)
        if passTargets?.colors.contains(target) != true && textures[name]?.isSingleNew != true { guard beginPass(Targets(colors: [target], depth: nil)) != nil else { return nil } }
        endPass(isLast: isLast)
        return textures[name]?.single
    }

    /// A clear that still waits is done now, by a pass that does nothing else.
    private func applyClear(_ target: Target) {
        guard clears[target] != nil, let texture = textures[target.name] else { return }
        endPass()
        _ = beginPass(Self.isDepth(texture.format) ? Targets(colors: [], depth: target) : Targets(colors: [target], depth: nil))
        endPass()
    }
    private func applyClears(of name: UInt32) { for target in clears.keys where target.name == name { applyClear(target) } }

    private func size(_ target: Target) -> (width: Int, height: Int)? {
        guard let texture = textures[target.name], target.level < texture.texture.mipmapLevelCount, target.slice < (texture.shape == 2 ? max(1, texture.slices >> Int(target.level)) : texture.slices) else { return nil }
        return (max(1, texture.texture.width >> Int(target.level)), max(1, texture.texture.height >> Int(target.level)))
    }

    private func beginPass(_ targets: Targets, counts: Bool = false) -> MTL4RenderCommandEncoder? {
        if let pass, passTargets == targets, passCounts || !counts { return pass }
        endPass()
        let all = targets.colors.compactMap { $0 } + [targets.depth, targets.stencil].compactMap { $0 }
        guard let first = all.first, let size = size(first), let samples = textures[first.name]?.samples else { return nil }
        for target in all { guard let own = self.size(target), own == size, textures[target.name]?.samples == samples else { return nil } }
        guard let gpu = gpuWork() else { return nil }
        let description = MTL4RenderPassDescriptor()
        func attach(_ target: Target, _ attachment: MTLRenderPassAttachmentDescriptor) {
            let texture = textures[target.name]!
            attachment.texture = texture.texture
            gpu.use(texture.texture)
            attachment.level = Int(target.level)
            if texture.shape == 2 { attachment.depthPlane = Int(target.slice) } else { attachment.slice = Int(target.slice) }
            attachment.loadAction = .load
            attachment.storeAction = .store
        }
        for (index, target) in targets.colors.enumerated() {
            guard let target else { continue }
            guard let format = textures[target.name]?.format, !Self.isDepth(format), let attachment = description.colorAttachments[index] else { return nil }
            attach(target, attachment)
            if let single = textures[target.name]?.single {
                gpu.use(single)
                attachment.resolveTexture = single
                attachment.storeAction = .unknown
                textures[target.name]?.isSingleNew = false
            }
            if let color = clears.removeValue(forKey: target)?.color { attachment.loadAction = .clear; attachment.clearColor = color }
        }
        if let target = targets.depth {
            guard let format = textures[target.name]?.format, Self.isDepth(format) else { return nil }
            let clear = clears.removeValue(forKey: target)
            attach(target, description.depthAttachment)
            description.depthAttachment.storeAction = .unknown
            if let depth = clear?.depth { description.depthAttachment.loadAction = .clear; description.depthAttachment.clearDepth = depth }
            if format == FacetDepthStencil.rawValue {
                attach(target, description.stencilAttachment)
                description.stencilAttachment.storeAction = .unknown
                if let stencil = clear?.stencil { description.stencilAttachment.loadAction = .clear; description.stencilAttachment.clearStencil = stencil }
            }
        }
        if counts, let countBuffer {
            gpu.use(countBuffer)
            description.visibilityResultBuffer = countBuffer
            description.visibilityResultType = .accumulate
        }
        if let target = targets.stencil {
            guard let stencils = view(target.name, "stencils", { $0.makeTextureView(pixelFormat: .x32_stencil8) }) else { return nil }
            attach(target, description.stencilAttachment)
            description.stencilAttachment.texture = stencils
            gpu.keep(stencils)
        }
        pass = gpu.render(description)
        passTargets = pass == nil ? nil : targets
        passCounts = pass != nil && counts
        return pass
    }

    private func setWhole(_ pass: MTL4RenderCommandEncoder, _ texture: Texture, level: Int) {
        pass.setViewport(MTLViewport(originX: 0, originY: 0, width: Double(max(1, texture.texture.width >> level)), height: Double(max(1, texture.texture.height >> level)), znear: 0, zfar: 1))
    }

    private func target(_ target: FacetTarget) -> Target? { target.name == 0 ? nil : Target(name: target.name, slice: target.slice, level: target.level) }

    /// Left, bottom, right and top, no further than the picture; nil if nothing is left.
    private func rectangle(_ left: Int, _ bottom: Int, _ right: Int, _ top: Int, in size: (width: Int, height: Int)) -> MTLScissorRect? {
        let x = max(0, left), y = max(0, bottom), endX = min(size.width, right), endY = min(size.height, top)
        return x < endX && y < endY ? MTLScissorRect(x: x, y: y, width: endX - x, height: endY - y) : nil
    }

    private static func writeMask(_ mask: UInt32) -> MTLColorWriteMask {
        var made: MTLColorWriteMask = []
        if mask & 1 != 0 { made.insert(.red) }
        if mask & 2 != 0 { made.insert(.green) }
        if mask & 4 != 0 { made.insert(.blue) }
        if mask & 8 != 0 { made.insert(.alpha) }
        return made
    }

    private func clear(_ command: FacetClearCommand) -> Bool {
        guard let target = target(command.target), let size = size(target), let texture = textures[target.name] else { return false }
        let isDepth = Self.isDepth(texture.format), area = [command.area.0, command.area.1, command.area.2, command.area.3].map { Int(Int32(bitPattern: $0)) }
        guard isDepth == (command.what & 6 != 0) else { return false }
        guard let rectangle = rectangle(area[0], area[1], area[2], area[3], in: size) else { return true }
        let isWhole = rectangle.width == size.width && rectangle.height == size.height, isWholeNumbers = texture.format == FacetWholes.rawValue
        let words = [command.color.0, command.color.1, command.color.2, command.color.3], isCleanStencil = command.what & 4 == 0 || command.stencilMask & 255 == 255
        let isUsed = passTargets.map { $0.colors.contains(target) || $0.depth == target || $0.stencil == target } ?? false
        if isWhole && isCleanStencil && (isDepth || command.mask & 15 == 15) {
            if isUsed { endPass() }
            var clear = clears[target] ?? Clear()
            if command.what & 1 != 0 {
                let four = words.map { isWholeNumbers ? Double(Int32(bitPattern: $0)) : Double(Float(bitPattern: $0)) }
                clear.color = MTLClearColor(red: four[0], green: four[1], blue: four[2], alpha: four[3])
            }
            if command.what & 2 != 0 { clear.depth = Double(min(max(command.depth, 0), 1)) }
            if command.what & 4 != 0 { clear.stencil = command.stencil & 255 }
            clears[target] = clear
            return true
        }
        // A part of it, or not all its channels: that is drawn.
        guard let pass = isUsed ? self.pass : beginPass(isDepth ? Targets(colors: [], depth: target) : Targets(colors: [target], depth: nil)), let gpu else { return false }
        if isUsed { endPass(); return self.clear(command) }
        guard let pipeline = renderer.pipeline(isDepth ? "clearDepth" : isWholeNumbers ? "clearWholes" : "clearFloats", format: texture.texture.pixelFormat, samples: texture.samples, mask: isDepth ? .all : Self.writeMask(command.mask)) else { return false }
        var depth = min(max(command.depth, 0), 1), color = words
        let replace = FacetStencil(function: 0x207, reference: 0, reads: 255, writes: command.stencilMask, fails: 0x1E01, depthFails: 0x1E01, passes: 0x1E01)
        pass.setRenderPipelineState(pipeline)
        setWhole(pass, texture, level: Int(target.level))
        pass.setScissorRect(rectangle)
        pass.setCullMode(.none); pass.setDepthBias(0, slopeScale: 0, clamp: 0)
        if isDepth, let state = renderer.depthState(function: command.what & 2 != 0 ? 0x207 : 0, writes: true, stencils: command.what & 4 != 0 && texture.format == FacetDepthStencil.rawValue ? (replace, replace) : nil) {
            pass.setDepthStencilState(state)
            pass.setStencilReferenceValue(command.stencil & 255)
        }
        gpu.corners.setAddress(gpu.bytes(&depth, 4), index: 0)
        if !isDepth { gpu.pixels.setAddress(gpu.bytes(&color, 16), index: 0) }
        pass.drawPrimitives(primitiveType: .triangle, vertexStart: 0, vertexCount: 3)
        return true
    }

    // MARK: Drawing

    private struct Attribute { var offset: UInt32, stride: UInt32, divisor: UInt32, length: UInt32, fixed: SIMD4<UInt32> }

    /// What a program is told of its attributes, and the buffers they are in, with their number for it.
    private func attributes(_ attributes: [FacetAttribute], _ program: FacetProgram) -> (kept: [Attribute], buffers: [(Int, MTLBuffer)])? {
        var kept: [Attribute] = [], attributeBuffers: [(Int, MTLBuffer)] = []
        for (index, attribute) in attributes.enumerated() {
            var own = Attribute(offset: attribute.offset, stride: attribute.stride, divisor: attribute.divisor, length: 0, fixed: SIMD4(attribute.fixed.0.bitPattern, attribute.fixed.1.bitPattern, attribute.fixed.2.bitPattern, attribute.fixed.3.bitPattern))
            if attribute.buffer != 0, program.usesAttribute(index) {
                guard let buffer = buffers[attribute.buffer], FacetProgram.byteCount(attribute.type) != nil else { return nil }
                own.length = UInt32(buffer.length)
                attributeBuffers.append((index + 4, buffer))
            }
            kept.append(own)
        }
        return (kept, attributeBuffers)
    }

    /// A texture as a program looks at it: from its first level to its last.
    private func lookedAt(_ texture: FacetTexture, _ unit: FacetProgram.Unit) -> MTLTexture? {
        if texture.name != 0, let own = textures[texture.name], own.shape == UInt32(unit.shape), own.samples == 1, (own.format == FacetWholes.rawValue) == unit.isWhole, !unit.isCompared || Self.isDepth(own.format),
           texture.base <= texture.last, texture.last < own.texture.mipmapLevelCount {
            if texture.base == 0, Int(texture.last) == own.texture.mipmapLevelCount - 1, own.format != FacetDepthStencil.rawValue { return own.texture }
            return view(texture.name, "\(texture.base) \(texture.last)") {
                $0.makeTextureView(pixelFormat: $0.pixelFormat, textureType: $0.textureType, levels: Int(texture.base)..<Int(texture.last) + 1, slices: 0..<(own.shape == 1 ? 6 : own.shape == 3 ? own.slices : 1))
            }
        }
        // Black, and not to be seen through.
        let key = "\(unit.shape) \(unit.isCompared) \(unit.isWhole)"
        if let known = nothing[key] { return known }
        let description = MTLTextureDescriptor()
        description.textureType = [.type2D, .typeCube, .type3D, .type2DArray][Int(unit.shape)]
        description.pixelFormat = unit.isCompared ? .depth32Float : unit.isWhole ? .rgba32Sint : .rgba8Unorm
        description.storageMode = .private
        description.usage = [.shaderRead, .renderTarget]
        guard let made = renderer.device.makeTexture(descriptor: description) else { return nil }
        endPass()
        for slice in 0..<(unit.shape == 1 ? 6 : 1) {
            let pass = MTL4RenderPassDescriptor(), attachment: MTLRenderPassAttachmentDescriptor = unit.isCompared ? pass.depthAttachment : pass.colorAttachments[0]
            attachment.texture = made; attachment.slice = slice; attachment.loadAction = .clear; attachment.storeAction = .store
            if unit.isCompared { pass.depthAttachment.clearDepth = 0 } else { pass.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1) }
            gpuWork()?.use(made)
            gpu?.render(pass)?.endEncoding()
        }
        nothing[key] = made
        return made
    }

    /// One level, all of it or one layer or side; the sides of a cube are layers.
    private func image(_ image: FacetImage, _ unit: FacetProgram.Unit) -> MTLTexture? {
        guard let own = textures[image.name], own.texture.usage.contains(.shaderWrite), (own.format == FacetWholes.rawValue) == unit.isWhole, Int(image.level) < own.texture.mipmapLevelCount,
              image.isLayered != 0 ? unit.shape != 0 && UInt32(unit.shape) == own.shape : unit.shape == 0 && own.shape != 2 && Int(image.layer) < own.slices else { return nil }
        let level = Int(image.level), layer = Int(image.layer), type: MTLTextureType = unit.shape == 0 ? .type2D : own.shape == 2 ? .type3D : .type2DArray
        return view(image.name, "image \(level) \(type.rawValue) \(layer)") {
            $0.makeTextureView(pixelFormat: $0.pixelFormat, textureType: type, levels: level..<level + 1, slices: unit.shape == 0 ? layer..<layer + 1 : 0..<(own.shape == 2 ? 1 : own.slices))
        }
    }

    private static func blendFactor(_ factor: UInt32) -> MTLBlendFactor {
        switch factor {
        case 0: return .zero
        case 0x300: return .sourceColor
        case 0x301: return .oneMinusSourceColor
        case 0x302: return .sourceAlpha
        case 0x303: return .oneMinusSourceAlpha
        case 0x304: return .destinationAlpha
        case 0x305: return .oneMinusDestinationAlpha
        case 0x306: return .destinationColor
        case 0x307: return .oneMinusDestinationColor
        case 0x308: return .sourceAlphaSaturated
        case 0x8001: return .blendColor
        case 0x8002: return .oneMinusBlendColor
        case 0x8003: return .blendAlpha
        case 0x8004: return .oneMinusBlendAlpha
        default: return .one
        }
    }
    private static func blendOperation(_ equation: UInt32) -> MTLBlendOperation {
        switch equation {
        case 0x800A: return .subtract
        case 0x800B: return .reverseSubtract
        case 0x8007: return .min
        case 0x8008: return .max
        default: return .add
        }
    }

    /// The channels a page's picture has; those it lacks are never written (X51 gives them with the mask).
    private func pipeline(_ command: FacetDrawCommand, _ program: FacetProgram, _ attributes: [FacetAttribute], _ targets: Targets, samples: Int) -> MTLRenderPipelineState? {
        let formats = targets.colors.map { $0.flatMap { textures[$0.name]?.texture.pixelFormat } }, depthFormat = targets.depth.flatMap { textures[$0.name]?.texture.pixelFormat }, isPoints = command.mode == 0
        var key = formats.map { $0.map { "\($0.rawValue)" } ?? "-" }.joined(separator: ",")
        key += " \(depthFormat?.rawValue ?? 0) \(samples) \(command.colorMask) \(command.fadesByAlpha) \(isPoints ? 0 : command.mode < 4 ? 1 : 2)"
        if command.blends != 0 { key += " \(command.blendEquation) \(command.blendFrom) \(command.blendTo)" }
        for (index, attribute) in attributes.enumerated() where program.usesAttribute(index) { key += " " + FacetProgram.layout(attribute) }
        if let known = program.pipelines[key] { return known }
        let description = MTL4RenderPipelineDescriptor()
        guard let corner = program.vertexFunction(attributes, isPoints: isPoints, renderer),
              let pixel = program.fragmentFunction(formats.map { $0.map { $0 == .rgba32Sint } }, isPoints: isPoints, writesDepth: depthFormat != nil, renderer) else { return nil }
        description.vertexFunctionDescriptor = corner; description.fragmentFunctionDescriptor = pixel
        description.inputPrimitiveTopology = isPoints ? .point : command.mode < 4 ? .line : .triangle
        description.rasterSampleCount = samples
        description.alphaToCoverageState = command.fadesByAlpha != 0 && samples > 1 && formats.first.map { $0 != nil && $0 != .rgba32Sint } ?? false ? .enabled : .disabled
        for (index, format) in formats.enumerated() {
            guard let format, let attachment = description.colorAttachments[index] else { continue }
            attachment.pixelFormat = format
            attachment.writeMask = Self.writeMask(command.colorMask >> UInt32(index * 4))
            guard command.blends != 0, format != .rgba32Sint else { continue }
            attachment.blendingState = .enabled
            attachment.rgbBlendOperation = Self.blendOperation(command.blendEquation.0); attachment.alphaBlendOperation = Self.blendOperation(command.blendEquation.1)
            attachment.sourceRGBBlendFactor = Self.blendFactor(command.blendFrom.0); attachment.sourceAlphaBlendFactor = Self.blendFactor(command.blendFrom.1)
            attachment.destinationRGBBlendFactor = Self.blendFactor(command.blendTo.0); attachment.destinationAlphaBlendFactor = Self.blendFactor(command.blendTo.1)
        }
        guard let made = renderer.board.pipelines.render(description) else { return nil }
        program.pipelines[key] = made
        return made
    }

    /// The corners in an order Metal knows: it has no fans and no lines that close. And what is flat it takes from the first corner of a
    /// shape, not from the last: so with `isFlat` they are triangles or lines one by one, turned round until the last is the first.
    private func order(_ command: FacetDrawCommand, isFlat: Bool) -> (buffer: MTLBuffer, offset: Int, count: Int, isLong: Bool)?? {
        let count = Int(command.count), isFan = command.mode == 6, isLoop = command.mode == 2
        var numbers: [UInt32] = []
        if command.elements != 0 {
            guard let buffer = buffers[command.elements], let size = FacetProgram.byteCount(command.elementType), [0x1401, 0x1403, 0x1405].contains(command.elementType),
                  Int(command.elementOffset) % size == 0, Int(command.elementOffset) + count * size <= buffer.length else { return nil }
            if size > 1 && command.breaks != 0 && !isFan && !isLoop && !isFlat && command.elementOffset & 3 == 0 { return .some((buffer, Int(command.elementOffset), count, size == 4)) }
            let from = buffer.contents() + Int(command.elementOffset)
            let end = command.breaks != 0 ? 0xFFFF_FFFF : UInt32.zero, last: UInt32 = size == 1 ? 0xFF : 0xFFFF      // what the largest index stands for: a break, or itself
            numbers.reserveCapacity(count)
            for index in 0..<count {
                switch size {
                case 1: let one = from.load(fromByteOffset: index, as: UInt8.self); numbers.append(UInt32(one) == last ? end | last : UInt32(one))
                case 2: let one = from.load(fromByteOffset: index * 2, as: UInt16.self); numbers.append(UInt32(one) == last ? end | last : UInt32(one))
                default: numbers.append(from.load(fromByteOffset: index * 4, as: UInt32.self))
                }
            }
        } else {
            if !isFan && !isLoop && !isFlat { return .some(nil) }
            numbers = (0..<UInt32(count)).map { command.first &+ $0 }
        }
        if isFlat {
            var made: [UInt32] = []
            made.reserveCapacity(numbers.count * 3)
            for part in numbers.split(separator: 0xFFFF_FFFF, omittingEmptySubsequences: true) {
                let first = part.startIndex, count = part.count
                switch command.mode {
                case 1: for index in stride(from: first, to: first + count - 1, by: 2) { made += [part[index + 1], part[index]] }
                case 2, 3:
                    for index in stride(from: first, to: first + count - 1, by: 1) { made += [part[index + 1], part[index]] }
                    if isLoop && count > 2 { made += [part[first], part[first + count - 1]] }
                case 4: for index in stride(from: first, to: first + count - 2, by: 3) { made += [part[index + 2], part[index], part[index + 1]] }
                case 5: for index in stride(from: first, to: first + count - 2, by: 1) { let isOdd = (index - first) & 1; made += [part[index + 2], part[index + isOdd], part[index + 1 - isOdd]] }
                default: for index in stride(from: first + 1, to: first + count - 1, by: 1) { made += [part[index + 1], part[first], part[index]] }
                }
            }
            numbers = made
        } else if isFan || isLoop {
            var made: [UInt32] = []
            for part in numbers.split(separator: 0xFFFF_FFFF) {
                if isFan { if part.count > 2 { for index in part.indices.dropFirst().dropLast() { made += [part.first!, part[index], part[index + 1]] } } }
                else { if part.count > 1 { made += part; if part.count > 2 { made.append(part.first!) }; made.append(0xFFFF_FFFF) } }
            }
            numbers = made
        }
        guard !numbers.isEmpty else { return .some((work, 0, 0, true)) }
        guard let buffer = renderer.device.makeBuffer(bytes: numbers, length: numbers.count * 4, options: .storageModeShared) else { return nil }
        return .some((buffer, 0, numbers.count, true))
    }

    private func drawState(_ own: FacetDrawStateCommand) -> Bool {
        guard let state = states[own.state] else { return false }
        var made = state.draw
        made.count = own.count; made.first = own.first; made.copies = own.copies; made.elements = own.elements; made.elementOffset = own.elementOffset; made.elementType = own.elementType
        made.uniforms = own.uniforms; made.same = own.same; made.area = own.area
        made.colors = setTargets.colors; made.depth = setTargets.depth; made.stencil = setTargets.stencil; made.viewport = setTargets.viewport
        if made.stencil.name == 0 { made.hasStencil = 0 }
        let streams = [own.streams.0, own.streams.1, own.streams.2, own.streams.3], offsets = [own.offsets.0, own.offsets.1, own.offsets.2, own.offsets.3]
        let isRight = withUnsafeMutableBytes(of: &made.attributes) { bytes in
            for attribute in bytes.bindMemory(to: FacetAttribute.self).indices {
                let all = bytes.bindMemory(to: FacetAttribute.self), stream = Int(all[attribute].buffer)
                if stream == 0 { continue }
                guard stream <= streams.count, streams[stream - 1] != 0 else { return false }
                all[attribute].buffer = streams[stream - 1]
                all[attribute].offset &+= offsets[stream - 1]
            }
            return true
        }
        guard isRight else { return false }
        withUnsafeBytes(of: own.textures) { names in
            withUnsafeMutableBytes(of: &made.textures) { bytes in
                let names = names.bindMemory(to: UInt32.self), all = bytes.bindMemory(to: FacetTexture.self)
                for unit in all.indices where all[unit].name != 0 {
                    all[unit].name = all[unit].name <= FACET_SLOTS ? names[Int(all[unit].name) - 1] : 0
                    if all[unit].last == FACET_ALL_LEVELS { all[unit].last = UInt32((textures[all[unit].name]?.texture.mipmapLevelCount ?? 1) - 1) }
                }
            }
        }
        return draw(made, state)
    }

    /// `state`: what it was made of, which keeps what was looked up for it.
    private func draw(_ command: FacetDrawCommand) -> Bool { draw(command, nil) }
    private func draw(_ command: FacetDrawCommand, _ state: State?) -> Bool {
        guard let program = programs[command.program], command.mode <= 6, command.count > 0, command.count <= 1 << 26, command.copies > 0, command.copies <= 1 << 24 else { return false }
        var targets = Targets(colors: withUnsafeBytes(of: command.colors) { $0.bindMemory(to: FacetTarget.self).map(target) }, depth: target(command.depth))
        while targets.colors.last == .some(nil) { targets.colors.removeLast() }
        if let stencil = target(command.stencil) { // Metal has both in one,
            if targets.depth == nil { targets.depth = stencil }
            guard textures[stencil.name]?.format == FacetDepthStencil.rawValue else { return false }
            if targets.depth != stencil { // or a depth alone, and of the other only its stencils
                guard let depth = targets.depth, textures[depth.name]?.format == FacetDepth.rawValue else { return false }
                targets.stencil = stencil
                applyClear(stencil)         // its depths too, which are not in the pass
            }
        }
        guard let first = targets.colors.compactMap({ $0 }).first ?? targets.depth, let size = size(first), let samples = textures[first.name]?.samples else { return false }
        let area = command.area, viewport = command.viewport
        guard let rectangle = rectangle(Int(area.0), Int(area.1), Int(area.2), Int(area.3), in: size), viewport.2 > 0, viewport.3 > 0 else { return true }
        let shaders = [program.corner.shader, program.pixel.shader], uniforms = [command.uniforms.0, command.uniforms.1], same = [command.same.0, command.same.1]
        for side in 0..<2 { guard uniforms[side] & 255 == 0, same[side] & 255 == 0, isInside(uniforms[side], Int(shaders[side].uniformCount) * 4 + 4), isInside(same[side], Int(shaders[side].sameCount) * 4 + 4) else { return false } }

        let attributes = withUnsafeBytes(of: command.attributes) { Array($0.bindMemory(to: FacetAttribute.self)) }
        guard let (kept, attributeBuffers) = self.attributes(attributes, program) else { return false }
        // What is looked at has to be finished before the pass begins.
        var looked: [(side: Int, index: Int, texture: MTLTexture, sampler: MTLSamplerState)] = []
        for (side, all) in [command.textures.0, command.textures.1].enumerated() {
            let list = withUnsafeBytes(of: all) { Array($0.bindMemory(to: FacetTexture.self)) }
            for (index, unit) in program.units[side] {
                applyClears(of: list[index].name)
                guard let texture = lookedAt(list[index], unit), let sampler = state?.samplers[side * 64 + index] ?? renderer.sampler(list[index], isCompared: unit.isCompared) else { return false }
                state?.samplers[side * 64 + index] = sampler
                looked.append((side, index, texture, sampler))
            }
        }
        let isFlat = program.hasFlat && command.mode >= 1
        let way = state.map { _ in State.Way(formats: targets.colors.map { $0.flatMap { textures[$0.name]?.format } ?? 0 } + [targets.depth.flatMap { textures[$0.name]?.format } ?? 0], samples: samples) }
        guard let ordered = order(command, isFlat: isFlat), let pipeline = way.flatMap({ state?.pipelines[$0] }) ?? pipeline(command, program, attributes, targets, samples: samples) else { return false }
        if let way { state?.pipelines[way] = pipeline }
        if let ordered, ordered.count == 0 { return true }
        let hasStencil = command.hasStencil != 0 && command.stencil.name != 0
        let isTested = targets.depth != nil && command.depth.name != 0, depthKey = (isTested ? 1 : 0) | (hasStencil ? 2 : 0)
        guard let depthState = state?.depths[depthKey] ?? renderer.depthState(function: targets.depth != nil && command.depth.name != 0 ? command.depthFunction : 0, writes: command.writesDepth != 0, stencils: hasStencil ? command.stencils : nil), nextCount == 0 || makeCountPlace(), let pass = beginPass(targets, counts: nextCount != 0), let gpu else { return false }
        state?.depths[depthKey] = depthState
        gpu.keep(pipeline); gpu.keep(depthState)

        pass.setRenderPipelineState(pipeline)
        pass.setDepthStencilState(depthState)
        if hasStencil { pass.setStencilReferenceValue(front: command.stencils.0.reference & 255, back: command.stencils.1.reference & 255) }
        pass.setViewport(MTLViewport(originX: Double(viewport.0), originY: Double(viewport.1), width: Double(viewport.2), height: Double(viewport.3), znear: Double(command.depthRange.0), zfar: Double(command.depthRange.1)))
        pass.setScissorRect(rectangle)
        // Upside down, what went one way round goes the other.
        pass.setFrontFacing(command.front == 0x900 ? .counterClockwise : .clockwise)
        pass.setCullMode(command.culls == 0x404 ? .front : command.culls == 0x405 ? .back : .none)
        if command.culls == 0x408 && command.mode >= 4 { return true }
        pass.setDepthBias(command.offsets != 0 && command.mode >= 4 ? command.offsetUnits : 0, slopeScale: command.offsets != 0 && command.mode >= 4 ? command.offsetFactor : 0, clamp: 0)
        pass.setBlendColor(red: command.blendColor.0, green: command.blendColor.1, blue: command.blendColor.2, alpha: command.blendColor.3)
        for (table, side) in [(gpu.corners, 0), (gpu.pixels, 1)] {
            table.setAddress(work.gpuAddress + UInt64(uniforms[side]), index: 0)
            table.setAddress(work.gpuAddress + UInt64(same[side]), index: 1)
        }
        gpu.corners.setAddress(gpu.bytes(kept, kept.count * MemoryLayout<Attribute>.stride), index: 2)
        var fromZero = command.fromZero
        gpu.corners.setAddress(gpu.bytes(&fromZero, 4), index: 3)
        for (index, buffer) in attributeBuffers { gpu.use(buffer); gpu.corners.setAddress(buffer.gpuAddress, index: index) }
        for one in looked {
            let table = one.side == 0 ? gpu.corners : gpu.pixels
            gpu.keep(one.texture); gpu.use(one.texture.parent ?? one.texture); gpu.keep(one.sampler)
            table.setTexture(one.texture.gpuResourceID, index: one.index); table.setSamplerState(one.sampler.gpuResourceID, index: one.index)
        }
        count(pass, for: nextCount)
        let kind: MTLPrimitiveType = [.point, .line, .lineStrip, .lineStrip, .triangle, .triangleStrip, .triangle][isFlat ? command.mode < 4 ? 1 : 4 : Int(command.mode)]
        if let ordered {
            gpu.use(ordered.buffer)
            pass.drawIndexedPrimitives(primitiveType: kind, indexCount: ordered.count, indexType: ordered.isLong ? .uint32 : .uint16, indexBuffer: ordered.buffer.gpuAddress + UInt64(ordered.offset),
                                       indexBufferLength: ordered.buffer.length - ordered.offset, instanceCount: Int(command.copies))
        }
        else { pass.drawPrimitives(primitiveType: kind, vertexStart: Int(command.first), vertexCount: Int(command.count), instanceCount: Int(command.copies)) }
        return true
    }
}
