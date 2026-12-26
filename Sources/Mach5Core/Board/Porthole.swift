import Foundation

/// What X51 and a web page say to each other: one 4 KiB block of memory, laid out as
/// X51WebMessage in X51/Shared/X51System.h.
public struct PortholeMessage: Sendable {
    public enum Kind: UInt32, Sendable {
        // To the page.
        case setSize = 1, go, goBack, goForward, reload, stop, pointerMoved, buttonDown, buttonUp, scroll, key, edit, insertText, takePicture, answer, place
        // From it.
        case title = 100, address, progress, history, pictureReady, pictureTaken, download, downloadData, copiedText, question
    }
    public static let byteCount = 4096, headerBytes = 44
    public static let longestBody = byteCount - headerBytes

    public var kind: Kind
    public var value: UInt32 = 0
    public var x = 0, y = 0, width = 0, height = 0
    /// Where a picture goes: only the kernel fills these in.
    var pictureAddress: UInt32 = 0, bytesPerRow: UInt32 = 0
    public var body = Data()

    public init(_ kind: Kind, value: UInt32 = 0, x: Int = 0, y: Int = 0, width: Int = 0, height: Int = 0, body: Data = Data()) {
        self.kind = kind; self.value = value
        self.x = x; self.y = y; self.width = width; self.height = height
        self.body = body.count > Self.longestBody ? body.prefix(Self.longestBody) : body
    }

    public var text: String { String(decoding: body, as: UTF8.self) }

    init?(bytes: [UInt8], isLittleEndian: Bool = false) {
        func word(_ index: Int) -> UInt32 {
            let value = (0..<4).reduce(UInt32(0)) { $0 << 8 | UInt32(bytes[index * 4 + $1]) }
            return isLittleEndian ? value.byteSwapped : value
        }
        func number(_ index: Int) -> Int { Int(Int32(bitPattern: word(index))) }
        guard bytes.count == Self.byteCount, let kind = Kind(rawValue: word(0)), kind.rawValue < Kind.title.rawValue, word(6) <= Self.longestBody else { return nil }
        self.init(kind, value: word(1), x: number(2), y: number(3), width: number(4), height: number(5),
                  body: Data(bytes[Self.headerBytes..<Self.headerBytes + Int(word(6))]))
        if isLittleEndian && kind == .place { for index in stride(from: 1, to: body.count, by: 2) { body.swapAt(index - 1, index) } }   // 16-bit numbers
        pictureAddress = word(8)
        bytesPerRow = word(9)
    }

    func bytes(isLittleEndian: Bool = false) -> [UInt8] {
        let words = [kind.rawValue, value] + [x, y, width, height, body.count].map { UInt32(bitPattern: Int32(truncatingIfNeeded: $0)) }
        var result = words.map { isLittleEndian ? $0.byteSwapped : $0 }.flatMap { word in (0..<4).map { UInt8(truncatingIfNeeded: word >> (24 - 8 * $0)) } }
        result += [UInt8](repeating: 0, count: Self.headerBytes - result.count)
        result += body
        return result + [UInt8](repeating: 0, count: Self.byteCount - result.count)
    }
}

/// One page as the computer sees it. The host posts messages and pictures from any thread;
/// the guest takes them when it likes, so its memory only changes when it asks.
public final class PortholeView {
    /// A message from the guest; called on the computer's thread.
    public var onMessage: ((PortholeMessage) -> Void)?
    /// The guest is done with the page.
    public var onClose: (() -> Void)?

    private let lock = NSLock()
    private var messages: [PortholeMessage] = [], takenCount = 0     // those at the front that are gone
    private var picture: [UInt8] = [], pictureWidth = 0, pictureHeight = 0
    private var changed: (left: Int, top: Int, right: Int, bottom: Int)?
    private var isAnnounced = false
    private let onArrival: () -> Void

    init(onArrival: @escaping () -> Void) { self.onArrival = onArrival }

    public func post(_ message: PortholeMessage) {
        lock.withLock { messages.append(message) }
        onArrival()
    }

