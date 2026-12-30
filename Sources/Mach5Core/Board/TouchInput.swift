import Foundation
import Pads

/// Touch: the keyboard and pointer, as one queue of events the guest takes in order; and game controllers, which it looks at
/// when it wants to know how they are.
public final class TouchInput: RegisterDevice {
    enum EventKind: UInt32 { case keyDown = 1, keyUp = 2, pointerMoved = 3, buttonDown = 4, buttonUp = 5, scrolled = 6 }
    private struct Event { var kind: EventKind; var code: UInt32; var value: UInt32 }
    static let longestQueue = 1024

    private let lock = NSLock()
    private var events: [Event] = []
    private var interruptEnabled = false
    private var pointerX: UInt32 = 0, pointerY: UInt32 = 0, buttons: UInt32 = 0

    private var controllers = [X51Controller](repeating: X51Controller(), count: Int(X51_CONTROLLER_LIMIT)), chosen: [UInt32] = []
    private var controllerNumber: UInt32 = 0, rumbled: UInt32 = 0, strength: UInt32 = 0

    /// The motors of the controller at a place are to run: the heavy and the light one, from 0 to 1, for so many seconds. Called by whoever runs the guest.
    public var onRumble: ((_ place: Int, _ low: Float, _ high: Float, _ seconds: Double) -> Void)?
    private func rumble(_ number: UInt32, _ strength: UInt32, _ milliseconds: UInt32) {
        let places = lock.withLock { controllers.indices.filter { controllers[$0].kind != 0 && (number == 0 || controllers[$0].number == number) } }
        for place in places { onRumble?(place, Float(strength & 0xFFFF) / 65535, Float(strength >> 16) / 65535, Double(min(milliseconds, X51_LONGEST_RUMBLE)) / 1000) }
    }

    /// A place for a game controller that was plugged in; nil if there is none left.
    public func addController(_ kind: X51ControllerKind, name: String, maker: UInt32 = 0, model: UInt32 = 0) -> Int? {
        lock.withLock {
            guard let place = controllers.firstIndex(where: { $0.kind == 0 }) else { return nil }
            controllerNumber += 1
            var made = X51Controller()
            made.kind = kind.rawValue; made.number = controllerNumber; made.maker = maker; made.model = model
            withUnsafeMutableBytes(of: &made.name) { $0.copyBytes(from: Array(name.utf8.prefix($0.count - 1))) }
            controllers[place] = made
            return place
        }
    }
    public func removeController(_ place: Int) { lock.withLock { controllers[place] = X51Controller() } }
    /// What it is doing: its buttons, axes and turns.
    public func changeController(_ place: Int, _ change: (inout X51Controller) -> Void) { lock.withLock { if controllers[place].kind != 0 { change(&controllers[place]) } } }

    var raisesInterrupt: Bool { interruptEnabled && lock.withLock { !events.isEmpty } }

    func reset() { lock.withLock { events.removeAll(); buttons = 0 }; interruptEnabled = false; rumble(0, 0, 0) }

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
            case 0x100: return controllers.indices.reduce(0) { controllers[$1].kind != 0 ? $0 | 1 << UInt32($1) : $0 }
            case 0x180..<0x200: let word = Int(offset - 0x180) / 4; return word < chosen.count ? chosen[word] : 0
            default: return 0
            }
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x0C: lock.withLock { if !events.isEmpty { events.removeFirst() } }
        case 0x10: interruptEnabled = value & 1 != 0
        case 0x104: lock.withLock { chosen = value < X51_CONTROLLER_LIMIT ? withUnsafeBytes(of: controllers[Int(value)]) { Array($0.bindMemory(to: UInt32.self)) } : [] }
        case 0x108: lock.withLock { rumbled = value }
        case 0x10C: lock.withLock { strength = value }
        case 0x110: let (number, strength) = lock.withLock { (rumbled, self.strength) }; rumble(number, strength, value)
        default: break
        }
    }
}
