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

    /// On a device that has become larger the volume takes all of it, and nothing is lost if the power goes meanwhile.
    func testAVolumeGrowsWithItsDevice() throws {
        var random = Random(state: 51), model = Model()
        let small = RecordingMedium(blocks: 1024)
        try VolumeImage.format(small, name: "Grows")
        do {
            let volume = try VolumeImage(mounting: small)
            for _ in 0..<60 { try change(volume, &model, &random) }
            try volume.createLayer("before")
        }
        let start = small.bytes + [UInt8](repeating: 0xA5, count: 3072 * RecordingMedium.blockSize), medium = RecordingMedium(bytes: start)
        medium.records = true
        var volume: VolumeImage? = try VolumeImage(mounting: medium)
        XCTAssertEqual(volume!.volumeInformation.blockCount, 4096)
        try volume!.commit()
        medium.records = false
        for cut in 0...medium.steps.count {
            for torn in [512, 2048, 4096] {
                let crashed = RecordingMedium(bytes: start)
                for (index, step) in medium.steps[..<cut].enumerated() {
                    if case .write(let block, let bytes) = step { crashed.put(block, index == cut - 1 ? Array(bytes.prefix(torn)) : bytes) }
                }
                let recovered = try VolumeImage(mounting: crashed)
                XCTAssertEqual(recovered.volumeInformation.blockCount, 4096)
                XCTAssertEqual(try read(recovered), model)
                try assertSound(recovered)
            }
        }
        let file = try volume!.create("big", in: VolumeImage.rootNode, kind: VolumeImage.kindFile, permissions: 0o644)
        XCTAssertEqual(try volume!.write([UInt8](repeating: 7, count: 8 << 20), to: file), 8 << 20)     // more than there was
        try assertSound(volume!)
        volume = nil
        medium.steps = []; medium.records = true
        volume = try VolumeImage(mounting: medium)
        try volume!.commit()
        XCTAssertTrue(medium.steps.isEmpty, "it grows once")
        XCTAssertEqual(try read(volume!, view: volume!.layers()[0].view), model)
        try assertSound(volume!)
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

    // MARK: Older versions

    private func versions(_ volume: VolumeImage, of path: String) throws -> [(name: String, contents: String)] {
        guard let node = try? volume.node(at: "Versions/Home/" + path) else { return [] }
        return try volume.entries(of: node).sorted { $0.key < $1.key }.map { ($0.key, String(decoding: try volume.contents(of: $0.value), as: UTF8.self)) }
    }

    /// The three ways a file loses what it held, and what is not kept.
    func testVersionsAreKeptBeforeEveryKindOfChange() throws {
        var time: UInt32 = 1_798_022_465 // 2026-12-23 10:41:05
        let medium = RecordingMedium(blocks: 4096)
        try VolumeImage.format(medium, name: "Versions") { time }
        let volume = try VolumeImage(mounting: medium) { time }
        let home = try volume.create("Home", in: VolumeImage.rootNode, kind: VolumeImage.kindDirectory, permissions: 0o750, owner: 100)
        func make(_ name: String, _ contents: [UInt8], in directory: UInt32) throws -> UInt32 {
            let node = try volume.create(name, in: directory, kind: VolumeImage.kindFile, permissions: 0o640, owner: 100)
            try volume.write(contents, to: node)
            return node
        }
        let plan = try make("plan", Array("one".utf8), in: home)
        XCTAssertTrue(try volume.keepVersion(of: "plan", in: home, StrataKeepContents))
        XCTAssertEqual(try volume.contents(of: plan), [])
        time += 100
        let long = (0..<1_500_000).map { UInt8(truncatingIfNeeded: $0 &* 31 >> 5) }
        try volume.write(long, to: plan)
        let free = volume.volumeInformation.freeBlockCount
        XCTAssertTrue(try volume.keepVersion(of: "plan", in: home, StrataKeepContents))
        XCTAssertGreaterThan(volume.volumeInformation.freeBlockCount + 20, free, "the blocks were copied")
        time += 100
        try volume.write(Array("three".utf8), to: plan)
        XCTAssertFalse(try volume.keepVersion(of: "plan", in: home, StrataKeepCopy), "one change was taken for two")
        time += 100
        XCTAssertTrue(try volume.keepVersion(of: "plan", in: home, StrataKeepCopy))
        XCTAssertFalse(try volume.keepVersion(of: "plan", in: home, StrataKeepFile), "the same was kept twice")
        try volume.write(Array("fours".utf8), to: plan)
        XCTAssertTrue(try volume.keepVersion(of: "plan", in: home, StrataKeepFile))
        try volume.remove("plan", from: home)

        let kept = try versions(volume, of: "plan")
        XCTAssertEqual(kept.map(\.name), ["2026-12-23 10.41.05", "2026-12-23 10.42.45", "2026-12-23 10.44.25", "2026-12-23 10.46.05"])
        XCTAssertEqual([kept[0], kept[2], kept[3]].map(\.contents), ["one", "three", "fours"])
        let second = try volume.node(at: "Versions/Home/plan/2026-12-23 10.42.45")
        XCTAssertEqual(try volume.contents(of: second), long)
        // They are for the same people as the file and its folder.
        let information = try volume.information(of: second), folder = try volume.information(of: volume.node(at: "Versions/Home/plan"))
        XCTAssertEqual([information.mode & 0o777, information.owner, folder.mode & 0o777, folder.owner], [0o640, 100, 0o750, 100])

        // The same second twice; hidden files, files elsewhere, empty ones and those with another name.
        let quick = try make("quick", Array("a".utf8), in: home)
        try volume.keepVersion(of: "quick", in: home, StrataKeepContents)
        try volume.write(Array("b".utf8), to: quick)
        try volume.keepVersion(of: "quick", in: home, StrataKeepContents)
        XCTAssertEqual(try versions(volume, of: "quick").map(\.name), ["2026-12-23 10.46.05", "2026-12-23 10.46.05 2"])
        XCTAssertFalse(try volume.keepVersion(of: "quick", in: home, StrataKeepFile))
        _ = try make(".hidden", [1], in: home)
        XCTAssertFalse(try volume.keepVersion(of: ".hidden", in: home, StrataKeepFile))
        let hidden = try volume.create(".folder", in: home, kind: VolumeImage.kindDirectory, permissions: 0o755)
        _ = try make("inside", [1], in: hidden)
        XCTAssertFalse(try volume.keepVersion(of: "inside", in: hidden, StrataKeepFile))
        _ = try make("elsewhere", [1], in: VolumeImage.rootNode)
        XCTAssertFalse(try volume.keepVersion(of: "elsewhere", in: VolumeImage.rootNode, StrataKeepFile))
        try volume.link("same", in: home, to: make("double", [1], in: home))
        XCTAssertFalse(try volume.keepVersion(of: "double", in: home, StrataKeepFile))

        // They follow a folder that is renamed.
        let work = try volume.create("Work", in: home, kind: VolumeImage.kindDirectory, permissions: 0o755)
        _ = try make("list", Array("old".utf8), in: work)
        try volume.keepVersion(of: "list", in: work, StrataKeepContents)
        try volume.rename("Work", in: home, to: "Play", in: home)
        try volume.moveVersions(of: "Work", in: home, to: "Play", in: home)
        XCTAssertEqual(try versions(volume, of: "Play/list").map(\.contents), ["old"])
        XCTAssertTrue(try versions(volume, of: "Work/list").isEmpty)
        try assertSound(volume)
    }

    /// A file saved every ten minutes for a month: the last hours are dense, the old days few.
    func testManyVersionsAreThinnedByAge() throws {
        var time: UInt32 = 1_798_022_465
        let medium = RecordingMedium(blocks: 4096), start = time, step: UInt32 = 600
        try VolumeImage.format(medium, name: "Versions") { time }
        let volume = try VolumeImage(mounting: medium) { time }
        let home = try volume.create("Home", in: VolumeImage.rootNode, kind: VolumeImage.kindDirectory, permissions: 0o755)
        let file = try volume.create("diary", in: home, kind: VolumeImage.kindFile, permissions: 0o644)
        for round in 0..<4320 {
            time = start + UInt32(round) * step
            try volume.write(Array("\(round)".utf8), to: file)
            try volume.keepVersion(of: "diary", in: home, StrataKeepContents)
        }
        let rounds = try versions(volume, of: "diary").map { Int($0.contents)! }
        XCTAssertEqual(rounds.count, Int(STRATA_VERSIONS_PER_FILE))
        XCTAssertEqual([rounds.first, rounds.last], [0, 4319])
        XCTAssertGreaterThanOrEqual(rounds.filter { $0 >= 4320 - 6 }.count, 4, "the last hour: \(rounds)")
        XCTAssertGreaterThanOrEqual(rounds.filter { $0 >= 4320 - 144 }.count, 12, "the last day: \(rounds)")
        XCTAssertGreaterThanOrEqual(rounds.filter { $0 < 4320 - 7 * 144 }.count, 4, "older than a week: \(rounds)")
        try assertSound(volume)
    }

    func testTheOldestVersionsMakeRoom() throws {
        var time: UInt32 = 1_798_022_465
        let medium = RecordingMedium(blocks: 2048)
        try VolumeImage.format(medium, name: "Versions") { time }
        let volume = try VolumeImage(mounting: medium) { time }
        let home = try volume.create("Home", in: VolumeImage.rootNode, kind: VolumeImage.kindDirectory, permissions: 0o755)
        var round = 0
        while !volume.isShortOfSpace {
            let file = try volume.create("file \(round)", in: home, kind: VolumeImage.kindFile, permissions: 0o644)
            try volume.write([UInt8](repeating: UInt8(truncatingIfNeeded: round), count: 100_000), to: file)
            XCTAssertTrue(try volume.keepVersion(of: "file \(round)", in: home, StrataKeepFile))
            try volume.remove("file \(round)", from: home)
            time += 1
            round += 1
        }
        XCTAssertGreaterThan(try volume.dropOldVersions(), 0)
        XCTAssertFalse(volume.isShortOfSpace)
        XCTAssertTrue(try versions(volume, of: "file 0").isEmpty)
        XCTAssertThrowsError(try volume.node(at: "Versions/Home/file 0"))
        XCTAssertEqual(try versions(volume, of: "file \(round - 1)").count, 1)
        try assertSound(volume)
        // What a layer holds would give no room.
        try volume.createLayer("now")
        XCTAssertEqual(try volume.dropOldVersions(), 0)
    }

    /// The power goes at any write while files are replaced: the old text is in the file or with its versions.
    func testPowerFailureNeverLosesBothTheFileAndItsVersion() throws {
        var random = Random(state: 5), time: UInt32 = 1_798_022_465
        let medium = RecordingMedium(blocks: 4096)
        try VolumeImage.format(medium, name: "Versions") { time }
        let volume = try VolumeImage(mounting: medium, cacheBlocks: 256) { time }
        let home = try volume.create("Home", in: VolumeImage.rootNode, kind: VolumeImage.kindDirectory, permissions: 0o755)
        let file = try volume.create("text", in: home, kind: VolumeImage.kindFile, permissions: 0o644)
        try volume.write(Array("round 0".utf8), to: file)
        try volume.commit()
        for round in 1..<25 {
            let startingBytes = medium.bytes
            medium.steps = []; medium.records = true
            time += 100
            if round % 2 == 0 {
                try volume.keepVersion(of: "text", in: home, StrataKeepContents)
                try volume.write(Array("round \(round)".utf8), to: volume.lookup("text", in: home))
            } else {
                let new = try volume.create("new", in: home, kind: VolumeImage.kindFile, permissions: 0o644)
                try volume.write(Array("round \(round)".utf8), to: new)
                try volume.keepVersion(of: "text", in: home, StrataKeepFile)
                try volume.rename("new", in: home, to: "text", in: home)
            }
            for _ in 0..<random.below(30) { let other = try volume.create("filler", in: home, kind: VolumeImage.kindFile, permissions: 0o644); try volume.write(random.bytes(9000), to: other); try volume.remove("filler", from: home) }
            try volume.commit()
            medium.records = false
            for cut in 0...medium.steps.count {
                let crashed = RecordingMedium(bytes: startingBytes)
                for case .write(let block, let bytes) in medium.steps[..<cut] { crashed.put(block, bytes) }
                let recovered = try VolumeImage(mounting: crashed) { time }
                let found = String(decoding: try recovered.contents(of: recovered.node(at: "Home/text")), as: UTF8.self)
                let kept = try versions(recovered, of: "text").map(\.contents)
                XCTAssertTrue(found == "round \(round - 1)" || kept.contains("round \(round - 1)"), "round \(round) cut \(cut): \(found), \(kept)")
                try assertSound(recovered, "round \(round) cut \(cut)")
            }
        }
    }
}
