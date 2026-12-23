// The network the Mach5 finds on its Ethernet cable: one gateway that hands out an address,
// answers questions for names, and passes connections, datagrams and pings on through ordinary sockets of the
// Mac. So it needs no administrator rights and no change to the Mac's own network. The way it
// works is MacXT2's VirtualNetwork.
//
// Sources: the Internet standards cited in Packets.swift and NameService.swift; RFC 2131 and
// 2132 (DHCP and its options).

import Foundation
import Mach5Core

public final class Gateway: EthernetCable {
    public struct Configuration: Sendable {
        public var gatewayAddress = InternetAddress(10, 0, 51, 1)
        public var guestAddress = InternetAddress(10, 0, 51, 2)
        public var networkMask: UInt32 = 0xFFFF_FF00
        public var gatewayEthernetAddress = EthernetAddress([0x02, 0x4D, 0x43, 0x48, 0x35, 0x02])
        public var leaseSeconds: UInt32 = 86_400
        public init() {}
    }

    private enum Port {
        static let names: UInt16 = 53
        static let addressServer: UInt16 = 67
        static let addressClient: UInt16 = 68
    }

    /// A UDP port of the Mach5 talking to one address, and the Mac's socket that stands in for it.
    private struct DatagramRoute: Hashable { var guestPort: UInt16; var destination: InternetAddress }
    private struct Relay { var socket: HostSocket; var hostAddress: InternetAddress; var lastUse: UInt64 }

    static let relayLifetime: UInt64 = 120_000_000_000
    /// So long after a question the world may still answer it.
    static let answerTime: UInt64 = 5_000_000_000
    static let mostRelays = 128
    static let mostConnections = 256

    private let configuration: Configuration
    private let nameService = NameService()
    private var now: UInt64 = 0, lastQuestion: UInt64?
    private var output: [[UInt8]] = []
    private var guestEthernetAddress: EthernetAddress?
    private var connections: [ConnectionIdentity: RelayedConnection] = [:]
    private var datagramRelays: [DatagramRoute: Relay] = [:]
    private var echoRelays: [UInt16: Relay] = [:]           // by the identifier in the messages
    private var nextIdentification: UInt16 = 1

    public init(configuration: Configuration = Configuration()) { self.configuration = configuration }

    public var awaitsAnswer: Bool { nameService.isBusy || connections.values.contains { !$0.isFinished } || lastQuestion.map { now < $0 + Self.answerTime } ?? false }

    public func exchange(_ frames: [[UInt8]], atNanoseconds nanoseconds: UInt64) -> [[UInt8]] {
        now = nanoseconds
        for frame in frames { receive(frame) }
        serviceHost()
        for (identity, connection) in connections {
            connection.transmit(now: now)
            for segment in connection.takeOutput() { send(segment.packet) }
            if connection.isClosed { connections[identity] = nil }
        }
        defer { output.removeAll() }
        return output
    }

    // MARK: Ethernet

    private func receive(_ frame: [UInt8]) {
        guard frame.count >= 14 else { return }
        let destination = EthernetAddress(Array(frame[..<6])), source = EthernetAddress(Array(frame[6..<12]))
        guard source.bytes[0] & 1 == 0, destination == .broadcast || destination == configuration.gatewayEthernetAddress else { return }
        guestEthernetAddress = source
        switch frame.word(at: 12) {
        case EtherType.addressResolution: answerAddressResolution(Array(frame[14...]))
        case EtherType.internet: if let packet = InternetPacket(bytes: Array(frame[14...])) { receive(packet) }
        default: break
        }
    }

    private func sendFrame(to destination: EthernetAddress, type: UInt16, payload: [UInt8]) {
        var frame = destination.bytes + configuration.gatewayEthernetAddress.bytes
        frame.append(word: type)
        frame += payload
        if frame.count < 60 { frame += [UInt8](repeating: 0, count: 60 - frame.count) }
        output.append(frame)
    }

