import Foundation

/// An SD card for a real computer, a Raspberry Pi: a small FAT32 partition with what its firmware
/// reads, and after it a partition with an X51 volume.
public enum CardImage {
    static let sectorSize = 512
    static let firmwareStart = 2048, firmwareSectors = 131_072      // 1 MB in, 64 MB long
    static let volumeStart = firmwareStart + firmwareSectors
    /// X51's kind of partition (X51/Kernel/RaspberryPi/Board.c).
    static let volumeKind: UInt8 = 0x51
    static let firmwareKind: UInt8 = 0x0C

    /// `files` are put at the top of the firmware's partition; their names are at most 8 and 3 long.
    /// An `exact` image ends with the volume, which grows to the card's size when X51 starts from it.
    public static func create(at url: URL, files: [(name: String, contents: Data)], volume: URL, exact: Bool = false) throws {
        let volumeFile = try FileHandle(forReadingFrom: volume)
        let volumeSectors = Int(try volumeFile.seekToEnd()) / sectorSize
        try volumeFile.seek(toOffset: 0)
        guard FileManager.default.createFile(atPath: url.path, contents: nil) else { throw EmulationError.configuration("Cannot write \(url.path)") }
        let card = try FileHandle(forWritingTo: url)
        let end = (volumeStart + volumeSectors) * sectorSize
        var size = exact ? end : 64 << 20
        while size < end { size *= 2 }      // QEMU's cards have a power of two for a size
        try card.truncate(atOffset: UInt64(size))
        try card.seek(toOffset: 0)      // truncating went to the end
        try card.write(contentsOf: partitionTable(volumeSectors: volumeSectors))
        try writeFirmware(files, to: card)
        try card.seek(toOffset: UInt64(volumeStart * sectorSize))
        let nothing = Data(count: 4 << 20)
        while let part = try volumeFile.read(upToCount: nothing.count), !part.isEmpty {
            if part == nothing { try card.seek(toOffset: card.offset() + UInt64(part.count)) } else { try card.write(contentsOf: part) }     // it takes no room here
        }
        try card.close()
    }

    private static func partitionTable(volumeSectors: Int) -> Data {
        var table = Data(count: sectorSize)
        for (index, part) in [(firmwareKind, firmwareStart, firmwareSectors), (volumeKind, volumeStart, volumeSectors)].enumerated() {
            let entry = 446 + index * 16
            table.replaceSubrange(entry + 1..<entry + 4, with: [0xFE, 0xFF, 0xFF])      // no cylinders and heads
            table[entry + 4] = part.0
            table.replaceSubrange(entry + 5..<entry + 8, with: [0xFE, 0xFF, 0xFF])
            table.put(UInt32(part.1), at: entry + 8)
            table.put(UInt32(part.2), at: entry + 12)
        }
        table.put(UInt16(0xAA55), at: 510)
        return table
    }

    // MARK: FAT32, with one sector to a cluster

    private static let reservedSectors = 32
    /// Four bytes for every cluster and for the two numbers before the first; twice.
    private static let tableSectors = (firmwareSectors - reservedSectors + 2 + 129) / 130 + 9
    private static let firstCluster = 2, endOfChain: UInt32 = 0x0FFF_FFFF
    private static var clusterCount: Int { firmwareSectors - reservedSectors - 2 * tableSectors }

