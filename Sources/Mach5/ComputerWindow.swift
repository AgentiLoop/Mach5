import AppKit
import ImageIO
import Mach5Core
import Mach5Network
import Mach5Web
import UniformTypeIdentifiers

/// A picture in the display's own layout: x, red, green, blue.
func makeImage(_ pixels: Data, width: Int, height: Int, alpha: CGImageAlphaInfo = .noneSkipFirst) -> CGImage? {
    guard let provider = CGDataProvider(data: pixels as CFData), let colors = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
    let layout = CGBitmapInfo(rawValue: alpha.rawValue | CGBitmapInfo.byteOrder32Big.rawValue)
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
    /// The picture has another size than before: in pixels, and in points.
    var onSize: ((NSSize, NSSize) -> Void)?
    /// The pointer is elsewhere, or gone; with its image when that is new.
    var onPointer: ((PrismDisplay.Pointer?, CGImage?) -> Void)?
    /// The machine went off, or the emulator could not go on: then with the reason.
    var onStop: ((String?) -> Void)?
    private let lock = NSLock()
    private var isStopping = false
    private var asked: (() -> Void)?

    init(_ computer: Mach5Computer, glass: MetalGlass) { self.computer = computer; self.glass = glass; computer.display.pointerIsSeparate = true }

    func start() {
        let thread = Thread { [self] in
            var problem: String?
            HostThread.goFirst()
            // An app that nobody can see is given less of the processors and later timers: not this one, in which X51 goes on.
            let activity = ProcessInfo.processInfo.beginActivity(options: [.userInitiatedAllowingIdleSystemSleep, .latencyCritical], reason: "The computer is on")
            defer { ProcessInfo.processInfo.endActivity(activity) }
            do { try runUntilStopped() } catch { problem = "\(error)\n\(computer.processorSummary)" }
            DispatchQueue.main.async { self.onStop?(problem) }
        }
        thread.stackSize = 8 << 20
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    func stop() { lock.withLock { isStopping = true } }

    /// For measuring: `work` is done on the computer's thread once, between two of its runs.
    func betweenRuns(_ work: @escaping () -> Void) { lock.withLock { asked = work } }

    private func showPointer(_ shown: inout PrismDisplay.Pointer?) {
        let pointer = computer.display.pointer
        guard pointer != shown else { return }
        let image = pointer.flatMap { pointer in
            pointer.imageVersion == shown?.imageVersion ? nil : makeImage(computer.display.pointerImage, width: pointer.size, height: pointer.size, alpha: .premultipliedFirst)
        }
        shown = pointer
        DispatchQueue.main.async { self.onPointer?(pointer, image) }
    }

    private func runUntilStopped() throws {
        let slice = Mach5Computer.coreFrequency / 240, rate = Double(Mach5Computer.coreFrequency)
        var pacing = HostClockPacing(hostTime: ProcessInfo.processInfo.systemUptime)
        var shownFrame: UInt32 = .max, shownState: PrismDisplay.PictureState?, shownSize = NSSize.zero, shownPointer: PrismDisplay.Pointer?
        while !computer.isPoweredOff {
            let (stops, work) = lock.withLock { defer { asked = nil }; return (isStopping, asked) }
            work?()
            if stops {
                // X51 saves its volume every three seconds; let it do that once more.
                try computer.run(Mach5Computer.coreFrequency * 7 / 2)
                return
            }
            let started = ProcessInfo.processInfo.systemUptime
            try computer.run(slice)
            if computer.display.frameCount != shownFrame && !computer.display.isDrawing { // a list is seen when all of it is drawn
                shownFrame = computer.display.frameCount
                showPointer(&shownPointer)
                let state = computer.display.pictureState
                let wasMissed = glass.takeMissedFrame()
                if state != shownState || wasMissed {
                    shownState = glass.show(computer.display) ? state : nil
                    let size = NSSize(width: computer.display.width, height: computer.display.height)
                    if size != shownSize { shownSize = size; let scale = CGFloat(computer.display.scale), points = NSSize(width: size.width / scale, height: size.height / scale); DispatchQueue.main.async { self.onSize?(size, points) } }
                }
            }
            let now = ProcessInfo.processInfo.systemUptime
            let wait = pacing.wait(cycles: UInt64(slice), rate: rate, started: started, now: now)
            if wait > 0 { Thread.sleep(forTimeInterval: wait) }
            else { computer.letTimePass(Int(pacing.catchUp(now: now, limit: 0.02) * rate)) }
        }
    }
}

/// The glass: shows the picture, web pages where X51 has them, and the pointer above it all,
/// and passes on the keyboard and the mouse.
final class ComputerView: NSView, PageGlass {
    private let input: TouchInput
    var pictureSize: NSSize { didSet { arrange() } }
    private let pointerView = NSView()
    private var pointer: PrismDisplay.Pointer?
    private let glass: MetalGlass
    private var pointRemainder = 0.0
    private var scrollRemainder = 0.0

    init(computer: Mach5Computer, glass: MetalGlass) {
        self.glass = glass
        input = computer.input
        pictureSize = NSSize(width: computer.display.width, height: computer.display.height)
        super.init(frame: NSRect(origin: .zero, size: pictureSize))
        wantsLayer = true
        layerContentsRedrawPolicy = .never
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect], owner: self))
        pointerView.wantsLayer = true
        addSubview(pointerView)
    }
    required init?(coder: NSCoder) { fatalError("ComputerView is made in code") }

    override func makeBackingLayer() -> CALayer { glass.layer }

    // MARK: What is above the picture

    private var panes: [PagePane] { subviews.compactMap { $0 as? PagePane } }
    func show(_ pane: PagePane) { addSubview(pane, positioned: .below, relativeTo: pointerView) }
    override func setFrameSize(_ newSize: NSSize) { super.setFrameSize(newSize); arrange() }

    private func arrange() {
        panes.forEach { $0.arrange() }
        showPointer(pointer, image: nil)
    }

    func showPointer(_ pointer: PrismDisplay.Pointer?, image: CGImage?) {
        self.pointer = pointer
        pointerView.isHidden = pointer == nil
        if let image { pointerView.layer?.contents = image }
        guard let pointer else { return }
        let unit = bounds.width / pictureSize.width, size = Double(pointer.size) * unit
        pointerView.frame = NSRect(x: Double(pointer.left) * unit, y: bounds.height - Double(pointer.top) * unit - size, width: size, height: size)
    }

    // MARK: The keyboard and the mouse

    /// Everything is X51's, over a page too; it passes on what the page should have.
    override func hitTest(_ point: NSPoint) -> NSView? { super.hitTest(point) == nil ? nil : self }
    /// A page keeps the keys, which it passes back, or it would show no caret.
    override var acceptsFirstResponder: Bool { !panes.contains { $0.hasKeys } }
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
        input.button(UInt32(event.buttonNumber), down: down, modifiers: Self.modifiers(of: event))
    }
    override func mouseMoved(with event: NSEvent) { passPosition(event) }
    override func mouseExited(with event: NSEvent) { passPosition(event) }  // to the edge it left by, where a hidden dock waits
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
        let point = convert(event.locationInWindow, from: nil)
        if let pane = panes.first(where: { $0.isSeen(at: point) }) { pane.scroll(event); return }
        scrollRemainder -= event.hasPreciseScrollingDeltas ? event.scrollingDeltaY / 16 : event.scrollingDeltaY
        let lines = Int(scrollRemainder)
        var points = 0
        if event.hasPreciseScrollingDeltas {
            pointRemainder -= event.scrollingDeltaY
            points = Int(pointRemainder)
            pointRemainder -= Double(points)
        }
        guard lines != 0 || points != 0 else { return }
        scrollRemainder -= Double(lines)
        input.scroll(lines: lines, points: points)
    }

    private func passKey(_ event: NSEvent, down: Bool) {
        guard let usage = MacKeys.usages[event.keyCode] else { return }
        input.key(usage: usage, down: down, modifiers: Self.modifiers(of: event))
    }
    private static func modifiers(of event: NSEvent) -> UInt32 {
        let flags = event.modifierFlags
        var modifiers: UInt32 = 0
        if flags.contains(.shift) { modifiers |= 1 }
        if flags.contains(.control) { modifiers |= 2 }
        if flags.contains(.option) { modifiers |= 4 }
        if flags.contains(.command) { modifiers |= 8 }
        if flags.contains(.capsLock) { modifiers |= 16 }
        return modifiers
    }
    override func keyDown(with event: NSEvent) { passKey(event, down: true) }
    override func keyUp(with event: NSEvent) { passKey(event, down: false) }

    /// Cmd-Q, Cmd-H and Cmd-Option-H are X51's while the mouse is in the picture, and this Mac's anywhere else. The
    /// window asks here before the menus. A key held down quits or hides one program, not all of them in turn.
    /// Cmd-Escape is always X51's. macOS does not tell when a key is let go while Command is held, so that is said here.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        let flags = event.modifierFlags.intersection([.command, .shift, .option, .control])
        if event.type == .keyDown, flags == .command, MacKeys.usages[event.keyCode] == 0x29 {
            if !event.isARepeat { passKey(event, down: true); passKey(event, down: false) }
            return true
        }
        let key = event.charactersIgnoringModifiers?.lowercased()
        guard event.type == .keyDown, (flags == .command && ["q", "h"].contains(key)) || (flags == [.command, .option] && key == "h"),
              let window, bounds.contains(convert(window.mouseLocationOutsideOfEventStream, from: nil)) else { return super.performKeyEquivalent(with: event) }
        if !event.isARepeat { passKey(event, down: true) }
        return true
    }
}

