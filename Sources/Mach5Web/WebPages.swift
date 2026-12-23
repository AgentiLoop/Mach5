import AppKit
import Mach5Core
import WebKit

/// Puts web pages behind the computer's Porthole. The main thread has to run its loop.
public enum WebPages {
    /// How many pages are open; for the main thread.
    @MainActor public private(set) static var openCount = 0
    static let home = "https://duckduckgo.com/"

    /// Pages are shown in `glass`; without one they stay in hidden windows, and X51 has only pictures of them.
    public static func attach(to porthole: Porthole, glass: PageGlass? = nil, remembersVisits: Bool = true) {
        porthole.onOpen = { [weak glass] view in
            let page = WebPage(view, glass: glass, remembersVisits: remembersVisits)
            DispatchQueue.main.async { openCount += 1 }
            view.onMessage = { message in DispatchQueue.main.async { page.handle(message) } }
            view.onClose = { DispatchQueue.main.async { openCount -= 1; page.close() } }
        }
    }

    /// What was typed as an address: as it is, with https before it, or words to search for.
    /// Only the web: this Mac's own files are none of the guest's business.
    static func address(_ typed: String) -> URL? {
        let text = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.isEmpty { return URL(string: home) }
        if let url = URL(string: text), isWeb(url) { return url }
        if !text.contains(" "), !text.contains("://"), text.contains(".") || text.hasPrefix("localhost"), let url = URL(string: "https://" + text), url.host != nil { return url }
        var search = URLComponents(string: home)
        search?.queryItems = [URLQueryItem(name: "q", value: text)]
        return search?.url
    }

    static func isWeb(_ url: URL) -> Bool { ["http", "https", "about", "data", "blob"].contains(url.scheme?.lowercased() ?? "") }

    /// Meridian has the letters of ASCII only.
    static func plain(_ text: String) -> String {
        let folded = text.applyingTransform(StringTransform("Any-Latin; Latin-ASCII"), reverse: false) ?? text
        return String(folded.map { $0.isNewline || $0 == "\t" ? " " : $0 })
    }
}

/// A page that this Mac's WebKit lays out and draws, in the glass or in a window outside every
/// screen. X51 gets pictures of it and sends keys and clicks. Everything happens on the main thread.
final class WebPage: NSObject, WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate, WKScriptMessageHandlerWithReply {
    /// Never the key window, but it says so, or WebKit would show no caret and hold animations.
    private final class HiddenWindow: NSWindow {
        override var canBecomeKey: Bool { false }
        override var canBecomeMain: Bool { false }
        override var isKeyWindow: Bool { true }
        override var isMainWindow: Bool { true }
        override var occlusionState: NSWindow.OcclusionState { .visible }
    }

    private static let largestDownload = 64 << 20
    private static let largestCopy = 4 << 20     // CLIPBOARD_LIMIT
    private static let copyingSeconds = 10.0    // after a click or a key
    private static let picturesPerSecond = 30.0
    private static let turnsWhileWhole = 15     // from one picture to the next when the glass shows the page itself

    private let view: PortholeView
    private let remembersVisits: Bool
    private weak var glass: PageGlass?
    private var web: PageView?, pane: PagePane?, hiddenWindow: HiddenWindow?
    private var window: NSWindow? { web?.window }
    private var width = 0, height = 0, scale = 1    // in points, and pixels to one in the picture
    private var observations: [NSKeyValueObservation] = []
    private var timer: Timer?
    /// A new page is black: until it has drawn something, and its window has finished opening.
    private enum Showing { case nothing, fading, page }
    private var showing = Showing.nothing, hasPainted = false, isInSight = false
    private var isPhotographing = false, quietTurns = 0, turns = 0
    private var pointer = (x: 0, y: 0), eventNumber = 0
    private var lastUse = -Double.infinity      // when the page was last clicked or typed in
    private var answer: ((Bool) -> Void)?
    private var downloads: [ObjectIdentifier: URL] = [:]

    init(_ view: PortholeView, glass: PageGlass?, remembersVisits: Bool) { self.view = view; self.glass = glass; self.remembersVisits = remembersVisits }

    func close() {
        timer?.invalidate()
        observations.removeAll()
        answerQuestion(false)
        web?.stopLoading()
        web?.navigationDelegate = nil
        web?.uiDelegate = nil
        web?.configuration.userContentController.removeAllScriptMessageHandlers()
        pane?.close()
        hiddenWindow?.orderOut(nil)
        hiddenWindow?.contentView = nil
        (web, pane, hiddenWindow, timer) = (nil, nil, nil, nil)
    }