    private func answerAddressResolution(_ request: [UInt8]) {
        // Ethernet and IP addresses, operation 1: who has this address?
        guard request.count >= 28, request.long(at: 0) == 0x0001_0800, request.word(at: 4) == 0x0604, request.word(at: 6) == 1,
              InternetAddress(request.long(at: 24)) == configuration.gatewayAddress else { return }
        var reply = Array(request[0..<6])
        reply.append(word: 2)
        reply += configuration.gatewayEthernetAddress.bytes + configuration.gatewayAddress.bytes
        reply += request[8..<18]
        sendFrame(to: EthernetAddress(Array(request[8..<14])), type: EtherType.addressResolution, payload: reply)
    }

    // MARK: IP

    private func isLocal(_ address: InternetAddress) -> Bool {
        address.value & configuration.networkMask == configuration.gatewayAddress.value & configuration.networkMask
    }

    /// The address on the Mac's side for one the Mach5 names, or nil if nothing is there. The
    /// gateway stands for the Mac itself.
    private func hostAddress(for address: InternetAddress) -> InternetAddress? {
        if address == configuration.gatewayAddress { return .loopback }
        let firstByte = address.value >> 24
        // Not beyond the gateway: this network, loopback, multicast and broadcast.
        return isLocal(address) || firstByte == 0 || firstByte == 127 || firstByte >= 224 ? nil : address
    }

    private func receive(_ packet: InternetPacket) {
        // Before it has an address the Mach5 can only ask for one.
        if packet.source != configuration.guestAddress && packet.source != .unspecified { return }
        switch packet.protocolNumber {
        case InternetProtocol.controlMessage where packet.source != .unspecified: receiveControlMessage(packet)
        case InternetProtocol.userDatagram: if let datagram = UserDatagram(packet: packet) { receive(datagram) }
        case InternetProtocol.transmissionControl where packet.source != .unspecified:
            if let segment = TransmissionSegment(packet: packet) { receive(segment) }
        default: break
        }
    }

    private func send(_ packet: InternetPacket) {
        guard let guest = guestEthernetAddress, packet.payload.count <= InternetPacket.largestPayload else { return }
        nextIdentification &+= 1
        sendFrame(to: packet.destination == .broadcast ? .broadcast : guest, type: EtherType.internet, payload: packet.bytes(identification: nextIdentification))
    }

    // MARK: ICMP

    private func receiveControlMessage(_ packet: InternetPacket) {
        let message = packet.payload
        guard message.count >= 8, internetChecksum(message) == 0, message[0] == 8 else { return }
        if packet.destination == configuration.gatewayAddress {
            sendControlMessage([0, 0, 0, 0] + message[4...], from: packet.destination)
            return
        }
        guard let destination = hostAddress(for: packet.destination) else { return }
        let identifier = message.word(at: 4)
        if echoRelays[identifier] == nil, echoRelays.count < Self.mostRelays, let socket = HostSocket.echo() {
            echoRelays[identifier] = Relay(socket: socket, hostAddress: destination, lastUse: now)
        }
        echoRelays[identifier]?.lastUse = now
        echoRelays[identifier]?.socket.send(message, to: destination, port: 0)
        lastQuestion = now
    }

    private func sendControlMessage(_ message: [UInt8], from source: InternetAddress) {
        var message = message
        message.store(word: 0, at: 2)
        message.store(word: internetChecksum(message), at: 2)
        send(InternetPacket(source: source, destination: configuration.guestAddress, protocolNumber: InternetProtocol.controlMessage, payload: message))
    }

    // MARK: UDP

