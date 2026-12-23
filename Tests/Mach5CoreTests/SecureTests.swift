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
    private func makeCertificate(_ name: String, for host: String = "10.0.51.1", signedBy root: String? = nil, days: Int = 30, curve: Bool = false) throws {
        if curve { try openssl("ecparam", "-genkey", "-name", "prime256v1", "-noout", "-out", "\(name).key") } else { try openssl("genrsa", "-out", "\(name).key", "2048") }
        try openssl("req", "-new", "-key", "\(name).key", "-subj", "/CN=\(name)", "-out", "\(name).csr")
        let details = root == nil ? "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n" : "basicConstraints=CA:FALSE\nsubjectAltName=DNS:\(host)\n"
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
    private func startServer(_ certificate: String, _ more: String...) throws -> Int {
        let port = Int.random(in: 20000..<60000), pages = folder.appendingPathComponent("Pages")
        try FileManager.default.createDirectory(at: pages, withIntermediateDirectories: true)
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/openssl")
        process.arguments = ["s_server", "-accept", "\(port)", "-cert", "../\(certificate).pem", "-key", "../\(certificate).key", "-HTTP", "-quiet"] + more
        process.currentDirectoryURL = pages
        process.standardInput = Pipe(); process.standardOutput = FileHandle.nullDevice; process.standardError = FileHandle.nullDevice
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

    /// X51 with a network, which trusts the root `mine` besides its own.
    private func trustingComputer() throws -> Mach5Computer {
        let computer = try startedComputer { $0.causeway.cable = Gateway() }
        let lines = try String(contentsOf: folder.appendingPathComponent("mine.pem"), encoding: .utf8).split(separator: "\n")
        _ = try output(of: "network wait", computer)
        for line in lines { _ = try output(of: "echo '\(line)' >> /System/Certificates/Roots.pem", computer) }
        return computer
    }

    func testOnlyServersSomebodyVouchesForAreTalkedTo() throws {
        try makeCertificate("mine")
        try makeCertificate("stranger")
        try makeCertificate("good", signedBy: "mine")
        try makeCertificate("curved", signedBy: "mine", curve: true)
        try makeCertificate("other", for: "elsewhere.test", signedBy: "mine")
        try makeCertificate("unknown", signedBy: "stranger")
        let text = (0..<4000).map { "line \($0)" }.joined(separator: "\n") + "\n"
        try write(text, to: "page.txt")
        let computer = try trustingComputer()
        for (certificate, ciphers) in [("good", "ECDHE-RSA-CHACHA20-POLY1305"), ("good", "ECDHE-RSA-AES128-GCM-SHA256"), ("good", "ECDHE-RSA-AES256-GCM-SHA384"), ("curved", "ECDHE-ECDSA-CHACHA20-POLY1305"), ("curved", "ECDHE-ECDSA-AES128-GCM-SHA256")] {
            let port = try startServer(certificate, "-tls1_2", "-cipher", ciphers)
            let said = try outputInTime(of: "fetch -o /Home/page https://10.0.51.1:\(port)/page.txt; wc /Home/page; tail -n 1 /Home/page; rm /Home/page", computer, seconds: 30)
            XCTAssertTrue(said.contains("\(text.utf8.count)") && said.contains("line 3999\n"), "\(ciphers): \(said)")
        }
        for (certificate, options, reason) in [("other", [], "for another name"), ("unknown", [], "Nobody known vouches"), ("good", ["-tls1_1"], "No secure connection"), ("good", ["-tls1_2", "-cipher", "AES128-SHA"], "No secure connection")] as [(String, [String], String)] {
            let port = try options.isEmpty ? startServer(certificate) : options.count == 1 ? startServer(certificate, options[0]) : startServer(certificate, options[0], options[1], options[2])
            let said = try outputInTime(of: "fetch https://10.0.51.1:\(port)/page.txt", computer, seconds: 30)
            XCTAssertTrue(said.contains(reason) && !said.contains("line 0"), "\(certificate) \(options): \(said)")
        }
        // The same good server, once its time is over: X51 goes by its own clock.
        let port = try startServer("good")
        computer.keystone.wallClockSeconds = { Keystone.localSeconds() + 32 * 86400 }
        let said = try outputInTime(of: "fetch https://10.0.51.1:\(port)/page.txt", computer, seconds: 30)
        XCTAssertTrue(said.contains("has run out"), said)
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
        XCTAssertTrue(said.contains("No secure connection"), said)
        XCTAssertFalse(said.contains("36000"), said)
        XCTAssertFalse(relay.passed.range(of: Data("secret text".utf8)) != nil, "it was not encrypted")
        relay.changesAfter = nil
        relay.cutsAfter = 20000
        XCTAssertTrue(try outputInTime(of: "fetch https://10.0.51.1:\(relay.port)/page.txt | wc -c", computer, seconds: 30).contains("broke the connection"))
    }

    func testTheBrowserOpensSecurePages() throws {
        try makeCertificate("mine")
        try makeCertificate("good", signedBy: "mine")
        try makeCertificate("other", for: "elsewhere.test", signedBy: "mine")
        try write("<title>Secure</title><link rel=stylesheet href=looks.css><body>x", to: "page.html")
        try write("body{margin:0;background:#00ff00}", to: "looks.css", kind: "text/css")
        let port = try startServer("good"), wrong = try startServer("other")
        let plain = try WebServer { _, _, send in send(WebServer.head("200 OK", "Content-Type: text/html") + Data("<title>Plain</title>x".utf8)) }
        let computer = try trustingComputer()
        _ = try output(of: "mkdir -p /Home/.desktop; touch /Home/.desktop/Browser; chmod 777 /Home/.desktop; chmod 666 /Home/.desktop/Browser; attr /Home/.desktop/Browser engine own", computer)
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
        try computer.typeOnKeyboard("/Apps/Browser 10.0.51.1:\(port)/page.html &\n")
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
                    var enabled: Int32 = 1, place = Self.address(server)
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
