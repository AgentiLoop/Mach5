import Foundation
import Metal

/// This Mac's GPU by Metal 4, and two lines in which its work for the Mach5 stands: one for the pictures on the glass and what
/// is copied in them, one for all that is drawn in space, which may take long. In each, what is handed over first is done
/// first, whoever hands it over; neither waits for the other.
public final class SharedGPU: @unchecked Sendable {
    /// Nil on a Mac whose GPU does not know Metal 4.
    public static let board = SharedGPU()

    public let device: MTLDevice, pipelines: PipelineStore
    private let queue: MTL4CommandQueue, pictureQueue: MTL4CommandQueue
    /// Metal does not keep it.
    private static let feedbackQueue = DispatchQueue(label: "Mach5 GPU", qos: .userInteractive)
    /// What the GPU can always get at: the guest's memory. All else is in the set of the work that needs it.
    private let lasting: MTLResidencySet
    private let lock = NSLock()
    private var kits: [GPUWork.Kit] = []

    private init?() {
        let own = MTL4CommandQueueDescriptor()
        own.feedbackQueue = Self.feedbackQueue
        guard let device = MTLCreateSystemDefaultDevice(), device.supportsFamily(.metal4), let queue = try? device.makeMTL4CommandQueue(descriptor: own), let pictureQueue = try? device.makeMTL4CommandQueue(descriptor: own),
              let lasting = try? device.makeResidencySet(descriptor: MTLResidencySetDescriptor()), let pipelines = PipelineStore(device) else { return nil }
        self.device = device; self.queue = queue; self.pictureQueue = pictureQueue; self.lasting = lasting; self.pipelines = pipelines
        queue.addResidencySet(lasting); pictureQueue.addResidencySet(lasting)
    }

    func add(_ buffer: MTLBuffer) { lock.withLock { lasting.addAllocation(buffer); lasting.commit() } }
    func remove(_ buffer: MTLBuffer) { lock.withLock { lasting.removeAllocation(buffer); lasting.commit() } }
    /// A layer looks after its own pictures' set.
    public func add(_ layerSet: MTLResidencySet) { lock.withLock { pictureQueue.addResidencySet(layerSet) } }

    /// `isPicture`: it stands in the line of those.
    public func makeWork(isPicture: Bool = false) -> GPUWork? {
        guard let kit = lock.withLock({ kits.popLast() }) ?? GPUWork.Kit(device) else { return nil }
        return GPUWork(kit, self, isPicture: isPicture)
    }

    fileprivate func commit(_ work: GPUWork, _ options: MTL4CommitOptions, showing drawable: MTLDrawable?) {
        lock.withLock {
            let queue = work.isPicture ? pictureQueue : queue
            if let drawable { queue.waitForDrawable(drawable) }
            queue.commit([work.kit.commands], options: options)
            if let drawable { queue.signalDrawable(drawable) }
        }
        drawable?.present()
    }
    fileprivate func take(back kit: GPUWork.Kit) { lock.withLock { kits.append(kit) } }
}

/// Something for the GPU to do. Metal 4 looks after nothing by itself: so all that the work uses is kept, and kept within the
/// GPU's reach, until it is done, and each encoder begins when everything before it, in its line, has ended.
public final class GPUWork: @unchecked Sendable {
    /// What a piece of work is written with; used again when the GPU is done with it.
    fileprivate final class Kit {
        let commands: MTL4CommandBuffer, allocator: MTL4CommandAllocator, reach: MTLResidencySet
        /// What the programs are given. Metal takes note of a table at each draw, so one of each is enough.
        let corners: MTL4ArgumentTable, pixels: MTL4ArgumentTable, kernels: MTL4ArgumentTable
        var blocks: [MTLBuffer] = []

        init?(_ device: MTLDevice) {
            let table = MTL4ArgumentTableDescriptor()
            table.maxBufferBindCount = 31; table.maxTextureBindCount = 32; table.maxSamplerStateBindCount = 16
            guard let commands = device.makeCommandBuffer(), let allocator = device.makeCommandAllocator(), let reach = try? device.makeResidencySet(descriptor: MTLResidencySetDescriptor()),
                  let corners = try? device.makeArgumentTable(descriptor: table), let pixels = try? device.makeArgumentTable(descriptor: table), let kernels = try? device.makeArgumentTable(descriptor: table) else { return nil }
            self.commands = commands; self.allocator = allocator; self.reach = reach
            self.corners = corners; self.pixels = pixels; self.kernels = kernels
        }
    }

