import Foundation

/// The serial console: bytes out to the host as they are written, bytes in from a queue.
public final class SerialConsole: RegisterDevice {
    private let lock = NSLock()
    private var receivedBytes: [UInt8] = []
    private var interruptEnabled = false
    /// Everything the guest has printed since power-on.
    public private(set) var transcript: [UInt8] = []
    public var transcriptText: String { String(decoding: transcript, as: UTF8.self) }
    /// Called with each byte the guest prints.
    public var onTransmit: ((UInt8) -> Void)?

    var raisesInterrupt: Bool { interruptEnabled && lock.withLock { !receivedBytes.isEmpty } }

    func reset() { interruptEnabled = false; lock.withLock { receivedBytes.removeAll() } }

    /// Types `text` at the guest. Safe from any thread.
    public func type(_ text: String) { lock.withLock { receivedBytes += Array(text.utf8) } }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x04: return lock.withLock { receivedBytes.isEmpty ? 0 : UInt32(receivedBytes.removeFirst()) }
        case 0x08: return 2 | (lock.withLock { receivedBytes.isEmpty } ? 0 : 1)
        case 0x0C: return interruptEnabled ? 1 : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x00:
            let byte = UInt8(truncatingIfNeeded: value)
            transcript.append(byte)
            onTransmit?(byte)
        case 0x0C: interruptEnabled = value & 1 != 0
        default: break
        }
    }
}
