import Foundation

/// What is at the other end of the Ethernet cable.
public protocol EthernetCable: AnyObject {
    /// Takes the frames the computer sent and returns those for it, all without their checksums.
    /// Called often, on the computer's thread, so it never waits. The time is the computer's own.
    func exchange(_ frames: [[UInt8]], atNanoseconds now: UInt64) -> [[UInt8]]
    /// Something was asked of the world outside, which answers in its own time.
    var awaitsAnswer: Bool { get }
}

/// Causeway: the Ethernet controller. Writing a length sends the frame at the transmit address at
/// once; writing the receive register puts the next frame that has arrived at the receive address.
/// The line is up while frames are waiting.
public final class Causeway: RegisterDevice {
    public static let longestFrame = 1514
    static let bufferBytes = 2048
    /// More than these are lost, as on any Ethernet.
    static let longestQueue = 512
    /// How often the cable is asked for something new.
    static let cyclesPerLook = Mach5Computer.coreFrequency / 2000
    /// A locally administered address: 02, "MCH5", 1.
    public static let ethernetAddress: [UInt8] = [0x02, 0x4D, 0x43, 0x48, 0x35, 0x01]

    /// Plugged in before the computer starts, or not at all.
    public var cable: EthernetCable?

    private let bus: MemoryBus
    private var transmitAddress: UInt32 = 0, receiveAddress: UInt32 = 0, receivedLength: UInt32 = 0
    private var interruptEnabled = false
    private var waiting: [[UInt8]] = [], takenCount = 0     // those at the front that are gone
    private var cycles: UInt64 = 0, cyclesSinceLook = 0
    private var hasSent = false     // an answer can only come to someone who has spoken
    public private(set) var framesLost = 0

    init(bus: MemoryBus) { self.bus = bus }

    var raisesInterrupt: Bool { interruptEnabled && takenCount < waiting.count }

    func reset() {
        transmitAddress = 0; receiveAddress = 0; receivedLength = 0
        interruptEnabled = false
        waiting = []; takenCount = 0
        hasSent = false
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return cable == nil ? 0 : 1
        case 0x04: return Self.ethernetAddress[..<2].reduce(0) { $0 << 8 | UInt32($1) }
        case 0x08: return Self.ethernetAddress[2...].reduce(0) { $0 << 8 | UInt32($1) }
        case 0x0C: return transmitAddress
        case 0x14: return receiveAddress
        case 0x18: return receivedLength
        case 0x1C: return interruptEnabled ? 1 : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x0C: transmitAddress = value
        case 0x10: transmit(byteCount: Int(value))
        case 0x14: receiveAddress = value
        case 0x18: receive()
        case 0x1C: interruptEnabled = value & 1 != 0
        default: break
        }
    }

    private func transmit(byteCount: Int) {
        guard cable != nil, (14...Self.longestFrame).contains(byteCount), Int(transmitAddress) + byteCount <= bus.memorySize else { return }
        hasSent = true
        look(sending: [bus.readDMA(transmitAddress, count: byteCount)])
    }

    private func receive() {
        receivedLength = 0
        guard takenCount < waiting.count, Int(receiveAddress) + Self.bufferBytes <= bus.memorySize else { return }
        let frame = waiting[takenCount]
        takenCount += 1
        if takenCount == waiting.count { waiting.removeAll(keepingCapacity: true); takenCount = 0 }
        bus.writeDMA(receiveAddress, bytes: frame[...])
        receivedLength = UInt32(frame.count)
    }

    private func look(sending frames: [[UInt8]] = []) {
        guard let cable else { return }
        cyclesSinceLook = 0
        for frame in cable.exchange(frames, atNanoseconds: cycles * 1_000_000_000 / UInt64(Mach5Computer.coreFrequency)) {
            if waiting.count - takenCount < Self.longestQueue, frame.count <= Self.longestFrame { waiting.append(frame) } else { framesLost += 1 }
        }
    }

    /// How long until there may be something new; a second when nobody has used the cable.
    var cyclesUntilEvent: Int { hasSent ? max(0, Self.cyclesPerLook - cyclesSinceLook) : Mach5Computer.coreFrequency }

    @inline(__always) func advance(_ count: Int) {
        cycles += UInt64(count)
        guard hasSent else { return }
        cyclesSinceLook += count
        if cyclesSinceLook >= Self.cyclesPerLook { look() }
    }
}
