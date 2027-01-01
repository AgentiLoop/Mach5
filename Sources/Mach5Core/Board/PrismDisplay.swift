import Foundation
import Mach5Raster

/// Prism: scans a picture out of video memory, carries a hardware pointer image above it, and
/// draws. The guest builds a list of 80-byte commands in memory and names it; the engine
/// runs the list at once (Mach5Raster.c).
public final class PrismDisplay: RegisterDevice {
    public static let framesPerSecond = 60
    static let pointerImageSizes = [32, 64]
    static let commandSize = 80
    static let largestDrawList = 65536
    struct InterruptCause {
        static let frameStart: UInt32 = 1, drawingFinished: UInt32 = 2, apartFinished: UInt32 = 4
    }

    private let bus: MemoryBus
    /// Nil on a Mac without a GPU.
    public private(set) lazy var copier = PictureCopier(bus)
    private var hasCopier = false
    /// After this the GPU does nothing more in the guest's memory, until the next draw list.
    func finishCopies() { if hasCopier { copier?.finish() } }
    /// The sizes the display can have in pixels, and how many pixels wide and high a point should
    /// be drawn at each; by the points there is room for, smallest first. 2560 x 1440 HiDPI is 5120 x 2880. Which one is used is taken up at the
    /// next frame, with the picture's address and row length.
    public private(set) var sizes = [(width: 1024, height: 640, scale: 1), (width: 1280, height: 800, scale: 1), (width: 1440, height: 900, scale: 1),
                                     (width: 1680, height: 1050, scale: 1), (width: 1920, height: 1080, scale: 1), (width: 3840, height: 2160, scale: 2),
                                     (width: 1920, height: 1200, scale: 1), (width: 2560, height: 1440, scale: 1), (width: 5120, height: 2880, scale: 2),
                                     (width: 3840, height: 2160, scale: 1)]
    static let sizeAtPowerOn = 1
    private var sizeNumber = PrismDisplay.sizeAtPowerOn
    static let largestSize = (width: 6016, height: 3384)
    /// The size of the picture on the glass. It outlasts a restart, until the guest shows another.
    public private(set) var width = 1280
    public private(set) var height = 800
    /// Pixels to a point in that picture.
    public private(set) var scale = 1
    private var bytesPerRow: UInt32 = 0, frameBufferAddress: UInt32 = 0, isEnabled = false
    /// The picture being shown: the guest's address and row length, taken up at each frame.
    private var shownAddress: UInt32 = 0, shownBytesPerRow: UInt32 = 0, shownEnabled = false
    private var interruptCauses: UInt32 = 0, enabledCauses: UInt32 = 0
    public private(set) var frameCount: UInt32 = 0
    private var cyclesIntoFrame = 0
    private var pointerX: UInt32 = 0, pointerY: UInt32 = 0, pointerHotSpot: UInt32 = 0
    private var pointerImageAddress: UInt32 = 0, pointerEnabled = false, pointerSize = 32
    private var drawListAddress: UInt32 = 0, drawFailures: UInt32 = 0
    public private(set) var commandsDrawn: UInt64 = 0
    /// For measuring only: what the draw lists cost this Mac, and what whoever shows the picture has to copy of it.
    public struct DrawingMeasure {
        public var frames = 0, lists = 0, seconds = 0.0, processorSeconds = 0.0
        /// Of `seconds`, what was spent waiting until the GPU had done its copies in the guest's memory, the glass's and the large ones of the lists.
        public var glassWaitSeconds = 0.0
        /// By operation, 1 ... 7; 8 is a large copy the GPU did, 0 a command that made no sense.
        public var commands = [Int](repeating: 0, count: 9), pixels = [Int](repeating: 0, count: 9), operationSeconds = [Double](repeating: 0, count: 9)
        /// How often `changedPart` found something new, and how many pixels of the picture that was: all together, and at most.
        public var glassFrames = 0, glassPixels = 0, largestGlassPixels = 0
        public static let operationNames = ["no sense", "Fill", "Copy (CPU)", "Blend", "ScaleBlend", "GradientBlend", "TintCoverage", "SoftShadow", "Copy (GPU)"]
        public init() {}