private final class ApplicationController: NSObject, NSApplicationDelegate, NSWindowDelegate {
    let runner: ComputerRunner, glass: MetalGlass
    private var window: NSWindow?
    private var hasStopped = false, isQuitting = false
    /// The size of the display in points, which the window's shape follows.
    private var pictureSize = NSSize.zero
    /// For measuring: the window stays behind the others and forgets its place, X51 has `startSeconds` to start, and
    /// then the app says what the time after that costs this Mac, and quits.
    private let measuredSeconds: Double?
    private static let startSeconds = 30.0

    init(runner: ComputerRunner, glass: MetalGlass, measuredSeconds: Double?) { self.runner = runner; self.glass = glass; self.measuredSeconds = measuredSeconds }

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
        window.makeFirstResponder(view)
        self.window = window
        if let measuredSeconds {
            window.orderBack(nil)
            DispatchQueue.main.asyncAfter(deadline: .now() + Self.startSeconds) { self.measure(seconds: measuredSeconds) }
        } else {
            window.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
        }
        pictureSize = view.pictureSize
        var kept = keptWindow()
        func putBack() {    // X51 starts at the power-on size and then takes its own
            guard let place = kept, place.picture == pictureSize else { return }
            window.setFrame(place.frame, display: true)
            kept = nil
        }
        putBack()
        runner.onSize = { [self] size, points in
            view.pictureSize = size
            guard points != pictureSize else { return }
            let before = pictureSize
            pictureSize = points
            if kept?.picture == points { window.contentAspectRatio = points; putBack() } else { fitWindow(to: points, before: before) }
        }
        runner.onPointer = { view.showPointer($0, image: $1) }
        WebPages.attach(to: runner.computer.porthole, glass: view)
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

