import AVFoundation
import Mach5Core

/// Plays what the Chime is given on this Mac, on a queue of its own so that the computer
/// never waits for the sound to start.
final class SoundPlayer: @unchecked Sendable {
    private let queue = DispatchQueue(label: "ai.agentiloop.mach5.sound", qos: .userInteractive)
    private var player: AVAudioPlayer?      // only used on the queue

    func play(_ samples: [Int16]) {
        let file = Self.waveFile(samples)
        queue.async { [self] in
            player?.stop()
            player = try? AVAudioPlayer(data: file)
            player?.play()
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
