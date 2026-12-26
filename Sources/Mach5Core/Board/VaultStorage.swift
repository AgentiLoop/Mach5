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
    public private(set) var blocksRead: UInt64 = 0, blocksWritten: UInt64 = 0

    init(bus: MemoryBus) { self.bus = bus }

    var raisesInterrupt: Bool { interruptEnabled && status & (Status.finished | Status.failed) != 0 }

    func reset() {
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
        file = handle
        blockCount = UInt32(length / UInt64(Self.blockSize))
        isReadOnly = readOnly
    }

    /// Pulls the drive out, whatever the guest is doing.
    public func detach() throws {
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
        case 0x0C: blockNumber = value
        case 0x10: blocksToTransfer = value
        case 0x14: memoryAddress = value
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
    var cyclesUntilEvent: Int { commandInProgress == nil ? Mach5Computer.coreFrequency : max(0, cyclesUntilFinished) }

    @inline(__always) func advance(_ cycles: Int) {
        guard let command = commandInProgress else { return }
        cyclesUntilFinished -= cycles
        if cyclesUntilFinished <= 0 { finish(command) }
    }

    private func finish(_ command: Command) {
        commandInProgress = nil
        status = (try? perform(command)) == nil ? Status.failed : Status.finished
    }

    private func perform(_ command: Command) throws {
        guard let file else { throw EmulationError.configuration("No drive") }
        if command == .flush { try file.synchronize(); return }
        let byteCount = Int(blocksToTransfer) * Self.blockSize
        guard blocksToTransfer > 0, UInt64(blockNumber) + UInt64(blocksToTransfer) <= UInt64(blockCount),
              Int(memoryAddress) + byteCount <= bus.memorySize else {
            throw EmulationError.configuration("Transfer outside the drive or memory")
        }
        try file.seek(toOffset: UInt64(blockNumber) * UInt64(Self.blockSize))
        if command == .read {
            guard let data = try file.read(upToCount: byteCount), data.count == byteCount else {
                throw EmulationError.configuration("Short read")
            }
            bus.writeDMA(memoryAddress, bytes: [UInt8](data)[...])
            blocksRead += UInt64(blocksToTransfer)
        } else {
            guard !isReadOnly else { throw EmulationError.configuration("The drive is read-only") }
            try file.write(contentsOf: Data(bus.readDMA(memoryAddress, count: byteCount)))
            blocksWritten += UInt64(blocksToTransfer)
        }
    }
}
