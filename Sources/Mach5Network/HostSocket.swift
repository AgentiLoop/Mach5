// The Mac's own sockets, always non-blocking. From MacXT2's NeXTNetwork.

import Darwin

/// One open socket, closed when its owner lets go of it.
final class HostSocket {
    enum ReadResult { case data([UInt8]), nothingYet, ended }

    let descriptor: Int32

    private init?(descriptor: Int32) {
        guard descriptor >= 0 else { return nil }
        self.descriptor = descriptor
        _ = fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK)
        _ = fcntl(descriptor, F_SETFD, FD_CLOEXEC)
        var enabled: Int32 = 1
        setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &enabled, socklen_t(MemoryLayout<Int32>.size))
    }

    static func stream() -> HostSocket? { HostSocket(descriptor: socket(AF_INET, SOCK_STREAM, 0)) }
    static func datagram() -> HostSocket? { HostSocket(descriptor: socket(AF_INET, SOCK_DGRAM, 0)) }
    /// macOS lets any program send ICMP echo requests through a datagram socket.
    static func echo() -> HostSocket? { HostSocket(descriptor: socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)) }

    deinit { close(descriptor) }

    private static func withSocketAddress<Result>(_ address: InternetAddress, _ port: UInt16,
                                                  _ body: (UnsafePointer<sockaddr>, socklen_t) -> Result) -> Result {
        var native = sockaddr_in()
        native.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        native.sin_family = sa_family_t(AF_INET)
        native.sin_port = port.bigEndian
        native.sin_addr.s_addr = address.value.bigEndian
        return withUnsafePointer(to: &native) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { body($0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
        }
    }

    // MARK: Connections

    /// False if the connection has already failed; otherwise it completes later.
    func connect(to address: InternetAddress, port: UInt16) -> Bool {
        Self.withSocketAddress(address, port) { Darwin.connect(descriptor, $0, $1) } == 0 || errno == EINPROGRESS
    }

    /// The error a connection attempt ended with, 0 for success. Ask once the socket is writable.
    var pendingError: Int32 {
        var error: Int32 = 0
        var length = socklen_t(MemoryLayout<Int32>.size)
        return getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &error, &length) == 0 ? error : errno
    }

    /// Bytes the Mac took, or nil if the connection is broken.
    func send(_ bytes: [UInt8]) -> Int? {
        let count = Darwin.send(descriptor, bytes, bytes.count, 0)
        if count >= 0 { return count }
        return errno == EAGAIN || errno == EINTR || errno == ENOBUFS ? 0 : nil
    }

    func receive(maximumByteCount: Int) -> ReadResult? {
        var bytes = [UInt8](repeating: 0, count: maximumByteCount)
        let count = recv(descriptor, &bytes, maximumByteCount, 0)
        if count > 0 { return .data(Array(bytes[..<count])) }
        if count == 0 { return .ended }
        return errno == EAGAIN || errno == EINTR ? .nothingYet : nil
    }

    func finishSending() { shutdown(descriptor, SHUT_WR) }

    // MARK: Datagrams

    func send(_ bytes: [UInt8], to address: InternetAddress, port: UInt16) {
        _ = Self.withSocketAddress(address, port) { sendto(descriptor, bytes, bytes.count, 0, $0, $1) }
    }

    func receiveDatagram() -> (bytes: [UInt8], source: InternetAddress, port: UInt16)? {
        var bytes = [UInt8](repeating: 0, count: 65_536)
        var native = sockaddr_in()
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        let count = withUnsafeMutablePointer(to: &native) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(descriptor, &bytes, bytes.count, 0, $0, &length) }
        }
        guard count >= 0 else { return nil }
        return (Array(bytes[..<count]), InternetAddress(UInt32(bigEndian: native.sin_addr.s_addr)), UInt16(bigEndian: native.sin_port))
    }

    // MARK: Readiness

    struct Interest { var socket: HostSocket; var wantsToRead: Bool; var wantsToWrite: Bool }

    /// Which of the sockets can be read or written now; never waits.
    static func ready(_ interests: [Interest]) -> [(canRead: Bool, canWrite: Bool)] {
        guard !interests.isEmpty else { return [] }
        var entries = interests.map {
            pollfd(fd: $0.socket.descriptor, events: Int16(($0.wantsToRead ? POLLIN : 0) | ($0.wantsToWrite ? POLLOUT : 0)), revents: 0)
        }
        guard poll(&entries, nfds_t(entries.count), 0) > 0 else { return interests.map { _ in (false, false) } }
        return zip(entries, interests).map { entry, interest in
            let failed = entry.revents & Int16(POLLERR | POLLHUP | POLLNVAL) != 0
            return (interest.wantsToRead && (failed || entry.revents & Int16(POLLIN) != 0),
                    interest.wantsToWrite && (failed || entry.revents & Int16(POLLOUT) != 0))
        }
    }
}
