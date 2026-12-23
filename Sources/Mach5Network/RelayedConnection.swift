// One TCP connection of the Mach5, carried on by a socket of the Mac. This end speaks TCP
// (RFC 793) with X51 as if it were the distant computer. From MacXT2's NeXTNetwork.

/// Which connection a segment belongs to, seen from the Mach5.
struct ConnectionIdentity: Hashable {
    var guestAddress: InternetAddress
    var guestPort: UInt16
    var remoteAddress: InternetAddress
    var remotePort: UInt16
}

final class RelayedConnection {
    private enum Phase {
        case waitingForHost         // the Mac is still connecting
        case waitingForGuest        // our SYN is on its way to the Mach5
        case established
        case finished               // both directions closed; kept to answer a repeated FIN
    }

    static let receiveCapacity = 32_768
    static let sendCapacity = 65_536
    static let firstRetransmissionDelay: UInt64 = 1_000_000_000
    static let maximumRetransmissions = 8
    static let lingerTime: UInt64 = 5_000_000_000

    let identity: ConnectionIdentity
    let socket: HostSocket
    private var phase: Phase
    private(set) var isClosed = false
    var isFinished: Bool { isClosed || phase == .finished }

    // Towards the Mach5. `unacknowledged` starts at sequence number `sendUnacknowledged`.
    private var sendUnacknowledged: UInt32
    private var sendNext: UInt32
    /// One past the highest sequence number sent; ahead of `sendNext` while data is repeated.
    private var sendHighest: UInt32
    private var unacknowledged: [UInt8] = []
    private var guestWindow = 0
    private var maximumSegmentSize = 536
    private var hostHasEnded = false
    private var finishSent = false
    private var finishAcknowledged = false
    private var retransmissionTime: UInt64?
    private var retransmissionCount = 0
    private var closeTime: UInt64?

    // From the Mach5.
    private var receiveNext: UInt32 = 0
    private var bytesForHost: [UInt8] = []
    private var guestHasFinished = false
    private var hostToldOfFinish = false
    private var advertisedWindow = RelayedConnection.receiveCapacity
    private var owesAcknowledgment = false

    private var output: [TransmissionSegment] = []

    /// A connection the Mach5 opens: the Mac connects first, then the Mach5 gets its answer.
    init(identity: ConnectionIdentity, socket: HostSocket, openedBy segment: TransmissionSegment, initialSequence: UInt32) {
        self.identity = identity
        self.socket = socket
        phase = .waitingForHost
        sendUnacknowledged = initialSequence
        sendNext = initialSequence
        sendHighest = initialSequence
        receiveNext = segment.sequence &+ 1
        guestWindow = Int(segment.window)
        if let size = segment.maximumSegmentSize { maximumSegmentSize = max(64, min(1460, Int(size))) }
    }

    func takeOutput() -> [TransmissionSegment] {
        defer { output.removeAll() }
        return output
    }

    // MARK: segments out

    private var freeReceiveSpace: Int { max(0, Self.receiveCapacity - bytesForHost.count) }

    private func emit(_ flags: TransmissionSegment.Flags, sequence: UInt32, payload: [UInt8] = [], maximumSegmentSize: UInt16? = nil) {
        advertisedWindow = freeReceiveSpace
        if flags.contains(.acknowledge) { owesAcknowledgment = false }
        output.append(TransmissionSegment(source: identity.remoteAddress, sourcePort: identity.remotePort, destination: identity.guestAddress,
                                          destinationPort: identity.guestPort, sequence: sequence,
                                          acknowledgment: flags.contains(.acknowledge) ? receiveNext : 0, flags: flags,
                                          window: UInt16(advertisedWindow), maximumSegmentSize: maximumSegmentSize, payload: payload))
    }

    private func sendSynchronize(now: UInt64) {
        sendNext = sendUnacknowledged
        emit([.synchronize, .acknowledge], sequence: sendUnacknowledged, maximumSegmentSize: 1460)
        advanceSending(by: 1)
        startTimer(now)
    }

    private func advanceSending(by count: Int) {
        sendNext &+= UInt32(count)
        if Int32(bitPattern: sendNext &- sendHighest) > 0 { sendHighest = sendNext }
    }

    private func startTimer(_ now: UInt64) { retransmissionTime = now + Self.firstRetransmissionDelay << UInt64(min(retransmissionCount, 6)) }

    func abort() {
        guard !isClosed else { return }
        isClosed = true
        emit([.reset, .acknowledge], sequence: sendNext)
    }

    // MARK: segments in

    func receive(_ segment: TransmissionSegment, now: UInt64) {
        guard !isClosed else { return }
        if segment.flags.contains(.reset) {
            isClosed = true
            return
        }
        switch phase {
        case .waitingForHost: return        // a repeated SYN; the answer comes when the Mac has connected
        case .waitingForGuest where segment.flags.contains(.synchronize):     // our answer was lost
            sendSynchronize(now: now)
            return
        default: break
        }
        guard segment.flags.contains(.acknowledge) else { return }
        acceptAcknowledgment(segment, now: now)
        acceptData(segment)
        if phase == .established, guestHasFinished, finishAcknowledged {
            phase = .finished
            closeTime = now + Self.lingerTime
        }
    }