    // Where the window was the last time, and the display's size it had that place for.
    private static let frameKey = "windowFrame", pictureKey = "windowPicture"

    private func keptWindow() -> (frame: NSRect, picture: NSSize)? {
        guard let frame = UserDefaults.standard.string(forKey: Self.frameKey).map(NSRectFromString),
              let picture = UserDefaults.standard.string(forKey: Self.pictureKey).map(NSSizeFromString), !frame.isEmpty,
              NSScreen.screens.contains(where: { $0.visibleFrame.contains(NSPoint(x: frame.midX, y: frame.maxY - 10)) }) else { return nil }  // its title is within reach
        return (frame, picture)
    }

    private func keepWindow() {
        guard measuredSeconds == nil, let window, !window.styleMask.contains(.fullScreen) else { return }
        UserDefaults.standard.set(NSStringFromRect(window.frame), forKey: Self.frameKey)
        UserDefaults.standard.set(NSStringFromSize(pictureSize), forKey: Self.pictureKey)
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
        keepWindow()
        if hasStopped { return .terminateNow }
        isQuitting = true
        runner.stop()
        return .terminateLater
    }

    /// For whoever started the app from a terminal: what the draw lists and the glass have cost this Mac since the start.
    func applicationWillTerminate(_ notification: Notification) {
        let display = runner.computer.display, counts = glass.counts
        print("\nSince the start, \(counts.shown) pictures reached the screen and \(counts.missed) did not:")
        print(display.measure.lines(picturePixels: display.width * display.height).joined(separator: "\n"))
        guard let pipelines = SharedGPU.board?.pipelines else { return }
        pipelines.save()
        print("the GPU's programs: \(pipelines.counts.found) came from the disk, \(pipelines.counts.compiled) were compiled")
    }

    /// What the display has counted, taken where the computer runs; `then` is told here.
    private func takeMeasure(_ then: @escaping (PrismDisplay.DrawingMeasure) -> Void) {
        let display = runner.computer.display
        runner.betweenRuns { let measure = display.measure; DispatchQueue.main.async { then(measure) } }
    }

