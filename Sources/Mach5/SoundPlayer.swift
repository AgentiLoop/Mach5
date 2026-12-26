import AVFoundation
import Mach5Core

/// Plays what the Chime is given on this Mac, on a queue of its own so that the computer
/// never waits for the sound to start.
final class SoundPlayer: @unchecked Sendable {
    private let queue = DispatchQueue(label: "ai.agentiloop.mach5.sound", qos: .userInteractive)
    private var player: AVAudioPlayer?      // only used on the queue, as all that follows
    private let stream = SoundStream()
    private var engine: AVAudioEngine?
    private var goings = 0, takingsBefore = 0, lastTaking = 0.0, lastStart = -Double.infinity
    /// If the Mac has taken nothing for so many seconds, or could not begin, it is tried anew.
    private static let patience = 0.5

    func play(_ samples: [Int16]) {
        let file = Self.waveFile(samples)
        queue.async { [self] in
            player?.stop()
            player = try? AVAudioPlayer(data: file)
            player?.play()
        }
    }

    /// Plays them after those before.
    func goOn(_ samples: [Int16]) {
        stream.add(samples)
        queue.async { [self] in
            goings += 1
            keepPlaying()
            let last = goings       // if nothing more comes, the engine need not run
            queue.asyncAfter(deadline: .now() + 2) { [self] in if goings == last { engine?.stop(); engine = nil } }
        }
    }

    /// The engine stops by itself when the Mac gets another loudspeaker, or sleeps, and may stand still without saying so.
    /// A new one takes over then: nothing of the old one is worth keeping.
    private func keepPlaying() {
        let now = ProcessInfo.processInfo.systemUptime, takings = stream.takingCount
        if takings != takingsBefore { takingsBefore = takings; lastTaking = now }
        if let engine, engine.isRunning, now - max(lastTaking, lastStart) < Self.patience { return }
        guard now - lastStart >= Self.patience || engine?.isRunning == false else { return }
        lastStart = now
        engine?.stop()
        engine = nil
        let started = AVAudioEngine(), format = AVAudioFormat(standardFormatWithSampleRate: Double(SoundStream.samplesPerSecond), channels: 1)!
        let source = AVAudioSourceNode(format: format) { [stream] _, _, count, buffers in
            for buffer in UnsafeMutableAudioBufferListPointer(buffers) {
                if let levels = buffer.mData?.assumingMemoryBound(to: Float.self) { stream.take(into: levels, count: Int(count)) }
            }
            return noErr
        }
        started.attach(source)
        do {
            try started.connectNode(source, to: started.mainMixerNode, fromBus: 0, toBus: 0, format: format)
            try started.start()
            engine = started
        } catch { started.stop() }      // there is no loudspeaker now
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
