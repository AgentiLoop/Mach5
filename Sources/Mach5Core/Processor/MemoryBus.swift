import Foundation

public enum EmulationError: Error, CustomStringConvertible {
    case configuration(String)
    case bus(address: UInt32, width: Int, write: Bool)
    case readOnly(UInt32)
    case unsupported(pc: UInt32, instruction: UInt32, reason: String)

    public var description: String {
        switch self {
        case .configuration(let message): return message
        case .bus(let address, let width, let write):
            return "Unmapped/invalid \(write ? "write" : "read")\(width * 8) at \(hex(address))"
        case .readOnly(let address): return "Write to ROM at \(hex(address))"
        case .unsupported(let pc, let instruction, let reason):
            return "Stopped at PC=\(hex(pc)), instruction=\(hex(instruction)): \(reason)"
        }
    }
}

public func hex(_ value: UInt32) -> String { String(format: "0x%08X", value) }

/// Values on this interface are in CPU (big-endian) byte order.
public protocol MemoryMappedDevice: AnyObject {
    func read(offset: UInt32, width: Int) throws -> UInt32
    func write(offset: UInt32, width: Int, value: UInt32) throws
}

public final class MemoryBus {
    /// The boot ROM fills the last mebibyte, where the 750 fetches its reset vector.
    public static let romBase: UInt32 = 0xFFF0_0000
    public static let romSize = 1024 * 1024
    /// RAM contents (copy; use `ramPointer` for fast access).
    public var ram: [UInt8] { Array(UnsafeBufferPointer(start: ramPointer, count: ramSize)) }
    public let ramPointer: UnsafeMutablePointer<UInt8>
    /// Main memory and, right after it, video memory: what is at the processor's addresses from 0 on.
    public let ramSize: Int
    /// With what is only for programs, which an Arm64 processor finds at `moreMemoryBase`. Devices are given places in all of
    /// it, where that follows video memory at once: so 32 bits are enough for them.
    public let memorySize: Int
    public static let moreMemoryBase: UInt64 = 1 << 32
    public let rom: [UInt8]
    /// How the processor keeps numbers in memory, and so the lists and messages it hands to the
    /// devices. Pixels and sounds are bytes in one order for all.
    var isLittleEndian = false
    let romPointer: UnsafeMutablePointer<UInt8>
    public private(set) var writeGeneration: UInt64 = 0
    private var reservationBlock: UInt32?
    private(set) var reservationGeneration: UInt64 = 0

    func reserve(_ address: UInt32) -> UInt64 {
        reservationBlock = address & ~31
        reservationGeneration &+= 1
        return reservationGeneration
    }

    func clearReservation() { reservationBlock = nil }

    @inline(__always)
    private func invalidateReservation(_ address: UInt32, count: Int) {
        guard let block = reservationBlock,
              UInt64(address) < UInt64(block) + 32,
              UInt64(block) < UInt64(address) + UInt64(count) else { return }
        reservationBlock = nil
        reservationGeneration &+= 1
    }
    /// Which parts of memory have been written since `forgetWrittenPages()`: bit k is set
    /// when a 4 KiB page whose number ends in k has been written. It tells work from
    /// waiting without counting anything: a guest decompressing a system file or drawing
    /// writes all over memory and sets most of the bits, while one turning an idle event
    /// loop over writes its stack and a global or two and sets a handful.
    public private(set) var writtenPages: UInt64 = 0

    public func forgetWrittenPages() { writtenPages = 0 }

    /// Device transfers: plain RAM can be copied at once; device accesses retain byte ordering.
    public func readDMA(_ address: UInt32, count: Int) -> [UInt8] {
        if count > 0 && UInt64(address) + UInt64(count) <= UInt64(memorySize) {
            return Array(UnsafeBufferPointer(start: ramPointer + Int(address), count: count))
        }
        return (0..<count).map { UInt8((try? read(address &+ UInt32($0), width: 1)) ?? 0) }
    }

    public func writeDMA(_ address: UInt32, bytes: ArraySlice<UInt8>) {
        let count = bytes.count
        if count > 0 && UInt64(address) + UInt64(count) <= UInt64(memorySize) {
            bytes.withUnsafeBufferPointer { source in
                guard let base = source.baseAddress else { return }
                (ramPointer + Int(address)).update(from: base, count: count)
            }
            writeGeneration &+= UInt64(count)
            invalidateReservation(address, count: count)
            let firstPage = Int(address) >> 12
            let lastPage = (Int(address) + count - 1) >> 12
            for page in firstPage...lastPage { writtenPages |= 1 << UInt64(page & 63); pageVersions[page] &+= 1 }
            return
        }
        for (k, byte) in bytes.enumerated() { try? write(address &+ UInt32(k), width: 1, value: UInt32(byte)) }
    }
    /// Count of (ignored) processor writes into ROM space.
    public private(set) var romWrites: UInt64 = 0
    /// Opt-in bring-up survey: when non-nil, unmapped accesses are counted here
    /// instead of stopping. Reads return all ones (an open-bus survey assumption,
    /// not modeled hardware); writes are discarded. Default nil = strict.
    public var surveyLog: [String: Int]? = nil

