// The Mac's own sockets, always non-blocking. From MacXT2's NeXTNetwork.

import Darwin

/// One open socket, closed when its owner lets go of it.
final class HostSocket {
    let descriptor: Int32

    private init?(descriptor: Int32) {
        guard descriptor >= 0 else { return nil }
        self.descriptor = descriptor
        _ = fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK)
        _ = fcntl(descriptor, F_SETFD, FD_CLOEXEC)
    }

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

    /// Which of the sockets have something to read; never waits.
    static func readable(_ sockets: [HostSocket]) -> [Bool] {
        guard !sockets.isEmpty else { return [] }
        var entries = sockets.map { pollfd(fd: $0.descriptor, events: Int16(POLLIN), revents: 0) }
        guard poll(&entries, nfds_t(entries.count), 0) > 0 else { return sockets.map { _ in false } }
        return entries.map { $0.revents != 0 }
    }
}
