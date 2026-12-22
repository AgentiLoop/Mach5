import AppKit
import ImageIO
import Mach5Core
import UniformTypeIdentifiers

/// A picture in the display's own layout: x, red, green, blue.
func makeImage(_ pixels: Data, width: Int, height: Int) -> CGImage? {
    guard let provider = CGDataProvider(data: pixels as CFData), let colors = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
    let layout = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Big.rawValue)
    return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4, space: colors,
                   bitmapInfo: layout, provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
}

func currentPicture(_ display: PrismDisplay) -> Data {
    var pixels = Data(count: display.width * display.height * 4)
    pixels.withUnsafeMutableBytes { display.copyPicture(into: $0.bindMemory(to: UInt8.self).baseAddress!) }
    return pixels
}

func savePicture(_ display: PrismDisplay, to url: URL) throws {
    guard let image = makeImage(currentPicture(display), width: display.width, height: display.height),
          let file = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
        throw EmulationError.configuration("Cannot write \(url.path)")
    }
    CGImageDestinationAddImage(file, image, nil)
    guard CGImageDestinationFinalize(file) else { throw EmulationError.configuration("Cannot write \(url.path)") }
}

/// Runs the computer on a thread of its own at the speed of the clock on the wall, and hands
/// each new picture to the glass.
final class ComputerRunner {
    let computer: Mach5Computer
    private let glass: MetalGlass
    /// The picture has another size than before.
    var onSize: ((NSSize) -> Void)?
    /// The machine went off, or the emulator could not go on: then with the reason.
    var onStop: ((String?) -> Void)?
    private let lock = NSLock()
    private var isStopping = false

    init(_ computer: Mach5Computer, glass: MetalGlass) { self.computer = computer; self.glass = glass }

    func start() {
        let thread = Thread { [self] in
            var problem: String?
            do { try runUntilStopped() } catch { problem = "\(error)\n\(computer.processorSummary)" }
            DispatchQueue.main.async { self.onStop?(problem) }
        }
        thread.stackSize = 8 << 20
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    func stop() { lock.withLock { isStopping = true } }

    private func runUntilStopped() throws {
        let slice = Mach5Computer.coreFrequency / 240, rate = Double(Mach5Computer.coreFrequency)
        var pacing = HostClockPacing(hostTime: ProcessInfo.processInfo.systemUptime)
        var shownFrame: UInt32 = .max, shownState: PrismDisplay.PictureState?, shownSize = NSSize.zero
        while !computer.isPoweredOff {
            if lock.withLock({ isStopping }) {
                // X51 saves its volume every three seconds; let it do that once more.
                try computer.run(Mach5Computer.coreFrequency * 7 / 2)
                return
            }
            let started = ProcessInfo.processInfo.systemUptime
            try computer.run(slice)
            if computer.display.frameCount != shownFrame {
                shownFrame = computer.display.frameCount
                let state = computer.display.pictureState
                let wasMissed = glass.takeMissedFrame()
                if state != shownState || wasMissed {
                    shownState = glass.show(computer.display) ? state : nil
                    let size = NSSize(width: computer.display.width, height: computer.display.height)
                    if size != shownSize { shownSize = size; DispatchQueue.main.async { self.onSize?(size) } }
                }
            }
            let now = ProcessInfo.processInfo.systemUptime
            let wait = pacing.wait(cycles: UInt64(slice), rate: rate, started: started, now: now)
            if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            else { computer.letTimePass(Int(pacing.catchUp(now: now, limit: 0.02) * rate)) }
        }
    }
}

/// The glass: shows the picture and passes on the keyboard and the mouse.
final class ComputerView: NSView {
    private let input: TouchInput
    var pictureSize: NSSize
    private let glass: MetalGlass
    private var scrollRemainder = 0.0

