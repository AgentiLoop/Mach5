import Foundation

/// Keystone: what machine this is, what time it is, and the power switch.
final class Keystone: RegisterDevice {
    static let machineIdentifier: UInt32 = 0x4D43_4835   // 'MCH5'
    static let hardwareRevision: UInt32 = 1
    static let powerOffRequest: UInt32 = 0x4F46_4621     // 'OFF!'
    static let restartRequest: UInt32 = 0x5253_4554      // 'RSET'

    private let memorySize: UInt32
    /// Seconds since 1970, asked for each time the guest reads the clock.
    var wallClockSeconds: () -> UInt32 = { UInt32(truncatingIfNeeded: Int(Date().timeIntervalSince1970)) }
    private(set) var powerOffRequested = false
    var restartRequested = false

    init(memorySize: Int) { self.memorySize = UInt32(memorySize) }

    func reset() { powerOffRequested = false; restartRequested = false }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return Self.machineIdentifier
        case 0x04: return Self.hardwareRevision
        case 0x08: return memorySize
        case 0x0C: return UInt32(Mach5Computer.timeBaseFrequency)
        case 0x10: return UInt32(Mach5Computer.coreFrequency)
        case 0x14: return wallClockSeconds()
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        guard offset == 0x1C else { return }
        if value == Self.powerOffRequest { powerOffRequested = true }
        if value == Self.restartRequest { restartRequested = true }
    }
}
