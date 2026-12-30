import CoreMedia
import CoreVideo
import Foundation
import Mach5Raster
import Metal

/// Facet: draws in space for the guest with this Mac's GPU. The guest leaves a block of commands
/// in memory (X51/Shared/Facet.h) and names a context, which has textures, buffers and programs
/// of its own. FacetContext does the drawing; this routes registers and context-owned video sessions.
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
    private final class VideoSession {
        let decoder: VideoPacketDecoder
        var waiting: VideoDecoder.Frame?
        init(_ decoder: VideoPacketDecoder) { self.decoder = decoder }
    }
    private var videos: [UInt32: [UInt32: VideoSession]] = [:]
    private var audios: [UInt32: [UInt32: AudioPacketDecoder]] = [:]
    private struct Transfer { let owner: UInt32, texture: MTLTexture }
    private var transfers: [[UInt32]: Transfer] = [:]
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
        Self.queue.sync { transfers = [:]; videos = [:]; audios = [:]; for context in contexts.values { context.finish() }; contexts = [:]; videoCache = nil }
        settle()
        address = 0; byteCount = 0; aimAddress = 0; aimBytes = 0; runAddress = 0; isBusy = false; raisesInterrupt = false
    }

    override func readRegister(_ offset: UInt32) -> UInt32 { offset == 0 && isEnabled && bus.isLittleEndian && renderer != nil ? 1 : 0 }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x10: run(Int(value))
        case 0x18: Self.queue.sync { transfers = transfers.filter { $0.value.owner != value }; videos[value] = nil; audios[value] = nil; contexts[value]?.finish(); contexts[value] = nil }     // the memory it draws in is somebody else's soon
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
        if commandBytes >= 4, [FacetVideo.rawValue, FacetTransfer.rawValue, FacetAudio.rawValue].contains(memory.load(as: UInt32.self)) {
            Self.queue.async { [self] in
                let result = autoreleasepool {
                    memory.load(as: UInt32.self) == FacetAudio.rawValue
                        ? runAudio(memory, commandBytes: commandBytes, number: number, isLater: isLater)
                        : memory.load(as: UInt32.self) == FacetTransfer.rawValue
                            ? runTransfer(memory, commandBytes: commandBytes, number: number, isLater: isLater)
                            : runVideo(memory, commandBytes: commandBytes, number: number, isLater: isLater)
                }
                tell(result ? 0 : 1, 0, result)
            }
            return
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
        return Self.queue.sync { putVideo(frame, context: number, name: name, matrix: matrix) }
    }

    private func putVideo(_ frame: VideoDecoder.Frame, context number: UInt32, name: UInt32, matrix: FacetContext.VideoMatrix) -> Bool {
        guard let renderer, let context = contexts[number] else { return false }
        if videoCache == nil {
            guard CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &videoCache) == kCVReturnSuccess else { return false }
        }
        guard let videoCache, let textures = try? VideoFrameTextures(frame: frame, cache: videoCache) else { return false }
        return context.importVideo(textures, name: name, matrix: matrix)
    }

    /// Single-use capabilities move completed frames without exposing another context's names.
    private func runTransfer(_ memory: UnsafeMutableRawBufferPointer, commandBytes: Int, number: UInt32, isLater: Bool) -> Bool {
        guard !isLater, commandBytes == MemoryLayout<FacetTransferCommand>.size else { return false }
        let command = memory.load(as: FacetTransferCommand.self)
        guard command.wordCount == commandBytes / 4, command.reserved == 0 else { return false }
        let token = [command.token.0, command.token.1, command.token.2, command.token.3]
        switch FacetTransferOperation(command.operation) {
        case FacetTransferExport:
            let place = Int(command.replyPlace)
            guard token.allSatisfy({ $0 == 0 }), place & 7 == 0, place >= commandBytes,
                  place + 16 <= memory.count, transfers.count < 32 else { return false }
            guard let texture = contexts[number]?.exportVideo(command.name) else { return false }
            var handle: [UInt32]
            repeat { handle = (0..<4).map { _ in UInt32.random(in: .min ... .max) } }
            while handle.allSatisfy({ $0 == 0 }) || transfers[handle] != nil
            transfers[handle] = Transfer(owner: number, texture: texture)
            for (index, word) in handle.enumerated() { memory.storeBytes(of: word, toByteOffset: place + index * 4, as: UInt32.self) }
            return true
        case FacetTransferAdopt:
            guard command.replyPlace == 0, command.name != 0, let transfer = transfers[token], let renderer else { return false }
            let context = contexts[number] ?? FacetContext(renderer)
            guard context.adoptVideo(transfer.texture, name: command.name) else { return false }
            contexts[number] = context
            transfers[token] = nil
            return true
        case FacetTransferDiscard:
            guard command.replyPlace == 0, command.name == 0, transfers[token] != nil else { return false }
            transfers[token] = nil
            return true
        default: return false
        }
    }

    /// On the Facet queue. Replies are written only after the entire envelope has been checked.
    private func runVideo(_ memory: UnsafeMutableRawBufferPointer, commandBytes: Int, number: UInt32, isLater: Bool) -> Bool {
        guard !isLater, commandBytes == MemoryLayout<FacetVideoCommand>.size else { return false }
        let command = memory.load(as: FacetVideoCommand.self)
        let replyPlace = Int(command.replyPlace), replyBytes = Int(FACET_VIDEO_REPLY_BYTES)
        let packetPlace = Int(command.packetPlace), packetBytes = Int(command.packetBytes)
        let hasPacket = command.operation == FacetVideoOpen.rawValue || command.operation == FacetVideoSubmit.rawValue
        guard command.wordCount == commandBytes / 4, command.reserved == 0,
              replyPlace & 7 == 0, replyPlace >= commandBytes, replyPlace + replyBytes <= memory.count,
              packetBytes <= Int(FACET_VIDEO_LONGEST_PACKET) else { return false }
        if hasPacket {
            guard packetBytes > 0, packetPlace >= commandBytes, packetPlace + packetBytes <= memory.count,
                  packetPlace + packetBytes <= replyPlace || replyPlace + replyBytes <= packetPlace else { return false }
        } else if packetPlace != 0 || packetBytes != 0 { return false }
        var reply = FacetVideoReply()
        reply.status = FacetVideoInvalid.rawValue
        defer { memory.storeBytes(of: reply, toByteOffset: replyPlace, as: FacetVideoReply.self) }
        guard command.session != 0 else { return true }
        if command.operation == FacetVideoTake.rawValue {
            guard command.texture != 0, command.matrix == 601 || command.matrix == 709 else { return true }
        } else if command.texture != 0 || command.matrix != 0 { return true }
        guard (FacetVideoOpen.rawValue...FacetVideoClose.rawValue).contains(command.operation) else { return true }
        do {
            if command.operation == FacetVideoOpen.rawValue {
                guard videos[number]?[command.session] == nil else { return true }
                guard (videos[number]?.count ?? 0) < Int(FACET_VIDEO_SESSIONS) else { reply.status = FacetVideoFull.rawValue; return true }
                let packet = UnsafeRawBufferPointer(rebasing: memory[packetPlace..<packetPlace + packetBytes])
                let decoder = try VideoPacketDecoder(configuration: packet)
                videos[number, default: [:]][command.session] = VideoSession(decoder)
                if contexts[number] == nil, let renderer { contexts[number] = FacetContext(renderer) }
            }
            guard let session = videos[number]?[command.session] else { reply.status = FacetVideoMissing.rawValue; return true }
            reply.backend = session.decoder.backend == .hardware ? FacetVideoHardware.rawValue : FacetVideoSoftware.rawValue
            reply.detail = session.decoder.hardwareFailure ?? 0
            reply.status = FacetVideoOK.rawValue
            switch FacetVideoOperation(command.operation) {
            case FacetVideoSubmit:
                // A failed import retains one output; do not let that bypass the decoder's bound.
                if session.waiting != nil { reply.status = FacetVideoRetry.rawValue; break }
                let packet = UnsafeRawBufferPointer(rebasing: memory[packetPlace..<packetPlace + packetBytes])
                if try !session.decoder.submit(packet) { reply.status = FacetVideoRetry.rawValue }
            case FacetVideoTake:
                if session.waiting == nil { session.waiting = try session.decoder.takeFrame() }
                guard let frame = session.waiting else { reply.status = FacetVideoEmpty.rawValue; return true }
                guard putVideo(frame, context: number, name: command.texture, matrix: command.matrix == 709 ? .bt709 : .bt601) else {
                    reply.status = FacetVideoFailed.rawValue; return true
                }
                reply.presentationTime = frame.time.value; reply.timescale = UInt32(frame.time.timescale)
                if frame.duration.isNumeric, frame.duration.timescale > 0 {
                    reply.flags = MediaVideoHasDuration.rawValue
                    reply.duration = frame.duration.value; reply.durationScale = UInt32(frame.duration.timescale)
                }
                reply.width = UInt32(CVPixelBufferGetWidth(frame.pixels)); reply.height = UInt32(CVPixelBufferGetHeight(frame.pixels))
                session.waiting = nil
            case FacetVideoDrain:
                try session.decoder.finish()
                if contexts[number]?.finish() != true { reply.status = FacetVideoFailed.rawValue }
            case FacetVideoClose:
                session.decoder.close(); videos[number]?[command.session] = nil
            default: break
            }
        } catch {
            reply.status = FacetVideoFailed.rawValue
            reply.detail = (error as? VideoDecoder.Failure)?.status ?? -1
        }
        return true
    }

    /// Decoder-only service; all regions are checked before any guest memory is written.
    private func runAudio(_ memory: UnsafeMutableRawBufferPointer, commandBytes: Int, number: UInt32, isLater: Bool) -> Bool {
        guard !isLater, commandBytes == MemoryLayout<FacetAudioCommand>.size else { return false }
        let command = memory.load(as: FacetAudioCommand.self)
        let packet = Int(command.packetPlace)..<Int(command.packetPlace) + Int(command.packetBytes)
        let output = Int(command.outputPlace)..<Int(command.outputPlace) + Int(command.outputBytes)
        let result = Int(command.replyPlace)..<Int(command.replyPlace) + MemoryLayout<FacetAudioReply>.size
        guard command.wordCount == commandBytes / 4, command.reserved == 0,
              result.lowerBound & 7 == 0, result.lowerBound >= commandBytes, result.upperBound <= memory.count,
              command.packetBytes <= 65536, command.outputBytes <= 4096 else { return false }
        for region in [packet, output] {
            if region.isEmpty { guard region.lowerBound == 0 else { return false }; continue }
            guard region.lowerBound >= commandBytes, region.upperBound <= memory.count, !region.overlaps(result) else { return false }
        }
        guard !packet.overlaps(output), output.lowerBound & 1 == 0 else { return false }
        var reply = FacetAudioReply(status: 1, frames: 0, sampleRate: 0, channels: 0)
        defer { memory.storeBytes(of: reply, toByteOffset: result.lowerBound, as: FacetAudioReply.self) }
        guard command.session != 0 else { return true }
        do {
            switch FacetAudioOperation(command.operation) {
            case FacetAudioOpen:
                guard output.isEmpty, packet.count == 2 || packet.count == 5,
                      audios[number]?[command.session] == nil, (audios[number]?.count ?? 0) < 4 else { return true }
                let decoder = try AudioPacketDecoder(configuration: UnsafeRawBufferPointer(rebasing: memory[packet]))
                audios[number, default: [:]][command.session] = decoder
                reply.sampleRate = decoder.rate; reply.channels = decoder.channels
            case FacetAudioDecode:
                guard !packet.isEmpty, let decoder = audios[number]?[command.session],
                      output.count == 1024 * Int(decoder.channels) * 2 else { return true }
                let samples = try decoder.decode(UnsafeRawBufferPointer(rebasing: memory[packet]))
                samples.withUnsafeBytes { memory.baseAddress!.advanced(by: output.lowerBound).copyMemory(from: $0.baseAddress!, byteCount: $0.count) }
                reply.frames = 1024; reply.sampleRate = decoder.rate; reply.channels = decoder.channels
            case FacetAudioClose:
                guard packet.isEmpty, output.isEmpty else { return true }
                audios[number]?[command.session] = nil
            default: return true
            }
            reply.status = 0
        } catch { reply.status = 2 }
        return true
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