    private func receive(_ datagram: UserDatagram) {
        if datagram.destinationPort == Port.addressServer, datagram.destination == .broadcast || datagram.destination == configuration.gatewayAddress {
            answerAddressRequest(datagram.payload)
            return
        }
        guard datagram.source == configuration.guestAddress else { return }
        if datagram.destination == configuration.gatewayAddress, datagram.destinationPort == Port.names {
            nameService.receive(datagram.payload, from: .init(address: datagram.source, port: datagram.sourcePort))
            return
        }
        guard let address = hostAddress(for: datagram.destination) else { return }
        let route = DatagramRoute(guestPort: datagram.sourcePort, destination: datagram.destination)
        if datagramRelays[route] == nil {
            if datagramRelays.count >= Self.mostRelays, let oldest = datagramRelays.min(by: { $0.value.lastUse < $1.value.lastUse }) {
                datagramRelays[oldest.key] = nil
            }
            guard let socket = HostSocket.datagram() else { return }
            datagramRelays[route] = Relay(socket: socket, hostAddress: address, lastUse: now)
        }
        datagramRelays[route]!.lastUse = now
        datagramRelays[route]!.socket.send(datagram.payload, to: address, port: datagram.destinationPort)
        lastQuestion = now
    }

    private func send(from source: InternetAddress, port sourcePort: UInt16, to destination: InternetAddress, port: UInt16, _ payload: [UInt8]) {
        guard payload.count <= InternetPacket.largestPayload - 8 else { return }
        send(UserDatagram(source: source, sourcePort: sourcePort, destination: destination, destinationPort: port, payload: payload).packet)
    }

    // MARK: TCP

    private func receive(_ segment: TransmissionSegment) {
        let identity = ConnectionIdentity(guestAddress: segment.source, guestPort: segment.sourcePort, remoteAddress: segment.destination,
                                          remotePort: segment.destinationPort)
        if let connection = connections[identity] {
            connection.receive(segment, now: now)
            return
        }
        guard !segment.flags.contains(.reset) else { return }
        if segment.flags.contains(.synchronize), !segment.flags.contains(.acknowledge), connections.count < Self.mostConnections,
           let address = hostAddress(for: segment.destination), let socket = HostSocket.stream(), socket.connect(to: address, port: segment.destinationPort) {
            connections[identity] = RelayedConnection(identity: identity, socket: socket, openedBy: segment, initialSequence: .random(in: 0...UInt32.max))
            return
        }
        // Nothing is there: refused.
        let hasAcknowledgment = segment.flags.contains(.acknowledge)
        send(TransmissionSegment(source: segment.destination, sourcePort: segment.destinationPort, destination: segment.source,
                                 destinationPort: segment.sourcePort, sequence: hasAcknowledgment ? segment.acknowledgment : 0,
                                 acknowledgment: hasAcknowledgment ? 0 : segment.sequence &+ segment.sequenceLength,
                                 flags: hasAcknowledgment ? .reset : [.reset, .acknowledge], window: 0).packet)
    }

    // MARK: Addresses (DHCP)

    private enum AddressMessage { static let discover: UInt8 = 1, offer: UInt8 = 2, request: UInt8 = 3, accept: UInt8 = 5, refuse: UInt8 = 6 }
    private static let addressMagic: [UInt8] = [99, 130, 83, 99]

    private static func options(of request: [UInt8]) -> [UInt8: [UInt8]] {
        var options: [UInt8: [UInt8]] = [:], position = 240
        while position < request.count, request[position] != 255 {
            if request[position] == 0 { position += 1; continue }
            guard position + 1 < request.count, position + 2 + Int(request[position + 1]) <= request.count else { break }
            options[request[position]] = Array(request[(position + 2)..<(position + 2 + Int(request[position + 1]))])
            position += 2 + Int(request[position + 1])
        }
        return options
    }

