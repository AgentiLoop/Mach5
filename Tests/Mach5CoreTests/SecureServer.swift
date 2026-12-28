import CryptoKit
import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// A TLS 1.3 server that keeps to RFC 8446 or, where a test wants that, does not. It is written apart from X51's side,
/// with the Mac's own cryptography, and checks what X51 says about sessions. One request to a connection.
final class SecureServer {
    /// What came in one connection.
    struct Visit {
        var name = "", ticket: [UInt8]?, age: UInt32 = 0, isProofRight = false, isLast = false, modes: [UInt8]?, offersEarlyData = false
        var isResumed = false, isFinishedRight = false, path = ""
    }
    enum Choice {
        case known          // goes on with a session it knows
        case none           // never does
        case second         // says it goes on with the second one, of one
        case unasked        // says it goes on with a session, whether or not there is one
        case withoutSecret  // goes on without knowing its secret
    }
    struct Ticket {
        var lifetime: UInt32 = 3600
        var added: UInt32 = 0xFFFF_FF00
        var nonce: [UInt8]
        var name: [UInt8]
        var extensions: [UInt8] = [0xFA, 0xFA, 0, 3, 1, 2, 3, 0, 42, 0, 4, 0, 0, 0x40, 0]     // an unknown one, and that early data would be welcome
        var body: [UInt8] { SecureServer.bytes(lifetime, 4) + SecureServer.bytes(added, 4) + [UInt8(nonce.count)] + nonce + SecureServer.bytes(UInt32(name.count), 2) + name + SecureServer.bytes(UInt32(extensions.count), 2) + extensions }
    }

    let port: Int
    var choice = Choice.known
    /// What is in the messages with tickets, by the number of the connection.
    var tickets: (Int) -> [[UInt8]] = { number in [Ticket(nonce: [UInt8(number)], name: Array("ticket \(number) of this server".utf8)).body] }
    /// Where the first ones are sent on to; the others get "arrived".
    var moves: [String] = []
    var pause = 0.0         // before it answers
    var certificate: (chain: [UInt8], key: P256.Signing.PrivateKey)
    var visits: [Visit] { lock.withLock { seen } }

    private let listener: Int32
    private let lock = NSLock()
    private var seen: [Visit] = [], secrets: [[UInt8]: [UInt8]] = [:]

    static func bytes(_ value: UInt32, _ count: Int) -> [UInt8] { (0..<count).reversed().map { UInt8(truncatingIfNeeded: value >> (8 * UInt32($0))) } }

    /// `name`.pem and `name`.key in that folder, the key being one for P-256.
    static func readCertificate(_ name: String, in folder: URL) throws -> (chain: [UInt8], key: P256.Signing.PrivateKey) {
        func read(_ file: String) throws -> [UInt8] {
            let lines = try String(contentsOf: folder.appendingPathComponent(file), encoding: .utf8).split(separator: "\n").filter { !$0.hasPrefix("-") }
            return [UInt8](try XCTUnwrap(Data(base64Encoded: lines.joined())))
        }
        // The key's number is after 30 77 02 01 01 04 and its length. This Mac's openssl leaves out zeros before it, which CryptoKit does not take.
        let key = try read(name + ".key"), number = key[7..<7 + Int(key[6])]
        return (try read(name + ".pem"), try P256.Signing.PrivateKey(rawRepresentation: [UInt8](repeating: 0, count: 32 - number.count) + number))
    }

