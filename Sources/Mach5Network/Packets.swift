// Building and taking apart the packets on the Mach5's Ethernet cable. From MacXT2's NeXTNetwork.
//
// Sources: the Internet standards RFC 791 (IP), 792 (ICMP), 768 (UDP), 793 (TCP), 826 (ARP) and 894 (IP
// over Ethernet).

public struct EthernetAddress: Hashable, Sendable {
    public var bytes: [UInt8]
    public init(_ bytes: [UInt8]) { self.bytes = bytes }
    static let broadcast = EthernetAddress([UInt8](repeating: 0xFF, count: 6))
}

public struct InternetAddress: Hashable, Sendable, CustomStringConvertible {
    public var value: UInt32
    public init(_ value: UInt32) { self.value = value }
    public init(_ a: UInt8, _ b: UInt8, _ c: UInt8, _ d: UInt8) {
        value = UInt32(a) << 24 | UInt32(b) << 16 | UInt32(c) << 8 | UInt32(d)
    }
    static let broadcast = InternetAddress(0xFFFF_FFFF)
    static let unspecified = InternetAddress(0)
    static let loopback = InternetAddress(127, 0, 0, 1)
    public var bytes: [UInt8] { (0..<4).map { UInt8(truncatingIfNeeded: value >> (24 - 8 * $0)) } }
    public var description: String { bytes.map(String.init).joined(separator: ".") }
}

enum EtherType {
    static let internet: UInt16 = 0x0800
    static let addressResolution: UInt16 = 0x0806
}

enum InternetProtocol {
    static let controlMessage: UInt8 = 1
    static let transmissionControl: UInt8 = 6
    static let userDatagram: UInt8 = 17
}

extension Array where Element == UInt8 {
    func word(at offset: Int) -> UInt16 { UInt16(self[offset]) << 8 | UInt16(self[offset + 1]) }
    func long(at offset: Int) -> UInt32 { UInt32(word(at: offset)) << 16 | UInt32(word(at: offset + 2)) }

    mutating func append(word: UInt16) {
        append(UInt8(word >> 8))
        append(UInt8(truncatingIfNeeded: word))
    }

    mutating func append(long: UInt32) {
        append(word: UInt16(long >> 16))
        append(word: UInt16(truncatingIfNeeded: long))
    }

    mutating func store(word: UInt16, at offset: Int) {
        self[offset] = UInt8(word >> 8)
        self[offset + 1] = UInt8(truncatingIfNeeded: word)
    }
}

/// The ones' complement checksum shared by IP, ICMP, UDP and TCP. Over data that already holds a
/// correct checksum it comes out as zero.
func internetChecksum(_ parts: [UInt8]...) -> UInt16 {
    var sum: UInt32 = 0
    for bytes in parts {        // every part but the last has an even length
        var index = 0
        while index + 1 < bytes.count {
            sum += UInt32(bytes.word(at: index))
            index += 2
        }
        if index < bytes.count { sum += UInt32(bytes[index]) << 8 }
        sum = (sum & 0xFFFF) + (sum >> 16)
    }
    while sum > 0xFFFF { sum = (sum & 0xFFFF) + (sum >> 16) }
    return ~UInt16(sum)
}

struct InternetPacket {
    static let largestPayload = 1480        // of a packet that is one Ethernet frame

    var source: InternetAddress
    var destination: InternetAddress
    var protocolNumber: UInt8
    var payload: [UInt8]

    init(source: InternetAddress, destination: InternetAddress, protocolNumber: UInt8, payload: [UInt8]) {
        self.source = source
        self.destination = destination
        self.protocolNumber = protocolNumber
        self.payload = payload
    }

    /// Reads a packet, or returns nil if its header is damaged, it is cut short or only a part of one.
    init?(bytes: [UInt8]) {
        guard bytes.count >= 20, bytes[0] >> 4 == 4 else { return nil }
        let headerLength = Int(bytes[0] & 0x0F) * 4, totalLength = Int(bytes.word(at: 2))
        guard headerLength >= 20, totalLength >= headerLength, bytes.count >= totalLength,
              internetChecksum(Array(bytes[..<headerLength])) == 0, bytes.word(at: 6) & 0x3FFF == 0 else { return nil }
        source = InternetAddress(bytes.long(at: 12))
        destination = InternetAddress(bytes.long(at: 16))
        protocolNumber = bytes[9]
        payload = Array(bytes[headerLength..<totalLength])
    }

    /// The packet as it goes on the wire.
    func bytes(identification: UInt16) -> [UInt8] {
        var header: [UInt8] = [0x45, 0]
        header.append(word: UInt16(20 + payload.count))
        header.append(word: identification)
        header += [0, 0, 64, protocolNumber, 0, 0]
        header.append(long: source.value)
        header.append(long: destination.value)
        header.store(word: internetChecksum(header), at: 10)
        return header + payload
    }

    /// The part of the UDP and TCP checksums taken from the IP header.
    static func pseudoHeader(source: InternetAddress, destination: InternetAddress, protocolNumber: UInt8, length: Int) -> [UInt8] {
        var header = source.bytes + destination.bytes + [0, protocolNumber]
        header.append(word: UInt16(length))
        return header
    }

    var transportChecksumIsCorrect: Bool {
        internetChecksum(Self.pseudoHeader(source: source, destination: destination, protocolNumber: protocolNumber, length: payload.count), payload) == 0
    }
}