    private func answerAddressRequest(_ request: [UInt8]) {
        // Operation 1 (request), hardware type 1 (Ethernet) with six-byte addresses.
        guard request.count >= 240, request[0] == 1, request[1] == 1, request[2] == 6, Array(request[236..<240]) == Self.addressMagic else { return }
        let options = Self.options(of: request), currentAddress = InternetAddress(request.long(at: 12))
        let answer: UInt8
        switch options[53]?.first {
        case AddressMessage.discover: answer = AddressMessage.offer
        case AddressMessage.request:
            // Someone else's offer was taken.
            if let server = options[54], server != configuration.gatewayAddress.bytes { return }
            let wanted = options[50].flatMap { $0.count == 4 ? InternetAddress($0.long(at: 0)) : nil } ?? currentAddress
            answer = wanted == configuration.guestAddress ? AddressMessage.accept : AddressMessage.refuse
        default: return
        }
        let isRefusal = answer == AddressMessage.refuse
        var reply: [UInt8] = [2, 1, 6, 0] + request[4..<8] + [0, 0] + request[10..<12]
        reply += isRefusal ? [0, 0, 0, 0] : currentAddress.bytes
        reply += isRefusal ? [0, 0, 0, 0] : configuration.guestAddress.bytes
        reply += [0, 0, 0, 0] + request[24..<44] + [UInt8](repeating: 0, count: 192) + Self.addressMagic
        reply += [53, 1, answer, 54, 4] + configuration.gatewayAddress.bytes
        if !isRefusal {
            reply += [51, 4] + InternetAddress(configuration.leaseSeconds).bytes
            reply += [1, 4] + InternetAddress(configuration.networkMask).bytes
            reply += [3, 4] + configuration.gatewayAddress.bytes + [6, 4] + configuration.gatewayAddress.bytes
        }
        reply.append(255)
        reply += [UInt8](repeating: 0, count: max(0, 300 - reply.count))
        // One that has its address is answered there; the others hear only what is for everyone.
        let destination = currentAddress == configuration.guestAddress && !isRefusal ? currentAddress : .broadcast
        send(from: configuration.gatewayAddress, port: Port.addressServer, to: destination, port: Port.addressClient, reply)
    }

    // MARK: The Mac's side

    private func serviceHost() {
        for answer in nameService.takeAnswers() {
            send(from: configuration.gatewayAddress, port: Port.names, to: answer.client.address, port: answer.client.port, answer.message)
        }
        guard !connections.isEmpty || !datagramRelays.isEmpty || !echoRelays.isEmpty else { return }
        datagramRelays = datagramRelays.filter { now < $0.value.lastUse + Self.relayLifetime }
        echoRelays = echoRelays.filter { now < $0.value.lastUse + Self.relayLifetime }
        let datagrams = Array(datagramRelays), echoes = Array(echoRelays), streams = Array(connections.values)
        let ready = HostSocket.ready((datagrams.map(\.value.socket) + echoes.map(\.value.socket)).map { .init(socket: $0, wantsToRead: true, wantsToWrite: false) }
                                     + streams.map(\.interest))
        let readable = ready.map(\.canRead)
        for (index, connection) in streams.enumerated() {
            let ready = ready[datagrams.count + echoes.count + index]
            connection.serviceSocket(canRead: ready.canRead, canWrite: ready.canWrite, now: now)
        }
        for (index, (route, relay)) in datagrams.enumerated() where readable[index] {
            while let datagram = relay.socket.receiveDatagram() {
                datagramRelays[route]?.lastUse = now
                // An answer from the Mac itself comes from the gateway for the Mach5.
                let source = datagram.source == relay.hostAddress ? route.destination : datagram.source
                send(from: source, port: datagram.port, to: configuration.guestAddress, port: route.guestPort, datagram.bytes)
            }
        }
        for (index, (identifier, relay)) in echoes.enumerated() where readable[datagrams.count + index] {
            while let datagram = relay.socket.receiveDatagram() {
                // macOS delivers the IP header too, and every echo reply this Mac gets.
                guard let headerLength = datagram.bytes.first.map({ Int($0 & 0x0F) * 4 }), datagram.bytes.count >= headerLength + 8 else { continue }
                let message = Array(datagram.bytes[headerLength...])
                guard message[0] == 0, message.word(at: 4) == identifier else { continue }
                sendControlMessage(message, from: datagram.source)
            }
        }
    }
}