    /// Sends something longer than a message; the value of each part is how much is left after it.
    public func post(_ kind: PortholeMessage.Kind, parts data: Data) {
        var rest = data[...]
        repeat {
            let part = rest.prefix(PortholeMessage.longestBody)
            rest = rest.dropFirst(part.count)
            post(PortholeMessage(kind, value: UInt32(rest.count), body: Data(part)))
        } while !rest.isEmpty
    }

    /// The page looks like this now: `width` × `height` pixels of alpha, red, green and blue.
    /// Whether that is different from before.
    @discardableResult
    public func show(_ pixels: [UInt8], width: Int, height: Int) -> Bool {
        guard width > 0, height > 0, pixels.count == width * height * 4 else { return false }
        let isNews: (changed: Bool, announce: Bool) = lock.withLock {
            var box: (left: Int, top: Int, right: Int, bottom: Int)? = (0, 0, width, height)
            if width == pictureWidth && height == pictureHeight { box = Self.difference(picture, pixels, width: width, height: height) }
            else { changed = nil }
            guard let box else { return (false, false) }
            picture = pixels; pictureWidth = width; pictureHeight = height
            changed = changed.map { (min($0.left, box.left), min($0.top, box.top), max($0.right, box.right), max($0.bottom, box.bottom)) } ?? box
            defer { isAnnounced = true }
            return (true, !isAnnounced)
        }
        if isNews.announce { post(PortholeMessage(.pictureReady)) }
        return isNews.changed
    }

    /// The smallest rectangle with every pixel that differs.
    private static func difference(_ old: [UInt8], _ new: [UInt8], width: Int, height: Int) -> (left: Int, top: Int, right: Int, bottom: Int)? {
        old.withUnsafeBytes { old in new.withUnsafeBytes { new in
            let rowBytes = width * 4
            func differs(_ row: Int) -> Bool { memcmp(old.baseAddress! + row * rowBytes, new.baseAddress! + row * rowBytes, rowBytes) != 0 }
            guard let top = (0..<height).first(where: differs), let bottom = (top..<height).last(where: differs) else { return nil }
            let before = old.bindMemory(to: UInt32.self), after = new.bindMemory(to: UInt32.self)
            var left = width, right = 0
            for row in top...bottom {
                let start = row * width
                if let first = (0..<left).first(where: { before[start + $0] != after[start + $0] }) { left = first }
                if let last = (right..<width).last(where: { before[start + $0] != after[start + $0] }) { right = last + 1 }
            }
            return (left, top, right, bottom + 1)
        } }
    }

    var hasMessages: Bool { lock.withLock { takenCount < messages.count } }
    func takeMessage() -> PortholeMessage? {
        lock.withLock {
            guard takenCount < messages.count else { return nil }
            defer { if takenCount == messages.count { messages.removeAll(); takenCount = 0 } }
            defer { messages[takenCount].body = Data(); takenCount += 1 }
            return messages[takenCount]
        }
    }

    /// Copies what has changed since last time, or everything when the value is not 0. The
    /// answer has the rectangle. While the guest's window changes size the picture has another
    /// size than it expects: then it gets all of this one, until the new one is there.
    func takePicture(_ request: PortholeMessage, into bus: MemoryBus) {
        var answer = PortholeMessage(.pictureTaken)
        lock.withLock {
            isAnnounced = false
            guard pictureWidth > 0, request.width > 0, request.height > 0 else { return }
            guard request.width == pictureWidth, request.height == pictureHeight else {
                guard fitPicture(request, into: bus) else { return }
                changed = nil
                answer = PortholeMessage(.pictureTaken, width: request.width, height: request.height)
                return
            }
            let box = request.value != 0 ? (left: 0, top: 0, right: pictureWidth, bottom: pictureHeight) : changed
            let bytesPerRow = Int(request.bytesPerRow), start = Int(request.pictureAddress)
            guard let box, bytesPerRow >= pictureWidth * 4, start + bytesPerRow * pictureHeight <= bus.memorySize else { return }
            changed = nil
            for row in box.top..<box.bottom {
                let from = (row * pictureWidth + box.left) * 4
                bus.writeDMA(UInt32(start + row * bytesPerRow + box.left * 4), bytes: picture[from..<from + (box.right - box.left) * 4])
            }
            answer = PortholeMessage(.pictureTaken, x: box.left, y: box.top, width: box.right - box.left, height: box.bottom - box.top)
        }
        post(answer)
    }