    /// Keys a page has no use for come back as events of the application; they stop here
    /// instead of reaching this Mac's menus.
    private static let keyStop = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp]) { PageView.hasPassed($0) ? nil : $0 }

    private func open() {
        let configuration = WKWebViewConfiguration(), frame = NSRect(x: 0, y: 0, width: width, height: height)
        configuration.websiteDataStore = remembersVisits ? .default() : .nonPersistent()
        configuration.userContentController.addUserScript(WKUserScript(source: PageScripts.selectMenus, injectionTime: .atDocumentStart, forMainFrameOnly: false))
        configuration.userContentController.addScriptMessageHandler(self, contentWorld: .page, name: "mach5Clipboard")
        configuration.userContentController.addUserScript(WKUserScript(source: PageScripts.copying, injectionTime: .atDocumentStart, forMainFrameOnly: false))
        if glass != nil { configuration.userContentController.addUserScript(WKUserScript(source: PageScripts.noDrags, injectionTime: .atDocumentStart, forMainFrameOnly: false)) }
        let web = PageView(frame: frame, configuration: configuration)
        self.web = web
        if let glass {
            let pane = PagePane(web)
            self.pane = pane
            glass.show(pane)
            pane.setSize(width: width, height: height, scale: scale)
        } else {
            let window = HiddenWindow(contentRect: frame.offsetBy(dx: -30_000, dy: -30_000), styleMask: .borderless, backing: .buffered, defer: false)
            window.isReleasedWhenClosed = false
            window.contentView = web
            window.orderFrontRegardless()
            hiddenWindow = window
        }
        window?.makeFirstResponder(web)
        _ = Self.keyStop
        if let hiddenWindow { NotificationCenter.default.post(name: NSWindow.didBecomeKeyNotification, object: hiddenWindow) }
        web.navigationDelegate = self
        web.uiDelegate = self
        observations = [
            web.observe(\.title) { [view] web, _ in view.post(PortholeMessage(.title, body: Data(WebPages.plain(web.title ?? "").utf8))) },
            web.observe(\.url) { [view] web, _ in view.post(PortholeMessage(.address, body: Data((web.url?.absoluteString ?? "").utf8))) },
            web.observe(\.estimatedProgress) { [view] web, _ in view.post(PortholeMessage(.progress, value: UInt32(web.estimatedProgress * 100))) },
            web.observe(\.isLoading) { [view] web, _ in if !web.isLoading { view.post(PortholeMessage(.progress, value: 100)) } },
            web.observe(\.canGoBack) { [weak self] _, _ in self?.tellHistory() },
            web.observe(\.canGoForward) { [weak self] _, _ in self?.tellHistory() }
        ]
        let timer = Timer(timeInterval: 1 / Self.picturesPerSecond, repeats: true) { [weak self] _ in self?.photograph() }
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
    }

    private func tellHistory() {
        guard let web else { return }
        view.post(PortholeMessage(.history, value: (web.canGoBack ? 1 : 0) | (web.canGoForward ? 2 : 0)))
    }

    // MARK: Messages

    func handle(_ message: PortholeMessage) {
        quietTurns = 0
        if message.kind == .setSize {
            (width, height) = (min(max(64, message.width), 5120), min(max(64, message.height), 5120)) // WINDOW_LARGEST
            scale = message.value == 2 ? 2 : 1
            guard let web else { open(); return }
            if let pane { pane.setSize(width: width, height: height, scale: scale); return }
            hiddenWindow?.setContentSize(NSSize(width: width, height: height))
            web.frame = NSRect(x: 0, y: 0, width: width, height: height)
            return
        }
        guard let web else { return }
        switch message.kind {
        case .go: if let url = WebPages.address(message.text) { web.load(URLRequest(url: url)) }
        case .goBack: web.goBack()
        case .goForward: web.goForward()
        case .reload: web.reload()
        case .stop: web.stopLoading()
        case .pointerMoved: passMouse(message.value != 0 ? .leftMouseDragged : .mouseMoved, message)
        case .buttonDown: passMouse(.leftMouseDown, message)
        case .buttonUp: passMouse(.leftMouseUp, message)
        case .scroll: scroll(lines: Int(Int32(bitPattern: message.value)))
        case .key: passKey(message)
        case .edit: edit(message.value)
        case .insertText: web.callAsyncJavaScript("document.execCommand('insertText', false, text)", arguments: ["text": message.text], in: nil, in: .page)
        case .answer: answerQuestion(message.value != 0)
        case .place: takePlace(message)
        default: break
        }
    }

    private func takePlace(_ message: PortholeMessage) {
        guard let pane else { return }
        let numbers = stride(from: 0, to: message.body.count - 1, by: 2).map { offset in
            Int(Int16(truncatingIfNeeded: Int(message.body[message.body.startIndex + offset]) << 8 | Int(message.body[message.body.startIndex + offset + 1])))
        }
        let covers = stride(from: 0, to: numbers.count - 3, by: 4).map { CGRect(x: numbers[$0], y: numbers[$0 + 1], width: numbers[$0 + 2], height: numbers[$0 + 3]) }
        isInSight = message.width != 0
        let page = CGRect(x: 0, y: 0, width: width * scale, height: height * scale)
        pane.setPlace(CGPoint(x: message.x, y: message.y), inSight: isInSight ? PagePane.parts(of: page, without: covers) : [],
                      isWhole: isInSight && message.height == 0, cornerRadius: Double(message.value))
        showIfReady()
        photograph()
    }

    /// A place in the page as one in its window.
    private func inWindow(x: Int, y: Int) -> NSPoint {
        let zoom = pane?.zoom ?? 1
        return web?.convert(NSPoint(x: Double(x) * zoom, y: Double(y) * zoom), to: nil) ?? .zero
    }

    private func passMouse(_ type: NSEvent.EventType, _ message: PortholeMessage) {
        guard let web, let window else { return }
        pointer = (message.x, message.y)
        eventNumber += 1
        if type == .leftMouseDown || type == .leftMouseUp { lastUse = ProcessInfo.processInfo.systemUptime }
        if type == .leftMouseDown, window.firstResponder !== web { window.makeFirstResponder(web) }
        guard let event = NSEvent.mouseEvent(with: type, location: inWindow(x: message.x, y: message.y), modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
                                             windowNumber: window.windowNumber, context: nil, eventNumber: eventNumber, clickCount: type == .mouseMoved ? 0 : max(1, Int(message.value)),
                                             pressure: type == .leftMouseUp ? 0 : 1) else { return }
        switch type {
        case .leftMouseDown: web.mouseDown(with: event)
        case .leftMouseUp: web.mouseUp(with: event)
        default: web.mouseDragged(with: event) // moves too: WebKit takes mouseMoved only from an active application
        }
    }

    private func scroll(lines: Int) {
        guard let web, let window, let wheel = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: Int32(clamping: -lines * 16), wheel2: 0, wheel3: 0) else { return }
        let top = NSScreen.screens.first?.frame.maxY ?? 0
        let place = window.convertPoint(toScreen: inWindow(x: pointer.x, y: pointer.y))
        wheel.location = CGPoint(x: place.x, y: top - place.y)
        if let event = NSEvent(cgEvent: wheel) { web.scrollWheel(with: event) }
    }

    /// Keys that type nothing, by USB HID usage.
    private static let functionKeys: [UInt32: Int] = [
        0x4A: NSHomeFunctionKey, 0x4B: NSPageUpFunctionKey, 0x4C: NSDeleteFunctionKey, 0x4D: NSEndFunctionKey, 0x4E: NSPageDownFunctionKey,
        0x4F: NSRightArrowFunctionKey, 0x50: NSLeftArrowFunctionKey, 0x51: NSDownArrowFunctionKey, 0x52: NSUpArrowFunctionKey
    ]

    private func passKey(_ message: PortholeMessage) {
        guard let web, let window, let code = MacKeys.codes[message.value] else { return }
        var text = message.text, flags: NSEvent.ModifierFlags = message.x & 1 != 0 ? .shift : []
        if message.x & 2 != 0 { flags.insert(.control) }
        if let character = Self.functionKeys[message.value].flatMap({ UnicodeScalar(UInt32($0)) }) {
            text = String(Character(character))
            if message.x & 4 != 0 { flags.insert(.option) }
            flags.insert(.function)
            if message.value >= 0x4F { flags.insert(.numericPad) }
        } else if message.value == 0x2B, flags.contains(.shift) {
            text = "\u{19}"
        }
        guard !text.isEmpty else { return }
        lastUse = ProcessInfo.processInfo.systemUptime
        if window.firstResponder !== web { window.makeFirstResponder(web) }
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            guard let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: flags, timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
                                               context: nil, characters: text, charactersIgnoringModifiers: text, isARepeat: false, keyCode: code) else { continue }
            web.pass(key: event)
        }
    }

    private func edit(_ action: UInt32) {
        guard let web else { return }
        switch action {
        case 1, 2:
            web.evaluateJavaScript("""
                (() => {
                  const e = document.activeElement;
                  if (e && /^(INPUT|TEXTAREA)$/.test(e.tagName)) return e.type === 'password' || e.selectionStart == null ? '' : e.value.substring(e.selectionStart, e.selectionEnd);
                  return String(getSelection());
                })()
                """) { [weak self] result, _ in
                guard let self, let text = result as? String, !text.isEmpty else { return }
                view.post(.copiedText, parts: Data(text.utf8))
                if action == 2 { web.evaluateJavaScript("document.execCommand('delete')") }
            }
        case 3: web.evaluateJavaScript("document.execCommand('selectAll')")
        case 4: web.evaluateJavaScript("document.execCommand('undo')")
        default: break
        }
    }

    /// What the page itself copies (PageScripts.copying). A page can also call this without
    /// that script, so whether it may is asked here again.
    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage, replyHandler: @escaping (Any?, String?) -> Void) {
        guard let text = message.body as? String, text.utf8.count <= Self.largestCopy, ProcessInfo.processInfo.systemUptime - lastUse < Self.copyingSeconds else {
            replyHandler(nil, "refused")
            return
        }
        if !text.isEmpty { view.post(.copiedText, parts: Data(text.utf8)) }
        replyHandler(true, nil)
    }

    // MARK: Pictures

    private func notePaint() { hasPainted = true; showIfReady() }

    private func showIfReady() {
        guard showing == .nothing, hasPainted else { return }
        guard let pane else { showing = .page; return }
        guard isInSight else { return }
        showing = .fading
        pane.fadeIn { [weak self] in
            guard let self else { return }
            showing = .page
            turns = Self.turnsWhileWhole - 1    // X51 has only black so far
            photograph()
        }
    }

    /// Several times a second while things change, less often while they do not or X51's picture
    /// is behind the page itself.
    private func photograph() {
        guard let web, showing == .page, !isPhotographing else { return }
        turns += 1
        guard pane?.isWhole != true || pane?.isCatchingUp == true || turns % Self.turnsWhileWhole == 0 else { return }
        quietTurns += 1
        guard quietTurns < 30 || quietTurns % 5 == 0 else { return }
        isPhotographing = true
        let settings = WKSnapshotConfiguration(), (pixelWidth, pixelHeight) = (width * scale, height * scale)
        // In points of this Mac, which may have two pixels each itself.
        settings.snapshotWidth = NSNumber(value: max(Double(width), Double(pixelWidth) / Double(window?.backingScaleFactor ?? 1)))
        web.takeSnapshot(with: settings) { [weak self] image, _ in
            guard let self else { return }
            isPhotographing = false
            guard let image, let pixels = Self.pixels(of: image, width: pixelWidth, height: pixelHeight) else { return }
            if view.show(pixels, width: pixelWidth, height: pixelHeight) { quietTurns = 0 }
        }
    }

    private static func pixels(of image: NSImage, width: Int, height: Int) -> [UInt8]? {
        guard let colors = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        var pixels = [UInt8](repeating: 0xFF, count: width * height * 4)
        let isDrawn = pixels.withUnsafeMutableBytes { memory in
            guard let context = CGContext(data: memory.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: colors,
                                          bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Big.rawValue) else { return false }
            context.interpolationQuality = .high
            NSGraphicsContext.saveGraphicsState()
            defer { NSGraphicsContext.restoreGraphicsState() }
            NSGraphicsContext.current = NSGraphicsContext(cgContext: context, flipped: false)
            image.draw(in: CGRect(x: 0, y: 0, width: width, height: height))
            return true
        }
        return isDrawn ? pixels : nil
    }

    // MARK: Going from page to page

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction, decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard let url = action.request.url, WebPages.isWeb(url) else { decisionHandler(.cancel); return }
        decisionHandler(action.shouldPerformDownload ? .download : .allow)
    }

    func webView(_ webView: WKWebView, decidePolicyFor response: WKNavigationResponse, decisionHandler: @escaping (WKNavigationResponsePolicy) -> Void) {
        decisionHandler(response.canShowMIMEType ? .allow : .download)
    }

    func webView(_ webView: WKWebView, didCommit navigation: WKNavigation!) {
        guard !hasPainted else { return }
        webView.callAsyncJavaScript(PageScripts.firstPaint, arguments: [:], in: nil, in: .defaultClient) { [weak self] result in
            if case .success = result { self?.notePaint() }
        }
    }

    /// Also for a page with nothing in it.
    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) { notePaint() }

    /// What wants a window of its own opens in this one.
    func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration, for action: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? {
        if action.request.url != nil { webView.load(action.request) }
        return nil
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        let failure = error as NSError
        // Stopped, or it became a download.
        if failure.code == NSURLErrorCancelled || (failure.domain == "WebKitErrorDomain" && failure.code == 102) { return }
        guard let url = failure.userInfo[NSURLErrorFailingURLErrorKey] as? URL ?? webView.url else { return }
        func escaped(_ text: String) -> String { text.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;") }
        webView.loadSimulatedRequest(URLRequest(url: url), responseHTML: """
            <title>Not found</title><body style="font: 16px sans-serif; margin: 80px; color: #1b2433; background: #f6f8fb">
            <h2>This page did not open</h2><p>\(escaped(error.localizedDescription))</p><p style="color: #67758a">\(escaped(url.absoluteString))</p>
            """)
    }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) { webView.reload() }

    // MARK: Questions

    private func answerQuestion(_ isYes: Bool) {
        let waiting = answer
        answer = nil
        waiting?(isYes)
    }

    private func ask(_ text: String, wantsChoice: Bool, _ answered: @escaping (Bool) -> Void) {
        answerQuestion(false)
        answer = answered
        view.post(PortholeMessage(.question, value: wantsChoice ? 1 : 0, body: Data(WebPages.plain(text).utf8)))
    }

    func webView(_ webView: WKWebView, runJavaScriptAlertPanelWithMessage message: String, initiatedByFrame frame: WKFrameInfo, completionHandler: @escaping () -> Void) {
        ask(message, wantsChoice: false) { _ in completionHandler() }
    }
    func webView(_ webView: WKWebView, runJavaScriptConfirmPanelWithMessage message: String, initiatedByFrame frame: WKFrameInfo, completionHandler: @escaping (Bool) -> Void) {
        ask(message, wantsChoice: true, completionHandler)
    }

    /// The computer has no camera and no microphone.
    func webView(_ webView: WKWebView, requestMediaCapturePermissionFor origin: WKSecurityOrigin, initiatedByFrame frame: WKFrameInfo, type: WKMediaCaptureType,
                 decisionHandler: @escaping (WKPermissionDecision) -> Void) { decisionHandler(.deny) }

    // MARK: Files

    func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) { download.delegate = self }
    func webView(_ webView: WKWebView, navigationResponse: WKNavigationResponse, didBecome download: WKDownload) { download.delegate = self }

    func download(_ download: WKDownload, decideDestinationUsing response: URLResponse, suggestedFilename: String, completionHandler: @escaping (URL?) -> Void) {
        guard response.expectedContentLength <= Self.largestDownload else { refuse(suggestedFilename); completionHandler(nil); return }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Mach5-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let file = folder.appendingPathComponent((suggestedFilename as NSString).lastPathComponent)
        downloads[ObjectIdentifier(download)] = file
        completionHandler(file)
    }

    func downloadDidFinish(_ download: WKDownload) {
        guard let file = downloads.removeValue(forKey: ObjectIdentifier(download)) else { return }
        defer { try? FileManager.default.removeItem(at: file.deletingLastPathComponent()) }
        guard let data = try? Data(contentsOf: file), data.count <= Self.largestDownload else { refuse(file.lastPathComponent); return }
        let name = WebPages.plain(file.lastPathComponent).replacingOccurrences(of: "/", with: "-")
        view.post(PortholeMessage(.download, body: Data(name.utf8)))
        view.post(.downloadData, parts: data)
    }

    func download(_ download: WKDownload, didFailWithError error: Error, resumeData: Data?) {
        guard let file = downloads.removeValue(forKey: ObjectIdentifier(download)) else { return }
        try? FileManager.default.removeItem(at: file.deletingLastPathComponent())
        ask("\(file.lastPathComponent) did not arrive: \(error.localizedDescription)", wantsChoice: false) { _ in }
    }

    private func refuse(_ name: String) { ask("\(name) is larger than 64 MB.", wantsChoice: false) { _ in } }
}
