import CoreMedia
import CoreVideo
import Foundation
import Metal
import VideoToolbox

/// The Mac service's compressed-video backend. Containers, clocks and browser events live above it.
/// Only complete, single-frame samples are accepted. Recreate after a seek or a format change.
public final class VideoDecoder {
    public enum Backend { case hardware, software }
    public struct Failure: Error { public let status: OSStatus }
    public struct Frame {
        public let pixels: CVPixelBuffer
        public let time: CMTime, duration: CMTime
    }
    public let backend: Backend
    public let hardwareFailure: OSStatus?
    public static let capacity = 8

    private final class Output {
        let lock = NSLock()
        var frames: [Frame] = []
        var pending = 0
        var failure: OSStatus?
    }
    private let output = Output(), commands = NSLock()
    private var session: VTDecompressionSession?
    private let format: CMVideoFormatDescription

    public init(format: CMVideoFormatDescription, allowSoftwareFallback: Bool = true) throws {
        self.format = format
        let attributes: [CFString: Any] = [
            kCVPixelBufferPixelFormatTypeKey: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            kCVPixelBufferMetalCompatibilityKey: true,
            kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]
        ]
        func create(hardware: Bool) -> (OSStatus, VTDecompressionSession?) {
            let specification: [CFString: Any] = hardware
                ? [kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder: true]
                : [kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder: false]
            var made: VTDecompressionSession?
            let status = VTDecompressionSessionCreate(allocator: kCFAllocatorDefault, formatDescription: format,
                decoderSpecification: specification as CFDictionary, imageBufferAttributes: attributes as CFDictionary,
                outputCallback: nil, decompressionSessionOut: &made)
            return (status, made)
        }
        var (status, made) = create(hardware: true)
        hardwareFailure = status == noErr ? nil : status
        if status != noErr && allowSoftwareFallback { (status, made) = create(hardware: false) }
        guard status == noErr, let made else { throw Failure(status: status == noErr ? kVTInvalidSessionErr : status) }
        var used: Unmanaged<CFTypeRef>?
        let checked = VTSessionCopyProperty(made, key: kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
            allocator: kCFAllocatorDefault, valueOut: &used)
        let value = used?.takeRetainedValue()
        guard checked == noErr, let hardware = value as? Bool else {
            VTDecompressionSessionInvalidate(made)
            throw Failure(status: checked == noErr ? kVTPropertyNotSupportedErr : checked)
        }
        guard hardware || (allowSoftwareFallback && hardwareFailure != nil) else {
            VTDecompressionSessionInvalidate(made)
            throw Failure(status: kVTCouldNotFindVideoDecoderErr)
        }
        backend = hardware ? .hardware : .software
        session = made
    }

    /// False is backpressure: take an output frame before submitting this sample again.
    /// No queue grows beyond capacity, including frames still being decoded.
    public func submit(_ sample: CMSampleBuffer) throws -> Bool {
        try commands.withLock {
            guard let session else { throw Failure(status: kVTInvalidSessionErr) }
            guard CMSampleBufferDataIsReady(sample), CMSampleBufferGetNumSamples(sample) == 1,
                  let given = CMSampleBufferGetFormatDescription(sample), CMFormatDescriptionEqual(format, otherFormatDescription: given),
                  CMSampleBufferGetPresentationTimeStamp(sample).isNumeric else {
                throw Failure(status: kVTParameterErr)
            }
            let reserved = try output.lock.withLock { () throws -> Bool in
                if let failure = output.failure { throw Failure(status: failure) }
                guard output.frames.count + output.pending < Self.capacity else { return false }
                output.pending += 1
                return true
            }
            guard reserved else { return false }
            let output = output
            let status = VTDecompressionSessionDecodeFrame(session, sampleBuffer: sample,
                flags: [._EnableAsynchronousDecompression], infoFlagsOut: nil) { status, _, image, time, duration in
                output.lock.withLock {
                    output.pending -= 1
                    if status != noErr { output.failure = status }
                    else if let image { output.frames.append(Frame(pixels: image, time: time, duration: duration)) }
                }
            }
            if status != noErr {
                output.lock.withLock { output.pending -= 1; output.failure = status }
                throw Failure(status: status)
            }
            return true
        }
    }

    /// The caller presents by timestamp, not by decode-callback order.
    public func takeFrame() throws -> Frame? {
        try output.lock.withLock {
            if let failure = output.failure { throw Failure(status: failure) }
            return output.frames.isEmpty ? nil : output.frames.removeFirst()
        }
    }

    /// End-of-stream drain. Call away from the browser/UI thread.
    public func finish() throws {
        try commands.withLock {
            guard let session else { throw Failure(status: kVTInvalidSessionErr) }
            let status = VTDecompressionSessionFinishDelayedFrames(session)
            guard status == noErr else { throw Failure(status: status) }
            let waited = VTDecompressionSessionWaitForAsynchronousFrames(session)
            guard waited == noErr else { throw Failure(status: waited) }
            try output.lock.withLock { if let failure = output.failure { throw Failure(status: failure) } }
        }
    }

    /// Waits for callbacks before releasing the session. Idempotent; drops unpresented frames.
    public func close() {
        commands.withLock {
            if let session {
                VTDecompressionSessionWaitForAsynchronousFrames(session)
                VTDecompressionSessionInvalidate(session)
                self.session = nil
            }
            output.lock.withLock { output.frames.removeAll(); output.pending = 0 }
        }
    }
    deinit { close() }
}

/// GPU views of decoded NV12 planes; keeps the pixel buffer and Core Video views alive.
/// A Facet consumer must retain this object until its GPU work finishes.
public final class VideoFrameTextures {
    public let frame: VideoDecoder.Frame
    public let luma: MTLTexture, chroma: MTLTexture
    private let views: [CVMetalTexture]

    public init(frame: VideoDecoder.Frame, cache: CVMetalTextureCache) throws {
        let pixels = frame.pixels
        guard CVPixelBufferGetPixelFormatType(pixels) == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
              CVPixelBufferGetPlaneCount(pixels) == 2 else { throw VideoDecoder.Failure(status: kCVReturnInvalidPixelFormat) }
        var kept: [CVMetalTexture] = [], textures: [MTLTexture] = []
        for plane in 0..<2 {
            var view: CVMetalTexture?
            let status = CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault, cache, pixels, nil,
                plane == 0 ? .r8Unorm : .rg8Unorm, CVPixelBufferGetWidthOfPlane(pixels, plane),
                CVPixelBufferGetHeightOfPlane(pixels, plane), plane, &view)
            guard status == kCVReturnSuccess, let view, let texture = CVMetalTextureGetTexture(view) else {
                throw VideoDecoder.Failure(status: status == kCVReturnSuccess ? kCVReturnError : status)
            }
            kept.append(view); textures.append(texture)
        }
        self.frame = frame; views = kept; luma = textures[0]; chroma = textures[1]
    }
}
