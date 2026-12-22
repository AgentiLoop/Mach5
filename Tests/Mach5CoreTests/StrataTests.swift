import XCTest
import Strata
@testable import Mach5Core

/// Blocks in memory that remember every write, so that a test can cut the power anywhere.
private final class RecordingMedium: VolumeStorageMedium {
    enum Step { case write(block: Int, bytes: [UInt8]), flush }
    static let blockSize = Int(STRATA_BLOCK_SIZE)
    var bytes: [UInt8]
    var steps: [Step] = []
    var records = false
    let blockCount: UInt32
    init(blocks: Int) { bytes = [UInt8](repeating: 0, count: blocks * Self.blockSize); blockCount = UInt32(blocks) }
    init(bytes: [UInt8]) { self.bytes = bytes; blockCount = UInt32(bytes.count / Self.blockSize) }
    func read(firstBlock: UInt32, into memory: UnsafeMutableRawBufferPointer) -> Bool {
        bytes.withUnsafeBytes { memory.copyMemory(from: UnsafeRawBufferPointer(rebasing: $0[Int(firstBlock) * Self.blockSize ..< Int(firstBlock) * Self.blockSize + memory.count])) }
        return true
    }
    func write(firstBlock: UInt32, from memory: UnsafeRawBufferPointer) -> Bool {
        put(Int(firstBlock), Array(memory))
        if records { steps.append(.write(block: Int(firstBlock), bytes: Array(memory))) }
        return true
    }
    func flush() -> Bool { if records { steps.append(.flush) }; return true }
    func put(_ block: Int, _ data: [UInt8]) { bytes.replaceSubrange(block * Self.blockSize ..< block * Self.blockSize + data.count, with: data) }
}

final class StrataTests: XCTestCase {
    private struct Random {
        var state: UInt64
        mutating func next() -> UInt64 {
            state &+= 0x9E37_79B9_7F4A_7C15
            var z = state
            z = (z ^ (z >> 30)) &* 0xBF58_476D_1CE4_E5B9
            z = (z ^ (z >> 27)) &* 0x94D0_49BB_1331_11EB
            return z ^ (z >> 31)
        }
        mutating func below(_ n: Int) -> Int { Int(next() % UInt64(n)) }
        mutating func bytes(_ count: Int) -> [UInt8] { let seed = UInt8(truncatingIfNeeded: next()); return (0..<count).map { UInt8(truncatingIfNeeded: $0 &* 31 >> 3) ^ seed } }
    }

    /// What the volume should hold: paths to contents and attributes, or nil for a directory.
    private struct Model: Equatable {
        struct File: Equatable { var contents: [UInt8]; var attributes: [String: [UInt8]] = [:] }
        var files: [String: File] = [:]
        var directories: Set<String> = [""]
    }

    private func parts(_ path: String) -> (String, String) {
        let slash = path.lastIndex(of: "/")!
        return (String(path[..<slash]), String(path[path.index(after: slash)...]))
    }

    private func read(_ volume: VolumeImage, view: UInt32 = 0) throws -> Model {
        var model = Model()
        func visit(_ directory: UInt32, _ path: String) throws {
            for (name, node) in try volume.entries(of: directory, view: view) {
                let information = try volume.information(of: node, view: view)
                if information.mode & VolumeImage.kindMask == VolumeImage.kindDirectory {
                    model.directories.insert(path + "/" + name)
                    try visit(node, path + "/" + name)
                } else {
                    var file = Model.File(contents: try volume.contents(of: node, view: view))
                    for attribute in ["position", "opened", "note"] { file.attributes[attribute] = try volume.attribute(attribute, of: node, view: view) }
                    model.files[path + "/" + name] = file
                }
            }
        }
        try visit(VolumeImage.rootNode, "")
        return model
    }

    private func assertSound(_ volume: VolumeImage, _ message: String = "", line: UInt = #line) throws {
        let result = try volume.verify()
        XCTAssertEqual(result.damagedBlocks, 0, message, line: line)
        XCTAssertEqual(result.wrongLinkCounts, 0, message, line: line)
        XCTAssertEqual(result.badDirectoryEntries, 0, message, line: line)
    }

