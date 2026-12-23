import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// X51 on the Ethernet cable, and the gateway at its other end. Nothing here leaves this Mac.
final class NetworkTests: DesktopTestCase {
    /// A cable with someone on it who can listen, cut it and add frames of their own.
    private final class TappedCable: EthernetCable {
        let gateway: Gateway
        var isCut = false
        var sent: [[UInt8]] = [], received: [[UInt8]] = []
        var change: (([UInt8]) -> [[UInt8]])?
        /// What becomes of the frames on their way, in both directions.
        var trouble: (([[UInt8]]) -> [[UInt8]])?

        init(_ gateway: Gateway = Gateway()) { self.gateway = gateway }
        var awaitsAnswer: Bool { gateway.awaitsAnswer }

        func exchange(_ frames: [[UInt8]], atNanoseconds now: UInt64) -> [[UInt8]] {
            sent += frames
            var answers = isCut ? [] : gateway.exchange(trouble?(frames) ?? frames, atNanoseconds: now)
            if let trouble { answers = trouble(answers) }
            received += answers
            return change.map { answers.flatMap($0) } ?? answers
        }

        /// The kinds of the DHCP messages this computer has sent, by who they went to.
        var addressMessages: [(kind: UInt8, destination: InternetAddress)] {
            sent.compactMap { frame in
                guard frame.word(at: 12) == EtherType.internet, let packet = InternetPacket(bytes: Array(frame[14...])),
                      let datagram = UserDatagram(packet: packet), datagram.destinationPort == 67 else { return nil }
                return (datagram.payload[242], datagram.destination)
            }
        }
    }

    private func connectedComputer(_ cable: EthernetCable?) throws -> Mach5Computer { try startedComputer { $0.causeway.cable = cable } }

    // MARK: The gateway alone

    private func addressRequest(_ options: [UInt8], current: InternetAddress = .unspecified) -> [UInt8] {
        let hardware: [UInt8] = [2, 0, 0, 0, 0, 9]
        var message: [UInt8] = [1, 1, 6, 0, 0xDE, 0xAD, 0xBE, 0xEF, 0, 0, 0x80, 0] + current.bytes
        message += [UInt8](repeating: 0, count: 12) + hardware + [UInt8](repeating: 0, count: 202) + [99, 130, 83, 99] + options + [255]
        let packet = UserDatagram(source: current, sourcePort: 68, destination: .broadcast, destinationPort: 67, payload: message).packet
        return EthernetAddress.broadcast.bytes + hardware + [8, 0] + packet.bytes(identification: 1)
    }

    private func answer(to frame: [UInt8], _ gateway: Gateway) throws -> (kind: UInt8, address: InternetAddress)? {
        guard let reply = gateway.exchange([frame], atNanoseconds: 0).first else { return nil }
        let datagram = try XCTUnwrap(UserDatagram(packet: try XCTUnwrap(InternetPacket(bytes: Array(reply[14...])))))
        XCTAssertEqual(datagram.destinationPort, 68)
        XCTAssertEqual(Array(datagram.payload[4..<8]), [0xDE, 0xAD, 0xBE, 0xEF])
        XCTAssertEqual(Array(datagram.payload[240..<242]), [53, 1])
        return (datagram.payload[242], InternetAddress(datagram.payload.long(at: 16)))
    }

    func testTheGatewayGivesItsAddressAndNoOther() throws {
        let gateway = Gateway(), address = InternetAddress(10, 0, 51, 2)
        let offer = try XCTUnwrap(try answer(to: addressRequest([53, 1, 1]), gateway))
        XCTAssertEqual(offer.kind, 2)
        XCTAssertEqual(offer.address, address)
        let accepted = try XCTUnwrap(try answer(to: addressRequest([53, 1, 3, 50, 4, 10, 0, 51, 2, 54, 4, 10, 0, 51, 1]), gateway))
        XCTAssertEqual(accepted.kind, 5)
        XCTAssertEqual(try answer(to: addressRequest([53, 1, 3], current: address), gateway)?.kind, 5, "not renewed")
        XCTAssertEqual(try answer(to: addressRequest([53, 1, 3, 50, 4, 192, 168, 1, 7]), gateway)?.kind, 6, "an address of another network")
        XCTAssertNil(try answer(to: addressRequest([53, 1, 3, 50, 4, 10, 0, 51, 2, 54, 4, 10, 0, 51, 9]), gateway), "another server was meant")
        XCTAssertNil(try answer(to: addressRequest([53, 200, 1]), gateway), "an option longer than the message")
    }

