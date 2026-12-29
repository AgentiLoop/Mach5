import CoreMedia
import Foundation
import Mach5Raster
import VideoToolbox

/// Mac adapter for X51/Shared/MediaVideo.h. The transport supplies stable bytes during each call.
/// This owns compressed input before returning; it does not own a browser clock or a Facet context.
final class VideoPacketDecoder {
    private let decoder: VideoDecoder, format: CMVideoFormatDescription
    private let nalLength: Int
    var backend: VideoDecoder.Backend { decoder.backend }
    var hardwareFailure: OSStatus? { decoder.hardwareFailure }

    private static func check(_ status: OSStatus) throws {
        if status != noErr { throw VideoDecoder.Failure(status: status) }
    }
    private static func require(_ valid: Bool) throws {
        if !valid { throw VideoDecoder.Failure(status: kVTParameterErr) }
    }
    private static func word(_ bytes: UnsafeRawBufferPointer, _ offset: Int) -> UInt32 {
        UInt32(littleEndian: bytes.loadUnaligned(fromByteOffset: offset, as: UInt32.self))
    }
    private static func time(_ bytes: UnsafeRawBufferPointer, _ offset: Int) -> Int64 {
        Int64(littleEndian: bytes.loadUnaligned(fromByteOffset: offset, as: Int64.self))
    }

    init(configuration bytes: UnsafeRawBufferPointer) throws {
        try Self.require(bytes.count >= Int(MEDIA_VIDEO_CONFIG_BYTES) && bytes.count <= Int(MEDIA_VIDEO_LONGEST_CONFIG))
        try Self.require(Self.word(bytes, 0) == MEDIA_VIDEO_VERSION && Int(Self.word(bytes, 4)) == bytes.count)
        let codec = Self.word(bytes, 8), length = Int(Self.word(bytes, 12)), count = Int(Self.word(bytes, 16)), flags = Self.word(bytes, 20)
        try Self.require(codec == MediaVideoH264.rawValue || codec == MediaVideoHEVC.rawValue)
        try Self.require([1, 2, 4].contains(length) && count > 0 && count <= MEDIA_VIDEO_MOST_PARAMETERS && flags & ~MediaVideoAllowSoftware.rawValue == 0)
        var pointers: [UnsafePointer<UInt8>] = [], sizes: [Int] = [], offset = Int(MEDIA_VIDEO_CONFIG_BYTES)
        for _ in 0..<count {
            try Self.require(bytes.count - offset >= 4)
            let size = Int(Self.word(bytes, offset))
            offset += 4
            try Self.require(size > 0 && size <= bytes.count - offset)
            pointers.append(bytes.baseAddress!.advanced(by: offset).assumingMemoryBound(to: UInt8.self))
            sizes.append(size)
            offset += size
        }
        try Self.require(offset == bytes.count)
        var made: CMVideoFormatDescription?
        let status = pointers.withUnsafeBufferPointer { pointers in sizes.withUnsafeBufferPointer { sizes in
            if codec == MediaVideoH264.rawValue {
                return CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: kCFAllocatorDefault,
                    parameterSetCount: count, parameterSetPointers: pointers.baseAddress!, parameterSetSizes: sizes.baseAddress!,
                    nalUnitHeaderLength: Int32(length), formatDescriptionOut: &made)
            }
            return CMVideoFormatDescriptionCreateFromHEVCParameterSets(allocator: kCFAllocatorDefault,
                parameterSetCount: count, parameterSetPointers: pointers.baseAddress!, parameterSetSizes: sizes.baseAddress!,
                nalUnitHeaderLength: Int32(length), extensions: nil, formatDescriptionOut: &made)
        } }
        try Self.check(status)
        guard let made else { throw VideoDecoder.Failure(status: kVTParameterErr) }
        format = made; nalLength = length
        decoder = try VideoDecoder(format: made, allowSoftwareFallback: flags & MediaVideoAllowSoftware.rawValue != 0)
    }

    /// False consumes nothing. Retry after taking output; malformed packets never reach the decoder.
    func submit(_ bytes: UnsafeRawBufferPointer) throws -> Bool {
        let header = Int(MEDIA_VIDEO_FRAME_BYTES)
        try Self.require(bytes.count > header && bytes.count <= Int(MEDIA_VIDEO_LONGEST_FRAME))
        try Self.require(Self.word(bytes, 0) == MEDIA_VIDEO_VERSION && Int(Self.word(bytes, 4)) == bytes.count)
        let scale = Self.word(bytes, 32), flags = Self.word(bytes, 36)
        let pts = Self.time(bytes, 8), dts = Self.time(bytes, 16), duration = Self.time(bytes, 24)
        let hasDTS = flags & MediaVideoHasDecodeTime.rawValue != 0, hasDuration = flags & MediaVideoHasDuration.rawValue != 0
        try Self.require(scale > 0 && scale <= Int32.max && flags & ~(MediaVideoHasDecodeTime.rawValue | MediaVideoHasDuration.rawValue) == 0)
        try Self.require((hasDTS || dts == 0) && (hasDuration ? duration >= 0 : duration == 0))
        var offset = header
        while offset < bytes.count {
            try Self.require(bytes.count - offset >= nalLength)
            var size = 0
            for byte in bytes[offset..<offset + nalLength] { size = size << 8 | Int(byte) }
            offset += nalLength
            try Self.require(size > 0 && size <= bytes.count - offset)
            offset += size
        }
        var block: CMBlockBuffer?
        var size = bytes.count - header
        try Self.check(CMBlockBufferCreateWithMemoryBlock(allocator: kCFAllocatorDefault, memoryBlock: nil,
            blockLength: size, blockAllocator: kCFAllocatorDefault, customBlockSource: nil,
            offsetToData: 0, dataLength: size, flags: 0, blockBufferOut: &block))
        guard let block else { throw VideoDecoder.Failure(status: kVTParameterErr) }
        try Self.check(CMBlockBufferReplaceDataBytes(with: bytes.baseAddress! + header, blockBuffer: block,
            offsetIntoDestination: 0, dataLength: size))
        var timing = CMSampleTimingInfo(duration: hasDuration ? CMTime(value: duration, timescale: Int32(scale)) : .invalid,
            presentationTimeStamp: CMTime(value: pts, timescale: Int32(scale)),
            decodeTimeStamp: hasDTS ? CMTime(value: dts, timescale: Int32(scale)) : .invalid)
        var sample: CMSampleBuffer?
        try Self.check(CMSampleBufferCreateReady(allocator: kCFAllocatorDefault, dataBuffer: block, formatDescription: format,
            sampleCount: 1, sampleTimingEntryCount: 1, sampleTimingArray: &timing,
            sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sample))
        guard let sample else { throw VideoDecoder.Failure(status: kVTParameterErr) }
        return try decoder.submit(sample)
    }

    func takeFrame() throws -> VideoDecoder.Frame? { try decoder.takeFrame() }
    func finish() throws { try decoder.finish() }
    func close() { decoder.close() }
}
