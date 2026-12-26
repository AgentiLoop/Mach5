import Foundation

/// Touch: the keyboard and pointer, as one queue of events the guest takes in order.
public final class TouchInput: RegisterDevice {
    enum EventKind: UInt32 { case keyDown = 1, keyUp = 2, pointerMoved = 3, buttonDown = 4, buttonUp = 5, scrolled = 6 }
    private struct Event { var kind: EventKind; var code: UInt32; var value: UInt32 }
    static let longestQueue = 1024

    private let lock = NSLock()
    private var events: [Event] = []
    private var interruptEnabled = false
    private var pointerX: UInt32 = 0, pointerY: UInt32 = 0, buttons: UInt32 = 0

    var raisesInterrupt: Bool { interruptEnabled && lock.withLock { !events.isEmpty } }

    func reset() { lock.withLock { events.removeAll(); buttons = 0 }; interruptEnabled = false }

    /// `usage` is the USB HID keyboard usage of the key; `modifiers` has bit 0 shift, 1
    /// control, 2 option, 3 command and 4 caps lock.
    public func key(usage: UInt32, down: Bool, modifiers: UInt32) {
        append(Event(kind: down ? .keyDown : .keyUp, code: usage, value: modifiers))
    }

    /// The pointer is at (x, y), in pixels from the top left.
    public func movePointer(x: Int, y: Int) {
        lock.withLock {
            pointerX = UInt32(max(0, x)); pointerY = UInt32(max(0, y))
            let position = pointerX << 16 | pointerY & 0xFFFF
            if let last = events.last, last.kind == .pointerMoved { events[events.count - 1].value = position; return }
            guard events.count < Self.longestQueue else { return }
            events.append(Event(kind: .pointerMoved, code: 0, value: position))
        }
    }

    /// `modifiers` as for a key.
    public func button(_ number: UInt32, down: Bool, modifiers: UInt32 = 0) {
        lock.withLock { buttons = down ? buttons | 1 << number : buttons & ~(1 << number) }
        append(Event(kind: down ? .buttonDown : .buttonUp, code: number | modifiers << 8, value: lock.withLock { pointerX << 16 | pointerY & 0xFFFF }))
    }

    /// Positive scrolls towards the end of the document. A trackpad also knows how many `points` that is, and tells
    /// of them before a line is full.
    public func scroll(lines: Int, points: Int = 0) {
        append(Event(kind: .scrolled, code: UInt32(UInt16(bitPattern: Int16(clamping: points))), value: UInt32(bitPattern: Int32(lines))))
    }

    private func append(_ event: Event) {
        lock.withLock { if events.count < Self.longestQueue { events.append(event) } }
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        lock.withLock {
            switch offset {
            case 0x00: return UInt32(events.count)
            case 0x04: return events.first.map { $0.kind.rawValue << 16 | $0.code & 0xFFFF } ?? 0
            case 0x08: return events.first?.value ?? 0
            case 0x10: return interruptEnabled ? 1 : 0
            case 0x14: return pointerX
            case 0x18: return pointerY
            case 0x1C: return buttons
            default: return 0
            }
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x0C: lock.withLock { if !events.isEmpty { events.removeFirst() } }
        case 0x10: interruptEnabled = value & 1 != 0
        default: break
        }
    }
}