    // MARK: X51

    func testAnAddressIsGivenAndKept() throws {
        var configuration = Gateway.Configuration()
        configuration.leaseSeconds = 8
        let cable = TappedCable(Gateway(configuration: configuration)), computer = try connectedComputer(cable)
        let shown = try output(of: "network wait", computer)
        for line in ["Ethernet     02:4d:43:48:35:01", "Address      10.0.51.2", "Mask         255.255.255.0", "Router       10.0.51.1", "Names        10.0.51.1"] {
            XCTAssertTrue(shown.contains(line), shown)
        }
        XCTAssertEqual(cable.addressMessages.map(\.kind), [1, 3])
        // Half the time later it asks its own server to go on with it.
        try computer.run(Mach5Computer.coreFrequency * 20)
        let renewals = cable.addressMessages.dropFirst(2)
        XCTAssertGreaterThanOrEqual(renewals.count, 4)
        XCTAssertTrue(renewals.allSatisfy { $0.kind == 3 && $0.destination == InternetAddress(10, 0, 51, 1) })
        XCTAssertTrue(try output(of: "network", computer).contains("10.0.51.2"))

        // Without an answer it asks everyone, and then has the address no longer.
        cable.isCut = true
        try computer.run(Mach5Computer.coreFrequency * 12)
        XCTAssertTrue(cable.addressMessages.contains { $0.kind == 3 && $0.destination == .broadcast })
        XCTAssertEqual(cable.addressMessages.last?.kind, 1)
        XCTAssertTrue(try output(of: "network", computer).contains("Asking for an address."))
        XCTAssertTrue(try output(of: "ping 10.0.51.1", computer).contains("No network"))
        cable.isCut = false
        try computer.run(Mach5Computer.coreFrequency * 40)
        XCTAssertTrue(try output(of: "network", computer).contains("10.0.51.2"))
        XCTAssertTrue(try output(of: "network renew", computer).contains("10.0.51.2"))
    }

    func testComputersAnswerOrDoNot() throws {
        let cable = TappedCable(), computer = try connectedComputer(cable)
        XCTAssertTrue(try output(of: "network wait; ping -c 3 10.0.51.1", computer).contains("3 of 3 answered"))
        XCTAssertTrue(try output(of: "ping -c 1 10.0.51.9", computer).contains("0 of 1 answered"))
        for address in ["127.0.0.1", "10.0.51.2", "224.0.0.1", "0.0.0.0"] {
            XCTAssertTrue(try output(of: "ping -c 1 \(address)", computer).contains("Cannot be reached"), address)
        }
        XCTAssertTrue(try output(of: "ping -c 1 10.0.51", computer).contains("There is no such name"))

        // And X51 answers others: a ping, and who has its address.
        let hardware: [UInt8] = [2, 0, 0, 0, 0, 9]
        var ping: [UInt8] = [8, 0, 0, 0, 0x12, 0x34, 0, 1] + (0..<33).map { UInt8($0) }
        ping.store(word: internetChecksum(ping), at: 2)
        let packet = InternetPacket(source: InternetAddress(10, 0, 51, 1), destination: InternetAddress(10, 0, 51, 2), protocolNumber: 1, payload: ping)
        let question: [UInt8] = [0, 1, 8, 0, 6, 4, 0, 1] + hardware + [10, 0, 51, 7, 0, 0, 0, 0, 0, 0, 10, 0, 51, 2]
        cable.sent = []
        cable.change = { _ in [Causeway.ethernetAddress + hardware + [8, 0] + packet.bytes(identification: 1), EthernetAddress.broadcast.bytes + hardware + [8, 6] + question] }
        cable.received = []
        // One frame from the gateway sets them off.
        _ = try output(of: "ping -c 1 10.0.51.1", computer)
        cable.change = nil
        let echoes = cable.sent.compactMap { InternetPacket(bytes: Array($0[14...])) }.filter { $0.protocolNumber == 1 && $0.payload[0] == 0 }
        XCTAssertEqual(echoes.first.map { Array($0.payload[4...]) }, Array(ping[4...]))
        XCTAssertTrue(cable.sent.contains { $0.word(at: 12) == EtherType.addressResolution && $0.word(at: 20) == 2 && Array($0[..<6]) == hardware && Array($0[28..<32]) == [10, 0, 51, 2] })
    }