    fileprivate let kit: Kit, isPicture: Bool
    private let board: SharedGPU
    private var kept: [ObjectIdentifier: AnyObject] = [:], reached: Set<ObjectIdentifier> = []
    private var usedBlocks = 0, blockPlace = 0
    private var isCommitted = false, isGood = false
    private let done = DispatchGroup()
    private static let blockSize = 1 << 16

    public var corners: MTL4ArgumentTable { kit.corners }
    public var pixels: MTL4ArgumentTable { kit.pixels }
    public var kernels: MTL4ArgumentTable { kit.kernels }

    fileprivate init(_ kit: Kit, _ board: SharedGPU, isPicture: Bool) {
        self.kit = kit; self.board = board; self.isPicture = isPicture
        kit.commands.beginCommandBuffer(allocator: kit.allocator)
        kit.commands.useResidencySet(kit.reach)
    }
    deinit { if !isCommitted { kit.commands.endCommandBuffer() } }

    /// It is there until the work is done.
    public func keep(_ object: AnyObject) { kept[ObjectIdentifier(object)] = object }
    /// That, and the GPU can get at it. For a view of a texture or buffer, what it is a view of.
    public func use(_ resource: MTLResource) {
        keep(resource)
        if reached.insert(ObjectIdentifier(resource)).inserted { kit.reach.addAllocation(resource) }
    }

    /// A copy of these bytes for the GPU to read.
    public func bytes(_ from: UnsafeRawPointer, _ count: Int) -> MTLGPUAddress {
        precondition(count <= Self.blockSize)
        if usedBlocks == 0 || blockPlace + count > Self.blockSize {
            if usedBlocks == kit.blocks.count { kit.blocks.append(board.device.makeBuffer(length: Self.blockSize, options: .storageModeShared)!) }
            use(kit.blocks[usedBlocks])
            usedBlocks += 1; blockPlace = 0
        }
        let block = kit.blocks[usedBlocks - 1], place = blockPlace
        memcpy(block.contents() + place, from, count)
        blockPlace = (place + count + 255) & ~255
        return block.gpuAddress + UInt64(place)
    }

    /// For copies too.
    public func compute() -> MTL4ComputeCommandEncoder? {
        guard let encoder = kit.commands.makeComputeCommandEncoder() else { return nil }
        encoder.barrier(afterQueueStages: .all, beforeStages: .all, visibilityOptions: .device)
        encoder.setArgumentTable(kit.kernels)
        return encoder
    }
    public func render(_ pass: MTL4RenderPassDescriptor) -> MTL4RenderCommandEncoder? {
        guard let encoder = kit.commands.makeRenderCommandEncoder(descriptor: pass) else { return nil }
        encoder.barrier(afterQueueStages: .all, beforeStages: .all, visibilityOptions: .device)
        encoder.setArgumentTable(kit.corners, stages: .vertex)
        encoder.setArgumentTable(kit.pixels, stages: .fragment)
        return encoder
    }

    /// Hands it to the GPU; `then` is told, on a thread of the GPU's, whether it went well.
    public func commit(showing drawable: MTLDrawable? = nil, then: (@Sendable (Bool) -> Void)? = nil) {
        isCommitted = true
        kit.reach.commit()
        kit.commands.endCommandBuffer()
        done.enter()
        let options = MTL4CommitOptions()
        options.addFeedbackHandler { [self] feedback in     // which keeps the work until then
            isGood = feedback.error == nil
            kept = [:]
            kit.reach.removeAllAllocations(); kit.reach.commit()
            kit.allocator.reset()
            board.take(back: kit)
            done.leave()
            then?(feedback.error == nil)
        }
        board.commit(self, options, showing: drawable)
    }

    /// Whether it is done.
    public var isOver: Bool { done.wait(timeout: .now()) == .success }
    /// Until it is done. Whether it went well.
    @discardableResult public func wait() -> Bool { done.wait(); return isGood }
}

