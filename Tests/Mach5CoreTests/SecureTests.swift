import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// https in X51, with servers of this Mac's own openssl. Nothing leaves this Mac.
final class SecureTests: DesktopTestCase {
    private var folder: URL!
    private var servers: [Process] = []

    override func setUpWithError() throws {
        folder = FileManager.default.temporaryDirectory.appendingPathComponent("Secure-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    }
    override func tearDown() {
        for server in servers { server.terminate(); server.waitUntilExit() }
        servers = []
        try? FileManager.default.removeItem(at: folder)
        super.tearDown()
    }

    private func openssl(_ arguments: String...) throws {
        let process = Process(), said = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/openssl")
        process.arguments = arguments
        process.currentDirectoryURL = folder
        process.standardError = said; process.standardOutput = said
        try process.run()
        let text = String(decoding: said.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        XCTAssertEqual(process.terminationStatus, 0, text)
    }

    /// `name`.key and `name`.pem, for a server or as a root others are signed with.
    private func makeCertificate(_ name: String, for host: String = "IP:10.0.51.1", signedBy root: String? = nil, days: Int = 30, curve: Bool = false) throws {
        if curve { try openssl("ecparam", "-genkey", "-name", "prime256v1", "-noout", "-out", "\(name).key") } else { try openssl("genrsa", "-out", "\(name).key", "2048") }
        try openssl("req", "-new", "-key", "\(name).key", "-subj", "/CN=\(name)", "-out", "\(name).csr")
        let details = root == nil ? "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n" : "basicConstraints=CA:FALSE\nsubjectAltName=\(host)\nextendedKeyUsage=serverAuth\n"
        try Data(details.utf8).write(to: folder.appendingPathComponent("\(name).txt"))
        let signing = root.map { ["-CA", "\($0).pem", "-CAkey", "\($0).key", "-CAcreateserial"] } ?? ["-signkey", "\(name).key"]
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/openssl")
        process.arguments = ["x509", "-req", "-sha256", "-in", "\(name).csr", "-days", "\(days)", "-extfile", "\(name).txt", "-out", "\(name).pem"] + signing
        process.currentDirectoryURL = folder
        process.standardError = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        XCTAssertEqual(process.terminationStatus, 0)
    }

    /// A server that answers with the files of the folder `Pages`; its port.
    private func startServer(_ certificate: String, _ more: String..., program: String = "/usr/bin/openssl", saying said: FileHandle = .nullDevice) throws -> Int {
        let port = Int.random(in: 20000..<60000), pages = folder.appendingPathComponent("Pages")
        try FileManager.default.createDirectory(at: pages, withIntermediateDirectories: true)
        let process = Process()
        process.executableURL = URL(fileURLWithPath: program)
        process.arguments = ["s_server", "-accept", "\(port)", "-cert", "../\(certificate).pem", "-key", "../\(certificate).key", "-HTTP", "-quiet"] + more
        process.currentDirectoryURL = pages
        process.standardInput = Pipe(); process.standardOutput = said; process.standardError = FileHandle.nullDevice
        try process.run()
        servers.append(process)
        for _ in 0..<100 { // until it listens
            let descriptor = socket(AF_INET, SOCK_STREAM, 0)
            defer { close(descriptor) }
            var address = sockaddr_in()
            address.sin_family = sa_family_t(AF_INET)
            address.sin_port = in_port_t(port).bigEndian
            address.sin_addr.s_addr = UInt32(0x7F000001).bigEndian
            let status = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(descriptor, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } }
            if status == 0 { return port }
            Thread.sleep(forTimeInterval: 0.05)
        }
        throw EmulationError.configuration("openssl does not listen")
    }

    /// With its head: openssl does not say when it has sent everything, so the length has to.
    private func write(_ text: String, to page: String, kind: String = "text/html") throws {
        let pages = folder.appendingPathComponent("Pages")
        try FileManager.default.createDirectory(at: pages, withIntermediateDirectories: true)
        try (WebServer.head("200 OK", "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)") + Data(text.utf8)).write(to: pages.appendingPathComponent(page))
    }

    /// X51 with a network, whose console trusts the root `mine` besides its own.
    private func trustingComputer(_ cable: EthernetCable = Gateway()) throws -> Mach5Computer {
        try openssl("x509", "-in", "mine.pem", "-outform", "DER", "-out", "mine.der")
        let root = try Data(contentsOf: folder.appendingPathComponent("mine.der"))
        let files = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Length: \(root.count)") + root) }
        let computer = try startedComputer { $0.causeway.cable = cable }
        _ = try outputInTime(of: "network wait; fetch -o /Home/root http://10.0.51.1:\(files.port)/; chmod 644 /Home/root; export X51_CERTIFICATES=/Home/root", computer)
        return computer
    }

    func testAChangedByteOnTheWayIsNoticed() throws {
        try makeCertificate("mine")
        try makeCertificate("good", signedBy: "mine")
        try write(String(repeating: "secret text ", count: 3000), to: "page.txt")
        let port = try startServer("good"), relay = try Relay(to: port)
        let computer = try trustingComputer()
        XCTAssertTrue(try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/page.txt | wc -c", computer, seconds: 30).contains("36000"))
        relay.changesAfter = 20000
        let said = try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/page.txt | wc -c", computer, seconds: 30)
        XCTAssertTrue(said.contains("something was changed on the way"), said)
        XCTAssertFalse(said.contains("36000"), said)
        XCTAssertFalse(relay.passed.range(of: Data("secret text".utf8)) != nil, "it was not encrypted")
        relay.changesAfter = nil
        relay.cutsAfter = 20000
        XCTAssertTrue(try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/page.txt | wc -c", computer, seconds: 30).contains("broke the connection"))
    }

    // MARK: Sessions taken up again. `fetch` asks once more wherever it is sent on to, all in one process.

    /// The openssl of this Mac gives no tickets; the newer one does.
    func testASessionWithOpenSSLIsTakenUpAgain() throws {
        let newer = "/opt/homebrew/bin/openssl", said = folder.appendingPathComponent("said.txt")
        guard FileManager.default.fileExists(atPath: newer) else { throw XCTSkip("needs OpenSSL: brew install openssl") }
        try makeCertificate("mine")
        try makeCertificate("good", signedBy: "mine")
        try write("arrived", to: "page.txt")
        try WebServer.head("302 Found", "Location: /page.txt", "Content-Length: 0").write(to: folder.appendingPathComponent("Pages/first"))
        try WebServer.head("302 Found", "Location: /first", "Content-Length: 0").write(to: folder.appendingPathComponent("Pages/start"))
        FileManager.default.createFile(atPath: said.path, contents: nil)
        let port = try startServer("good", "-msg", program: newer, saying: try FileHandle(forWritingTo: said)), relay = try Relay(to: port), computer = try trustingComputer()
        /// How many messages of a kind there were since the last time.
        var before = 0
        func messages() throws -> (hellos: Int, certificates: Int, proofs: Int, finished: Int) {
            let lines = String(decoding: try Data(contentsOf: said), as: UTF8.self).split(separator: "\n").filter { $0.contains("Handshake [") }, new = lines.dropFirst(before)
            before = lines.count
            return (new.filter { $0.hasSuffix(", ClientHello") }.count, new.filter { $0.hasSuffix(", Certificate") }.count, new.filter { $0.hasSuffix(", CertificateVerify") }.count, new.filter { $0.hasPrefix("<<<") && $0.hasSuffix(", Finished") }.count)
        }
        _ = try messages()
        XCTAssertTrue(try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/start", computer, seconds: 30).contains("arrived"))
        XCTAssertTrue(try messages() == (3, 1, 1, 3), "of three connections only the first needs the certificate")

        // Another server with the same certificate does not know the ticket, and shows it.
        let other = try startServer("good", "-msg", program: newer)
        relay.route = [port, other]
        let answer = try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/first", computer, seconds: 30)
        XCTAssertTrue(answer.contains("arrived"), answer)
        XCTAssertTrue(try messages() == (1, 1, 1, 1))
        // The older one knows nothing of tickets.
        relay.route = [port, try startServer("good")]
        XCTAssertTrue(try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/first", computer, seconds: 30).contains("arrived"))
        // And one that cannot show a certificate is not let through because it was asked to go on with a session.
        try makeCertificate("other", for: "DNS:elsewhere.test", signedBy: "mine")
        relay.route = [port, try startServer("other", program: newer)]
        let refused = try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/first", computer, seconds: 30)
        XCTAssertTrue(refused.contains("the server's certificate is no proof"), refused)
        XCTAssertFalse(refused.contains("arrived"), refused)
    }

    private func secureServer(_ certificate: String = "good") throws -> SecureServer { try SecureServer(SecureServer.readCertificate(certificate, in: folder)) }
    private func makeNamedCertificates() throws {
        try makeCertificate("mine")
        try makeCertificate("good", for: "IP:10.0.51.1,DNS:one.test,DNS:two.test", signedBy: "mine", curve: true)
    }

    func testATicketIsUsedOnceAndOnlyWhereItCameFrom() throws {
        try makeNamedCertificates()
        let computer = try trustingComputer(NamingCable())
        func fetch(_ server: SecureServer, _ host: String = "one.test") throws -> [SecureServer.Visit] {
            let said = try outputInTime(of: "fetch https://\(host):\(server.port)/0", computer, seconds: 30)
            XCTAssertTrue(said.contains("arrived"), said)
            XCTAssertTrue(server.visits.allSatisfy { $0.isFinishedRight && $0.modes == [1, 1] && !$0.offersEarlyData })
            XCTAssertTrue(server.visits.allSatisfy { $0.ticket == nil || $0.isLast }, "the ticket has to be the last extension")
            return server.visits
        }
        func ticket(_ number: Int, _ name: String, lifetime: UInt32 = 3600, nonce: Int = 1) -> [UInt8] { SecureServer.Ticket(lifetime: lifetime, nonce: [UInt8](repeating: UInt8(number), count: nonce), name: Array(name.utf8)).body }

        // Each time with the newest one.
        var server = try secureServer()
        server.moves = ["/1", "/2"]
        server.tickets = { [ticket($0, "older \($0)"), ticket($0 + 100, "newer \($0)")] }
        var visits = try fetch(server)
        XCTAssertEqual(visits.map(\.ticket), [nil, Array("newer 0".utf8), Array("newer 1".utf8)])
        XCTAssertEqual(visits.map(\.isProofRight), [false, true, true])
        XCTAssertEqual(visits.map(\.isResumed), [false, true, true])
        XCTAssertEqual(visits.map(\.path), ["/0", "/1", "/2"])
        // Its age came with 0xFFFFFF00 added.
        XCTAssertLessThan(visits[1].age &+ 0x100, 60000)

        // No new one: then it is without one the third time.
        server = try secureServer()
        server.moves = ["/1", "/2"]
        server.tickets = { $0 == 0 ? [ticket(0, "only")] : [] }
        visits = try fetch(server)
        XCTAssertEqual(visits.map(\.ticket), [nil, Array("only".utf8), nil])
        XCTAssertEqual(visits.map(\.isResumed), [false, true, false])

        // Another name of the same server, and back.
        server = try secureServer()
        server.moves = ["https://two.test:\(server.port)/1", "https://one.test:\(server.port)/2"]
        visits = try fetch(server)
        XCTAssertEqual(visits.map(\.name), ["one.test", "two.test", "one.test"])
        XCTAssertEqual(visits.map(\.ticket), [nil, nil, Array("ticket 0 of this server".utf8)])
        XCTAssertEqual(visits.map(\.isResumed), [false, false, true])

        // Another port.
        server = try secureServer()
        let neighbour = try secureServer()
        server.moves = ["https://one.test:\(neighbour.port)/1"]
        _ = try fetch(server)
        XCTAssertEqual(neighbour.visits.map(\.path), ["/1"])
        XCTAssertEqual(neighbour.visits.map(\.ticket), [nil])

        // Those with the longest nonce and of the greatest length kept are used; longer ones, and those for no time, are not.
        for (body, isKept) in [(ticket(1, "x", nonce: 255), true), (ticket(1, String(repeating: "x", count: 2048)), true), (ticket(1, String(repeating: "x", count: 2049)), false),
                               (ticket(1, String(repeating: "x", count: 16000)), false), (ticket(1, "x", lifetime: 0), false), (ticket(1, "x", lifetime: .max), true)] {
            server = try secureServer()
            server.moves = ["/1"]
            server.tickets = { _ in [body] }
            XCTAssertEqual(try fetch(server).map(\.isResumed), [false, isKept], "\(body.count) bytes")
        }
        // Nor are those whose time is over.
        server = try secureServer()
        server.moves = ["/1"]
        server.pause = 3
        server.tickets = { [ticket($0, "short", lifetime: 1)] }
        XCTAssertEqual(try fetch(server).map(\.ticket), [nil, nil])
    }

    func testAServerThatDeclinesHasToShowItsCertificate() throws {
        try makeNamedCertificates()
        try makeCertificate("other", for: "DNS:elsewhere.test", signedBy: "mine", curve: true)
        let computer = try trustingComputer(), server = try secureServer()
        server.moves = ["/1"]
        server.choice = .none
        let said = try outputInTime(of: "fetch https://10.0.51.1:\(server.port)/0", computer, seconds: 30)
        XCTAssertTrue(said.contains("arrived"), said)
        XCTAssertEqual(server.visits.map(\.isProofRight), [false, true], "it was not asked")
        XCTAssertEqual(server.visits.map(\.isResumed), [false, false])

        let changing = try secureServer(), wrong = try SecureServer.readCertificate("other", in: folder)
        changing.moves = ["/1"]
        changing.choice = .none
        changing.tickets = { [weak changing] in changing?.certificate = wrong; return [SecureServer.Ticket(nonce: [UInt8($0)], name: [1, 2, 3]).body] }
        let refused = try outputInTime(of: "fetch https://10.0.51.1:\(changing.port)/0", computer, seconds: 30)
        XCTAssertTrue(refused.contains("the server's certificate is no proof"), refused)
        XCTAssertEqual(changing.visits.map(\.ticket), [nil, [1, 2, 3]])
        XCTAssertEqual(changing.visits.map(\.isFinishedRight), [true, false])
    }

    func testDamagedTicketsAndFalseSessionsAreRefused() throws {
        try makeNamedCertificates()
        let computer = try trustingComputer(), whole = SecureServer.Ticket(nonce: [1, 2], name: [3, 4, 5]).body
        var empty = SecureServer.Ticket(nonce: [1], name: [])
        empty.extensions = []
        var damaged: [[UInt8]] = (0..<whole.count).map { Array(whole[..<$0]) }      // cut off anywhere
        damaged += [whole + [0], empty.body]
        damaged.append(Array(whole[..<8]) + [255] + whole[9...])                     // a nonce longer than all of it
        damaged.append(Array(whole[..<11]) + [0xFF, 0xFF] + whole[13...])            // a ticket longer than that
        damaged.append(Array(whole[..<16]) + [0xFF, 0xFF] + whole[18...])            // extensions
        damaged.append(Array(whole[..<20]) + [0xFF, 0xFF] + whole[22...])            // one of them
        for body in damaged {
            let server = try secureServer()
            server.tickets = { _ in [body] }
            let said = try outputInTime(of: "fetch https://10.0.51.1:\(server.port)/0", computer, seconds: 30)
            XCTAssertTrue(said.contains("the server sent a ticket that is damaged"), "\(body): \(said)")
            XCTAssertFalse(said.contains("arrived"), said)
        }
        // One says it goes on with a session nobody spoke of, one with another than was offered, and one does not know the secret.
        for (choice, words) in [(SecureServer.Choice.unasked, "out of place"), (.second, "out of place"), (.withoutSecret, "something was changed on the way")] {
            let server = try secureServer()
            server.moves = ["/1"]
            server.choice = choice == .unasked ? .unasked : .known
            server.tickets = { [weak server] in server?.choice = choice; return [SecureServer.Ticket(nonce: [UInt8($0)], name: [1, 2, 3]).body] }
            let said = try outputInTime(of: "fetch https://10.0.51.1:\(server.port)/0", computer, seconds: 30)
            XCTAssertTrue(said.contains(words), "\(choice): \(said)")
            XCTAssertFalse(said.contains("arrived"), said)
            XCTAssertEqual(server.visits.map(\.isFinishedRight), choice == .unasked ? [false] : [true, false])
        }
    }

    func testStrataSphereOpensSecurePages() throws {
        try makeCertificate("mine")
        try makeCertificate("good", signedBy: "mine")
        try makeCertificate("other", for: "DNS:elsewhere.test", signedBy: "mine")
        try write("<title>Secure</title><link rel=stylesheet href=looks.css><body>x", to: "page.html")
        try write("body{margin:0;background:#00ff00}", to: "looks.css", kind: "text/css")
        let port = try startServer("good"), wrong = try startServer("other")
        let plain = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Type: text/html") + Data("<title>Plain</title>x".utf8)) }
        let computer = try trustingComputer()
        func wait(for title: String) throws -> ListedWindow {
            for _ in 0..<150 {
                for _ in 0..<10 { try step(computer) }
                if let window = try windows(computer).first(where: { $0.title == title }) { return window }
            }
            throw EmulationError.configuration("no window \(title): \(try windows(computer).map(\.title))")
        }
        func open(_ typed: String) throws {
            try press(0x0F, command: true, computer)
            try computer.typeOnKeyboard(typed + "\n")
        }
        // Without https in front of it that is tried first.
        try computer.typeOnKeyboard("export X51_CERTIFICATES=/Home/root; /Apps/StrataSphere 10.0.51.1:\(port)/page.html &\n")
        let window = try wait(for: "Secure")
        for _ in 0..<60 { try step(computer) }
        XCTAssertEqual(Array(part(picture(computer), x: window.x + 300, y: window.y + 376, width: 1, height: 1)[1...]), [0, 0xFF, 0], "no style sheet")
        // And then http; but not when https was asked for.
        try open("10.0.51.1:\(plain.port)/")
        _ = try wait(for: "Plain")
        try open("https://10.0.51.1:\(wrong)/page.html")
        _ = try wait(for: "Not found")
    }

    func testRandomNumbersAreNeverTheSame() throws {
        let computer = try startedComputer()
        // Eight lines of it are about 2000 bytes; every byte there is should be among them.
        let said = try output(of: "for i in 1 2 3; do head -n 8 /dev/random > /Home/r$i; done; cat /Home/r1 /Home/r2 /Home/r3 | wc -c; cmp /Home/r1 /Home/r2; cmp /Home/r2 /Home/r3", computer)
        let lines = said.split(separator: "\n").dropFirst()
        XCTAssertGreaterThan(lines.first.flatMap { Int($0.trimmingCharacters(in: .whitespaces)) } ?? 0, 1000, said)
        XCTAssertEqual(lines.filter { $0.contains("/Home/r") && $0.contains("differ") }.count, 2, said)
    }

    /// Someone between X51 and a server who sees every byte, and can change one or cut the connection.
    private final class Relay {
        let port: Int
        private let listener: Int32
        private let lock = NSLock()
        private var seen = Data()
        var changesAfter: Int?, cutsAfter: Int?
        var route: [Int] = []       // the servers of the next connections, if not always the same
        var passed: Data { lock.withLock { seen } }

        private static func address(_ port: Int) -> sockaddr_in {
            var address = sockaddr_in()
            address.sin_family = sa_family_t(AF_INET)
            address.sin_port = in_port_t(port).bigEndian
            address.sin_addr.s_addr = UInt32(0x7F000001).bigEndian
            return address
        }

        init(to server: Int) throws {
            listener = socket(AF_INET, SOCK_STREAM, 0)
            var own = Self.address(0), length = socklen_t(MemoryLayout<sockaddr_in>.size)
            let listener = listener
            let isListening = withUnsafeMutablePointer(to: &own) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(listener, $0, length) == 0 && listen(listener, 8) == 0 && getsockname(listener, $0, &length) == 0 }
            }
            guard isListening else { throw EmulationError.configuration("no relay") }
            port = Int(UInt16(bigEndian: own.sin_port))
            Thread.detachNewThread { [weak self] in
                while true {
                    let client = accept(listener, nil, nil), other = socket(AF_INET, SOCK_STREAM, 0)
                    guard client >= 0 else { return }
                    var enabled: Int32 = 1, place = Self.address(self.flatMap { $0.route.isEmpty ? nil : $0.route.removeFirst() } ?? server)
                    for end in [client, other] { setsockopt(end, SOL_SOCKET, SO_NOSIGPIPE, &enabled, 4) }
                    _ = withUnsafePointer(to: &place) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(other, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } }
                    let change = self?.changesAfter, cut = self?.cutsAfter
                    Thread.detachNewThread {
                        var buffer = [UInt8](repeating: 0, count: 4096)
                        while case let count = recv(client, &buffer, 4096, 0), count > 0 { _ = send(other, buffer, count, 0) }
                        shutdown(other, SHUT_WR)
                    }
                    Thread.detachNewThread { [weak self] in
                        var buffer = [UInt8](repeating: 0, count: 4096), total = 0
                        while case let count = recv(other, &buffer, 4096, 0), count > 0 {
                            if let change, total <= change, change < total + count { buffer[change - total] ^= 1 }
                            if let cut, cut < total + count { break }
                            total += count
                            self?.lock.withLock { self?.seen.append(contentsOf: buffer[..<count]) }
                            _ = send(client, buffer, count, 0)
                        }
                        shutdown(client, SHUT_RDWR)
                        close(client); close(other)
                    }
                }
            }
        }
        deinit { close(listener) }
    }
}
