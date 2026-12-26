/// Satchel: the clipboard of the Mac underneath, as text. The guest names a block of memory and
/// moves the text through it in pieces. The Mac's is only looked at when the guest wants it.
public final class Satchel: RegisterDevice {
    static let blockBytes = 65536
    public static let longestText = 4 << 20     // bytes; X51_LONGEST_CLIPBOARD

    /// The Mac's text, nil when it has none, and what takes the guest's. Called on the computer's
    /// thread. Without the first the board has no Satchel.
    public var onPaste: (() -> [UInt8]?)?
    public var onCopy: (([UInt8]) -> Void)?

    private let bus: MemoryBus
    private var address: UInt32 = 0, offset = 0, receivedCount = 0
    private var incoming: [UInt8] = [], outgoing: [UInt8] = []

    init(bus: MemoryBus) { self.bus = bus }

    func reset() { address = 0; offset = 0; receivedCount = 0; incoming = []; outgoing = [] }

    override func readRegister(_ register: UInt32) -> UInt32 {
        switch register {
        case 0x00: return onPaste == nil ? 0 : 1
        case 0x04: return address
        case 0x08: return UInt32(offset)
        case 0x0C: return UInt32(receivedCount)
        default: return 0
        }
    }

    override func writeRegister(_ register: UInt32, _ value: UInt32) {
        switch register {
        case 0x04: address = value
        case 0x08: offset = Int(value)
        case 0x0C: receive(Int(value))
        case 0x10: send(Int(value))
        case 0x14:
            if !outgoing.isEmpty { onCopy?(outgoing) }
            outgoing = []
        default: break
        }
    }

    private func isBlock(_ count: Int) -> Bool { count > 0 && count <= Self.blockBytes && Int(address) + count <= bus.memorySize }

    private func receive(_ count: Int) {
        receivedCount = 0
        guard isBlock(count) else { return }
        if offset == 0 {
            let text = onPaste?() ?? []
            incoming = text.count <= Self.longestText ? text : []
        }
        guard offset < incoming.count else { incoming = []; return }
        let part = incoming[offset..<min(offset + count, incoming.count)]
        bus.writeDMA(address, bytes: part)
        receivedCount = part.count
    }

    private func send(_ count: Int) {
        if offset == 0 { outgoing = [] }
        guard isBlock(count), offset == outgoing.count, offset + count <= Self.longestText else { return }
        outgoing += bus.readDMA(address, count: count)
    }
}
