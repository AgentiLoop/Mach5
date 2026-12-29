import CoreMedia
import CoreVideo
import Metal
import VideoToolbox
import XCTest
@testable import Mach5Core

final class VideoDecoderTests: XCTestCase {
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