    init(_ certificate: (chain: [UInt8], key: P256.Signing.PrivateKey)) throws {
        self.certificate = certificate
        listener = socket(AF_INET, SOCK_STREAM, 0)
        var address = sockaddr_in(), length = socklen_t(MemoryLayout<sockaddr_in>.size)
        address.sin_family = sa_family_t(AF_INET)
        address.sin_addr.s_addr = UInt32(0x7F000001).bigEndian
        let listener = listener
        let isListening = withUnsafeMutablePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(listener, $0, length) == 0 && Darwin.listen(listener, 8) == 0 && getsockname(listener, $0, &length) == 0 }
        }
        guard isListening else { throw EmulationError.configuration("no server") }
        port = Int(UInt16(bigEndian: address.sin_port))
        Thread.detachNewThread { [self] in     // it answers as long as the tests run: closed, its number could be another server's
            while case let connection = accept(listener, nil, nil), connection >= 0 {
                var enabled: Int32 = 1
                setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &enabled, 4)
                try? serve(connection)        // what goes wrong X51 has to say
                close(connection)
            }
        }
    }

    // MARK: Keys

    private static let nothing = [UInt8](SHA256.hash(data: Data()))
    private static func extract(_ salt: [UInt8], _ secret: [UInt8]) -> [UInt8] { [UInt8](HMAC<SHA256>.authenticationCode(for: secret, using: SymmetricKey(data: salt))) }
    private static func expand(_ secret: [UInt8], _ label: String, _ context: [UInt8] = [], count: Int = 32) -> [UInt8] {
        let name = Array("tls13 \(label)".utf8), information = bytes(UInt32(count), 2) + [UInt8(name.count)] + name + [UInt8(context.count)] + context
        return HKDF<SHA256>.expand(pseudoRandomKey: SymmetricKey(data: secret), info: information, outputByteCount: count).withUnsafeBytes { [UInt8]($0) }
    }
    private static func proof(_ secret: [UInt8], over messages: [UInt8]) -> [UInt8] { extract(expand(secret, "finished"), hash(messages)) }
    private static func hash(_ messages: [UInt8]) -> [UInt8] { [UInt8](SHA256.hash(data: messages)) }

    private struct Sealing {
        let key: SymmetricKey, start: [UInt8]
        var number: UInt64 = 0
        init(_ secret: [UInt8]) { key = SymmetricKey(data: SecureServer.expand(secret, "key")); start = SecureServer.expand(secret, "iv", count: 12) }
        mutating func nonce() throws -> ChaChaPoly.Nonce {
            var bytes = start
            for index in 0..<8 { bytes[11 - index] ^= UInt8(truncatingIfNeeded: number >> (8 * UInt64(index))) }
            number += 1
            return try ChaChaPoly.Nonce(data: bytes)
        }
    }

    // MARK: Records

    private struct Broken: Error {}
    private struct Reader {
        var rest: ArraySlice<UInt8>
        mutating func take(_ count: Int) throws -> [UInt8] {
            guard count <= rest.count else { throw Broken() }
            defer { rest = rest.dropFirst(count) }
            return Array(rest.prefix(count))
        }
        mutating func number(_ size: Int) throws -> Int { try take(size).reduce(0) { $0 << 8 | Int($1) } }
        mutating func part(_ size: Int) throws -> [UInt8] { try take(try number(size)) }
    }

    private static func receive(_ connection: Int32, _ count: Int) throws -> [UInt8] {
        var bytes = [UInt8](repeating: 0, count: count), have = 0
        while have < count {
            let got = bytes.withUnsafeMutableBytes { recv(connection, $0.baseAddress! + have, count - have, 0) }
            guard got > 0 else { throw Broken() }
            have += got
        }
        return bytes
    }
    private static func receiveRecord(_ connection: Int32, _ sealing: inout Sealing?) throws -> [UInt8] {
        while true {
            let head = try receive(connection, 5), content = try receive(connection, Int(head[3]) << 8 | Int(head[4]))
            if head[0] == 20 { continue }
            guard sealing != nil else { return content }
            let box = try ChaChaPoly.SealedBox(nonce: try sealing!.nonce(), ciphertext: content.dropLast(16), tag: content.suffix(16))
            return Array(try ChaChaPoly.open(box, using: sealing!.key, authenticating: head).dropLast())
        }
    }
    private static func send(_ connection: Int32, _ kind: UInt8, _ bytes: [UInt8], _ sealing: inout Sealing?) throws {
        var record = [kind, 3, 3] + self.bytes(UInt32(bytes.count), 2) + bytes
        if sealing != nil {
            let head = [23, 3, 3] + self.bytes(UInt32(bytes.count + 17), 2)
            let box = try ChaChaPoly.seal(bytes + [kind], using: sealing!.key, nonce: try sealing!.nonce(), authenticating: head)
            record = head + box.ciphertext + box.tag
        }
        guard Darwin.send(connection, record, record.count, 0) == record.count else { throw Broken() }
    }
    private static func message(_ kind: UInt8, _ body: [UInt8]) -> [UInt8] { [kind] + bytes(UInt32(body.count), 3) + body }

    // MARK: One connection

    private func serve(_ connection: Int32) throws {
        var visit = Visit(), open: Sealing?, receiving: Sealing?
        let number = visits.count
        lock.withLock { seen.append(visit) }
        func note() { lock.withLock { seen[number] = visit } }       // before X51 can go on

        let hello = try Self.receiveRecord(connection, &open)
        var reader = Reader(rest: hello[38...]), share: [UInt8] = [], early = Self.extract([UInt8](repeating: 0, count: 32), [UInt8](repeating: 0, count: 32))
        let session = try reader.part(1)
        _ = try reader.part(2)
        _ = try reader.part(1)
        var extensions = Reader(rest: try reader.part(2)[...])
        while !extensions.rest.isEmpty {
            let kind = try extensions.number(2), value = try extensions.part(2)
            visit.isLast = kind == 41
            switch kind {
            case 0: visit.name = String(decoding: value[5...], as: UTF8.self)
            case 42: visit.offersEarlyData = true
            case 45: visit.modes = value
            case 51: share = Array(value.suffix(32))
            case 41:
                var both = Reader(rest: value[...]), identities = Reader(rest: try both.part(2)[...])
                let ticket = try identities.part(2), proofs = try both.part(2)
                visit.ticket = ticket
                visit.age = try UInt32(identities.number(4))
                guard identities.rest.isEmpty, both.rest.isEmpty, proofs.count == 33, let secret = lock.withLock({ secrets[ticket] }) else { break }
                let known = Self.extract([UInt8](repeating: 0, count: 32), secret)
                visit.isProofRight = Array(proofs.dropFirst()) == Self.proof(Self.expand(known, "res binder", Self.nothing), over: Array(hello.dropLast(35)))
                if visit.isProofRight, choice == .known { visit.isResumed = true; early = known }
            default: break
            }
        }
        note()

        let own = Curve25519.KeyAgreement.PrivateKey()
        let shared = try own.sharedSecretFromKeyAgreement(with: .init(rawRepresentation: share)).withUnsafeBytes { [UInt8]($0) }
        var answer: [UInt8] = [0, 43, 0, 2, 3, 4, 0, 51, 0, 36, 0, 0x1D, 0, 32] + own.publicKey.rawRepresentation
        let pretends = choice == .unasked || choice == .second || choice == .withoutSecret && visit.ticket != nil
        if visit.isResumed || pretends { answer += [0, 41, 0, 2, 0, choice == .second ? 1 : 0] }
        let random = (0..<32).map { _ in UInt8.random(in: 0...255) }
        var transcript = hello + Self.message(2, [3, 3] + random + [32] + session + [0x13, 3, 0] + Self.bytes(UInt32(answer.count), 2) + answer)
        try Self.send(connection, 22, Array(transcript[hello.count...]), &open)
        let agreed = Self.extract(Self.expand(early, "derived", Self.nothing), shared), main = Self.extract(Self.expand(agreed, "derived", Self.nothing), [UInt8](repeating: 0, count: 32))
        let serverSecret = Self.expand(agreed, "s hs traffic", Self.hash(transcript)), clientSecret = Self.expand(agreed, "c hs traffic", Self.hash(transcript))
        var sending: Sealing? = Sealing(serverSecret)
        receiving = Sealing(clientSecret)

        func say(_ kind: UInt8, _ body: [UInt8]) throws {
            let message = Self.message(kind, body)
            transcript += message
            try Self.send(connection, 22, message, &sending)
        }
        try say(8, [0, 0])
        if !visit.isResumed && !pretends {
            let entry = Self.bytes(UInt32(certificate.chain.count), 3) + certificate.chain + [0, 0]
            try say(11, [0] + Self.bytes(UInt32(entry.count), 3) + entry)
            let signature = try certificate.key.signature(for: [UInt8](repeating: 32, count: 64) + Array("TLS 1.3, server CertificateVerify\0".utf8) + Self.hash(transcript)).derRepresentation
            try say(15, [4, 3] + Self.bytes(UInt32(signature.count), 2) + signature)
        }
        try say(20, Self.proof(serverSecret, over: transcript))
        sending = Sealing(Self.expand(main, "s ap traffic", Self.hash(transcript)))
        let next = Sealing(Self.expand(main, "c ap traffic", Self.hash(transcript)))
        let finished = try Self.receiveRecord(connection, &receiving)
        visit.isFinishedRight = finished == Self.message(20, Self.proof(clientSecret, over: transcript))
        note()
        guard visit.isFinishedRight else { return }
        receiving = next
        transcript += finished

        let resumption = Self.expand(main, "res master", Self.hash(transcript))
        for body in tickets(number) {
            var reader = Reader(rest: body[...].dropFirst(8))
            if let nonce = try? reader.part(1), let ticket = try? reader.part(2) { lock.withLock { secrets[ticket] = Self.expand(resumption, "resumption", nonce) } }
            try Self.send(connection, 22, Self.message(4, body), &sending)
        }
        visit.path = String(decoding: try Self.receiveRecord(connection, &receiving), as: UTF8.self).split(separator: " ").dropFirst().first.map(String.init) ?? ""
        note()
        Thread.sleep(forTimeInterval: pause)
        let page = number < moves.count ? WebServer.head("302 Found", "Location: \(moves[number])", "Content-Length: 0") : WebServer.head("200 OK", "Content-Length: 7") + Data("arrived".utf8)
        try Self.send(connection, 23, [UInt8](page), &sending)
        try Self.send(connection, 21, [1, 0], &sending)
        _ = try? Self.receiveRecord(connection, &receiving)      // it closes too
    }
}

/// The gateway's cable, on which every name that ends in .test is this Mac.
final class NamingCable: EthernetCable {
    private let gateway = Gateway()
    private var answers: [[UInt8]] = []
    var awaitsAnswer: Bool { gateway.awaitsAnswer }

    func exchange(_ frames: [[UInt8]], atNanoseconds now: UInt64) -> [[UInt8]] {
        let others = frames.filter { frame in
            guard frame.count > 34, frame.word(at: 12) == EtherType.internet, let packet = InternetPacket(bytes: Array(frame[14...])), let datagram = UserDatagram(packet: packet), datagram.destinationPort == 53,
                  let question = NameService.Question(datagram.payload), question.name.hasSuffix(".test") else { return true }
            let reply = UserDatagram(source: datagram.destination, sourcePort: 53, destination: datagram.source, destinationPort: datagram.sourcePort, payload: question.reply(0, [InternetAddress(10, 0, 51, 1)])).packet
            answers.append(Array(frame[6..<12]) + Array(frame[0..<6]) + [8, 0] + reply.bytes(identification: 7))
            return false
        }
        defer { answers = [] }
        return answers + gateway.exchange(others, atNanoseconds: now)
    }
}