    private struct Mapping {
        let base: UInt32
        let size: UInt32
        let device: any MemoryMappedDevice
    }
    private var devices: [Mapping] = []

    public init(ramSize: Int = 64 * 1024 * 1024, moreSize: Int = 0, rom: [UInt8]) throws {
        guard ramSize > 0, ramSize <= 3 << 30 else {
            throw EmulationError.configuration("Memory must be between 1 byte and 3 GiB")
        }
        guard moreSize >= 0, ramSize + moreSize <= 4 << 30 else { throw EmulationError.configuration("A Mach5 has no more than 4 GiB") }
        guard rom.count == Self.romSize else {
            throw EmulationError.configuration("The Mach5 boot ROM is exactly 1 MiB; got \(rom.count) bytes")
        }
        self.ramSize = ramSize
        memorySize = ramSize + moreSize
        // Zeros from the system, which gives this Mac's memory only for the parts that are used.
        guard let memory = mmap(nil, memorySize, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0), memory != MAP_FAILED else { throw EmulationError.configuration("This Mac has no \(memorySize >> 20) MB for the Mach5's memory") }
        ramPointer = memory.assumingMemoryBound(to: UInt8.self)
        pageVersions = .allocate(capacity: (memorySize >> 12) + 1)
        pageVersions.initialize(repeating: 0, count: (memorySize >> 12) + 1)
        self.rom = rom
        // On a page of this Mac's, which a virtual machine wants.
        romPointer = UnsafeMutableRawPointer.allocate(byteCount: rom.count, alignment: Int(getpagesize())).assumingMemoryBound(to: UInt8.self)
        romPointer.initialize(from: rom, count: rom.count)
    }

    /// All of the RAM for the GPU; nil on a Mac without one.
    private(set) lazy var gpuMemory = GuestMemory(ramPointer, memorySize)

    deinit { gpuMemory = nil; munmap(ramPointer, memorySize); romPointer.deallocate(); pageVersions.deallocate() }
    /// One counter per 4 KiB page of RAM, moved by every write into that page, however it
    /// is made (processor stores, DMA, firmware and patches). A compiled block whose page
    /// counter has not moved since its words were last compared need not compare them again.
    /// Code that writes RAM through `ramPointer` must call `touched` for what it wrote.
    public let pageVersions: UnsafeMutablePointer<UInt32>
    /// `count` bytes of RAM from `address` were written outside `write`/`writeDMA`.
    public func touched(_ address: Int, _ count: Int) {
        guard count > 0, address < memorySize else { return }
        let last = (min(memorySize, address + count) - 1) >> 12
        for page in max(0, address) >> 12...last { pageVersions[page] &+= 1 }
    }
    /// Anything in RAM may have been written outside `write`/`writeDMA`.
    public func touchedAll() { touched(0, memorySize) }

    @inline(__always) static func load(_ p: UnsafeMutablePointer<UInt8>, _ width: Int) -> UInt32 {
        switch width {
        case 4: return UInt32(bigEndian: UnsafeRawPointer(p).loadUnaligned(as: UInt32.self))
        case 2: return UInt32(UInt16(bigEndian: UnsafeRawPointer(p).loadUnaligned(as: UInt16.self)))
        default: return UInt32(p.pointee)
        }
    }

    @inline(__always) static func store(_ p: UnsafeMutablePointer<UInt8>, _ width: Int, _ value: UInt32) {
        switch width {
        case 4: UnsafeMutableRawPointer(p).storeBytes(of: value.bigEndian, as: UInt32.self)
        case 2: UnsafeMutableRawPointer(p).storeBytes(of: UInt16(truncatingIfNeeded: value).bigEndian, as: UInt16.self)
        default: p.pointee = UInt8(truncatingIfNeeded: value)
        }
    }

    /// Direct pointer to RAM/ROM backing `address` for `width` bytes, if plain memory.
    @inline(__always) public func memoryPointer(_ address: UInt32, _ width: Int) -> UnsafeMutablePointer<UInt8>? {
        if Int(address) + width <= ramSize { return ramPointer + Int(address) }
        if address >= Self.romBase && UInt64(address) + UInt64(width) <= 0x1_0000_0000 { return romPointer + Int(address - Self.romBase) }
        return nil
    }

    public func map(base: UInt32, size: UInt32, device: any MemoryMappedDevice) throws {
        let start = UInt64(base), end = start + UInt64(size)
        guard size > 0, start >= UInt64(ramSize), end <= UInt64(Self.romBase),
              !devices.contains(where: {
                  start < UInt64($0.base) + UInt64($0.size) && UInt64($0.base) < end
              }) else {
            throw EmulationError.configuration("Overlapping or invalid MMIO mapping at \(hex(base))")
        }
        devices.append(Mapping(base: base, size: size, device: device))
    }

    /// No device is at any address any more. A device knows the bus it reads and writes memory through, and
    /// the bus its devices: whoever made them calls this at its end, or neither would ever be given back.
    public func unmapDevices() { devices.removeAll() }

