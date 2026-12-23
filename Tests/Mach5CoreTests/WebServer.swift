import XCTest
@testable import Mach5Core

/// A web server on this Mac, one request to a connection. A path decides the answer.
final class WebServer {
    let port: Int
    private let listener: Int32
    private let lock = NSLock()
    private var bodies: [Data] = []
    var receivedBodies: [Data] { lock.withLock { bodies } }

    /// `answer` gets the path and writes to the socket itself.
    convenience init(_ answer: @escaping (String, Data, (Data) -> Void) -> Void) throws {
        try self.init(givesHeads: true) { head, body, send in answer(String(head.split(separator: " ")[1]), body, send) }
    }

    /// Here it gets all of the request's head.
    init(givesHeads: Bool, _ answer: @escaping (String, Data, (Data) -> Void) -> Void) throws {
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
        Thread.detachNewThread { [self] in     // it answers as long as the tests run
            while true {
                let connection = accept(listener, nil, nil)
                guard connection >= 0 else { return }
                var enabled: Int32 = 1
                setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &enabled, 4)
                Thread.detachNewThread { [self] in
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
                    lock.withLock { bodies.append(body) }
                    answer(String(decoding: request[..<head.lowerBound], as: UTF8.self), body) { data in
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

    static func head(_ status: String = "200 OK", _ lines: String...) -> Data { Data((["HTTP/1.1 " + status] + lines + ["", ""]).joined(separator: "\r\n").utf8) }
}

/// The Mac answers in its own time, so a computer that waits for it must not run far ahead.
extension DesktopTestCase {
    func step(_ computer: Mach5Computer) throws {
        try computer.run(Mach5Computer.coreFrequency / 200)
        if computer.causeway.cable?.awaitsAnswer == true { Thread.sleep(forTimeInterval: 0.001) }
    }

    func outputInTime(of command: String, _ computer: Mach5Computer, seconds: Int = 15) throws -> String {
        let start = computer.console.transcript.count
        computer.console.type(command + "; echo fin''ished\n")
        for _ in 0..<seconds * 200 {
            try step(computer)
            let text = String(decoding: computer.console.transcript[start...], as: UTF8.self)
            if let end = text.range(of: "finished\n") { return String(text[..<end.lowerBound]) }
        }
        XCTFail("\(command) did not finish:\n\(computer.console.transcriptText.suffix(600))")
        return ""
    }

    func wait(until isTrue: () -> Bool, _ computer: Mach5Computer) throws {
        for _ in 0..<4000 { if isTrue() { return }; try step(computer) }
        XCTFail("it did not happen:\n\(computer.console.transcriptText.suffix(600))")
    }

    /// Until something new with that in it is on the console.
    func wait(for text: String, _ computer: Mach5Computer) throws {
        let start = computer.console.transcript.count
        try wait(until: { String(decoding: computer.console.transcript[start...], as: UTF8.self).contains(text) }, computer)
    }
}
