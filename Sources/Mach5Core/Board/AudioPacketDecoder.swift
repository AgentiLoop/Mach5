import AVFoundation

/// One AAC-LC access unit at a time. The guest owns demuxing, timestamps and sound output.
/// No file, URL, playback clock or unbounded output queue is retained by the host.
final class AudioPacketDecoder {
    enum Failure: Error { case invalid, conversion }
    let rate: UInt32, channels: UInt32
    private let converter: AVAudioConverter
    private let input: AVAudioCompressedBuffer
    private let output: AVAudioPCMBuffer

    init(configuration: UnsafeRawBufferPointer) throws {
        let bytes = Array(configuration)
        guard bytes.count == 2 || bytes.count == 5 else { throw Failure.invalid }
        let bits = UInt16(bytes[0]) << 8 | UInt16(bytes[1])
        let rates: [UInt32] = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350]
        let frequency = Int(bits >> 7 & 15), channels = UInt32(bits >> 3 & 15)
        guard bits >> 11 == 2, bits & 7 == 0, frequency < rates.count, channels == 1 || channels == 2,
              bytes.count == 2 || Array(bytes[2...]) == [0x56, 0xe5, 0] else { throw Failure.invalid }
        rate = rates[frequency]; self.channels = channels
        var description = AudioStreamBasicDescription(mSampleRate: Double(rate), mFormatID: kAudioFormatMPEG4AAC,
            mFormatFlags: 2, mBytesPerPacket: 0, mFramesPerPacket: 1024, mBytesPerFrame: 0,
            mChannelsPerFrame: channels, mBitsPerChannel: 0, mReserved: 0)
        guard let source = AVAudioFormat(streamDescription: &description),
              let destination = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: Double(rate), channels: channels, interleaved: true),
              let converter = AVAudioConverter(from: source, to: destination),
              let output = AVAudioPCMBuffer(pcmFormat: destination, frameCapacity: 1024) else { throw Failure.conversion }
        converter.primeMethod = .none
        converter.magicCookie = Data(bytes)
        self.converter = converter
        self.output = output
        input = AVAudioCompressedBuffer(format: source, packetCapacity: 1, maximumPacketSize: 65536)
    }

    /// Exactly 1024 interleaved frames, in the host/Arm64 little-endian order.
    func decode(_ packet: UnsafeRawBufferPointer) throws -> [Int16] {
        guard !packet.isEmpty, packet.count <= 65536 else { throw Failure.invalid }
        input.data.copyMemory(from: packet.baseAddress!, byteCount: packet.count)
        input.byteLength = UInt32(packet.count); input.packetCount = 1
        input.packetDescriptions!.pointee = AudioStreamPacketDescription(mStartOffset: 0, mVariableFramesInPacket: 1024, mDataByteSize: UInt32(packet.count))
        var supplied = false, error: NSError?
        output.frameLength = 0
        let status = converter.convert(to: output, error: &error) { [input] _, state in
            if supplied { state.pointee = .noDataNow; return nil }
            supplied = true; state.pointee = .haveData; return input
        }
        guard status != .error, error == nil, supplied, output.frameLength == 1024,
              let samples = output.int16ChannelData?[0] else { throw Failure.conversion }
        return Array(UnsafeBufferPointer(start: samples, count: 1024 * Int(channels)))
    }
}