    /// The page X51 shows as it stands, scrolled down and up again, and with the pointer moving over it, `seconds` each:
    /// what each costs this Mac, said to whoever started the app from a terminal. Then the app quits.
    private func measure(seconds: Double) {
        let computer = runner.computer, display = computer.display, input = computer.input
        // An app nobody can see is given less of the processor and later timers: not this one.
        let activity = ProcessInfo.processInfo.beginActivity(options: .userInitiatedAllowingIdleSystemSleep, reason: "Measuring")
        var phases: [(name: String, each: ((Int) -> Void)?)] = [
            ("The page as it stands", nil),
            ("The page is scrolled down", { _ in input.scroll(lines: 2, points: 32) }),
            ("The page is scrolled up again", { _ in input.scroll(lines: -2, points: -32) }),
            ("The pointer moves over the page", { frame in input.movePointer(x: display.width / 4 + frame % 120 * 20, y: display.height / 3 + frame % 90 * 10) })]
        input.movePointer(x: display.width / 2, y: display.height * 3 / 5)
        print("\nIn the window, behind the others: the display is \(display.width) x \(display.height), \(display.scale) pixels to a point; processor \(computer.processorKind)")
        func next() {
            guard !phases.isEmpty else {
                ProcessInfo.processInfo.endActivity(activity)
                // Not from here, a block of the main queue: the queue would stand still while the app waits for `onStop`, which comes by it.
                RunLoop.main.perform { NSApp.terminate(nil) }
                return
            }
            let phase = phases.removeFirst()
            takeMeasure { [self] before in
                var frame = 0
                let use = ProcessUse(), shown = glass.counts, started = ProcessInfo.processInfo.systemUptime
                let timer = phase.each.map { each in Timer.scheduledTimer(withTimeInterval: 1.0 / 60, repeats: true) { _ in each(frame); frame += 1 } }
                DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { [self] in
                    timer?.invalidate()
                    let time = ProcessInfo.processInfo.systemUptime - started, counts = glass.counts
                    takeMeasure { after in
                        print(String(format: "\n== %@, %.0f seconds", phase.name, time))
                        print(String(format: "   %.1f pictures a second reached the screen, %.1f did not", Double(counts.shown - shown.shown) / time, Double(counts.missed - shown.missed) / time))
                        if let use, let now = ProcessUse() { print("   " + now.line(since: use, seconds: time)) }
                        for line in after.lines(since: before, picturePixels: display.width * display.height) { print("   " + line) }
                        next()
                    }
                }
            }
        }
        next()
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
func showComputer(rom: URL, disk: URL, system: URL? = nil, processorCount: Int = 1, measuredSeconds: Double? = nil) throws {
    let application = NSApplication.shared
    application.setActivationPolicy(.regular)
    let computer = try Mach5Computer(rom: [UInt8](try Data(contentsOf: rom)), processorCount: processorCount)
    if let screen = NSScreen.main { // every pixel of it, or its size in points if that is too much
        let (width, height, scale) = (Int(screen.frame.width), Int(screen.frame.height), Int(screen.backingScaleFactor))
        if !computer.display.addSize(width: width * scale, height: height * scale, scale: scale) { computer.display.addSize(width: width, height: height) }
    }
    do { try attachDisk(disk, system: system, to: computer) } catch {
        guard system != nil else { throw error }
        let alert = NSAlert()
        alert.messageText = "The Mach5 cannot start"
        alert.informativeText = "\(error)"
        alert.runModal()
        throw error
    }
    computer.compilesBlocks = true
    computer.startHoldMilliseconds = 3000   // somebody looks at this one
    let sounds = SoundPlayer()
    computer.chime.onPlay = sounds.play
    computer.chime.onGoOn = sounds.goOn
    if computer.processorKind == .arm64 { Facet.prepare() }
    computer.causeway.cable = Gateway()
    MacClipboard.attach(to: computer.satchel)
    computer.antenna.radio = MacRadio.find()
    GameControllers.current = GameControllers(computer.input)
    computer.console.onTransmit = { byte in FileHandle.standardOutput.write(Data([byte])) }

    let menuBar = NSMenu(), applicationItem = NSMenuItem(), applicationMenu = NSMenu()
    applicationMenu.addItem(withTitle: "Hide Mach5", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
    applicationMenu.addItem(withTitle: "Hide Others", action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h").keyEquivalentModifierMask = [.command, .option]
    applicationMenu.addItem(withTitle: "Quit Mach5", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    applicationItem.submenu = applicationMenu
    menuBar.addItem(applicationItem)
    if let processorItem = ProcessorMenu.shared.makeItem(running: computer.processorKind, processorCount: computer.processorCount) { menuBar.addItem(processorItem) }
    application.mainMenu = menuBar
    let glass = try MetalGlass(), controller = ApplicationController(runner: ComputerRunner(computer, glass: glass), glass: glass, measuredSeconds: measuredSeconds)
    application.delegate = controller
    withExtendedLifetime(controller) { application.run() }
}
