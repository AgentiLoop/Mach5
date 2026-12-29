import CoreMedia
import CoreVideo
import Mach5Raster
import Metal
import VideoToolbox
import XCTest
@testable import Mach5Core

final class VideoDecoderTests: XCTestCase {
    private func readVideo(_ context: FacetContext, name: UInt32 = 1) throws -> [UInt8] {
        let commandBytes = MemoryLayout<FacetTexelsCommand>.size
        let memory = UnsafeMutableRawBufferPointer.allocate(byteCount: commandBytes + 64 * 64 * 4, alignment: 16)
        defer { memory.deallocate() }
        memory.initializeMemory(as: UInt8.self, repeating: 0)
        var command = FacetTexelsCommand()
        command.command = FacetTakeTexels.rawValue; command.wordCount = UInt32(commandBytes / 4)
        command.name = name; command.rowCount = 64; command.place = UInt32(commandBytes)
        memory.storeBytes(of: command, as: FacetTexelsCommand.self)
        let result = context.run(memory, commandBytes: commandBytes, ram: nil, ramPlace: 0)
        XCTAssertEqual(result.failed, 0)
        XCTAssertTrue(result.hasWritten)
        return Array(memory[commandBytes...])
    }

    func testFacetVideoMatricesReplacementAndLifetime() throws {
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        let fixtures: [(UInt8, UInt8, UInt8, FacetContext.VideoMatrix, [Int])] = [
            (16, 128, 128, .bt601, [0, 0, 0, 255]),
            (235, 128, 128, .bt709, [255, 255, 255, 255]),
            (100, 90, 180, .bt601, [181, 70, 21, 255]),
            (100, 90, 180, .bt709, [191, 78, 18, 255])
        ]
        for (y, cb, cr, matrix, expected) in fixtures {
            weak var released: VideoFrameTextures?
            try autoreleasepool {
                var made: CVPixelBuffer?
                let attributes: [CFString: Any] = [kCVPixelBufferMetalCompatibilityKey: true,
                    kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]]
                XCTAssertEqual(CVPixelBufferCreate(kCFAllocatorDefault, 64, 64,
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes as CFDictionary, &made), kCVReturnSuccess)
                let pixels = try XCTUnwrap(made)
                XCTAssertEqual(CVPixelBufferLockBaseAddress(pixels, []), kCVReturnSuccess)
                let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 0))
                memset(luma, Int32(y), CVPixelBufferGetBytesPerRowOfPlane(pixels, 0) * 64)
                let chroma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 1)).assumingMemoryBound(to: UInt8.self)
                for row in 0..<32 {
                    for column in 0..<32 {
                        let offset = row * CVPixelBufferGetBytesPerRowOfPlane(pixels, 1) + column * 2
                        chroma[offset] = cb; chroma[offset + 1] = cr
                    }
                }
                XCTAssertEqual(CVPixelBufferUnlockBaseAddress(pixels, []), kCVReturnSuccess)
                let frame = VideoDecoder.Frame(pixels: pixels, time: .zero, duration: CMTime(value: 1, timescale: 30))
                let views = try VideoFrameTextures(frame: frame, cache: cache)
                released = views
                XCTAssertFalse(context.importVideo(views, name: 0, matrix: matrix))
                XCTAssertTrue(context.importVideo(views, name: 1, matrix: matrix))
            }
            // Only submitted GPU work owns the input now; readback also waits for that conversion.
            let bytes = try readVideo(context)
            for offset in stride(from: 0, to: bytes.count, by: 4) {
                for channel in 0..<4 { XCTAssertEqual(Int(bytes[offset + channel]), expected[channel], accuracy: 1) }
            }
            XCTAssertNil(released)
        }
    }
    func testFacetVideoDrainWithoutReadback() throws {
        final class WeakFrame {
            weak var value: VideoFrameTextures?
            init(_ value: VideoFrameTextures) { self.value = value }
        }
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        let frame = try XCTUnwrap(decoder.takeFrame())
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        XCTAssertTrue(context.finish())
        for useEmptyBatch in [false, true] {
            var released: [WeakFrame] = []
            // More than the tracking bound, without intervening readback or explicit drains.
            for _ in 0..<24 {
                try autoreleasepool {
                    let views = try VideoFrameTextures(frame: frame, cache: cache)
                    released.append(WeakFrame(views))
                    XCTAssertTrue(context.importVideo(views, name: 1, matrix: .bt709))
                }
            }
            if useEmptyBatch {
                let result = context.run(UnsafeMutableRawBufferPointer(start: nil, count: 0),
                    commandBytes: 0, ram: nil, ramPlace: 0)
                XCTAssertEqual(result.failed, 0)
            } else { XCTAssertTrue(context.finish()) }
            XCTAssertTrue(released.allSatisfy { $0.value == nil })
            XCTAssertTrue(context.finish())
            let bytes = try readVideo(context)
            XCTAssertEqual(Int(bytes[0]), 19, accuracy: 5)
            XCTAssertEqual(bytes[3], 255)
        }
    }

    func testFacetDeviceVideoReadbackAndLifecycle() throws {
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertEqual(decoder.backend, .hardware)
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        let frame = try XCTUnwrap(decoder.takeFrame())
        let bus = try MemoryBus(ramSize: 1 << 20, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        bus.isLittleEndian = true
        let facet = Facet(bus: bus)
        defer { facet.reset() }
        XCTAssertEqual(facet.readRegister(0), 1)
        let request = UnsafeMutableRawPointer(bus.ramPointer + 256)
        let work = UnsafeMutableRawPointer(bus.ramPointer + 16384)
        let commandBytes = MemoryLayout<FacetTexelsCommand>.size
        func batch(readback: Bool = false, context: UInt32 = 1) throws {
            let words: [UInt32] = [16384, 32768, readback ? UInt32(commandBytes) : 0, 0, 0, context, 1, 0, 0, 0, 0]
            for (index, word) in words.enumerated() { request.storeBytes(of: word.littleEndian, toByteOffset: index * 4, as: UInt32.self) }
            if readback {
                var command = FacetTexelsCommand()
                command.command = FacetTakeTexels.rawValue; command.wordCount = UInt32(commandBytes / 4)
                command.name = 7; command.rowCount = 64; command.place = UInt32(commandBytes)
                work.storeBytes(of: command, as: FacetTexelsCommand.self)
            }
            let finished = expectation(description: "Facet device batch")
            facet.onDone = { finished.fulfill() }
            facet.writeRegister(0x10, 256)
            XCTAssertTrue(facet.isBusy)
            XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            guard XCTWaiter.wait(for: [finished], timeout: 10) == .completed else {
                XCTFail("Facet device did not finish")
                throw VideoDecoder.Failure(status: kVTParameterErr)
            }
            facet.settle()
            facet.onDone = {}
            XCTAssertFalse(facet.isBusy)
            XCTAssertTrue(facet.raisesInterrupt)
            XCTAssertEqual(request.load(fromByteOffset: 24, as: UInt32.self), 0)
            XCTAssertEqual(request.load(fromByteOffset: 28, as: UInt32.self), 0)
            facet.writeRegister(0x1C, 0)
            XCTAssertFalse(facet.raisesInterrupt)
        }
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        try batch()
        XCTAssertFalse(facet.importVideo(frame, context: UInt32(Facet.contextCount), name: 7, matrix: .bt709))
        XCTAssertFalse(facet.importVideo(frame, context: 2, name: 7, matrix: .bt709))
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 0, matrix: .bt709))
        facet.isEnabled = false
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        facet.isEnabled = true
        bus.isLittleEndian = false
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        bus.isLittleEndian = true
        let renderer = try XCTUnwrap(FacetRenderer())
        let reference = FacetContext(renderer)
        var cache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &cache), kCVReturnSuccess)
        let views = try VideoFrameTextures(frame: frame, cache: XCTUnwrap(cache))
        XCTAssertTrue(reference.importVideo(views, name: 7, matrix: .bt709))
        let expected = try readVideo(reference, name: 7)
        for useReset in [false, true] {
            XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            try batch()
            try batch(readback: true)
            XCTAssertEqual(Array(UnsafeRawBufferPointer(start: work + commandBytes, count: expected.count)), expected)
            // Closing or resetting also drains a conversion that has not been read back.
            XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            if useReset { facet.reset() } else { facet.writeRegister(0x18, 1) }
            XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            try batch()
        }
        XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        try batch(readback: true)
        XCTAssertEqual(Array(UnsafeRawBufferPointer(start: work + commandBytes, count: expected.count)), expected)
        XCTAssertEqual(facet.failureCount, 0)
    }

    private func packetWord<T: FixedWidthInteger>(_ value: T, at offset: Int, in bytes: inout [UInt8]) {
        var value = value.littleEndian
        withUnsafeBytes(of: &value) { bytes.replaceSubrange(offset..<offset + $0.count, with: $0) }
    }

    private func configurationPacket(_ format: CMVideoFormatDescription) throws -> [UInt8] {
        let h264 = CMFormatDescriptionGetMediaSubType(format) == kCMVideoCodecType_H264
        var bytes = [UInt8](repeating: 0, count: Int(MEDIA_VIDEO_CONFIG_BYTES))
        var count = 0, length: Int32 = 0, index = 0
        repeat {
            var pointer: UnsafePointer<UInt8>?, size = 0
            let status = h264
                ? CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size, parameterSetCountOut: &count, nalUnitHeaderLengthOut: &length)
                : CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size, parameterSetCountOut: &count, nalUnitHeaderLengthOut: &length)
            XCTAssertEqual(status, noErr)
            let start = bytes.count
            bytes += [UInt8](repeating: 0, count: 4)
            packetWord(UInt32(size), at: start, in: &bytes)
            bytes += UnsafeBufferPointer(start: try XCTUnwrap(pointer), count: size)
            index += 1
        } while index < count
        for (index, value) in [MEDIA_VIDEO_VERSION, UInt32(bytes.count), h264 ? MediaVideoH264.rawValue : MediaVideoHEVC.rawValue,
            UInt32(length), UInt32(count), UInt32(0)].enumerated() { packetWord(value, at: index * 4, in: &bytes) }
        return bytes
    }

    private func framePacket(_ sample: CMSampleBuffer) throws -> [UInt8] {
        let block = try XCTUnwrap(CMSampleBufferGetDataBuffer(sample)), header = Int(MEDIA_VIDEO_FRAME_BYTES)
        let size = CMBlockBufferGetDataLength(block)
        var bytes = [UInt8](repeating: 0, count: header + size)
        let status = bytes.withUnsafeMutableBytes { CMBlockBufferCopyDataBytes(block, atOffset: 0, dataLength: size, destination: $0.baseAddress! + header) }
        XCTAssertEqual(status, noErr)
        let time = CMSampleBufferGetPresentationTimeStamp(sample)
        let duration = CMTimeConvertScale(CMSampleBufferGetDuration(sample), timescale: time.timescale, method: .default)
        packetWord(MEDIA_VIDEO_VERSION, at: 0, in: &bytes)
        packetWord(UInt32(bytes.count), at: 4, in: &bytes)
        packetWord(time.value, at: 8, in: &bytes)
        packetWord(duration.value, at: 24, in: &bytes)
        packetWord(UInt32(time.timescale), at: 32, in: &bytes)
        packetWord(MediaVideoHasDuration.rawValue, at: 36, in: &bytes)
        return bytes
    }

    func testVideoPacketsDecodeOwnedBytesAndBackpressure() throws {
        XCTAssertEqual(MemoryLayout<MediaVideoConfig>.size, Int(MEDIA_VIDEO_CONFIG_BYTES))
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.size, Int(MEDIA_VIDEO_FRAME_BYTES))
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.offset(of: \.presentationTime), 8)
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.offset(of: \.timescale), 32)
        for codec in [kCMVideoCodecType_H264, kCMVideoCodecType_HEVC] {
            let input = try samples(codec: codec, count: VideoDecoder.capacity + 1)
            var config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(input[0])))
            let decoder = try config.withUnsafeBytes { try VideoPacketDecoder(configuration: $0) }
            defer { decoder.close() }
            config = [UInt8](repeating: 0, count: config.count)
            XCTAssertEqual(decoder.backend, .hardware)
            XCTAssertNil(decoder.hardwareFailure)
            for sample in input.prefix(VideoDecoder.capacity) {
                var packet = try framePacket(sample)
                XCTAssertTrue(try packet.withUnsafeBytes { try decoder.submit($0) })
                // Neither the asynchronous decoder nor its format can borrow the caller's bytes.
                packet.withUnsafeMutableBytes { _ = $0.initializeMemory(as: UInt8.self, repeating: 0) }
            }
            let last = try framePacket(input.last!)
            XCTAssertFalse(try last.withUnsafeBytes { try decoder.submit($0) })
            try decoder.finish()
            var frames: [VideoDecoder.Frame] = []
            while let frame = try decoder.takeFrame() { frames.append(frame) }
            XCTAssertEqual(frames.count, VideoDecoder.capacity)
            XCTAssertTrue(try last.withUnsafeBytes { try decoder.submit($0) })
            try decoder.finish()
            frames.append(try XCTUnwrap(decoder.takeFrame()))
            XCTAssertNil(try decoder.takeFrame())
            frames.sort { $0.time < $1.time }
            for (index, frame) in frames.enumerated() {
                XCTAssertEqual(CMTimeCompare(frame.time, CMSampleBufferGetPresentationTimeStamp(input[index])), 0)
                XCTAssertEqual(CMTimeCompare(frame.duration, CMSampleBufferGetDuration(input[index])), 0)
                XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
                let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).load(as: UInt8.self)
                XCTAssertEqual(Int(luma), index % 2 == 0 ? 32 : 192, accuracy: 4)
                XCTAssertEqual(CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            }
            decoder.close()
            XCTAssertThrowsError(try last.withUnsafeBytes { try decoder.submit($0) })
        }
    }

    func testVideoPacketsRejectMalformedInput() throws {
        let sample = try XCTUnwrap(try samples(count: 1).first)
        let config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(sample)))
        func rejectConfig(_ bytes: [UInt8]) {
            XCTAssertThrowsError(try bytes.withUnsafeBytes { try VideoPacketDecoder(configuration: $0) })
        }
        for size in 0..<config.count { rejectConfig(Array(config.prefix(size))) }
        for (offset, value): (Int, UInt32) in [(0, 2), (4, 0), (8, 99), (12, 3), (16, 0), (16, 17), (20, 2), (24, 0), (24, UInt32.max)] {
            var bytes = config
            packetWord(value, at: offset, in: &bytes)
            rejectConfig(bytes)
        }
        var extra = config + [0]
        packetWord(UInt32(extra.count), at: 4, in: &extra)
        rejectConfig(extra)
        rejectConfig([UInt8](repeating: 0, count: Int(MEDIA_VIDEO_LONGEST_CONFIG) + 1))
        // Byte-aligned shared-memory views must work too.
        let unaligned = [UInt8(0)] + config
        let decoder = try unaligned.withUnsafeBytes { try VideoPacketDecoder(configuration: UnsafeRawBufferPointer(rebasing: $0[1...])) }
        defer { decoder.close() }
        let packet = try framePacket(sample)
        func rejectFrame(_ bytes: [UInt8]) {
            XCTAssertThrowsError(try bytes.withUnsafeBytes { try decoder.submit($0) })
        }
        for size in 0..<packet.count { rejectFrame(Array(packet.prefix(size))) }
        for (offset, value): (Int, UInt32) in [(0, 2), (4, 0), (32, 0), (32, UInt32.max), (36, 4), (16, 1), (40, 0), (40, UInt32.max)] {
            var bytes = packet
            packetWord(value, at: offset, in: &bytes)
            rejectFrame(bytes)
        }
        var negative = packet
        packetWord(Int64(-1), at: 24, in: &negative)
        rejectFrame(negative)
        var absentDuration = packet
        packetWord(UInt32(0), at: 36, in: &absentDuration)
        rejectFrame(absentDuration)
        extra = packet + [0]
        packetWord(UInt32(extra.count), at: 4, in: &extra)
        rejectFrame(extra)
        rejectFrame([UInt8](repeating: 0, count: Int(MEDIA_VIDEO_LONGEST_FRAME) + 1))
        var valid = [UInt8(0)] + packet
        packetWord(Int64(-1), at: 9, in: &valid)
        packetWord(Int64(-2), at: 17, in: &valid)
        packetWord(MediaVideoHasDuration.rawValue | MediaVideoHasDecodeTime.rawValue, at: 37, in: &valid)
        XCTAssertTrue(try valid.withUnsafeBytes { try decoder.submit(UnsafeRawBufferPointer(rebasing: $0[1...])) })
        try decoder.finish()
        XCTAssertEqual(try XCTUnwrap(decoder.takeFrame()).time.value, -1)
    }

    private final class Encoded {
        let lock = NSLock()
        var samples: [CMSampleBuffer] = []
        var failure: OSStatus?
    }

    /// Original silent footage: alternating dark and light NV12 frames, compressed locally.
    private func samples(codec: CMVideoCodecType = kCMVideoCodecType_H264, count: Int = 12) throws -> [CMSampleBuffer] {
        let output = Encoded()
        var made: VTCompressionSession?
        XCTAssertEqual(VTCompressionSessionCreate(allocator: kCFAllocatorDefault, width: 64, height: 64,
            codecType: codec, encoderSpecification: nil, imageBufferAttributes: nil,
            compressedDataAllocator: nil, outputCallback: nil, refcon: nil, compressionSessionOut: &made), noErr)
        let session = try XCTUnwrap(made)
        defer { VTCompressionSessionInvalidate(session) }
        XCTAssertEqual(VTSessionSetProperty(session, key: kVTCompressionPropertyKey_AllowFrameReordering, value: kCFBooleanFalse), noErr)
        XCTAssertEqual(VTSessionSetProperty(session, key: kVTCompressionPropertyKey_RealTime, value: kCFBooleanTrue), noErr)
        XCTAssertEqual(VTCompressionSessionPrepareToEncodeFrames(session), noErr)
        for index in 0..<count {
            var madePixels: CVPixelBuffer?
            let attributes: [CFString: Any] = [kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]]
            XCTAssertEqual(CVPixelBufferCreate(kCFAllocatorDefault, 64, 64,
                kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes as CFDictionary, &madePixels), kCVReturnSuccess)
            let pixels = try XCTUnwrap(madePixels)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(pixels, []), kCVReturnSuccess)
            for plane in 0..<2 {
                let address = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, plane))
                memset(address, plane == 0 ? (index % 2 == 0 ? 32 : 192) : 128,
                    CVPixelBufferGetBytesPerRowOfPlane(pixels, plane) * CVPixelBufferGetHeightOfPlane(pixels, plane))
            }
            XCTAssertEqual(CVPixelBufferUnlockBaseAddress(pixels, []), kCVReturnSuccess)
            let status = VTCompressionSessionEncodeFrame(session, imageBuffer: pixels,
                presentationTimeStamp: CMTime(value: Int64(index), timescale: 30), duration: CMTime(value: 1, timescale: 30),
                frameProperties: nil, infoFlagsOut: nil) { status, _, sample in
                output.lock.withLock {
                    if status != noErr { output.failure = status }
                    else if let sample { output.samples.append(sample) }
                }
            }
            XCTAssertEqual(status, noErr)
        }
        XCTAssertEqual(VTCompressionSessionCompleteFrames(session, untilPresentationTimeStamp: .invalid), noErr)
        return try output.lock.withLock {
            if let failure = output.failure { throw VideoDecoder.Failure(status: failure) }
            XCTAssertEqual(output.samples.count, count)
            return output.samples.sorted { CMSampleBufferGetPresentationTimeStamp($0) < CMSampleBufferGetPresentationTimeStamp($1) }
        }
    }

    private func hardwareFrames(codec: CMVideoCodecType) throws {
        let input = try samples(codec: codec)
        let first = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(first)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertEqual(decoder.backend, .hardware)
        XCTAssertNil(decoder.hardwareFailure)
        for sample in input.prefix(VideoDecoder.capacity) { XCTAssertTrue(try decoder.submit(sample)) }
        XCTAssertFalse(try decoder.submit(input[VideoDecoder.capacity]), "queue must apply backpressure, not lose a frame")
        try decoder.finish()
        var frames: [VideoDecoder.Frame] = []
        while let frame = try decoder.takeFrame() { frames.append(frame) }
        XCTAssertEqual(frames.count, VideoDecoder.capacity)
        for sample in input.dropFirst(VideoDecoder.capacity) { XCTAssertTrue(try decoder.submit(sample)) }
        try decoder.finish()
        while let frame = try decoder.takeFrame() { frames.append(frame) }
        frames.sort { $0.time < $1.time }
        XCTAssertEqual(frames.count, input.count)
        for (index, frame) in frames.enumerated() {
            XCTAssertEqual(CMTimeCompare(frame.time, CMTime(value: Int64(index), timescale: 30)), 0)
            XCTAssertEqual(CVPixelBufferGetWidth(frame.pixels), 64)
            XCTAssertEqual(CVPixelBufferGetHeight(frame.pixels), 64)
            XCTAssertEqual(CVPixelBufferGetPixelFormatType(frame.pixels), kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).load(as: UInt8.self)
            XCTAssertEqual(Int(luma), index % 2 == 0 ? 32 : 192, accuracy: 4)
            XCTAssertEqual(CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
        }
        let device = try XCTUnwrap(MTLCreateSystemDefaultDevice())
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        let views = try VideoFrameTextures(frame: XCTUnwrap(frames.first), cache: cache)
        XCTAssertEqual(views.luma.pixelFormat, .r8Unorm)
        XCTAssertEqual(views.chroma.pixelFormat, .rg8Unorm)
        XCTAssertEqual(views.luma.width, 64)
        XCTAssertEqual(views.chroma.width, 32)
        let queue = try XCTUnwrap(device.makeCommandQueue())
        let command = try XCTUnwrap(queue.makeCommandBuffer())
        let blit = try XCTUnwrap(command.makeBlitCommandEncoder())
        let readback = try XCTUnwrap(device.makeBuffer(length: 256 * 64, options: .storageModeShared))
        blit.copy(from: views.luma, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0),
            sourceSize: MTLSize(width: 64, height: 64, depth: 1), to: readback, destinationOffset: 0,
            destinationBytesPerRow: 256, destinationBytesPerImage: 256 * 64)
        blit.endEncoding()
        command.commit(); command.waitUntilCompleted()
        XCTAssertEqual(command.status, .completed)
        XCTAssertNil(command.error)
        XCTAssertEqual(Int(readback.contents().load(as: UInt8.self)), 32, accuracy: 4)
        withExtendedLifetime(views) {}
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        for frame in frames {
            let converted = try VideoFrameTextures(frame: frame, cache: cache)
            XCTAssertTrue(context.importVideo(converted, name: 1, matrix: .bt709))
            let bytes = try readVideo(context)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            defer { CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly) }
            let yPlane = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).assumingMemoryBound(to: UInt8.self)
            let uvPlane = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 1)).assumingMemoryBound(to: UInt8.self)
            for row in 0..<64 {
                for column in 0..<64 {
                    let y = (Double(yPlane[row * CVPixelBufferGetBytesPerRowOfPlane(frame.pixels, 0) + column]) - 16) / 219
                    let uv = row / 2 * CVPixelBufferGetBytesPerRowOfPlane(frame.pixels, 1) + column / 2 * 2
                    let cb = (Double(uvPlane[uv]) - 128) / 224, cr = (Double(uvPlane[uv + 1]) - 128) / 224
                    let expected = [y + 1.5748 * cr, y - 0.187324 * cb - 0.468124 * cr, y + 1.8556 * cb]
                    let offset = (row * 64 + column) * 4
                    for channel in 0..<3 {
                        XCTAssertEqual(Int(bytes[offset + channel]), Int((min(1, max(0, expected[channel])) * 255).rounded()), accuracy: 1)
                    }
                    XCTAssertEqual(bytes[offset + 3], 255)
                }
            }
        }
    }

    func testH264HardwareDecodeAndMetalPlanes() throws { try hardwareFrames(codec: kCMVideoCodecType_H264) }
    func testHEVCHardwareDecodeAndMetalPlanes() throws { try hardwareFrames(codec: kCMVideoCodecType_HEVC) }

    func testInvalidTimeAndClosedSession() throws {
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)))
        var invalid: CMSampleBuffer?
        var timing = CMSampleTimingInfo(duration: .invalid, presentationTimeStamp: .invalid, decodeTimeStamp: .invalid)
        XCTAssertEqual(CMSampleBufferCreateCopyWithNewTiming(allocator: kCFAllocatorDefault, sampleBuffer: sample,
            sampleTimingEntryCount: 1, sampleTimingArray: &timing, sampleBufferOut: &invalid), noErr)
        XCTAssertThrowsError(try decoder.submit(XCTUnwrap(invalid))) { error in
            XCTAssertEqual((error as? VideoDecoder.Failure)?.status, kVTParameterErr)
        }
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        XCTAssertNotNil(try decoder.takeFrame())
        XCTAssertNil(try decoder.takeFrame())
        decoder.close(); decoder.close()
        XCTAssertThrowsError(try decoder.submit(sample)) { error in
            XCTAssertEqual((error as? VideoDecoder.Failure)?.status, kVTInvalidSessionErr)
        }
        XCTAssertThrowsError(try decoder.finish())
        XCTAssertNil(try decoder.takeFrame())
    }

    func testCloseWhileFramesArePending() throws {
        let input = try samples(count: VideoDecoder.capacity)
        let first = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(first)))
        for sample in input { XCTAssertTrue(try decoder.submit(sample)) }
        decoder.close()
        XCTAssertNil(try decoder.takeFrame())
    }
}