    private func endAddress(_ address: UInt32, _ width: Int, write: Bool) throws -> UInt64 {
        guard width == 1 || width == 2 || width == 4, UInt64(address) + UInt64(width) <= 0x1_0000_0000 else {
            throw EmulationError.bus(address: address, width: width, write: write)
        }
        return UInt64(address) + UInt64(width)
    }

    /// The mapping the last device access went to. A guest polling a drive's status or a
    /// card's registers comes back to the same device thousands of times in a row, and
    /// searching the list for each one was a large part of the cost of disk transfers.
    private var recent = 0

    /// The mapping that claims `address` for `width` bytes, or nil.
    @inline(__always)
    private func mapping(for address: UInt32, end: UInt64) -> Mapping? {
        if recent < devices.count {
            let candidate = devices[recent]
            if address >= candidate.base && end <= UInt64(candidate.base) + UInt64(candidate.size) { return candidate }
        }
        for index in devices.indices {
            let candidate = devices[index]
            if address >= candidate.base && end <= UInt64(candidate.base) + UInt64(candidate.size) {
                recent = index
                return candidate
            }
        }
        return nil
    }

    @inline(__always)
    public func read(_ address: UInt32, width: Int = 4) throws -> UInt32 {
        if Int(address) + width <= ramSize && (width == 4 || width == 2 || width == 1) { return Self.load(ramPointer + Int(address), width) }
        return try slowRead(address, width: width)
    }

    /// Optional observer of non-RAM accesses (address, width, write, value).
    public var accessHook: ((UInt32, Int, Bool, UInt32) -> Void)?

    func slowRead(_ address: UInt32, width: Int) throws -> UInt32 {
        if let hook = accessHook, address < Self.romBase {
            let value = try slowRead2(address, width: width)
            hook(address, width, false, value)
            return value
        }
        return try slowRead2(address, width: width)
    }

    func slowRead2(_ address: UInt32, width: Int) throws -> UInt32 {
        let end = try endAddress(address, width, write: false)
        if address >= Self.romBase {
            return Self.load(romPointer + Int(address - Self.romBase), width)
        }
        if let mapping = mapping(for: address, end: end) {
            if width > 1 && address & UInt32(width - 1) != 0 {
                // Misaligned device access: the processor bus splits it; model as bytes.
                var value: UInt32 = 0
                for k in 0..<width {
                    value = value << 8 | (try mapping.device.read(offset: address - mapping.base + UInt32(k), width: 1))
                }
                return value
            }
            return try mapping.device.read(offset: address - mapping.base, width: width)
        }
        if surveyLog != nil {
            surveyLog?[EmulationError.bus(address: address, width: width, write: false).description, default: 0] += 1
            return width == 4 ? 0xFFFF_FFFF : (1 << (width * 8)) - 1
        }
        throw EmulationError.bus(address: address, width: width, write: false)
    }

    @inline(__always)
    public func write(_ address: UInt32, width: Int = 4, value: UInt32) throws {
        if Int(address) + width <= ramSize && (width == 4 || width == 2 || width == 1) {
            Self.store(ramPointer + Int(address), width, value)
            pageVersions[Int(address) >> 12] &+= 1
            pageVersions[(Int(address) + width - 1) >> 12] &+= 1
            invalidateReservation(address, count: width)
            writeGeneration &+= 1
            writtenPages |= 1 << UInt64((address >> 12) & 63)
            return
        }
        try slowWrite(address, width: width, value: value)
    }

    /// dcbz on RAM: the 32-byte line at `address` (aligned, wholly in RAM) becomes zero,
    /// with the same bookkeeping as the eight word stores it stands for.
    func zeroLine(_ address: UInt32) {
        (ramPointer + Int(address)).update(repeating: 0, count: 32)
        pageVersions[Int(address) >> 12] &+= 1
        invalidateReservation(address, count: 32)
        writeGeneration &+= 8
        writtenPages |= 1 << UInt64((address >> 12) & 63)
    }

    func slowWrite(_ address: UInt32, width: Int, value: UInt32) throws {
        accessHook?(address, width, true, value)
        writtenPages |= 1 << UInt64((address >> 12) & 63)
        let end = try endAddress(address, width, write: true)
        if address >= Self.romBase { romWrites &+= 1; return } // ROM ignores writes
        if let mapping = mapping(for: address, end: end) {
            invalidateReservation(address, count: width)
            if width > 1 && address & UInt32(width - 1) != 0 {
                for k in 0..<width {
                    try mapping.device.write(offset: address - mapping.base + UInt32(k), width: 1,
                                             value: (value >> UInt32((width - 1 - k) * 8)) & 0xFF)
                }
            } else {
                try mapping.device.write(offset: address - mapping.base, width: width, value: value)
            }
            writeGeneration &+= 1
            return
        }
        if surveyLog != nil {
            surveyLog?[EmulationError.bus(address: address, width: width, write: true).description, default: 0] += 1
            return
        }
        throw EmulationError.bus(address: address, width: width, write: true)
    }
}
