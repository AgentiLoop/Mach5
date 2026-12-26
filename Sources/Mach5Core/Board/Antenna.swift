import Foundation

/// The Wi-Fi of the computer underneath, for the Antenna. All of it is called on the computer's thread and
/// never waits; what takes time goes on elsewhere, and `state` tells how far it is.
public protocol WirelessRadio: AnyObject {
    var state: WirelessState { get }
    func look()
    func join(_ name: [UInt8], password: String)
    func leave()
}

public struct WirelessState: Equatable {
    public struct Network: Equatable {
        public var name: [UInt8], signal: Int, channel: Int, isSecret: Bool
        public init(name: [UInt8], signal: Int, channel: Int, isSecret: Bool) { self.name = name; self.signal = signal; self.channel = channel; self.isSecret = isSecret }
    }
    /// The numbers X51 has for what went wrong (X51Errors.h).
    public enum Trouble: UInt32 { case none = 0, notPermitted = 1, notFound = 2, device = 5, accessDenied = 13, notSupported = 38, switchedOff = 100, timedOut = 110, refused = 111 }

    public var joined: [UInt8]?, joining: [UInt8]?
    public var found: [Network] = []        // the strongest first
    public var trouble = Trouble.none       // of the last thing it was told to do
    public var isBusy = false               // with that
    public init() {}
}

/// Antenna: the Mac's Wi-Fi, as X51 sees that of any computer: what is in the air, and which network it is in.
/// Frames do not come this way; they have the Causeway, whichever way the Mac itself is connected.
public final class Antenna: RegisterDevice {
    static let longestName = 32, longestPassword = 64, foundLimit = 40
    static let nameRoom = longestName + 4, passwordRoom = longestPassword + 4

    /// Set before the computer starts; without it the board has no Antenna.
    public var radio: WirelessRadio?

    private let bus: MemoryBus
    private var address: UInt32 = 0

    init(bus: MemoryBus) { self.bus = bus }
    func reset() { address = 0 }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return radio == nil ? 0 : 1
        case 0x04: return address
        case 0x10: return radio?.state.isBusy == true ? 1 : 0
        case 0x14: return radio?.state.trouble.rawValue ?? 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        guard let radio else { return }
        switch offset {
        case 0x04: address = value
        case 0x08: describe(radio.state)
        case 0x0C where value == 1: radio.look()
        case 0x0C where value == 2:
            guard Int(address) + Self.nameRoom + Self.passwordRoom <= bus.memorySize else { return }
            let bytes = bus.readDMA(address, count: Self.nameRoom + Self.passwordRoom)
            let name = bytes[..<Self.longestName].prefix { $0 != 0 }, password = bytes[Self.nameRoom...].prefix(Self.longestPassword).prefix { $0 != 0 }
            if !name.isEmpty { radio.join(Array(name), password: String(decoding: password, as: UTF8.self)) }
        case 0x0C where value == 3: radio.leave()
        default: break
        }
    }

    /// Writes X51's struct X51Radio (X51System.h) at the block's address.
    private func describe(_ state: WirelessState) {
        enum Stage: UInt32 { case idle = 2, joining = 3, joined = 4 }
        var bytes: [UInt8] = []
        func add(_ word: UInt32) { withUnsafeBytes(of: bus.isLittleEndian ? word.littleEndian : word.bigEndian) { bytes.append(contentsOf: $0) } }
        func add(name: [UInt8]) { bytes += name.prefix(Self.longestName) + [UInt8](repeating: 0, count: Self.nameRoom - min(name.count, Self.longestName)) }
        add((state.joining != nil ? Stage.joining : state.joined != nil ? .joined : .idle).rawValue)
        add(state.trouble.rawValue)
        add(name: state.joining ?? state.joined ?? [])
        let found = state.found.prefix(Self.foundLimit)
        add(UInt32(found.count))
        add(1)              // the Mac remembers networks and passwords itself
        for network in found {
            add(name: network.name)
            add(UInt32(bitPattern: Int32(network.signal)))
            add(UInt32(network.channel))
            add(network.isSecret ? 1 : 0)
        }
        if Int(address) + bytes.count <= bus.memorySize { bus.writeDMA(address, bytes: bytes[...]) }
    }
}