    init(computer: Mach5Computer, glass: MetalGlass) {
        self.glass = glass
        input = computer.input
        pictureSize = NSSize(width: computer.display.width, height: computer.display.height)
        super.init(frame: NSRect(origin: .zero, size: pictureSize))
        wantsLayer = true
        layerContentsRedrawPolicy = .never
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .activeInKeyWindow, .inVisibleRect], owner: self))
    }
    required init?(coder: NSCoder) { fatalError("ComputerView is made in code") }

    override func makeBackingLayer() -> CALayer { glass.layer }

    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    // X51 shows its own pointer.
    private static let invisibleCursor = NSCursor(image: NSImage(size: NSSize(width: 16, height: 16)), hotSpot: .zero)
    override func resetCursorRects() { addCursorRect(bounds, cursor: Self.invisibleCursor) }

    private func passPosition(_ event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        let x = point.x / bounds.width * pictureSize.width, y = (1 - point.y / bounds.height) * pictureSize.height
        input.movePointer(x: Int(min(max(0, x), pictureSize.width - 1)), y: Int(min(max(0, y), pictureSize.height - 1)))
    }
    private func passButton(_ event: NSEvent, down: Bool) {
        passPosition(event)
        input.button(UInt32(event.buttonNumber), down: down)
    }
    override func mouseMoved(with event: NSEvent) { passPosition(event) }
    override func mouseDragged(with event: NSEvent) { passPosition(event) }
    override func rightMouseDragged(with event: NSEvent) { passPosition(event) }
    override func otherMouseDragged(with event: NSEvent) { passPosition(event) }
    override func mouseDown(with event: NSEvent) { passButton(event, down: true) }
    override func mouseUp(with event: NSEvent) { passButton(event, down: false) }
    override func rightMouseDown(with event: NSEvent) { passButton(event, down: true) }
    override func rightMouseUp(with event: NSEvent) { passButton(event, down: false) }
    override func otherMouseDown(with event: NSEvent) { passButton(event, down: true) }
    override func otherMouseUp(with event: NSEvent) { passButton(event, down: false) }

    override func scrollWheel(with event: NSEvent) {
        scrollRemainder -= event.hasPreciseScrollingDeltas ? event.scrollingDeltaY / 16 : event.scrollingDeltaY
        let lines = Int(scrollRemainder)
        guard lines != 0 else { return }
        scrollRemainder -= Double(lines)
        input.scroll(lines: lines)
    }

    private func passKey(_ event: NSEvent, down: Bool) {
        guard let usage = Self.usages[event.keyCode] else { return }
        let flags = event.modifierFlags
        var modifiers: UInt32 = 0
        if flags.contains(.shift) { modifiers |= 1 }
        if flags.contains(.control) { modifiers |= 2 }
        if flags.contains(.option) { modifiers |= 4 }
        if flags.contains(.command) { modifiers |= 8 }
        if flags.contains(.capsLock) { modifiers |= 16 }
        input.key(usage: usage, down: down, modifiers: modifiers)
    }
    override func keyDown(with event: NSEvent) { passKey(event, down: true) }
    override func keyUp(with event: NSEvent) { passKey(event, down: false) }

    /// This Mac's key codes to USB HID keyboard usages.
    private static let usages: [UInt16: UInt32] = [
        0: 0x04, 11: 0x05, 8: 0x06, 2: 0x07, 14: 0x08, 3: 0x09, 5: 0x0A, 4: 0x0B, 34: 0x0C, 38: 0x0D, 40: 0x0E, 37: 0x0F, 46: 0x10,
        45: 0x11, 31: 0x12, 35: 0x13, 12: 0x14, 15: 0x15, 1: 0x16, 17: 0x17, 32: 0x18, 9: 0x19, 13: 0x1A, 7: 0x1B, 16: 0x1C, 6: 0x1D,
        18: 0x1E, 19: 0x1F, 20: 0x20, 21: 0x21, 23: 0x22, 22: 0x23, 26: 0x24, 28: 0x25, 25: 0x26, 29: 0x27,
        36: 0x28, 53: 0x29, 51: 0x2A, 48: 0x2B, 49: 0x2C, 27: 0x2D, 24: 0x2E, 33: 0x2F, 30: 0x30, 42: 0x31, 41: 0x33, 39: 0x34,
        50: 0x35, 43: 0x36, 47: 0x37, 44: 0x38, 122: 0x3A, 120: 0x3B, 99: 0x3C, 118: 0x3D, 96: 0x3E, 97: 0x3F, 98: 0x40, 100: 0x41,
        101: 0x42, 109: 0x43, 103: 0x44, 111: 0x45, 115: 0x4A, 116: 0x4B, 117: 0x4C, 119: 0x4D, 121: 0x4E, 124: 0x4F, 123: 0x50,
        125: 0x51, 126: 0x52, 75: 0x54, 67: 0x55, 78: 0x56, 69: 0x57, 76: 0x58, 83: 0x59, 84: 0x5A, 85: 0x5B, 86: 0x5C, 87: 0x5D,
        88: 0x5E, 89: 0x5F, 91: 0x60, 92: 0x61, 82: 0x62, 65: 0x63
    ]
}