    private func acceptAcknowledgment(_ segment: TransmissionSegment, now: UInt64) {
        let advance = Int(segment.acknowledgment &- sendUnacknowledged)
        guard advance <= Int(sendHighest &- sendUnacknowledged) else {
            // Behind what is already acknowledged is an old segment; ahead of it is nonsense.
            if Int32(bitPattern: segment.acknowledgment &- sendHighest) > 0 { owesAcknowledgment = true }
            return
        }
        guestWindow = Int(segment.window)
        guard advance > 0 else { return }
        var acknowledgedBytes = advance
        if phase == .waitingForGuest {
            phase = .established
            acknowledgedBytes -= 1
        }
        if acknowledgedBytes > unacknowledged.count {
            finishAcknowledged = true
            acknowledgedBytes = unacknowledged.count
        }
        unacknowledged.removeFirst(acknowledgedBytes)
        sendUnacknowledged = segment.acknowledgment
        if Int32(bitPattern: sendNext &- sendUnacknowledged) < 0 { sendNext = sendUnacknowledged }
        retransmissionCount = 0
        if sendUnacknowledged == sendNext { retransmissionTime = nil } else { startTimer(now) }
    }

    private func acceptData(_ segment: TransmissionSegment) {
        guard segment.sequenceLength > 0, phase != .waitingForGuest else { return }
        owesAcknowledgment = true
        // Anything already received is cut off the front; a segment past a gap has to come again.
        let repeated = Int32(bitPattern: receiveNext &- segment.sequence)
        guard !guestHasFinished, repeated >= 0, !segment.flags.contains(.synchronize), Int(repeated) <= segment.payload.count else { return }
        let fresh = segment.payload.dropFirst(Int(repeated)).prefix(freeReceiveSpace)
        bytesForHost += fresh
        receiveNext &+= UInt32(fresh.count)
        if segment.flags.contains(.finish), Int(repeated) + fresh.count == segment.payload.count {
            guestHasFinished = true
            receiveNext &+= 1
        }
    }

    // MARK: the Mac's side

    var interest: HostSocket.Interest {
        switch phase {
        case .waitingForHost: return .init(socket: socket, wantsToRead: false, wantsToWrite: true)
        case .established:
            return .init(socket: socket, wantsToRead: !hostHasEnded && unacknowledged.count < Self.sendCapacity, wantsToWrite: !bytesForHost.isEmpty)
        case .waitingForGuest, .finished: return .init(socket: socket, wantsToRead: false, wantsToWrite: false)
        }
    }

    func serviceSocket(canRead: Bool, canWrite: Bool, now: UInt64) {
        guard !isClosed else { return }
        if phase == .waitingForHost {
            guard canWrite else { return }
            guard socket.pendingError == 0 else {
                abort()
                return
            }
            phase = .waitingForGuest
            sendSynchronize(now: now)
            return
        }
        if canWrite, !bytesForHost.isEmpty {
            guard let count = socket.send(bytesForHost) else {
                abort()
                return
            }
            bytesForHost.removeFirst(count)
        }
        if guestHasFinished, bytesForHost.isEmpty, !hostToldOfFinish {
            hostToldOfFinish = true
            socket.finishSending()
        }
        if canRead, !hostHasEnded {
            switch socket.receive(maximumByteCount: Self.sendCapacity - unacknowledged.count) {
            case .data(let bytes): unacknowledged += bytes
            case .nothingYet: break
            case .ended: hostHasEnded = true
            case nil: abort()
            }
        }
    }

    // MARK: sending

    /// Sends what the Mach5 has room for, repeats what it has not acknowledged in time, and
    /// acknowledges what arrived.
    func transmit(now: UInt64) {
        guard !isClosed else { return }
        if let closeTime, now >= closeTime {
            isClosed = true
            return
        }
        if let time = retransmissionTime, now >= time {
            retransmissionCount += 1
            guard retransmissionCount <= Self.maximumRetransmissions else {
                abort()
                return
            }
            startRepeating(now)
        }
        if phase == .established {
            var offset = Int(sendNext &- sendUnacknowledged)
            while offset < unacknowledged.count, offset < guestWindow {
                let count = min(maximumSegmentSize, unacknowledged.count - offset, guestWindow - offset)
                let isLast = offset + count == unacknowledged.count
                emit(isLast ? [.acknowledge, .push] : .acknowledge, sequence: sendNext, payload: Array(unacknowledged[offset..<(offset + count)]))
                advanceSending(by: count)
                offset += count
                if retransmissionTime == nil { startTimer(now) }
            }
            if hostHasEnded, !finishSent, !finishAcknowledged, offset == unacknowledged.count {
                emit([.finish, .acknowledge], sequence: sendNext)
                finishSent = true
                advanceSending(by: 1)
                if retransmissionTime == nil { startTimer(now) }
            }
            // With the Mach5's window shut the timer keeps asking, in case the news of its
            // opening is lost.
            if retransmissionTime == nil, !unacknowledged.isEmpty { startTimer(now) }
        }
        let windowGrewUseful = advertisedWindow < 2 * maximumSegmentSize && freeReceiveSpace >= Self.receiveCapacity / 2
        if phase != .waitingForHost, phase != .waitingForGuest, owesAcknowledgment || windowGrewUseful { emit(.acknowledge, sequence: sendNext) }
    }

    /// Goes back to the oldest unacknowledged byte; `transmit` then sends from there again.
    private func startRepeating(_ now: UInt64) {
        startTimer(now)
        switch phase {
        case .waitingForHost, .finished: break
        case .waitingForGuest: sendSynchronize(now: now)
        case .established:
            sendNext = sendUnacknowledged
            finishSent = false
            if guestWindow == 0, !unacknowledged.isEmpty {
                emit(.acknowledge, sequence: sendNext, payload: [unacknowledged[0]])
                advanceSending(by: 1)
            }
        }
    }
}