        /// What has come to it since `before`, in lines to print; the whole picture has `picturePixels`. The most that was
        /// copied to the glass at once is not since then, but since somebody set it to 0.
        public func lines(since before: DrawingMeasure = DrawingMeasure(), picturePixels: Int) -> [String] {
            let guestFrames = Double(max(frames - before.frames, 1)), drawing = (seconds - before.seconds) * 1000, drawingProcessor = (processorSeconds - before.processorSeconds) * 1000
            var lines = [String(format: "%d draw lists, %d commands: %.1f ms inside them, %.1f of that waiting for the GPU's copies, %.1f ms of processor time (%.2f and %.2f ms per guest frame; %.1f and %.1f ms for each second of the guest)",
                                lists - before.lists, zip(commands, before.commands).map(-).reduce(0, +), drawing, (glassWaitSeconds - before.glassWaitSeconds) * 1000, drawingProcessor, drawing / guestFrames, drawingProcessor / guestFrames, drawing / guestFrames * 60, drawingProcessor / guestFrames * 60)]
            for slot in 0..<9 where commands[slot] != before.commands[slot] {
                let count = commands[slot] - before.commands[slot], drawn = pixels[slot] - before.pixels[slot], milliseconds = (operationSeconds[slot] - before.operationSeconds[slot]) * 1000
                lines.append(String(format: "%@ %8d commands %9.2f Mpixels %9.2f ms  %6.2f ns a pixel  %7.0f pixels a command", Self.operationNames[slot].padding(toLength: 14, withPad: " ", startingAt: 0),
                                    count, Double(drawn) / 1e6, milliseconds, milliseconds * 1e6 / Double(max(drawn, 1)), Double(drawn) / Double(count)))
            }
            let copies = glassFrames - before.glassFrames
            lines.append(String(format: "the glass: %d frames with something new, %.2f Mpixels to copy in each on average, %.2f at most (the whole picture is %.2f)",
                                copies, Double(glassPixels - before.glassPixels) / Double(max(copies, 1)) / 1e6, Double(largestGlassPixels) / 1e6, Double(picturePixels) / 1e6))
            return lines
        }
    }
    public var measure = DrawingMeasure()
    /// Whoever shows the picture puts the pointer above it: the picture is then without it.
    public var pointerIsSeparate = false

    /// Where video memory is.
    private let videoMemory: Range<Int>

    init(bus: MemoryBus, videoMemory: Range<Int>) { self.bus = bus; self.videoMemory = videoMemory }

    /// Gives the display one more size, such as that of the screen it is shown on; before the
    /// computer starts. One it has already, or that is smaller than at power-on or too large,
    /// changes nothing. Whether the display has it now.
    @discardableResult
    public func addSize(width: Int, height: Int, scale: Int = 1) -> Bool {
        if sizes.contains(where: { $0.width == width && $0.height == height }) { return true }
        guard scale == 1 || scale == 2, width >= sizes[Self.sizeAtPowerOn].width * scale, height >= sizes[Self.sizeAtPowerOn].height * scale,
              width <= Self.largestSize.width, height <= Self.largestSize.height else { return false }
        let place = sizes.firstIndex { ($0.width / $0.scale, $0.height / $0.scale) > (width / scale, height / scale) } ?? sizes.count
        sizes.insert((width: width, height: height, scale: scale), at: place)
        return true
    }

    /// Large lists of a processor of this Mac's own are drawn on a thread of their own, one after the other, while that one goes on.
    private static let drawQueue = HostQueue("Mach5 Prism")
    private let apartLock = NSLock()
    private var apartStarted: UInt32 = 0, apartFinished: UInt32 = 0, apartTold: UInt32 = 0     // all but the first under the lock
    /// Whether one is being drawn.
    public var isDrawing: Bool { apartLock.withLock { apartFinished != apartStarted } }
    /// Told on that thread when one is done.
    var onDrawn: () -> Void = {}
    private static let largeList = 400_000      // pixels; fewer are drawn in the time it takes to sleep and wake up

