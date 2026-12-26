import AVFoundation
import Mach5Core

/// Plays what the Chime is given on this Mac, on a queue of its own so that the computer
/// never waits for the sound to start.
final class SoundPlayer: @unchecked Sendable {
    private let queue = DispatchQueue(label: "ai.agentiloop.mach5.sound", qos: .userInteractive)
    private var player: AVAudioPlayer?      // only used on the queue, as all that follows
    private let engine = AVAudioEngine(), stream = AVAudioPlayerNode()
    private let format = AVAudioFormat(standardFormatWithSampleRate: Double(Chime.samplesPerSecond), channels: 1)!
    private var isPrepared = false
    private var waitingSamples = 0          // given to the stream and not played yet
    private var goings = 0
    /// So much stays between what comes and what is heard, as neither the computer nor this Mac is always on time.
    private static let cushion = Chime.samplesPerSecond / 20, mostWaiting = Chime.samplesPerSecond / 5

    func play(_ samples: [Int16]) {
        let file = Self.waveFile(samples)
        queue.async { [self] in
            player?.stop()
            player = try? AVAudioPlayer(data: file)
            player?.play()
        }
    }

    /// Plays them after those before. What would be heard much too late, because more comes than is played, is left out.
    func goOn(_ samples: [Int16]) {
        queue.async { [self] in
            guard waitingSamples < Self.mostWaiting else { return }
            goings += 1
            if !engine.isRunning {
                do {
                    if !isPrepared { engine.attach(stream); try engine.connectNode(stream, to: engine.mainMixerNode, fromBus: 0, toBus: 0, format: format); isPrepared = true }
                    try engine.start()
                    try stream.playAudio()
                } catch { return }
            }
            if waitingSamples == 0 { schedule([Int16](repeating: 0, count: Self.cushion)) }
            schedule(samples)
        }
    }

    private func schedule(_ samples: [Int16]) {
        guard let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(samples.count)), let levels = buffer.floatChannelData?[0] else { return }
        buffer.frameLength = AVAudioFrameCount(samples.count)
        for (index, sample) in samples.enumerated() { levels[index] = Float(sample) / 32768 }
        waitingSamples += samples.count
        stream.scheduleBuffer(buffer, completionCallbackType: .dataConsumed) { [self] _ in
            queue.async { [self] in
                waitingSamples -= samples.count
                guard waitingSamples == 0 else { return }
                let last = goings       // if nothing more comes, the engine need not run
                queue.asyncAfter(deadline: .now() + 2) { [self] in if goings == last { stream.stop(); engine.stop() } }
            }
        }
    }

    private static func waveFile(_ samples: [Int16]) -> Data {
        var file = Data()
        func append<Number: FixedWidthInteger>(_ number: Number) { withUnsafeBytes(of: number.littleEndian) { file.append(contentsOf: $0) } }
        let byteCount = UInt32(samples.count * 2), rate = UInt32(Chime.samplesPerSecond)
        file.append(contentsOf: "RIFF".utf8); append(byteCount + 36)
        file.append(contentsOf: "WAVEfmt ".utf8); append(UInt32(16))
        append(UInt16(1)); append(UInt16(1)); append(rate); append(rate * 2); append(UInt16(2)); append(UInt16(16))
        file.append(contentsOf: "data".utf8); append(byteCount)
        for sample in samples { append(sample) }
        return file
    }
}