    /// The Mac answers in its own time, so the computer must not run far ahead of it.
    private func outputInTime(of command: String, _ cable: TappedCable, _ computer: Mach5Computer, seconds: Int = 15) throws -> String {
        let start = computer.console.transcript.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<seconds * 200 {
            try computer.run(Mach5Computer.coreFrequency / 200)
            let text = String(decoding: computer.console.transcript[start...], as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
            if cable.awaitsAnswer { Thread.sleep(forTimeInterval: 0.001) }
        }
        XCTFail("\(command) did not finish:\n\(computer.console.transcriptText.suffix(600))")
        return ""
    }

    func testNamesAreLookedUp() throws {
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        XCTAssertTrue(try outputInTime(of: "lookup localhost", cable, computer).contains("127.0.0.1\n"))
        XCTAssertTrue(try outputInTime(of: "lookup 192.168.3.4", cable, computer).contains("192.168.3.4\n"))
        for name in [String(repeating: "a", count: 64) + ".com", "two..dots", "."] {
            XCTAssertTrue(try outputInTime(of: "lookup \(name)", cable, computer).contains("There is no such name"), name)
        }
        // With nobody there it does not wait for ever.
        cable.isCut = true
        XCTAssertTrue(try outputInTime(of: "lookup localhost", cable, computer).contains("No answer in time"))
    }

    // MARK: Streams

    /// A web server on this Mac, one request to a connection. A path decides the answer.
    private final class WebServer {
        let port: Int
        private let listener: Int32
        private let lock = NSLock()
        private var bodies: [Data] = []
        var receivedBodies: [Data] { lock.withLock { bodies } }

        /// `answer` gets the path and writes to the socket itself.
        init(_ answer: @escaping (String, Data, (Data) -> Void) -> Void) throws {
            listener = socket(AF_INET, SOCK_STREAM, 0)
            var address = sockaddr_in(), length = socklen_t(MemoryLayout<sockaddr_in>.size)
            address.sin_family = sa_family_t(AF_INET)
            address.sin_addr.s_addr = UInt32(0x7F000001).bigEndian
            let listener = listener
            let isListening = withUnsafeMutablePointer(to: &address) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(listener, $0, length) == 0 && Darwin.listen(listener, 64) == 0 && getsockname(listener, $0, &length) == 0 }
            }
            guard isListening else { throw EmulationError.configuration("no server") }
            port = Int(UInt16(bigEndian: address.sin_port))
            Thread.detachNewThread { [weak self] in
                while true {
                    let connection = accept(listener, nil, nil)
                    guard connection >= 0 else { return }
                    var enabled: Int32 = 1
                    setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &enabled, 4)
                    Thread.detachNewThread { [weak self] in
                        defer { close(connection) }
                        var request = Data(), buffer = [UInt8](repeating: 0, count: 65536), wanted: Int?
                        while wanted == nil || request.count < wanted! {
                            let count = recv(connection, &buffer, buffer.count, 0)
                            guard count > 0 else { return }
                            request.append(contentsOf: buffer[..<count])
                            if wanted == nil, let end = request.range(of: Data("\r\n\r\n".utf8)) {
                                let head = String(decoding: request[..<end.lowerBound], as: UTF8.self)
                                let length = head.components(separatedBy: "\r\n").first { $0.hasPrefix("Content-Length: ") }.flatMap { Int($0.dropFirst(16)) } ?? 0
                                wanted = end.upperBound + length
                            }
                        }
                        let head = request.range(of: Data("\r\n\r\n".utf8))!, body = Data(request[head.upperBound...])
                        self?.lock.withLock { self?.bodies.append(body) }
                        let path = String(decoding: request[..<head.lowerBound], as: UTF8.self).split(separator: " ")[1]
                        answer(String(path), body) { data in
                            var rest = data[...]
                            while !rest.isEmpty {
                                let count = rest.withUnsafeBytes { Darwin.send(connection, $0.baseAddress, $0.count, 0) }
                                guard count > 0 else { return }
                                rest = rest.dropFirst(count)
                            }
                        }
                    }
                }
            }
        }
        deinit { close(listener) }
    }

    private static func head(_ status: String = "200 OK", _ lines: String...) -> Data { Data((["HTTP/1.1 " + status] + lines + ["", ""]).joined(separator: "\r\n").utf8) }

    func testPagesAreFetchedInEveryWayTheyAreSent() throws {
        let server = try WebServer { path, body, send in
            switch path {
            case "/length": send(Self.head("200 OK", "Content-Length: 5") + Data("exactand more".utf8))
            case "/end": send(Self.head() + Data("to the end".utf8))
            case "/pieces":
                send(Self.head("200 OK", "transfer-encoding: chunked"))
                for part in ["3\r\none\r\n", "4;x=y\r\n tw", "o\r\n", "0\r\nafter: all\r\n\r\n"] { send(Data(part.utf8)); usleep(20_000) }
            case "/moved": send(Self.head("302 Found", "Location: /length", "Content-Length: 9") + Data("not this!".utf8))
            case "/round": send(Self.head("302 Found", "Location: /round", "Content-Length: 0"))
            case "/continue": send(Self.head("100 Continue") + Self.head("200 OK", "Content-Length: 2") + Data("ok".utf8))
            case "/short": send(Self.head("200 OK", "Content-Length: 50") + Data("too little".utf8))
            case "/nonsense": send(Data("What do you want?\r\n\r\n".utf8))
            case "/body": send(Self.head("200 OK", "Content-Length: \(body.count)") + body)
            default: send(Self.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        func shown(_ path: String, _ options: String = "") throws -> String {
            _ = try outputInTime(of: "fetch \(options) http://10.0.51.1:\(server.port)\(path) > /Temporary/page 2>&1", cable, computer)
            return try outputInTime(of: "echo \"[$(cat /Temporary/page)]\"", cable, computer)
        }
        for (path, wanted) in [("/length", "[exact]"), ("/end", "[to the end]"), ("/pieces", "[one two]"), ("/moved", "[exact]"), ("/continue", "[ok]")] {
            let text = try shown(path)
            XCTAssertTrue(text.contains(wanted), "\(path): \(text)")
        }
        XCTAssertTrue(try shown("/body", "-d 'sent there'").contains("[sent there]"))
        XCTAssertTrue(try shown("/short").contains("The other side broke the connection"))
        XCTAssertTrue(try shown("/nonsense").contains("Invalid argument"))
        XCTAssertTrue(try shown("/none").contains("the server said 404"))
        XCTAssertTrue(try shown("/round").contains("the server said 302"))
        XCTAssertTrue(try outputInTime(of: "fetch http://10.0.51.1:1/", cable, computer).contains("Connection refused"))
    }

    func testStreamsAreWholeOverABadCable() throws {
        let program = try Data(contentsOf: Self.buildFolder.appendingPathComponent("Root/Apps/Files"))
        let server = try WebServer { path, _, send in send(Self.head("200 OK", "Content-Length: \(path == "/files" ? program.count : 0)") + (path == "/files" ? program : Data())) }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        XCTAssertTrue(try outputInTime(of: "fetch -o /Home/got http://10.0.51.1:\(server.port)/files && cmp /Home/got /Apps/Files && echo sa''me", cable, computer).contains("same"))

        var seed: UInt64 = 7, held: [[UInt8]] = [], lost = 0
        func random(_ limit: Int) -> Int { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return Int(seed >> 33) % limit }
        // Of a hundred frames four are lost, four come twice, four late, and one is damaged.
        cable.trouble = { frames in
            var result: [[UInt8]] = []
            for frame in frames {
                switch random(100) {
                case 0..<4: lost += 1
                case 4..<8: result += [frame, frame]
                case 8..<12: held.append(frame)
                case 12: var damaged = frame; damaged[random(frame.count)] ^= UInt8(1 << random(8)); result.append(damaged)
                default: result.append(frame)
                }
            }
            if !frames.isEmpty, random(3) == 0 { result += held; held = [] }
            return result
        }
        let text = try outputInTime(of: "rm /Home/got; fetch -o /Home/got http://10.0.51.1:\(server.port)/files && cmp /Home/got /Apps/Files && echo sa''me", cable, computer, seconds: 90)
        XCTAssertTrue(text.contains("same"), text)
        let numbers = (1...9000).map(String.init).joined(separator: "\n")
        let sent = try outputInTime(of: "fetch -d \"$(seq 1 9000)\" http://10.0.51.1:\(server.port)/", cable, computer, seconds: 90)
        XCTAssertFalse(sent.contains("fetch:"), sent)
        XCTAssertTrue(server.receivedBodies.last == Data(numbers.utf8), "\(server.receivedBodies.last?.count ?? -1) bytes came, not \(numbers.utf8.count)")
        XCTAssertGreaterThan(lost, 5)

        // Nothing of them stays in the kernel: the memory is back, but for what the files take.
        cable.trouble = nil
        func freeMemory() throws -> Int { Int(try outputInTime(of: "uname -a", cable, computer).components(separatedBy: ", ").first { $0.contains("MB of memory free") }?.split(separator: " ").first ?? "") ?? 0 }
        try computer.run(Mach5Computer.coreFrequency * 80)
        let before = try freeMemory()
        for _ in 0..<40 { _ = try outputInTime(of: "fetch http://10.0.51.1:\(server.port)/; fetch http://10.0.51.1:1/ 2> /dev/null", cable, computer) }
        try computer.run(Mach5Computer.coreFrequency * 80)
        XCTAssertGreaterThanOrEqual(try freeMemory(), before - 1)
    }

    func testAStreamEndsWhenTheCableIsCut() throws {
        let server = try WebServer { _, _, send in send(Self.head() + Data("beginning".utf8)); sleep(30) }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        cable.isCut = true
        XCTAssertTrue(try outputInTime(of: "fetch http://10.0.51.1:\(server.port)/", cable, computer, seconds: 90).contains("No answer in time"))
        cable.isCut = false
        // One that waits can be stopped.
        computer.console.type("fetch http://10.0.51.1:\(server.port)/\n")
        for _ in 0..<100 { try computer.run(Mach5Computer.coreFrequency / 200); Thread.sleep(forTimeInterval: 0.002) }
        computer.console.type("\u{3}")
        XCTAssertTrue(try outputInTime(of: "echo go''es on", cable, computer).contains("goes on"))
    }

    func testDamagedFramesDoNoHarm() throws {
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        var seed: UInt64 = 51
        func random(_ limit: Int) -> Int { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return Int(seed >> 33) % limit }
        // Every frame comes with some that are cut short, changed, or changed with a header that is right again.
        cable.change = { frame in
            var frames = [frame]
            for kind in 0..<12 {
                var damaged = frame
                for _ in 0...random(4) { damaged[random(damaged.count)] = UInt8(random(256)) }
                if kind % 3 == 0 { damaged = Array(damaged.prefix(random(damaged.count + 1))) }
                if kind % 3 == 1, damaged.count >= 34 {
                    damaged.replaceSubrange(0..<6, with: Causeway.ethernetAddress)
                    damaged.replaceSubrange(12..<14, with: [8, 0])
                    damaged.store(word: 0, at: 24)
                    damaged.store(word: internetChecksum(Array(damaged[14..<34])), at: 24)
                }
                frames.append(damaged)
            }
            return frames
        }
        for _ in 0..<6 {
            _ = try outputInTime(of: "network renew", cable, computer)
            _ = try outputInTime(of: "ping -c 3 10.0.51.1", cable, computer)
            _ = try outputInTime(of: "lookup localhost", cable, computer)
        }
        cable.change = nil
        let shown = try outputInTime(of: "network renew; ping -c 1 10.0.51.1", cable, computer)
        XCTAssertTrue(shown.contains("1 of 1 answered"), shown)
    }

    func testWithoutACableThereIsNoNetwork() throws {
        let computer = try connectedComputer(nil)
        XCTAssertTrue(try output(of: "network", computer).contains("There is no network cable."))
        XCTAssertTrue(try output(of: "ping 10.0.51.1; network wait", computer).contains("No network"))
    }
}