private final class ApplicationController: NSObject, NSApplicationDelegate, NSWindowDelegate {
    let runner: ComputerRunner, glass: MetalGlass
    private var window: NSWindow?
    private var hasStopped = false, isQuitting = false

    init(runner: ComputerRunner, glass: MetalGlass) { self.runner = runner; self.glass = glass }

    func applicationDidFinishLaunching(_ notification: Notification) {
        let view = ComputerView(computer: runner.computer, glass: glass)
        let window = NSWindow(contentRect: view.frame, styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "Mach5"
        window.contentView = view
        window.contentAspectRatio = view.frame.size
        window.contentMinSize = NSSize(width: 640, height: 400)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(view)
        self.window = window
        NSApp.activate(ignoringOtherApps: true)
        runner.onSize = { [self] size in
            let sizeBefore = view.pictureSize
            view.pictureSize = size
            if size != sizeBefore { fitWindow(to: size, before: sizeBefore) }
        }
        runner.onStop = { [self] problem in
            hasStopped = true
            if let problem {
                let alert = NSAlert()
                alert.messageText = "The Mach5 stopped"
                alert.informativeText = problem
                alert.runModal()
            }
            if isQuitting { NSApp.reply(toApplicationShouldTerminate: true) } else { NSApp.terminate(nil) }
        }
        runner.start()
    }

    /// The display has another size: the window takes it at the scale it had, as far as this
    /// Mac's screen has room, and stays around the same middle.
    private func fitWindow(to size: NSSize, before: NSSize) {
        guard let window, let view = window.contentView else { return }
        window.contentAspectRatio = size
        guard !window.styleMask.contains(.fullScreen), let room = (window.screen ?? NSScreen.main)?.visibleFrame else { return }
        let borders = window.frame.height - view.frame.height
        let scale = min(view.frame.width / before.width, room.width / size.width, (room.height - borders) / size.height)
        let frameSize = NSSize(width: (size.width * scale).rounded(), height: (size.height * scale).rounded() + borders)
        let x = min(max(room.minX, window.frame.midX - frameSize.width / 2), room.maxX - frameSize.width)
        let y = min(max(room.minY, window.frame.midY - frameSize.height / 2), room.maxY - frameSize.height)
        window.setFrame(NSRect(origin: NSPoint(x: x, y: y), size: frameSize), display: true, animate: true)
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool { NSApp.terminate(nil); return false }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if hasStopped { return .terminateNow }
        isQuitting = true
        runner.stop()
        return .terminateLater
    }
}

/// Attaches the owner's disk, made from `system` the first time and given its system files
/// whenever those are newer; what the owner keeps on it stays.
private func attachDisk(_ disk: URL, system: URL?, to computer: Mach5Computer) throws {
    if let system {
        if !FileManager.default.fileExists(atPath: disk.path) { try FileManager.default.copyItem(at: system, to: disk) }
        try computer.storage.attach(image: disk)    // first, so that nobody else is using it
        try SystemVolume.update(disk, from: system)
    } else {
        try computer.storage.attach(image: disk)
    }
}

/// Starts the computer in a window; returns only by ending the program.
func showComputer(rom: URL, disk: URL, system: URL? = nil) throws {
    let application = NSApplication.shared
    application.setActivationPolicy(.regular)
    let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)))
    do { try attachDisk(disk, system: system, to: computer) } catch {
        guard system != nil else { throw error }
        let alert = NSAlert()
        alert.messageText = "The Mach5 cannot start"
        alert.informativeText = "\(error)"
        alert.runModal()
        throw error
    }
    computer.compilesBlocks = true
    computer.console.onTransmit = { byte in FileHandle.standardOutput.write(Data([byte])) }

    let menuBar = NSMenu(), applicationItem = NSMenuItem(), applicationMenu = NSMenu()
    applicationMenu.addItem(withTitle: "Hide Mach5", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
    applicationMenu.addItem(withTitle: "Quit Mach5", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    applicationItem.submenu = applicationMenu
    menuBar.addItem(applicationItem)
    application.mainMenu = menuBar
    let glass = try MetalGlass(), controller = ApplicationController(runner: ComputerRunner(computer, glass: glass), glass: glass)
    application.delegate = controller
    withExtendedLifetime(controller) { application.run() }
}