    /// One random change, made to the volume and to the model of it.
    private func change(_ volume: VolumeImage, _ model: inout Model, _ random: inout Random) throws {
        let directories = model.directories.sorted(), files = model.files.keys.sorted()
        func newPath() -> String { directories[random.below(directories.count)] + "/n\(random.below(60))" }
        func isFree(_ path: String) -> Bool { model.files[path] == nil && !model.directories.contains(path) }
        switch random.below(14) {
        case 0, 1, 2:
            let path = newPath(), (parent, name) = parts(path)
            let directory = try volume.node(at: parent)
            if isFree(path) {
                _ = try volume.create(name, in: directory, kind: VolumeImage.kindFile, permissions: 0o644)
                model.files[path] = .init(contents: [])
            } else {
                XCTAssertThrowsError(try volume.create(name, in: directory, kind: VolumeImage.kindFile, permissions: 0o644)) { XCTAssertEqual(($0 as? VolumeError)?.code, -17) }
            }
        case 3 where directories.count < 12:
            let path = newPath(), (parent, name) = parts(path)
            if isFree(path) {
                _ = try volume.create(name, in: try volume.node(at: parent), kind: VolumeImage.kindDirectory, permissions: 0o755)
                model.directories.insert(path)
            }
        case 4, 5, 6, 7:
            guard let path = files.isEmpty ? nil : files[random.below(files.count)] else { return }
            var contents = model.files[path]!.contents
            let offset = [0, contents.count, random.below(contents.count + 1), random.below(40_000)][random.below(4)]
            let data = random.bytes([1, 50, 150, 4096, 20_000, 1 + random.below(9000)][random.below(6)])
            XCTAssertEqual(try volume.write(data, to: try volume.node(at: path), at: UInt32(offset)), data.count)
            if contents.count < offset + data.count { contents += [UInt8](repeating: 0, count: offset + data.count - contents.count) }
            contents.replaceSubrange(offset..<offset + data.count, with: data)
            model.files[path]!.contents = contents
        case 8:
            guard let path = files.isEmpty ? nil : files[random.below(files.count)] else { return }
            var contents = model.files[path]!.contents
            let size = random.below(3) == 0 ? random.below(30_000) : random.below(contents.count + 1)
            try volume.resize(try volume.node(at: path), to: UInt32(size))
            contents = size <= contents.count ? Array(contents.prefix(size)) : contents + [UInt8](repeating: 0, count: size - contents.count)
            model.files[path]!.contents = contents
        case 9, 10:
            guard let path = files.isEmpty ? nil : files[random.below(files.count)] else { return }
            let (parent, name) = parts(path)
            try volume.remove(name, from: try volume.node(at: parent))
            model.files[path] = nil
        case 11:
            guard let path = files.isEmpty ? nil : files[random.below(files.count)] else { return }
            let target = newPath(), (parent, name) = parts(path), (targetParent, targetName) = parts(target)
            guard !model.directories.contains(target) else { return }
            try volume.rename(name, in: try volume.node(at: parent), to: targetName, in: try volume.node(at: targetParent))
            let file = model.files.removeValue(forKey: path)
            model.files[target] = file
        case 12:
            // Move or remove a directory.
            let candidates = directories.filter { !$0.isEmpty }
            guard !candidates.isEmpty else { return }
            let path = candidates[random.below(candidates.count)], (parent, name) = parts(path)
            let isEmpty = !model.files.keys.contains { $0.hasPrefix(path + "/") } && !directories.contains { $0.hasPrefix(path + "/") }
            if random.below(2) == 0 {
                if isEmpty { try volume.remove(name, from: try volume.node(at: parent)); model.directories.remove(path) }
                else { XCTAssertThrowsError(try volume.remove(name, from: try volume.node(at: parent))) { XCTAssertEqual(($0 as? VolumeError)?.code, -39) } }
                return
            }
            let target = newPath(), (targetParent, targetName) = parts(target)
            let goesInside = target.hasPrefix(path + "/")
            guard isFree(target) else { return }
            let targetDirectory = try volume.node(at: targetParent)
            if goesInside {
                XCTAssertThrowsError(try volume.rename(name, in: try volume.node(at: parent), to: targetName, in: targetDirectory))
                return
            }
            try volume.rename(name, in: try volume.node(at: parent), to: targetName, in: targetDirectory)
            func moved(_ old: String) -> String { old == path || old.hasPrefix(path + "/") ? target + old.dropFirst(path.count) : old }
            model.directories = Set(model.directories.map(moved))
            model.files = Dictionary(uniqueKeysWithValues: model.files.map { (moved($0.key), $0.value) })
        default:
            guard let path = files.isEmpty ? nil : files[random.below(files.count)] else { return }
            let attribute = ["position", "opened", "note"][random.below(3)], node = try volume.node(at: path)
            if model.files[path]!.attributes[attribute] != nil && random.below(3) == 0 {
                try volume.removeAttribute(attribute, of: node)
                model.files[path]!.attributes[attribute] = nil
            } else {
                let value = random.bytes(random.below(300))
                try volume.setAttribute(attribute, of: node, to: value)
                model.files[path]!.attributes[attribute] = value
            }
        }
    }