    private static func writeFirmware(_ files: [(name: String, contents: Data)], to card: FileHandle) throws {
        var table: [UInt32] = [0x0FFF_FFF8, endOfChain, endOfChain]     // the third is the directory, one cluster
        var directory = Data(), contents = Data()
        directory += entry(name: Array("X51 BOOT   ".utf8), attributes: 0x08, cluster: 0, size: 0)
        guard files.count < sectorSize / 32 else { throw EmulationError.configuration("At most \(sectorSize / 32 - 1) files fit on the firmware's partition") }
        for file in files {
            let (name, caseFlags) = try shortName(file.name)
            let clusters = (file.contents.count + sectorSize - 1) / sectorSize, first = table.count
            directory += entry(name: name, attributes: 0x20, caseFlags: caseFlags, cluster: clusters == 0 ? 0 : first, size: file.contents.count)
            for index in 0..<clusters { table.append(index == clusters - 1 ? endOfChain : UInt32(first + index + 1)) }
            contents += file.contents + Data(count: clusters * sectorSize - file.contents.count)
        }
        guard table.count <= clusterCount else { throw EmulationError.configuration("The files are too large for the firmware's partition") }

        var start = Data(count: sectorSize)
        start.replaceSubrange(0..<3, with: [0xEB, 0x58, 0x90])
        start.replaceSubrange(3..<11, with: Array("X51     ".utf8))
        start.put(UInt16(sectorSize), at: 11)
        start[13] = 1
        start.put(UInt16(reservedSectors), at: 14)
        start[16] = 2
        start[21] = 0xF8
        start.put(UInt16(63), at: 24); start.put(UInt16(255), at: 26)
        start.put(UInt32(firmwareStart), at: 28); start.put(UInt32(firmwareSectors), at: 32)
        start.put(UInt32(tableSectors), at: 36)
        start.put(UInt32(firstCluster), at: 44)
        start.put(UInt16(1), at: 48); start.put(UInt16(6), at: 50)      // the counts of free clusters, and a second copy of this
        start[64] = 0x80; start[66] = 0x29
        start.put(UInt32(0x5831_3551), at: 67)
        start.replaceSubrange(71..<90, with: Array("X51 BOOT   FAT32   ".utf8))
        start.put(UInt16(0xAA55), at: 510)
        var counts = Data(count: sectorSize)
        counts.put(UInt32(0x4161_5252), at: 0); counts.put(UInt32(0x6141_7272), at: 484)
        counts.put(UInt32(firstCluster + clusterCount - table.count), at: 488); counts.put(UInt32(table.count), at: 492)
        counts.put(UInt32(0xAA55_0000), at: 508)

        func write(_ data: Data, at sector: Int) throws {
            try card.seek(toOffset: UInt64((firmwareStart + sector) * sectorSize))
            try card.write(contentsOf: data)
        }
        for copy in [0, 6] { try write(start + counts, at: copy) }
        let tableData = table.withUnsafeBytes { Data($0) }              // little-endian, as this Mac is
        for copy in 0..<2 { try write(tableData, at: reservedSectors + copy * tableSectors) }
        try write(directory + Data(count: sectorSize - directory.count) + contents, at: reservedSectors + 2 * tableSectors)
    }

    /// The eleven characters of a name, and which of its two parts are in small letters.
    private static func shortName(_ name: String) throws -> ([UInt8], UInt8) {
        let parts = name.split(separator: ".", omittingEmptySubsequences: false).map(String.init), ending = parts.count > 1 ? parts[1] : ""
        guard parts.count <= 2, (1...8).contains(parts[0].utf8.count), ending.utf8.count <= 3, name.allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber || "._-".contains($0)) }) else {
            throw EmulationError.configuration("\(name): the firmware's partition holds only names of 8 and 3 characters")
        }
        func padded(_ text: String, _ length: Int) -> [UInt8] { Array(text.uppercased().utf8) + [UInt8](repeating: 0x20, count: length - text.utf8.count) }
        return (padded(parts[0], 8) + padded(ending, 3), (parts[0] == parts[0].lowercased() ? 0x08 : 0) | (ending == ending.lowercased() ? 0x10 : 0))
    }

    private static func entry(name: [UInt8], attributes: UInt8, caseFlags: UInt8 = 0, cluster: Int, size: Int) -> Data {
        var entry = Data(count: 32)
        entry.replaceSubrange(0..<11, with: name)
        entry[11] = attributes; entry[12] = caseFlags
        for place in [16, 18, 24] { entry.put(UInt16(0x5C21), at: place) }      // the first day of 2026
        entry.put(UInt16(cluster >> 16), at: 20); entry.put(UInt16(cluster & 0xFFFF), at: 26)
        entry.put(UInt32(size), at: 28)
        return entry
    }
}

private extension Data {
    /// Data made here starts at 0.
    mutating func put<Number: FixedWidthInteger>(_ number: Number, at offset: Int) {
        replaceSubrange(offset..<offset + MemoryLayout<Number>.size, with: Swift.withUnsafeBytes(of: number.littleEndian) { Array($0) })
    }
}
