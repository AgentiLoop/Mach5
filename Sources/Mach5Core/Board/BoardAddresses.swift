/// Where the Mach5 board's own devices answer. Every device has one 4 KiB page of 32-bit
/// registers. The same numbers are in X51/Shared/Mach5Board.h for the guest.
public enum BoardAddress {
    public static let keystone: UInt32 = 0xF000_0000      // machine identity, clock, power
    public static let signalRouter: UInt32 = 0xF000_1000  // interrupt routing
    public static let console: UInt32 = 0xF000_2000       // serial console
    public static let vault: UInt32 = 0xF000_3000         // block storage
    public static let prism: UInt32 = 0xF000_4000         // display and drawing engine
    public static let touch: UInt32 = 0xF000_5000         // keyboard and pointer
    public static let porthole: UInt32 = 0xF000_6000      // web pages
    public static let chime: UInt32 = 0xF000_7000         // short sounds
    public static let causeway: UInt32 = 0xF000_8000      // Ethernet
    public static let satchel: UInt32 = 0xF000_9000       // the Mac's clipboard
    public static let facet: UInt32 = 0xF000_A000         // drawing in space
    public static let antenna: UInt32 = 0xF000_B000       // the Mac's Wi-Fi
    public static let pageSize: UInt32 = 0x1000
}

/// The lines into the signal router, by bit number.
public enum SignalSource: Int, CaseIterable, Sendable {
    case console = 0, storage = 1, display = 2, input = 3, porthole = 4, ethernet = 6, facet = 7     // 5 is the Arm64 timer's
}

/// A device made of 32-bit registers. Narrower accesses are a guest bug and stop the machine.
public class RegisterDevice: MemoryMappedDevice {
    public func read(offset: UInt32, width: Int) throws -> UInt32 {
        guard width == 4 else { throw EmulationError.configuration("Mach5 device registers are 32 bits wide; \(width * 8)-bit read at offset \(hex(offset)) of \(type(of: self))") }
        return readRegister(offset)
    }
    public func write(offset: UInt32, width: Int, value: UInt32) throws {
        guard width == 4 else { throw EmulationError.configuration("Mach5 device registers are 32 bits wide; \(width * 8)-bit write at offset \(hex(offset)) of \(type(of: self))") }
        writeRegister(offset, value)
    }
    func readRegister(_ offset: UInt32) -> UInt32 { 0 }
    func writeRegister(_ offset: UInt32, _ value: UInt32) {}
}