struct UserDatagram {
    var source: InternetAddress
    var sourcePort: UInt16
    var destination: InternetAddress
    var destinationPort: UInt16
    var payload: [UInt8]

    init(source: InternetAddress, sourcePort: UInt16, destination: InternetAddress, destinationPort: UInt16, payload: [UInt8]) {
        self.source = source
        self.sourcePort = sourcePort
        self.destination = destination
        self.destinationPort = destinationPort
        self.payload = payload
    }

    init?(packet: InternetPacket) {
        let bytes = packet.payload
        guard packet.protocolNumber == InternetProtocol.userDatagram, bytes.count >= 8 else { return nil }
        let length = Int(bytes.word(at: 4))
        guard length >= 8, length <= bytes.count else { return nil }
        // A checksum of zero means the sender did not compute one.
        guard bytes.word(at: 6) == 0 || packet.transportChecksumIsCorrect else { return nil }
        self.init(source: packet.source, sourcePort: bytes.word(at: 0), destination: packet.destination,
                  destinationPort: bytes.word(at: 2), payload: Array(bytes[8..<length]))
    }

    var packet: InternetPacket {
        var bytes: [UInt8] = []
        bytes.reserveCapacity(8 + payload.count)
        bytes.append(word: sourcePort)
        bytes.append(word: destinationPort)
        bytes.append(word: UInt16(8 + payload.count))
        bytes.append(word: 0)
        bytes += payload
        let checksum = internetChecksum(InternetPacket.pseudoHeader(source: source, destination: destination,
                                                                    protocolNumber: InternetProtocol.userDatagram, length: bytes.count), bytes)
        bytes.store(word: checksum == 0 ? 0xFFFF : checksum, at: 6)
        return InternetPacket(source: source, destination: destination, protocolNumber: InternetProtocol.userDatagram, payload: bytes)
    }
}

struct TransmissionSegment {
    struct Flags: OptionSet {
        let rawValue: UInt8
        static let finish = Flags(rawValue: 0x01)
        static let synchronize = Flags(rawValue: 0x02)
        static let reset = Flags(rawValue: 0x04)
        static let push = Flags(rawValue: 0x08)
        static let acknowledge = Flags(rawValue: 0x10)
    }

    var source: InternetAddress
    var sourcePort: UInt16
    var destination: InternetAddress
    var destinationPort: UInt16
    var sequence: UInt32
    var acknowledgment: UInt32
    var flags: Flags
    var window: UInt16
    var maximumSegmentSize: UInt16?
    var payload: [UInt8]

    init(source: InternetAddress, sourcePort: UInt16, destination: InternetAddress, destinationPort: UInt16, sequence: UInt32,
         acknowledgment: UInt32, flags: Flags, window: UInt16, maximumSegmentSize: UInt16? = nil, payload: [UInt8] = []) {
        self.source = source
        self.sourcePort = sourcePort
        self.destination = destination
        self.destinationPort = destinationPort
        self.sequence = sequence
        self.acknowledgment = acknowledgment
        self.flags = flags
        self.window = window
        self.maximumSegmentSize = maximumSegmentSize
        self.payload = payload
    }

    init?(packet: InternetPacket) {
        let bytes = packet.payload
        guard packet.protocolNumber == InternetProtocol.transmissionControl, bytes.count >= 20 else { return nil }
        let headerLength = Int(bytes[12] >> 4) * 4
        guard headerLength >= 20, headerLength <= bytes.count, packet.transportChecksumIsCorrect else { return nil }
        self.init(source: packet.source, sourcePort: bytes.word(at: 0), destination: packet.destination, destinationPort: bytes.word(at: 2),
                  sequence: bytes.long(at: 4), acknowledgment: bytes.long(at: 8), flags: Flags(rawValue: bytes[13]),
                  window: bytes.word(at: 14), payload: Array(bytes[headerLength...]))
        var option = 20
        while option < headerLength, bytes[option] != 0 {
            if bytes[option] == 1 {
                option += 1
                continue
            }
            guard option + 1 < headerLength, bytes[option + 1] >= 2 else { break }
            if bytes[option] == 2, bytes[option + 1] == 4, option + 4 <= headerLength { maximumSegmentSize = bytes.word(at: option + 2) }
            option += Int(bytes[option + 1])
        }
    }

    /// Sequence numbers the segment takes up: its data, and one each for its SYN and FIN.
    var sequenceLength: UInt32 {
        UInt32(payload.count) + (flags.contains(.synchronize) ? 1 : 0) + (flags.contains(.finish) ? 1 : 0)
    }

    var packet: InternetPacket {
        var bytes: [UInt8] = []
        bytes.reserveCapacity(24 + payload.count)
        bytes.append(word: sourcePort)
        bytes.append(word: destinationPort)
        bytes.append(long: sequence)
        bytes.append(long: acknowledgment)
        bytes.append(maximumSegmentSize == nil ? 0x50 : 0x60)
        bytes.append(flags.rawValue)
        bytes.append(word: window)
        bytes.append(long: 0)
        if let maximumSegmentSize {
            bytes += [2, 4]
            bytes.append(word: maximumSegmentSize)
        }
        bytes += payload
        bytes.store(word: internetChecksum(InternetPacket.pseudoHeader(source: source, destination: destination,
                                                                       protocolNumber: InternetProtocol.transmissionControl,
                                                                       length: bytes.count), bytes), at: 16)
        return InternetPacket(source: source, destination: destination, protocolNumber: InternetProtocol.transmissionControl, payload: bytes)
    }
}