    func testRandomChangesMatchAModelAcrossRemounts() throws {
        for seed in 0..<12 {
            var random = Random(state: UInt64(seed)), model = Model()
            let medium = RecordingMedium(blocks: 4096)
            try VolumeImage.format(medium, name: "Test")
            for round in 0..<6 {
                let volume = try VolumeImage(mounting: medium, cacheBlocks: seed % 2 == 0 ? 256 : 1024)
                XCTAssertEqual(try read(volume), model, "seed \(seed) round \(round) after mounting")
                for _ in 0..<250 { try change(volume, &model, &random); if random.below(40) == 0 { try volume.commit() } }
                XCTAssertEqual(try read(volume), model, "seed \(seed) round \(round)")
                try assertSound(volume, "seed \(seed) round \(round)")
                XCTAssertEqual(try read(volume), model, "seed \(seed) round \(round) after reading everything back")
            }
        }
    }

    /// The power goes at any write, with the writes since the last flush kept or lost in any
    /// combination. What is found afterwards is always one of the two committed states around it.
    func testPowerFailureLeavesACommittedState() throws {
        for seed in 100..<106 {
            var random = Random(state: UInt64(seed)), model = Model()
            let medium = RecordingMedium(blocks: 2048)
            try VolumeImage.format(medium, name: "Crash")
            let volume = try VolumeImage(mounting: medium, cacheBlocks: 1024)
            for _ in 0..<60 { try change(volume, &model, &random) }
            try volume.commit()
            for round in 0..<12 {
                let before = model, startingBytes = medium.bytes
                for _ in 0..<(5 + random.below(40)) { try change(volume, &model, &random) }
                medium.steps = []; medium.records = true
                if round % 5 == 4 { try volume.createLayer("layer \(round)") } else { try volume.commit() }
                medium.records = false
                let steps = medium.steps
                for _ in 0..<12 {
                    let cut = random.below(steps.count + 1)
                    let crashed = RecordingMedium(bytes: startingBytes)
                    var unflushed: [(Int, [UInt8])] = []
                    for step in steps[..<cut] {
                        switch step {
                        case .write(let block, let bytes): unflushed.append((block, bytes))
                        case .flush: for (block, bytes) in unflushed { crashed.put(block, bytes) }; unflushed = []
                        }
                    }
                    for (block, bytes) in unflushed {
                        switch random.below(3) {
                        case 0: crashed.put(block, bytes)
                        case 1: crashed.put(block, Array(bytes.prefix(512 * random.below(8)))) // torn
                        default: break
                        }
                    }
                    let recovered = try VolumeImage(mounting: crashed, cacheBlocks: 512)
                    let found = try read(recovered)
                    XCTAssertTrue(found == before || found == model, "seed \(seed) round \(round), power lost after step \(cut) of \(steps.count)")
                    if cut == steps.count { XCTAssertEqual(found, model) }
                    try assertSound(recovered, "seed \(seed) round \(round) cut \(cut)")
                }
            }
        }
    }

