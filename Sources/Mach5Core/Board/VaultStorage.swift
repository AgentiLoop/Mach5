import Foundation

/// Vault: the storage controller. One drive of 4096-byte blocks backed by a host file. The
/// guest names a run of blocks and a place in memory; the controller moves them itself and
/// raises its line when they are there.
public final class VaultStorage: RegisterDevice {
    public static let blockSize = 4096
    enum Command: UInt32 { case read = 1, write = 2, flush = 3 }
    struct Status {
        static let busy: UInt32 = 1, finished: UInt32 = 2, failed: UInt32 = 4
    }
    /// Modelled seek and transfer time, in processor cycles.
    static let cyclesPerCommand = Mach5Computer.coreFrequency / 25_000   // 40 microseconds
    static let cyclesPerBlock = Mach5Computer.coreFrequency / 200_000    // 5 microseconds

    private let bus: MemoryBus
    private var file: FileHandle?
    public private(set) var blockCount: UInt32 = 0
    public private(set) var isReadOnly = false
    private var blockNumber: UInt32 = 0, blocksToTransfer: UInt32 = 0, memoryAddress: UInt32 = 0
    private var status: UInt32 = 0
    private var interruptEnabled = false
    private var commandInProgress: Command?
    private var cyclesUntilFinished = 0
    /// Whether this Mac's disk is used on a thread of its own, while the processors go on: it may take long when others use it too.
    /// Then this is told, on that thread, when a command is done.
    var onDone: (() -> Void)?
    private let queue = HostQueue("Mach5 Vault")
    private let lock = NSLock()
    private var outcome: Result<[UInt8], Error>?    // under the lock, until the computer's thread has taken it
    private(set) var isWorking = false
    public private(set) var blocksRead: UInt64 = 0, blocksWritten: UInt64 = 0

    init(bus: MemoryBus) { self.bus = bus }

    var raisesInterrupt: Bool { interruptEnabled && status & (Status.finished | Status.failed) != 0 }

    func reset() {
        settle()
        status = 0; interruptEnabled = false; commandInProgress = nil
        blockNumber = 0; blocksToTransfer = 0; memoryAddress = 0
    }

    public func attach(image: URL, readOnly: Bool = false) throws {
        let handle = readOnly ? try FileHandle(forReadingFrom: image) : try FileHandle(forUpdating: image)
        // A volume has one user at a time; two would destroy it.
        guard readOnly || flock(handle.fileDescriptor, LOCK_EX | LOCK_NB) == 0 else {
            throw EmulationError.configuration("\(image.lastPathComponent) is in use by another Mach5")
        }
        let length = try handle.seekToEnd()
        guard length >= UInt64(Self.blockSize), length % UInt64(Self.blockSize) == 0, length / UInt64(Self.blockSize) <= UInt64(UInt32.max) else {
            throw EmulationError.configuration("\(image.path) is not a whole number of \(Self.blockSize)-byte blocks")
        }
        reset()
        file = handle
        blockCount = UInt32(length / UInt64(Self.blockSize))
        isReadOnly = readOnly
    }

    /// Pulls the drive out, whatever the guest is doing.
    public func detach() throws {
        let wasBusy = commandInProgress != nil
        reset()
        if wasBusy { status = Status.failed }
        try file?.close()
        file = nil
        blockCount = 0
    }

    override func readRegister(_ offset: UInt32) -> UInt32 {
        switch offset {
        case 0x00: return file == nil ? 0 : 1
        case 0x04: return UInt32(Self.blockSize)
        case 0x08: return blockCount
        case 0x0C: return blockNumber
        case 0x10: return blocksToTransfer
        case 0x14: return memoryAddress
        case 0x1C: return status
        case 0x20: return interruptEnabled ? 1 : 0
        case 0x24: return isReadOnly ? 1 : 0
        default: return 0
        }
    }

    override func writeRegister(_ offset: UInt32, _ value: UInt32) {
        switch offset {
        case 0x0C: if commandInProgress == nil { blockNumber = value }
        case 0x10: if commandInProgress == nil { blocksToTransfer = value }
        case 0x14: if commandInProgress == nil { memoryAddress = value }
        case 0x18: begin(value)
        case 0x1C: status &= ~(value & (Status.finished | Status.failed))
        case 0x20: interruptEnabled = value & 1 != 0
        default: break
        }
    }

    private func begin(_ value: UInt32) {
        guard commandInProgress == nil, let command = Command(rawValue: value) else { status |= Status.failed; return }
        status = Status.busy
        commandInProgress = command
        let transferred = command == .flush ? 0 : min(Int(blocksToTransfer), 1 << 16)
        cyclesUntilFinished = Self.cyclesPerCommand + transferred * Self.cyclesPerBlock
    }

    /// How long until there is something new; a second when nothing is under way.
    var cyclesUntilEvent: Int { commandInProgress == nil || isWorking ? Mach5Computer.coreFrequency : max(0, cyclesUntilFinished) }

    @inline(__always) func advance(_ cycles: Int) {
        guard let command = commandInProgress else { return }
        if isWorking {
            guard let outcome = lock.withLock({ defer { self.outcome = nil }; return self.outcome }) else { return }
            isWorking = false
            finish(command, outcome)
            return
        }
        cyclesUntilFinished -= cycles
        guard cyclesUntilFinished <= 0 else { return }
        let work: () throws -> [UInt8]
        do { work = try prepare(command) } catch { finish(command, .failure(error)); return }
        guard let onDone else { finish(command, Result(catching: work)); return }
        isWorking = true
        queue.async { [self] in
            let result = Result(catching: work)
            lock.withLock { outcome = result }
            onDone()
        }
    }

    /// What is still being done is done, and nobody wants to know.
    private func settle() {
        guard isWorking else { return }
        queue.finish()
        lock.withLock { outcome = nil }
        isWorking = false
    }

    private func finish(_ command: Command, _ outcome: Result<[UInt8], Error>) {
        commandInProgress = nil
        guard case .success(let bytes) = outcome else { status = Status.failed; return }
        if command == .read { bus.writeDMA(memoryAddress, bytes: bytes[...]); blocksRead += UInt64(blocksToTransfer) }
        if command == .write { blocksWritten += UInt64(blocksToTransfer) }
        status = Status.finished
    }

    /// What is to be done with this Mac's file, and only with that; it gives what was read.
    private func prepare(_ command: Command) throws -> () throws -> [UInt8] {
        guard let file else { throw EmulationError.configuration("No drive") }
        if command == .flush { return { try file.synchronize(); return [] } }
        let byteCount = Int(blocksToTransfer) * Self.blockSize, offset = UInt64(blockNumber) * UInt64(Self.blockSize)
        guard blocksToTransfer > 0, UInt64(blockNumber) + UInt64(blocksToTransfer) <= UInt64(blockCount),
              Int(memoryAddress) + byteCount <= bus.memorySize else {
            throw EmulationError.configuration("Transfer outside the drive or memory")
        }
        if command == .read {
            return {
                try file.seek(toOffset: offset)
                guard let data = try file.read(upToCount: byteCount), data.count == byteCount else { throw EmulationError.configuration("Short read") }
                return [UInt8](data)
            }
        }
        guard !isReadOnly else { throw EmulationError.configuration("The drive is read-only") }
        let bytes = Data(bus.readDMA(memoryAddress, count: byteCount))
        return { try file.seek(toOffset: offset); try file.write(contentsOf: bytes); return [] }
    }
}