    /// The picture as it is, from the top left; what it does not reach has the colors of its edges.
    private func fitPicture(_ request: PortholeMessage, into bus: MemoryBus) -> Bool {
        let bytesPerRow = Int(request.bytesPerRow), start = Int(request.pictureAddress), rowBytes = pictureWidth * 4, kept = min(request.width, pictureWidth) * 4
        guard bytesPerRow >= request.width * 4, start + bytesPerRow * request.height <= bus.memorySize else { return false }
        var row: [UInt8] = []
        for number in 0..<request.height {
            if number < pictureHeight {
                let from = number * rowBytes
                row.removeAll(keepingCapacity: true)
                row += picture[from..<from + kept]
                let edge = picture[from + rowBytes - 4..<from + rowBytes]
                for _ in 0..<max(0, request.width - pictureWidth) { row += edge }
            }
            bus.writeDMA(UInt32(start + number * bytesPerRow), bytes: row[...])
        }
        return true
    }
}

/// Porthole: views of web pages that the Mac underneath draws and X51 shows in its windows.
/// The guest opens a view by number, sends it messages, and takes messages and pictures from it.
public final class Porthole: RegisterDevice {
    public static let viewCount: UInt32 = 16

    /// Makes the page behind a new view; called on the computer's thread. Without it the
    /// board has no Porthole.
    public var onOpen: ((PortholeView) -> Void)?

    private let bus: MemoryBus
    private var views: [UInt32: PortholeView] = [:]
    private let lock = NSLock()
    private var hasArrivals = false
    private var interruptEnabled = false
    private var messageAddress: UInt32 = 0, hasReceived = false

    init(bus: MemoryBus) { self.bus = bus }

    var raisesInterrupt: Bool { interruptEnabled && lock.withLock { hasArrivals } }

    func reset() {
        for number in Array(views.keys) { close(number) }
        lock.withLock { hasArrivals = false }
        interruptEnabled = false; messageAddress = 0; hasReceived = false
    }

    private func open(_ number: UInt32) {
        guard let onOpen, number < Self.viewCount else { return }
        close(number)
        let view = PortholeView { [weak self] in self?.lock.withLock { self?.hasArrivals = true } }
        views[number] = view
        onOpen(view)
    }

    private func close(_ number: UInt32) {
        guard let view = views.removeValue(forKey: number) else { return }
        view.onClose?()
        (view.onMessage, view.onClose) = (nil, nil)
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return onOpen == nil ? 0 : 1
        case 0x04: return messageAddress
        case 0x18: return hasReceived ? 1 : 0
        case 0x1C: return views.reduce(0) { $1.value.hasMessages ? $0 | 1 << $1.key : $0 }
        case 0x20: return lock.withLock { hasArrivals } ? 1 : 0
        case 0x24: return interruptEnabled ? 1 : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x04: messageAddress = value
        case 0x08: open(value)
        case 0x0C: close(value)
        case 0x10: send(to: value)
        case 0x14:
            let message = views[value]?.takeMessage()
            hasReceived = message != nil
            if let message { bus.writeDMA(messageAddress, bytes: message.bytes(isLittleEndian: bus.isLittleEndian)[...]) }
        case 0x20: if value & 1 != 0 { lock.withLock { hasArrivals = false } }
        case 0x24: interruptEnabled = value & 1 != 0
        default: break
        }
    }

    private func send(to number: UInt32) {
        guard let view = views[number], Int(messageAddress) + PortholeMessage.byteCount <= bus.memorySize,
              let message = PortholeMessage(bytes: bus.readDMA(messageAddress, count: PortholeMessage.byteCount), isLittleEndian: bus.isLittleEndian) else { return }
        if message.kind == .takePicture { view.takePicture(message, into: bus) } else { view.onMessage?(message) }
    }
}