    func testLayersKeepTheVolumeAsItWas() throws {
        var random = Random(state: 77), model = Model()
        let medium = RecordingMedium(blocks: 8192)
        try VolumeImage.format(medium, name: "Layers")
        var volume = try VolumeImage(mounting: medium)
        var kept: [String: Model] = [:]
        for round in 0..<9 {
            for _ in 0..<120 { try change(volume, &model, &random) }
            try volume.createLayer("round \(round)")
            kept["round \(round)"] = model
            if round == 4 { try volume.deleteLayer("round 1"); kept["round 1"] = nil; try volume.deleteLayer("round 4"); kept["round 4"] = nil }
            if round % 3 == 2 { volume = try VolumeImage(mounting: medium) }
        }
        XCTAssertEqual(volume.layers().map(\.name), kept.keys.sorted())
        for (name, view) in volume.layers() { XCTAssertEqual(try read(volume, view: view), kept[name], name) }
        try assertSound(volume)
        XCTAssertThrowsError(try volume.createLayer("round 0"))

        // With every layer gone, only the live tree's blocks are in use, as a fresh mount counts them.
        for name in kept.keys { try volume.deleteLayer(name) }
        let free = volume.volumeInformation.freeBlockCount
        volume.abandon()
        XCTAssertEqual(try VolumeImage(mounting: medium).volumeInformation.freeBlockCount, free)
        volume = try VolumeImage(mounting: medium)
        XCTAssertEqual(try read(volume), model)
    }

    func testAFullVolumeRefusesWritesAndCanBeEmptied() throws {
        let medium = RecordingMedium(blocks: 512)
        try VolumeImage.format(medium, name: "Small")
        let volume = try VolumeImage(mounting: medium, cacheBlocks: 256)
        let free = volume.volumeInformation.freeBlockCount
        let file = try volume.create("big", in: VolumeImage.rootNode, kind: VolumeImage.kindFile, permissions: 0o644)
        let written = try volume.write([UInt8](repeating: 7, count: 4 << 20), to: file)
        XCTAssertGreaterThan(written, 1 << 20)
        XCTAssertLessThan(written, 2 << 20)
        XCTAssertThrowsError(try volume.write([1, 2, 3], to: file, at: UInt32(written) + 8192)) { XCTAssertEqual(($0 as? VolumeError)?.code, -28) }
        XCTAssertEqual(try volume.contents(of: file), [UInt8](repeating: 7, count: written))
        try assertSound(volume)
        try volume.remove("big", from: VolumeImage.rootNode)
        try volume.commit()
        XCTAssertGreaterThanOrEqual(volume.volumeInformation.freeBlockCount + 2, free)
        try assertSound(volume)
    }

    func testADamagedBlockIsReportedNotReturned() throws {
        let medium = RecordingMedium(blocks: 1024)
        try VolumeImage.format(medium, name: "Damage")
        var volume: VolumeImage? = try VolumeImage(mounting: medium)
        let contents = (0..<8192).map { UInt8(truncatingIfNeeded: $0 &* 7) ^ 0x5A }
        let file = try volume!.create("file", in: VolumeImage.rootNode, kind: VolumeImage.kindFile, permissions: 0o644)
        try volume!.write(contents, to: file)
        volume = nil // unmount
        let start = medium.bytes.withUnsafeBytes { bytes in (0..<1024).first { block in bytes[(block * 4096)..<(block * 4096 + 4096)].elementsEqual(contents[4096...]) } }
        medium.bytes[start! * 4096 + 100] ^= 1
        let damaged = try VolumeImage(mounting: medium)
        XCTAssertThrowsError(try damaged.contents(of: file))
        XCTAssertEqual(try damaged.verify().damagedBlocks, 1)
    }

    func testLargeFileUsesDeepTreesAndHolesTakeNoSpace() throws {
        let medium = RecordingMedium(blocks: 16384)
        try VolumeImage.format(medium, name: "Large")
        let volume = try VolumeImage(mounting: medium)
        let file = try volume.create("sparse", in: VolumeImage.rootNode, kind: VolumeImage.kindFile, permissions: 0o644)
        let offsets: [UInt32] = [0, 5000, 1 << 20, 0x1000_0000 - 2, 0x7000_0000]
        for offset in offsets { XCTAssertEqual(try volume.write([1, 2, 3, 4], to: file, at: offset), 4) }
        XCTAssertLessThan(try volume.information(of: file).dataBlockCount, 10)
        try volume.commit()
        try volume.resize(file, to: (1 << 20) + 2)
        XCTAssertEqual(try volume.contents(of: file).suffix(3), [0, 1, 2])
        try volume.resize(file, to: (1 << 20) + 8)
        XCTAssertEqual(try volume.contents(of: file).suffix(8), [1, 2, 0, 0, 0, 0, 0, 0])
        try assertSound(volume)
    }
}