/// The GPU's programs, compiled for it. Each is compiled once and then kept on the disk, for the next start.
public final class PipelineStore: @unchecked Sendable {
    private let device: MTLDevice, compiler: MTL4Compiler, serializer: MTL4PipelineDataSetSerializer
    private var archives: [MTL4Archive] = []
    private let lock = NSLock(), folder: URL?
    /// Metal ends the program when it has to compile while it writes what it compiled.
    private let compilerLock = NSLock()
    private static let mostFiles = 16
    private let savingQueue = DispatchQueue(label: "Mach5 pipelines", qos: .utility)
    private var savedCount = 0
    private let fileName = UUID().uuidString
    private var found = 0, compiled = 0
    /// How many programs came from the disk, and how many had to be compiled.
    public var counts: (found: Int, compiled: Int) { lock.withLock { (found, compiled) } }

    init?(_ device: MTLDevice) {
        let capture = MTL4PipelineDataSetSerializerDescriptor(), description = MTL4CompilerDescriptor()
        capture.configuration = .captureBinaries
        serializer = device.makePipelineDataSetSerializer(descriptor: capture)
        description.pipelineDataSetSerializer = serializer
        guard let compiler = try? device.makeCompiler(descriptor: description) else { return nil }
        self.device = device; self.compiler = compiler
        // What one macOS compiled is not for another.
        let version = ProcessInfo.processInfo.operatingSystemVersionString.filter { $0.isLetter || $0.isNumber || $0 == "." }
        folder = try? FileManager.default.url(for: .cachesDirectory, in: .userDomainMask, appropriateFor: nil, create: true).appendingPathComponent("ai.agentiloop.mach5/Pipelines \(version)")
        guard let folder else { return }
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let files = ((try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []).filter { $0.pathExtension == "mtl4archive" }
        // Each start that had something to compile leaves a file. When there are too many, it begins anew.
        if files.count > Self.mostFiles { files.forEach { try? FileManager.default.removeItem(at: $0) }; return }
        for file in files { if let archive = try? device.makeArchive(url: file) { archives.append(archive) } else { try? FileManager.default.removeItem(at: file) } }
    }

    public func render(_ description: MTL4RenderPipelineDescriptor) -> MTLRenderPipelineState? {
        for archive in archives { if let made = try? archive.makeRenderPipelineState(descriptor: description) { lock.withLock { found += 1 }; return made } }
        guard let made = compilerLock.withLock({ try? compiler.makeRenderPipelineState(descriptor: description, compilerTaskOptions: nil) }) else { return nil }
        noteCompiled()
        return made
    }
    public func compute(_ function: MTL4LibraryFunctionDescriptor) -> MTLComputePipelineState? {
        let description = MTL4ComputePipelineDescriptor()
        description.computeFunctionDescriptor = function
        for archive in archives { if let made = try? archive.makeComputePipelineState(descriptor: description) { lock.withLock { found += 1 }; return made } }
        guard let made = compilerLock.withLock({ try? compiler.makeComputePipelineState(descriptor: description, compilerTaskOptions: nil) }) else { return nil }
        noteCompiled()
        return made
    }

    private func noteCompiled() {
        let count = lock.withLock { compiled += 1; return compiled }
        // When nothing more came for a while: whoever needs another meanwhile would wait.
        savingQueue.asyncAfter(deadline: .now() + 5) { if self.counts.compiled == count { self.saveNow() } }
    }
    private func saveNow() {
        let count = counts.compiled
        guard let folder, count > savedCount else { return }
        // Beside its place and then into it: another Mach5 that starts now sees all of it or nothing.
        let part = folder.appendingPathComponent(fileName + ".part"), file = folder.appendingPathComponent(fileName + ".mtl4archive")
        guard compilerLock.withLock({ try? serializer.serializeAsArchiveAndFlush(url: part) }) != nil, rename(part.path, file.path) == 0 else { return }
        savedCount = count
    }
    /// What was compiled in the last seconds too: before the program ends.
    public func save() { savingQueue.sync { saveNow() } }
}

extension MTL4LibraryFunctionDescriptor {
    public convenience init(_ name: String, in library: MTLLibrary) { self.init(); self.name = name; self.library = library }
}
