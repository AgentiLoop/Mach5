import Darwin
import Foundation

/// The gateway's name server (RFC 1035). It asks the Mac's own resolver, so a name means the same
/// here as in every program of the Mac: private networks, /etc/hosts and .local names included.
/// Only IPv4 addresses are known; the network has no others.
final class NameService: @unchecked Sendable {
    struct Client { var address: InternetAddress; var port: UInt16 }

    private let queue = DispatchQueue(label: "ai.agentiloop.mach5.names", qos: .userInitiated, attributes: .concurrent)
    private let lock = NSLock()
    private var answers: [(client: Client, message: [UInt8])] = []
    private var questionCount = 0

    static let mostQuestions = 32

    /// Questions the Mac has not answered yet, or whose answers nobody has taken.
    var isBusy: Bool { lock.withLock { questionCount > 0 || !answers.isEmpty } }

    func takeAnswers() -> [(client: Client, message: [UInt8])] {
        lock.withLock { defer { answers.removeAll() }; return answers }
    }

    func receive(_ message: [UInt8], from client: Client) {
        guard let question = Question(message) else { return }
        guard question.type == 1, question.networkClass == 1 else {
            // The name may exist, but not with an address of that kind.
            lock.withLock { answers.append((client, question.reply(question.networkClass == 1 ? 0 : 4, []))) }
            return
        }
        guard lock.withLock({ questionCount < Self.mostQuestions ? { questionCount += 1; return true }() : false }) else { return }
        queue.async { [self] in
            let (code, addresses) = Self.lookUp(question.name)
            lock.withLock {
                questionCount -= 1
                answers.append((client, question.reply(code, addresses)))
            }
        }
    }

    /// The code for the answer (0: found, 2: could not find out, 3: no such name) and the addresses.
    private static func lookUp(_ name: String) -> (UInt8, [InternetAddress]) {
        // The resolver also takes numbers, even short ones: "10.1" is 10.0.0.1 to it. They are no names.
        var number = in_addr()
        guard inet_aton(name, &number) == 0 else { return (3, []) }
        var hints = addrinfo(), first: UnsafeMutablePointer<addrinfo>?
        hints.ai_family = AF_INET
        hints.ai_socktype = SOCK_STREAM
        let status = getaddrinfo(name, nil, &hints, &first)
        guard status == 0 else { return (status == EAI_NONAME ? 3 : 2, []) }
        defer { freeaddrinfo(first) }
        var addresses: [InternetAddress] = []
        for entry in sequence(first: first, next: { $0?.pointee.ai_next }).prefix(while: { $0 != nil }) {
            guard let native = entry?.pointee.ai_addr else { continue }
            let address = native.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { InternetAddress(UInt32(bigEndian: $0.pointee.sin_addr.s_addr)) }
            if !addresses.contains(address) { addresses.append(address) }
        }
        return (0, Array(addresses.prefix(16)))
    }

    /// A message with exactly one question in it.
    struct Question {
        let name: String, type: UInt16, networkClass: UInt16
        private let identifier: [UInt8], flags: UInt8, section: [UInt8]

        init?(_ message: [UInt8]) {
            guard message.count >= 17, message[2] & 0xF8 == 0, message.word(at: 4) == 1 else { return nil }
            var labels: [String] = [], position = 12
            while position < message.count, message[position] != 0 {
                let length = Int(message[position])
                guard length < 64, position + 1 + length < message.count,
                      let label = String(bytes: message[(position + 1)..<(position + 1 + length)], encoding: .utf8), !label.contains("\0") else { return nil }
                labels.append(label)
                position += 1 + length
            }
            guard !labels.isEmpty, position - 12 < 255, position + 5 <= message.count else { return nil }
            name = labels.joined(separator: ".")
            type = message.word(at: position + 1)
            networkClass = message.word(at: position + 3)
            identifier = Array(message[..<2])
            flags = message[2]
            section = Array(message[12..<(position + 5)])
        }

        func reply(_ code: UInt8, _ addresses: [InternetAddress]) -> [UInt8] {
            // An answer, by a server that asks others if it is told to.
            var reply = identifier + [0x80 | flags & 1, 0x80 | code, 0, 1, 0, UInt8(addresses.count), 0, 0, 0, 0] + section
            for address in addresses {
                reply += [0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4]     // the name asked for; good for a minute
                reply += address.bytes
            }
            return reply
        }
    }
}
