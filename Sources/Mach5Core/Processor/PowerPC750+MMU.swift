/// PowerPC 32-bit MMU: block address translation then segmented hashed page
/// tables, with referenced/changed updates and key/PP protection.
/// Reference: MPCFPE32B chapter 7 (sections 7.4 BAT, 7.5–7.6 page tables).
extension PowerPC750 {
    enum AccessKind { case fetch, read, write }

    @inline(__always)
    func fetch(_ address: UInt32) throws -> UInt32 {
        if address & ~0xFFF == fetchPage, let base = fetchBase {
            return UInt32(bigEndian: UnsafeRawPointer(base + Int(address & 0xFFF)).load(as: UInt32.self))
        }
        if address & 3 != 0 { throw PPCInterrupt.program(0x80000) }
        let physical = try translate(address, kind: .fetch)
        if let pointer = bus.memoryPointer(physical & ~0xFFF, 0x1000) {
            fetchPage = address & ~0xFFF
            fetchBase = pointer
        }
        return try bus.read(physical)
    }

    /// Public diagnostic fetch at the current PC (no exception delivery).
    public func fetchInstruction() throws -> UInt32 {
        do { return try fetch(pc) } catch is PPCInterrupt {
            throw stop(0, "Instruction fetch at \(hex(pc)) would raise ISI")
        }
    }

    @inline(__always)
    func load(_ ea: UInt32, _ width: Int) throws -> UInt32 {
        if width > 1 && (ea & 0xFFF) > UInt32(0x1000 - width) {
            // With translation off, a page boundary does not split plain RAM.
            if msr & Self.msrDR == 0, UInt64(ea) + UInt64(width) <= UInt64(bus.ramSize) {
                return MemoryBus.load(bus.ramPointer + Int(ea), width)
            }
            var value: UInt32 = 0
            for k in 0..<width { value = value << 8 | (try bus.read(translate(ea &+ UInt32(k), kind: .read), width: 1)) }
            return value
        }
        let physical = try translate(ea, kind: .read)
        let value = try bus.read(physical, width: width)
        return value
    }

    @inline(__always)
    func store(_ ea: UInt32, _ width: Int, _ value: UInt32) throws {
        if width > 1 && (ea & 0xFFF) > UInt32(0x1000 - width) {
            // Translate every byte first so a fault leaves memory unchanged.
            let first = try translate(ea, kind: .write)
            let second = try translate(ea &+ 1, kind: .write)
            if width == 2 {
                try bus.write(first, width: 1, value: value >> 8)
                try bus.write(second, width: 1, value: value)
            } else {
                let third = try translate(ea &+ 2, kind: .write)
                let fourth = try translate(ea &+ 3, kind: .write)
                try bus.write(first, width: 1, value: value >> 24)
                try bus.write(second, width: 1, value: value >> 16)
                try bus.write(third, width: 1, value: value >> 8)
                try bus.write(fourth, width: 1, value: value)
            }
            return
        }
        try bus.write(translate(ea, kind: .write), width: width, value: truncate(value, width))
    }

    @inline(__always) private func truncate(_ value: UInt32, _ width: Int) -> UInt32 {
        width == 4 ? value : value & ((1 << UInt32(width * 8)) - 1)
    }

    @inline(__always)
    func translate(_ ea: UInt32, kind: AccessKind) throws -> UInt32 {
        let enabled = kind == .fetch ? msr & Self.msrIR != 0 : msr & Self.msrDR != 0
        guard enabled else { return ea }
        let page = ea >> 12
        let tag = page | (msr & Self.msrPR != 0 ? 0x10_0000 : 0) | 0x20_0000
        let index = Int(page) & (Self.tlbSize - 1)
        switch kind {
        case .fetch: if iTag[index] == tag { return iPhys[index] | (ea & 0xFFF) }
        case .read: if rTag[index] == tag { return rPhys[index] | (ea & 0xFFF) }
        case .write: if wTag[index] == tag { return wPhys[index] | (ea & 0xFFF) }
        }
        let physical = try walk(ea, kind: kind)
        switch kind {
        case .fetch: iTag[index] = tag; iPhys[index] = physical & ~0xFFF
        case .read: rTag[index] = tag; rPhys[index] = physical & ~0xFFF
        case .write: wTag[index] = tag; wPhys[index] = physical & ~0xFFF
        }
        return physical
    }

    private func fault(_ ea: UInt32, _ kind: AccessKind, _ bits: UInt32) -> PPCInterrupt {
        kind == .fetch ? .isi(bits) : .dsi(dar: ea, dsisr: bits | (kind == .write ? 0x0200_0000 : 0))
    }

    /// `update: false` (diagnostics) leaves the referenced/changed bits alone.
    func walk(_ ea: UInt32, kind: AccessKind, update: Bool = true) throws -> UInt32 {
        let user = msr & Self.msrPR != 0
        let write = kind == .write
        let bats = kind == .fetch ? ibat : dbat
        for n in 0..<4 {
            let upper = bats[n * 2], lower = bats[n * 2 + 1]
            guard upper & (user ? 1 : 2) != 0 else { continue }
            let blockMask = ~(((upper >> 2) & 0x7FF) << 17) & 0xFFFE_0000
            guard ea & blockMask == upper & blockMask else { continue }
            let pp = lower & 3
            if pp == 0 || (write && pp != 2) { throw fault(ea, kind, 0x0800_0000) }
            return (lower & blockMask) | (ea & ~blockMask)
        }
        let segment = segments[Int(ea >> 28)]
        if segment & 0x8000_0000 != 0 {
            throw fault(ea, kind, kind == .fetch ? 0x1000_0000 : 0x0400_0000) // direct-store segment
        }
        if kind == .fetch && segment & 0x1000_0000 != 0 { throw fault(ea, kind, 0x1000_0000) } // no-execute
        let vsid = segment & 0x00FF_FFFF
        let pageIndex = (ea >> 12) & 0xFFFF
        let api = pageIndex >> 10
        let primary = (vsid & 0x7FFFF) ^ pageIndex
        let key: UInt32 = user ? (segment >> 29) & 1 : (segment >> 30) & 1
        for secondary in 0..<2 {
            let hash = secondary == 0 ? primary : ~primary & 0x7FFFF
            let mask = sdr1 & 0x1FF
            let group = (sdr1 & 0xFE00_0000) |
                ((((sdr1 >> 16) & 0x1FF) | ((hash >> 10) & mask)) << 16) | ((hash & 0x3FF) << 6)
            let expected = 0x8000_0000 | (vsid << 7) | (UInt32(secondary) << 6) | api
            for entry in 0..<8 {
                let address = group &+ UInt32(entry * 8)
                guard try bus.read(address) == expected else { continue }
                var low = try bus.read(address + 4)
                let pp = low & 3
                let allowed: Bool
                if key == 0 { allowed = !write || pp != 3 }
                else { allowed = write ? pp == 2 : pp != 0 }
                guard allowed else { throw fault(ea, kind, 0x0800_0000) }
                if kind == .fetch && low & 0x8 != 0 { throw fault(ea, kind, 0x1000_0000) } // guarded
                let updated = low | 0x100 | (write ? 0x80 : 0)
                if update && updated != low { low = updated; try bus.write(address + 4, value: low) }
                return (low & 0xFFFF_F000) | (ea & 0xFFF)
            }
        }
        throw fault(ea, kind, 0x4000_0000)
    }
}
