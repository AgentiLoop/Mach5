import Foundation

/// Keystone: what machine this is, what time it is, and the power switch.
final class Keystone: RegisterDevice {
    static let machineIdentifier: UInt32 = 0x4D43_4835   // 'MCH5'
    static let hardwareRevision: UInt32 = 1
    static let powerOffRequest: UInt32 = 0x4F46_4621     // 'OFF!'
    static let restartRequest: UInt32 = 0x5253_4554      // 'RSET'

    private let memorySize: UInt32, timeBaseFrequency: UInt32, coreMegahertz: UInt32
    /// The clock on the wall, as seconds since the start of 1970 read off the same wall: the
    /// machine knows no time zones.
    public static func localSeconds() -> UInt32 {
        let now = Date()
        return UInt32(truncatingIfNeeded: Int(now.timeIntervalSince1970) + TimeZone.current.secondsFromGMT(for: now))
    }
    /// How far that is ahead of universal time.
    static func secondsAheadOfUniversalTime() -> UInt32 { UInt32(bitPattern: Int32(TimeZone.current.secondsFromGMT())) }
    /// Asked for each time the guest reads the clock.
    var wallClockSeconds: () -> UInt32 = Keystone.localSeconds
    /// How long the guest should let what it says while it starts be read, in milliseconds. 0: nobody looks.
    var startHoldMilliseconds: UInt32 = 0
    private(set) var powerOffRequested = false
    var restartRequested = false

    /// `coreMegahertz` is 0 when nobody can tell.
    init(memorySize: Int, timeBaseFrequency: Int, coreMegahertz: Int) {
        self.memorySize = UInt32(memorySize); self.timeBaseFrequency = UInt32(timeBaseFrequency); self.coreMegahertz = UInt32(coreMegahertz)
    }

    func reset() { powerOffRequested = false; restartRequested = false }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return Self.machineIdentifier
        case 0x04: return Self.hardwareRevision
        case 0x08: return memorySize
        case 0x0C: return timeBaseFrequency
        case 0x10: return coreMegahertz
        case 0x14: return wallClockSeconds()
        case 0x18: return Self.secondsAheadOfUniversalTime()
        case 0x20: return .random(in: 0 ... .max)      // the Mac's own generator, fit for keys
        case 0x24: return startHoldMilliseconds
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        guard offset == 0x1C else { return }
        if value == Self.powerOffRequest { powerOffRequested = true }
        if value == Self.restartRequest { restartRequested = true }
    }
}