    private func drawApart(commandCount: Int) {
        guard let commands = readList(commandCount) else { drawFailures &+= 1; finishApart(); return }
        let pixels = commands.reduce(0) { $0 + max(0, min(Int($1.destinationWidth), Int($1.clipWidth))) * max(0, min(Int($1.destinationHeight), Int($1.clipHeight))) }
        guard bus.isLittleEndian, pixels >= Self.largeList else { apartLock.withLock { apartStarted &+= 1 }; draw(commands); finishApart(); return }
        apartLock.withLock { apartStarted &+= 1 }
        Self.drawQueue.async { [self] in
            draw(commands)
            finishCopies()      // the guest may change what they are of now
            finishApart()
            onDrawn()
        }
    }
    private func finishApart() { apartLock.withLock { apartFinished &+= 1 } }

    var raisesInterrupt: Bool { interruptCauses & enabledCauses != 0 }

    func reset() {
        sizeNumber = Self.sizeAtPowerOn
        bytesPerRow = 0; frameBufferAddress = 0; isEnabled = false
        shownAddress = 0; shownBytesPerRow = 0; shownEnabled = false
        interruptCauses = 0; enabledCauses = 0; cyclesIntoFrame = 0; frameCount = 0
        pointerEnabled = false; pointerImageAddress = 0; pointerHotSpot = 0; pointerX = 0; pointerY = 0; pointerSize = 32
        drawListAddress = 0; drawFailures = 0
        Self.drawQueue.finish()
        apartLock.withLock { apartStarted = 0; apartFinished = 0; apartTold = 0 }
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return UInt32(sizes[sizeNumber].width)
        case 0x04: return UInt32(sizes[sizeNumber].height)
        case 0x08: return bytesPerRow
        case 0x0C: return frameBufferAddress
        case 0x10: return isEnabled ? 1 : 0
        case 0x14: return interruptCauses
        case 0x18: return enabledCauses
        case 0x1C: return frameCount
        case 0x20: return pointerX
        case 0x24: return pointerY
        case 0x28: return pointerHotSpot
        case 0x2C: return pointerImageAddress
        case 0x30: return pointerEnabled ? 1 : 0
        case 0x3C: return UInt32(pointerSize)
        case 0x40: return drawListAddress
        case 0x48: return drawFailures
        case 0x4C: return UInt32(videoMemory.lowerBound)
        case 0x50: return UInt32(videoMemory.count)
        case 0x54: return apartLock.withLock { apartFinished }
        case 0x34: return UInt32(sizeNumber)
        case 0x38: return UInt32(sizes.count)
        case 0x80..<0x100:
            let number = Int(offset - 0x80) / 4
            return number < sizes.count ? UInt32((sizes[number].scale - 1) << 31 | sizes[number].width << 16 | sizes[number].height) : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x08: bytesPerRow = value
        case 0x0C: frameBufferAddress = value
        case 0x10: isEnabled = value & 1 != 0
        case 0x14: interruptCauses &= ~value
        case 0x18: enabledCauses = value
        case 0x20: pointerX = value
        case 0x24: pointerY = value
        case 0x28: pointerHotSpot = value
        case 0x2C:
            pointerImageAddress = value
            bus.touched(Int(value), pointerSize * pointerSize * 4)      // a processor of the Mac's own wrote it unseen
        case 0x30: pointerEnabled = value & 1 != 0
        case 0x34: if Int(value) < sizes.count { sizeNumber = Int(value) }
        case 0x3C: if Self.pointerImageSizes.contains(Int(value)) { pointerSize = Int(value) }
        case 0x40: drawListAddress = value
        case 0x44: draw(commandCount: Int(value))
        case 0x54: drawApart(commandCount: Int(value))
        default: break
        }
    }

    var cyclesUntilEvent: Int { max(0, Mach5Computer.coreFrequency / Self.framesPerSecond - cyclesIntoFrame) }

    @inline(__always) func advance(_ cycles: Int) {
        if apartLock.withLock({ defer { apartTold = apartFinished }; return apartTold != apartFinished }) { interruptCauses |= InterruptCause.apartFinished }
        cyclesIntoFrame += cycles
        let cyclesPerFrame = Mach5Computer.coreFrequency / Self.framesPerSecond
        guard cyclesIntoFrame >= cyclesPerFrame else { return }
        let frames = cyclesIntoFrame / cyclesPerFrame
        cyclesIntoFrame -= frames * cyclesPerFrame
        frameCount &+= UInt32(truncatingIfNeeded: frames)
        measure.frames += frames
        shownAddress = frameBufferAddress; shownBytesPerRow = bytesPerRow; shownEnabled = isEnabled
        if isEnabled { (width, height, scale) = sizes[sizeNumber] }
        interruptCauses |= InterruptCause.frameStart
    }

    private func draw(commandCount: Int) {
        defer { interruptCauses |= InterruptCause.drawingFinished }
        guard commandCount > 0 else { return }
        guard let commands = readList(commandCount) else { drawFailures &+= 1; return }
        draw(commands)
    }

    /// The list that the guest has made. Nil: it is not all there.
    private func readList(_ commandCount: Int) -> [PrismCommand]? {
        guard commandCount >= 0, commandCount <= Self.largestDrawList, drawListAddress & 3 == 0,
              Int(drawListAddress) + commandCount * Self.commandSize <= bus.memorySize else { return nil }
        let isLittleEndian = bus.isLittleEndian
        return (0..<commandCount).map { index in
            let words = UnsafeRawPointer(bus.ramPointer + Int(drawListAddress) + index * Self.commandSize)
            func word(_ number: Int) -> UInt32 {
                let stored = words.loadUnaligned(fromByteOffset: number * 4, as: UInt32.self)
                return isLittleEndian ? UInt32(littleEndian: stored) : UInt32(bigEndian: stored)
            }
            /// Two signed 16-bit numbers in the place of one word.
            func pair(_ number: Int) -> (Int32, Int32) {
                let value = Int32(bitPattern: word(number)), upper = value >> 16, lower = Int32(Int16(truncatingIfNeeded: value))
                return isLittleEndian ? (lower, upper) : (upper, lower)
            }
            var command = PrismCommand()
            command.operation = word(0)
            command.destinationAddress = word(1); command.destinationBytesPerRow = word(2)
            (command.destinationX, command.destinationY) = pair(3)
            (command.destinationWidth, command.destinationHeight) = pair(4)
            command.sourceAddress = word(5); command.sourceBytesPerRow = word(6)
            (command.sourceX, command.sourceY) = pair(7)
            (command.sourceWidth, command.sourceHeight) = pair(8)
            command.firstColor = word(9); command.secondColor = word(10)
            command.opacity = word(11); command.cornerRadius = word(12)
            (command.clipX, command.clipY) = pair(13)
            (command.clipWidth, command.clipHeight) = pair(14)
            return command
        }
    }

    private func draw(_ commands: [PrismCommand]) {
        let listStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), processorStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)
        defer {
            measure.lists += 1
            measure.seconds += Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - listStart) / 1e9
            measure.processorSeconds += Double(clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processorStart) / 1e9
        }
        for var command in commands {
            var firstChangedByte = 0, changedByteCount = 0
            var commandStart = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)
            let seenWidth = min(Int(command.destinationX) + Int(command.destinationWidth), Int(command.clipX) + Int(command.clipWidth)) - max(Int(command.destinationX), Int(command.clipX), 0)
            let seenHeight = min(Int(command.destinationY) + Int(command.destinationHeight), Int(command.clipY) + Int(command.clipHeight)) - max(Int(command.destinationY), Int(command.clipY), 0)
            let seenPixels = max(0, seenWidth) * max(0, seenHeight)
            func note(_ slot: Int) {
                measure.commands[slot] += 1; measure.pixels[slot] += seenPixels
                measure.operationSeconds[slot] += Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - commandStart) / 1e9
            }
            if copyLarge(command) { note(8); continue }
            if hasCopier && seenPixels > 0 { // the GPU's copies there, and the glass taking the picture, come first
                let first = Int(command.destinationAddress) + max(0, Int(command.destinationY), Int(command.clipY)) * Int(command.destinationBytesPerRow), from = Int(command.sourceAddress) + max(0, Int(command.sourceY)) * Int(command.sourceBytesPerRow)
                copier?.finish(reading: from..<from + max(0, Int(command.sourceHeight)) * Int(command.sourceBytesPerRow), writing: first..<first + seenHeight * Int(command.destinationBytesPerRow))
                let waitEnd = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)
                measure.glassWaitSeconds += Double(waitEnd - commandStart) / 1e9
                commandStart = waitEnd
            }
            if prismExecute(bus.ramPointer, bus.memorySize, &command, &firstChangedByte, &changedByteCount) == 0 { drawFailures &+= 1 }
            note(command.operation >= 1 && command.operation <= 7 ? Int(command.operation) : 0)
            noteChange(from: firstChangedByte, byteCount: changedByteCount, bytesPerRow: Int(command.destinationBytesPerRow))
        }
        commandsDrawn &+= UInt64(commands.count)
    }

    private static let largeCopy = 700_000      // pixels; the GPU's answer takes as long as fewer do here

    /// A large plain copy, as of something that moves in a window, is the GPU's work. False: it is not one of those.
    private func copyLarge(_ command: PrismCommand) -> Bool {
        guard command.operation == PrismOperationCopy.rawValue else { return false }
        let left = max(Int(command.destinationX), Int(command.clipX)), top = max(Int(command.destinationY), Int(command.clipY))
        let right = min(Int(command.destinationX) + Int(command.destinationWidth), Int(command.clipX) + Int(command.clipWidth), Int(command.destinationBytesPerRow) / 4)
        let bottom = min(Int(command.destinationY) + Int(command.destinationHeight), Int(command.clipY) + Int(command.clipHeight))
        let width = right - left, height = bottom - top
        guard left >= 0, top >= 0, width > 0, height > 0, width * height >= Self.largeCopy else { return false }
        let column = Int(command.sourceX) + left - Int(command.destinationX), row = Int(command.sourceY) + top - Int(command.destinationY), sourceBytes = Int(command.sourceBytesPerRow), bytesPerRow = Int(command.destinationBytesPerRow)
        guard column >= 0, row >= 0, (column + width) * 4 <= sourceBytes else { return false }
        let source = Int(command.sourceAddress) + row * sourceBytes + column * 4, sourceEnd = source + (height - 1) * sourceBytes + width * 4
        let first = Int(command.destinationAddress) + top * bytesPerRow + left * 4, end = first + (height - 1) * bytesPerRow + width * 4
        guard sourceEnd <= bus.memorySize, end <= bus.memorySize, sourceEnd <= first || end <= source, let copier else { return false }
        hasCopier = true
        guard copier.copy(from: source, bytesPerRow: sourceBytes, to: Int(command.destinationAddress), bytesPerRow: bytesPerRow, x: left, y: top, width: width, height: height) else { return false }
        noteChange(from: first, byteCount: end - first, bytesPerRow: bytesPerRow)
        return true
    }

    /// Of a narrow part only what is in it, so that what is beside it is not copied again.
    private func noteChange(from start: Int, byteCount: Int, bytesPerRow: Int) {
        guard bytesPerRow > 0, byteCount > bytesPerRow else { bus.touched(start, byteCount); return }
        let rowCount = (byteCount + bytesPerRow - 1) / bytesPerRow, rowBytes = byteCount - (rowCount - 1) * bytesPerRow
        guard bytesPerRow - rowBytes > 8192 else { bus.touched(start, byteCount); return }
        for row in 0..<rowCount { bus.touched(start + row * bytesPerRow, rowBytes) }
    }

    /// Everything the picture on the glass depends on: while this stays the same, so does it.
    public struct PictureState: Equatable {
        fileprivate var registers: [UInt32]
        /// All the writes there have been to the memory it is in.
        fileprivate var writeCount: UInt64
    }

    public var pictureState: PictureState {
        var writeCount: UInt64 = 0
        func countWrites(from address: UInt32, byteCount: Int) {
            guard byteCount > 0, Int(address) + byteCount <= bus.memorySize else { return }
            for page in Int(address) >> 12...(Int(address) + byteCount - 1) >> 12 { writeCount &+= UInt64(bus.pageVersions[page]) }
        }
        if shownEnabled { countWrites(from: shownAddress, byteCount: Int(shownBytesPerRow) * height) }
        let hasPointer = pointerEnabled && !pointerIsSeparate
        if hasPointer { countWrites(from: pointerImageAddress, byteCount: pointerSize * pointerSize * 4) }
        return PictureState(registers: [shownAddress, shownBytesPerRow, shownEnabled ? 1 : 0, UInt32(width), UInt32(height)] +
                                       (hasPointer ? [pointerX, pointerY, pointerHotSpot, pointerImageAddress, UInt32(pointerSize)] : []), writeCount: writeCount)
    }

    /// The pointer by itself: where its image's corner is on the glass, in pixels.
    public struct Pointer: Equatable {
        public var left = 0, top = 0, size = 0
        /// Changes with every new image.
        public var imageVersion: UInt64 = 0
    }

    /// Nil while there is none to see.
    public var pointer: Pointer? {
        let byteCount = pointerSize * pointerSize * 4
        guard pointerEnabled, shownEnabled, Int(pointerImageAddress) + byteCount <= bus.memorySize else { return nil }
        let writeCount = (Int(pointerImageAddress) >> 12...(Int(pointerImageAddress) + byteCount - 1) >> 12).reduce(UInt64(0)) { $0 &+ UInt64(bus.pageVersions[$1]) }
        return Pointer(left: Int(Int32(bitPattern: pointerX)) - Int(pointerHotSpot >> 16), top: Int(Int32(bitPattern: pointerY)) - Int(pointerHotSpot & 0xFFFF),
                       size: pointerSize, imageVersion: UInt64(pointerImageAddress) << 32 &+ writeCount)
    }

    /// Rows of alpha, red, green and blue, already multiplied by alpha.
    public var pointerImage: Data { Data(bytes: bus.ramPointer + Int(pointerImageAddress), count: pointerSize * pointerSize * 4) }

    /// What a copy of the picture was made of, so that the next one into the same place takes only what has changed.
    public final class CopiedPicture {
        fileprivate var address = -1, byteCount = 0, versions: [UInt32] = []
        public init() {}
    }

    /// The rectangle that has changed since then, for whoever copies it from the guest's memory: from there on it counts as
    /// copied. Nil if the picture is not one that can be taken from there as it is; then `copyPicture(into:)` has to do it.
    public func changedPart(since copied: CopiedPicture) -> (address: Int, bytesPerRow: Int, x: Int, y: Int, width: Int, height: Int)? {
        let address = Int(shownAddress), rowBytes = width * 4, byteCount = rowBytes * height
        guard shownEnabled, Int(shownBytesPerRow) == rowBytes, address & 4095 == 0, address + byteCount <= bus.memorySize, !pointerEnabled || pointerIsSeparate, copier != nil else { copied.address = -1; return nil }
        hasCopier = true
        let versions = bus.pageVersions + (address >> 12), pageCount = (byteCount + 4095) >> 12
        func noteCopy(_ pixels: Int) { measure.glassFrames += 1; measure.glassPixels += pixels; measure.largestGlassPixels = max(measure.largestGlassPixels, pixels) }
        if copied.address != address || copied.byteCount != byteCount {
            copied.address = address; copied.byteCount = byteCount
            copied.versions = Array(UnsafeBufferPointer(start: versions, count: pageCount))
            noteCopy(width * height)
            return (address, rowBytes, 0, 0, width, height)
        }
        var left = rowBytes, right = 0, top = height, bottom = 0
        copied.versions.withUnsafeMutableBufferPointer { known in
            for page in 0..<pageCount where known[page] != versions[page] {
                known[page] = versions[page]
                let start = page << 12, end = min(start + 4096, byteCount), row = start / rowBytes, last = (end - 1) / rowBytes
                top = min(top, row); bottom = max(bottom, last + 1)
                if row == last { left = min(left, start - row * rowBytes); right = max(right, end - row * rowBytes) } else { left = 0; right = rowBytes }
            }
        }
        guard top < bottom else { return (address, rowBytes, 0, 0, 0, 0) }
        noteCopy((right - left) / 4 * (bottom - top))
        return (address, rowBytes, left / 4, top, (right - left) / 4, bottom - top)
    }

    /// The same as `copyPicture(into:)` for memory that still has what was copied there with `copied`.
    public func copyPicture(into picture: UnsafeMutablePointer<UInt8>, since copied: CopiedPicture) {
        Self.drawQueue.finish()
        finishCopies()
        let address = Int(shownAddress), byteCount = width * 4 * height
        guard shownEnabled, Int(shownBytesPerRow) == width * 4, address & 4095 == 0, address + byteCount <= bus.memorySize, !pointerEnabled || pointerIsSeparate else {
            copied.address = -1
            copyPicture(into: picture)
            return
        }
        let firstPage = address >> 12, pageCount = (byteCount + 4095) >> 12, isKnown = copied.address == address && copied.byteCount == byteCount
        if !isKnown { copied.address = address; copied.byteCount = byteCount; copied.versions = [UInt32](repeating: 0, count: pageCount) }
        let source = bus.ramPointer + address, versions = bus.pageVersions + firstPage
        copied.versions.withUnsafeMutableBufferPointer { buffer in
            var changedCount = isKnown ? 0 : pageCount
            if isKnown { for page in 0..<pageCount where buffer[page] != versions[page] { changedCount += 1 } }
            if changedCount == 0 { return }
            let bandCount = changedCount > 16 << 8 ? 8 : 1      // to wake others takes longer than to copy a few MB
            nonisolated(unsafe) let known = buffer.baseAddress!, picture = picture
            DispatchQueue.concurrentPerform(iterations: bandCount) { band in
                var page = pageCount * band / bandCount
                let end = pageCount * (band + 1) / bandCount
                while page < end {
                    if isKnown && known[page] == versions[page] { page += 1; continue }
                    let first = page
                    while page < end && !(isKnown && known[page] == versions[page]) { known[page] = versions[page]; page += 1 }
                    let start = first << 12
                    (picture + start).update(from: source + start, count: min(page << 12, byteCount) - start)
                }
            }
        }
    }

    /// Copies the picture on the glass, with the pointer unless that is separate, as rows of width × 4 bytes in
    /// x, red, green, blue order. Black when the display is off or points outside memory.
    public func copyPicture(into picture: UnsafeMutablePointer<UInt8>) {
        Self.drawQueue.finish()
        if hasCopier { copier?.finish() }
        let rowBytes = width * 4
        guard shownEnabled, Int(shownBytesPerRow) >= rowBytes,
              Int(shownAddress) + Int(shownBytesPerRow) * (height - 1) + rowBytes <= bus.memorySize else {
            picture.update(repeating: 0, count: rowBytes * height)
            return
        }
        // A fine picture is 60 MB: several of this Mac's processors copy a band of rows each.
        let source = bus.ramPointer + Int(shownAddress), sourceRowBytes = Int(shownBytesPerRow), rows = height
        let bandCount = rowBytes * rows > 16 << 20 ? 8 : 1
        DispatchQueue.concurrentPerform(iterations: bandCount) { band in
            for row in rows * band / bandCount..<rows * (band + 1) / bandCount { (picture + row * rowBytes).update(from: source + row * sourceRowBytes, count: rowBytes) }
        }
        let size = pointerSize
        guard pointerEnabled, !pointerIsSeparate, Int(pointerImageAddress) + size * size * 4 <= bus.memorySize else { return }
        let left = Int(Int32(bitPattern: pointerX)) - Int(pointerHotSpot >> 16)
        let top = Int(Int32(bitPattern: pointerY)) - Int(pointerHotSpot & 0xFFFF)
        for row in 0..<size where top + row >= 0 && top + row < height {
            for column in 0..<size where left + column >= 0 && left + column < width {
                let source = bus.ramPointer + Int(pointerImageAddress) + (row * size + column) * 4
                let remaining = 255 - Int(source[0])
                if remaining == 255 { continue }
                let destination = picture + (top + row) * rowBytes + (left + column) * 4
                for channel in 1...3 {
                    destination[channel] = UInt8(clamping: Int(source[channel]) + Int(destination[channel]) * remaining / 255)
                }
            }
        }
    }
}
