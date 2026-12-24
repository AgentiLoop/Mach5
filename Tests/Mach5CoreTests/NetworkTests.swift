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

    func testSettingsShowsTheNetwork() throws {
        var configuration = Gateway.Configuration()
        configuration.leaseSeconds = 8
        let cable = TappedCable(Gateway(configuration: configuration)), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        try showPage(.network, of: settings, computer)
        /// What the first line says: connected, or asking for an address.
        func state() throws -> [UInt8] {
            try computer.run(Mach5Computer.coreFrequency * 4)
            return part(picture(computer), x: settings.x + 150, y: settings.y + 32 + 60, width: 250, height: 24)
        }
        let connected = try state()
        XCTAssertTrue(try state() == connected)
        cable.isCut = true
        try computer.run(Mach5Computer.coreFrequency * 16)
        XCTAssertTrue(try output(of: "network", computer).contains("Asking for an address."))
        XCTAssertFalse(try state() == connected, "still shown as connected")
        cable.isCut = false
        try computer.run(Mach5Computer.coreFrequency * 40)
        XCTAssertTrue(try state() == connected, "not shown as connected again")
    }

    /// In place of the Mac's Wi-Fi, which the tests leave alone.
    private final class PretendedRadio: WirelessRadio {
        var state = WirelessState(), isPermitted = true, orders: [String] = []
        func look() {
            orders.append("look")
            state.trouble = isPermitted ? .none : .notPermitted
            state.found = isPermitted ? [.init(name: Array("Attic".utf8), signal: -44, channel: 149, isSecret: true), .init(name: Array("Cellar".utf8), signal: -71, channel: 6, isSecret: false)] : []
        }
        func join(_ name: [UInt8], password: String) {
            orders.append("join \(String(decoding: name, as: UTF8.self)) \(password)")
            state.trouble = name == Array("Attic".utf8) && password != "correct horse" ? .accessDenied : .none
            if state.trouble == .none { state.joined = name }
        }
        func leave() { orders.append("leave"); state.joined = nil; state.trouble = .none }
    }

    func testTheMacsWirelessNetworks() throws {
        let radio = PretendedRadio(), computer = try startedComputer { $0.antenna.radio = radio }
        radio.state.joined = Array("Cellar".utf8)
        XCTAssertTrue(try output(of: "wifi", computer).contains("In the network Cellar."))
        XCTAssertEqual(radio.orders, [], "nothing is joined or left at the start")
        let list = try output(of: "wifi scan", computer)
        XCTAssertTrue(list.contains(" -44 dBm  channel 149  password  Attic\n -71 dBm  channel   6  open      Cellar\n"), list)
        // A wrong password: the Mac sees to where it goes back, and is not told to leave.
        XCTAssertTrue(try output(of: "echo wrong horse > /Home/w; wifi join Attic < /Home/w", computer).contains("wifi: the password is not right"))
        XCTAssertTrue(try output(of: "echo correct horse > /Home/w; wifi join Attic < /Home/w; wifi", computer).contains("In the network Attic."))
        XCTAssertEqual(radio.orders, ["look", "join Attic wrong horse", "join Attic correct horse"])
        XCTAssertFalse(try output(of: "ls /Home/.desktop", computer).contains("Wireless"), "the password was kept")
        XCTAssertTrue(try output(of: "wifi leave; wifi", computer).contains("In no network."))
        radio.isPermitted = false
        XCTAssertTrue(try output(of: "wifi scan", computer).contains("Location Services"))
    }

    func testTheMacsWirelessNetworksInSettings() throws {
        let radio = PretendedRadio(), computer = try startedComputer { $0.antenna.radio = radio }
        try computer.run(Mach5Computer.coreFrequency * 2)
        try click(Self.dockSlots[5], computer)
        try computer.run(Mach5Computer.coreFrequency)
        let settings = try window("Settings", computer)
        XCTAssertEqual(settings.width, 660)
        try click((settings.x + 430, settings.y + 56), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(radio.orders, ["look"])
        try click((settings.x + 200, settings.y + 159), computer)
        try computer.typeOnKeyboard("correct horse\n")
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(radio.orders, ["look", "join Attic correct horse"])
        try click((settings.x + 479, settings.y + 104), computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(radio.orders.last, "leave")
    }

    func testWithoutWirelessThereIsNone() throws {
        XCTAssertTrue(try output(of: "wifi scan", startedComputer()).contains("this computer has no Wi-Fi"))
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

    func testNamesAreLookedUp() throws {
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        XCTAssertTrue(try outputInTime(of: "lookup localhost", computer).contains("127.0.0.1\n"))
        XCTAssertTrue(try outputInTime(of: "lookup 192.168.3.4", computer).contains("192.168.3.4\n"))
        for name in [String(repeating: "a", count: 64) + ".com", "two..dots", "."] {
            XCTAssertTrue(try outputInTime(of: "lookup \(name)", computer).contains("There is no such name"), name)
        }
        // With nobody there it does not wait for ever.
        cable.isCut = true
        XCTAssertTrue(try outputInTime(of: "lookup localhost", computer).contains("No answer in time"))
    }

    // MARK: Streams

    func testPagesAreFetchedInEveryWayTheyAreSent() throws {
        let server = try WebServer { path, body, send in
            switch path {
            case "/length": send(WebServer.head("200 OK", "Content-Length: 5") + Data("exactand more".utf8))
            case "/end": send(WebServer.head() + Data("to the end".utf8))
            case "/pieces":
                send(WebServer.head("200 OK", "transfer-encoding: chunked"))
                for part in ["3\r\none\r\n", "4;x=y\r\n tw", "o\r\n", "0\r\nafter: all\r\n\r\n"] { send(Data(part.utf8)); usleep(20_000) }
            case "/moved": send(WebServer.head("302 Found", "Location: /length", "Content-Length: 9") + Data("not this!".utf8))
            case "/round": send(WebServer.head("302 Found", "Location: /round", "Content-Length: 0"))
            case "/continue": send(WebServer.head("100 Continue") + WebServer.head("200 OK", "Content-Length: 2") + Data("ok".utf8))
            case "/short": send(WebServer.head("200 OK", "Content-Length: 50") + Data("too little".utf8))
            case "/nonsense": send(Data("What do you want?\r\n\r\n".utf8))
            case "/body": send(WebServer.head("200 OK", "Content-Length: \(body.count)") + body)
            default: send(WebServer.head("404 Not Found", "Content-Length: 0"))
            }
        }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        func shown(_ path: String, _ options: String = "") throws -> String {
            _ = try outputInTime(of: "fetch \(options) http://10.0.51.1:\(server.port)\(path) > /Temporary/page 2>&1", computer)
            return try outputInTime(of: "echo \"[$(cat /Temporary/page)]\"", computer)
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
        XCTAssertTrue(try outputInTime(of: "fetch http://10.0.51.1:1/", computer).contains("Connection refused"))
    }

    /// With certificates made for the occasion and the Mac's openssl as the server.
    func testSecureServersHaveToProveWhoTheyAre() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        func start(_ arguments: String) throws -> Process {
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/openssl")
            process.arguments = arguments.split(separator: " ").map(String.init)
            process.currentDirectoryURL = folder
            process.standardInput = FileHandle.nullDevice; process.standardOutput = FileHandle.nullDevice; process.standardError = FileHandle.nullDevice
            try process.run()
            return process
        }
        func openssl(_ arguments: String) throws {
            let process = try start(arguments)
            process.waitUntilExit()
            XCTAssertEqual(process.terminationStatus, 0, arguments)
        }
        func write(_ text: String, _ name: String) throws { try Data(text.utf8).write(to: folder.appendingPathComponent(name)) }
        try write("basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n", "root.txt")
        try write("subjectAltName=IP:10.0.51.1\nextendedKeyUsage=serverAuth\n", "right.txt")
        try write("subjectAltName=DNS:elsewhere.test\nextendedKeyUsage=serverAuth\n", "wrong.txt")
        for (name, kind) in [("root", "secp384r1"), ("right", "prime256v1"), ("wrong", "prime256v1")] {
            try openssl("ecparam -genkey -name \(kind) -noout -out \(name).key")
            try openssl("req -new -key \(name).key -subj /CN=\(name) -out \(name).csr")
            try openssl("x509 -req -in \(name).csr -days 30 -sha256 -extfile \(name).txt -out \(name).pem " + (name == "root" ? "-signkey root.key" : "-CA root.pem -CAkey root.key -set_serial \(name.count)"))
        }
        try openssl("x509 -in root.pem -outform DER -out root.der")
        try write("HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhush-hush.\n", "page")
        let root = try Data(contentsOf: folder.appendingPathComponent("root.der"))
        let files = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Length: \(root.count)") + root) }
        try write("HTTP/1.1 302 Found\r\nLocation: http://10.0.51.1:\(files.port)/\r\nContent-Length: 0\r\n\r\n", "away")
        try write("HTTP/1.1 302 Found\r\nLocation: /page\r\nContent-Length: 0\r\n\r\n", "along")
        var servers: [Process] = []
        defer { servers.forEach { $0.terminate() } }
        func serve(_ name: String) throws -> Int {
            let port = Int.random(in: 20_000..<40_000)
            servers.append(try start("s_server -accept \(port) -cert \(name).pem -key \(name).key -HTTP"))
            Thread.sleep(forTimeInterval: 0.5)
            return port
        }
        let right = try serve("right"), wrong = try serve("wrong")

        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try outputInTime(of: "network wait; fetch -o /Home/root http://10.0.51.1:\(files.port)/", computer)
        let unknown = try outputInTime(of: "fetch https://10.0.51.1:\(right)/page", computer)
        XCTAssertTrue(unknown.contains("nobody who is trusted here vouches for it"), unknown)
        _ = try outputInTime(of: "export X51_CERTIFICATES=/Home/root", computer)
        let page = try outputInTime(of: "fetch https://10.0.51.1:\(right)/page; echo \"status $?\"", computer)
        XCTAssertTrue(page.contains("hush-hush.") && page.contains("status 0"), page)
        let other = try outputInTime(of: "fetch https://10.0.51.1:\(wrong)/page", computer)
        XCTAssertTrue(other.contains("it is for another name"), other)
        // It may send us on, but not to where anyone can listen.
        let along = try outputInTime(of: "fetch https://10.0.51.1:\(right)/along", computer)
        XCTAssertTrue(along.contains("hush-hush."), along)
        let asked = files.receivedBodies.count
        let away = try outputInTime(of: "fetch https://10.0.51.1:\(right)/away; echo \"status $?\"", computer)
        XCTAssertTrue(away.contains("which is not secure") && away.contains("status 1"), away)
        XCTAssertEqual(files.receivedBodies.count, asked)
        // What goes over the cable cannot be read there.
        XCTAssertFalse(cable.received.contains { String(decoding: $0, as: UTF8.self).contains("hush-hush.") })
        let now = Date().timeIntervalSince1970
        for (days, wanted) in [(40.0, "it has expired"), (-10.0, "it is not valid yet")] {
            computer.setWallClock { UInt32(now + days * 86_400) }
            let text = try outputInTime(of: "fetch https://10.0.51.1:\(right)/page", computer)
            XCTAssertTrue(text.contains(wanted), text)
        }
    }

    func testStreamsAreWholeOverABadCable() throws {
        let program = try Data(contentsOf: Self.buildFolder.appendingPathComponent("Root/Apps/Files"))
        let server = try WebServer { path, _, send in send(WebServer.head("200 OK", "Content-Length: \(path == "/files" ? program.count : 0)") + (path == "/files" ? program : Data())) }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        XCTAssertTrue(try outputInTime(of: "fetch -o /Home/got http://10.0.51.1:\(server.port)/files && cmp /Home/got /Apps/Files && echo sa''me", computer).contains("same"))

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
        let text = try outputInTime(of: "rm /Home/got; fetch -o /Home/got http://10.0.51.1:\(server.port)/files && cmp /Home/got /Apps/Files && echo sa''me", computer, seconds: 90)
        XCTAssertTrue(text.contains("same"), text)
        let numbers = (1...9000).map(String.init).joined(separator: "\n")
        let sent = try outputInTime(of: "fetch -d \"$(seq 1 9000)\" http://10.0.51.1:\(server.port)/", computer, seconds: 90)
        XCTAssertFalse(sent.contains("fetch:"), sent)
        XCTAssertTrue(server.receivedBodies.last == Data(numbers.utf8), "\(server.receivedBodies.last?.count ?? -1) bytes came, not \(numbers.utf8.count)")
        XCTAssertGreaterThan(lost, 5)

        // Nothing of them stays in the kernel: the memory is back, but for what the files take.
        cable.trouble = nil
        func freeMemory() throws -> Int { Int(try outputInTime(of: "uname -a", computer).components(separatedBy: ", ").first { $0.contains("MB of memory free") }?.split(separator: " ").first ?? "") ?? 0 }
        try computer.run(Mach5Computer.coreFrequency * 80)
        let before = try freeMemory()
        for _ in 0..<40 { _ = try outputInTime(of: "fetch http://10.0.51.1:\(server.port)/; fetch http://10.0.51.1:1/ 2> /dev/null", computer) }
        try computer.run(Mach5Computer.coreFrequency * 80)
        XCTAssertGreaterThanOrEqual(try freeMemory(), before - 1)
    }

    func testAStreamEndsWhenTheCableIsCut() throws {
        let server = try WebServer { _, _, send in send(WebServer.head() + Data("beginning".utf8)); sleep(30) }
        let cable = TappedCable(), computer = try connectedComputer(cable)
        _ = try output(of: "network wait", computer)
        cable.isCut = true
        XCTAssertTrue(try outputInTime(of: "fetch http://10.0.51.1:\(server.port)/", computer, seconds: 90).contains("No answer in time"))
        cable.isCut = false
        // One that waits can be stopped.
        computer.console.type("fetch http://10.0.51.1:\(server.port)/\n")
        for _ in 0..<100 { try computer.run(Mach5Computer.coreFrequency / 200); Thread.sleep(forTimeInterval: 0.002) }
        computer.console.type("\u{3}")
        XCTAssertTrue(try outputInTime(of: "echo go''es on", computer).contains("goes on"))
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
            _ = try outputInTime(of: "network renew", computer)
            _ = try outputInTime(of: "ping -c 3 10.0.51.1", computer)
            _ = try outputInTime(of: "lookup localhost", computer)
        }
        cable.change = nil
        let shown = try outputInTime(of: "network renew; ping -c 1 10.0.51.1", computer)
        XCTAssertTrue(shown.contains("1 of 1 answered"), shown)
    }

    func testWithoutACableThereIsNoNetwork() throws {
        let computer = try connectedComputer(nil)
        XCTAssertTrue(try output(of: "network", computer).contains("There is no network cable."))
        XCTAssertTrue(try output(of: "ping 10.0.51.1; network wait", computer).contains("No network"))
    }
}
