import AppKit
import WebKit

/// What shows the Mach5's display on this Mac. Pages go into it, over X51's picture of them.
public protocol PageGlass: NSView {
    /// In the display's pixels.
    var pictureSize: NSSize { get }
    func show(_ pane: PagePane)
}

/// The web view of a page. In a glass it takes no events of its own accord: the keyboard and
/// the mouse are X51's, which hands on what is meant for the page.
final class PageView: WKWebView {
    /// The keys handed to it. One the page has no use for comes back as an event of the application.
    private static let passedKeys = NSHashTable<NSEvent>(options: [.weakMemory, .objectPointerPersonality])
    static func hasPassed(_ event: NSEvent) -> Bool { passedKeys.contains(event) }

    func pass(key event: NSEvent) {
        Self.passedKeys.add(event)
        if event.type == .keyDown { super.keyDown(with: event) } else { super.keyUp(with: event) }
    }

    override func keyDown(with event: NSEvent) { if !Self.hasPassed(event) { nextResponder?.keyDown(with: event) } }
    override func keyUp(with event: NSEvent) { if !Self.hasPassed(event) { nextResponder?.keyUp(with: event) } }
    override func performKeyEquivalent(with event: NSEvent) -> Bool { false }
    override func addTrackingArea(_ trackingArea: NSTrackingArea) {}    // or it would follow the mouse, and change its cursor
}

/// A page in the glass, exactly where X51's window has it, and only where nothing is in front
/// of it there. Places are in the display's pixels from the top left.
public final class PagePane: NSView {
    let web: PageView
    /// Of the page, in points, and the display's pixels to one of them.
    private var pageWidth = 0, pageHeight = 0, scale = 1
    private var place = CGPoint.zero, cornerRadius = 0.0
    private(set) var inSight: [CGRect] = []     // in the page
    /// Nothing of the page is hidden, so that X51's own picture of it is hardly seen.
    private(set) var isWhole = false
    private static let fadeSeconds = 0.3
    /// At a new size WebKit shows bare background until it has drawn the page again. Until then
    /// the pane is out of the way, and X51's picture of the page is what is seen.
    private(set) var isCatchingUp = false
    private var hasAppeared = false, sizeChanges = 0
    private static let longestCatchUp = 2.0     // seconds, for a page that is busy

    init(_ web: PageView) {
        self.web = web
        super.init(frame: .zero)
        wantsLayer = true
        layer?.masksToBounds = true
        layer?.backgroundColor = CGColor(gray: 0, alpha: 1)
        web.alphaValue = 0
        layer?.maskedCorners = [.layerMinXMinYCorner, .layerMaxXMinYCorner]
        layer?.mask = CAShapeLayer()
        addSubview(web)
    }
    required init?(coder: NSCoder) { fatalError("PagePane is made in code") }

    /// This Mac's points to one of the page's.
    var zoom: Double { Double(scale) * unit }
    private var unit: Double {
        guard let glass = superview as? PageGlass, glass.pictureSize.width > 0, glass.bounds.width > 0 else { return 1 }
        return glass.bounds.width / glass.pictureSize.width
    }

    func setSize(width: Int, height: Int, scale: Int) {
        (pageWidth, pageHeight, self.scale) = (width, height, scale)
        arrange()
    }

    func setPlace(_ place: CGPoint, inSight: [CGRect], isWhole: Bool, cornerRadius: Double) {
        (self.place, self.inSight, self.isWhole, self.cornerRadius) = (place, inSight, isWhole, cornerRadius)
        arrange()
    }

    /// Also for when the glass has another size.
    public func arrange() {
        guard let superview else { return }
        let unit = unit, size = NSSize(width: Double(pageWidth) * zoom, height: Double(pageHeight) * zoom), path = CGMutablePath()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        frame = NSRect(x: place.x * unit, y: superview.bounds.height - place.y * unit - size.height, width: size.width, height: size.height)
        if abs(web.pageZoom - zoom) > 0.0005 { web.pageZoom = zoom }
        if web.frame != bounds { web.frame = bounds; if hasAppeared { catchUp() } }
        for part in isCatchingUp ? [] : inSight { path.addRect(CGRect(x: part.minX * unit, y: size.height - part.maxY * unit, width: part.width * unit, height: part.height * unit)) }
        (layer?.mask as? CAShapeLayer)?.path = path
        layer?.cornerRadius = cornerRadius * unit
        CATransaction.commit()
    }

    private func catchUp() {
        sizeChanges += 1
        isCatchingUp = true
        let change = sizeChanges
        let finish = { [weak self] in
            guard let self, isCatchingUp, change == sizeChanges else { return }
            isCatchingUp = false
            arrange()
        }
        web.callAsyncJavaScript(PageScripts.drawnAtSize, arguments: ["width": pageWidth, "scale": zoom * (window?.backingScaleFactor ?? 1)], in: nil, in: .defaultClient) { [weak self] _ in
            guard let self, change == sizeChanges else { return }
            // A snapshot waits until what has been drawn is on the screen.
            let corner = WKSnapshotConfiguration()
            corner.rect = CGRect(x: 0, y: 0, width: 1, height: 1)
            web.takeSnapshot(with: corner) { _, _ in finish() }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.longestCatchUp, execute: finish)
    }

    /// The page is black until this brings it up.
    func fadeIn(_ whenDone: @escaping () -> Void) {
        NSAnimationContext.runAnimationGroup({ context in
            context.duration = Self.fadeSeconds
            web.animator().alphaValue = 1
        }, completionHandler: { [weak self] in self?.hasAppeared = true; whenDone() })
    }

    /// Whether the page itself is what is seen at a place in the glass.
    public func isSeen(at point: NSPoint) -> Bool {
        let inPane = CGPoint(x: (point.x - frame.minX) / unit, y: (frame.maxY - point.y) / unit)
        return inSight.contains { $0.contains(inPane) }
    }

    /// Straight from the trackpad, which is finer than the lines X51 counts in.
    public func scroll(_ event: NSEvent) { web.scrollWheel(with: event) }

    public var hasKeys: Bool { window?.firstResponder === web }

    func close() {
        let glass = superview, window = window, hasKeys = hasKeys
        removeFromSuperview()
        if hasKeys { window?.makeFirstResponder(glass) }
    }

    /// What is left of a rectangle without some others.
    static func parts(of whole: CGRect, without covers: [CGRect]) -> [CGRect] {
        covers.reduce([whole]) { parts, cover in
            parts.flatMap { part -> [CGRect] in
                let hidden = part.intersection(cover)
                if hidden.isEmpty { return [part] }
                return [CGRect(x: part.minX, y: part.minY, width: part.width, height: hidden.minY - part.minY),
                        CGRect(x: part.minX, y: hidden.maxY, width: part.width, height: part.maxY - hidden.maxY),
                        CGRect(x: part.minX, y: hidden.minY, width: hidden.minX - part.minX, height: hidden.height),
                        CGRect(x: hidden.maxX, y: hidden.minY, width: part.maxX - hidden.maxX, height: hidden.height)].filter { !$0.isEmpty }
            }
        }
    }
}
