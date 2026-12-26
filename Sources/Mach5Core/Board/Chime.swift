/// Chime: plays short sounds. The guest names a place in memory with 16-bit samples, one
/// channel at 22050 a second; writing how many there are takes them and starts the sound, or
/// has them go on where the last such ones end, beside it.
public final class Chime: RegisterDevice {
    public static let samplesPerSecond = 22050
    static let longestSound = 32768     // samples

    /// Plays a sound in place of the one before; called on the computer's thread.
    public var onPlay: (([Int16]) -> Void)?
    /// Plays samples after those it was given before; called on the computer's thread.
    public var onGoOn: (([Int16]) -> Void)?

    private let bus: MemoryBus
    private var address: UInt32 = 0

    init(bus: MemoryBus) { self.bus = bus }

    func reset() { address = 0 }

    override func readRegister(_ offset: UInt32) -> UInt32 { offset == 0x00 ? address : 0 }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x00: address = value
        case 0x04: play(sampleCount: Int(value), onPlay)
        case 0x08: play(sampleCount: Int(value), onGoOn)
        default: break
        }
    }

    private func play(sampleCount: Int, _ listener: (([Int16]) -> Void)?) {
        guard let listener, sampleCount > 0, sampleCount <= Self.longestSound, Int(address) + sampleCount * 2 <= bus.memorySize else { return }
        let bytes = bus.readDMA(address, count: sampleCount * 2)
        listener((0..<sampleCount).map { Int16(bitPattern: UInt16(bytes[$0 * 2]) << 8 | UInt16(bytes[$0 * 2 + 1])) })
    }
}
