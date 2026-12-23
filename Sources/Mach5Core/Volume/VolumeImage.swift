import Foundation
import Strata

public struct VolumeError: Error, CustomStringConvertible, Equatable {
    public let code: Int32
    public let operation: String
    public var description: String { "\(operation): X51 error \(-code)" }
}

/// Where a volume's blocks are kept.
public protocol VolumeStorageMedium: AnyObject {
    var blockCount: UInt32 { get }
    func read(firstBlock: UInt32, into memory: UnsafeMutableRawBufferPointer) -> Bool
    func write(firstBlock: UInt32, from memory: UnsafeRawBufferPointer) -> Bool
    func flush() -> Bool
}

public final class FileVolumeMedium: VolumeStorageMedium {
    private let descriptor: Int32
    public let blockCount: UInt32

    /// Opens an image, or makes one of `newBlockCount` blocks.
    public init(url: URL, newBlockCount: UInt32? = nil) throws {
        let flags = newBlockCount == nil ? O_RDWR : O_RDWR | O_CREAT | O_TRUNC
        descriptor = open(url.path, flags, 0o644)
        guard descriptor >= 0 else { throw EmulationError.configuration("Cannot open \(url.path): \(String(cString: strerror(errno)))") }
        if let newBlockCount { ftruncate(descriptor, off_t(newBlockCount) * off_t(STRATA_BLOCK_SIZE)) }
        blockCount = UInt32(lseek(descriptor, 0, SEEK_END) / off_t(STRATA_BLOCK_SIZE))
    }
    deinit { close(descriptor) }

    public func read(firstBlock: UInt32, into memory: UnsafeMutableRawBufferPointer) -> Bool {
        pread(descriptor, memory.baseAddress, memory.count, off_t(firstBlock) * off_t(STRATA_BLOCK_SIZE)) == memory.count
    }
    public func write(firstBlock: UInt32, from memory: UnsafeRawBufferPointer) -> Bool {
        pwrite(descriptor, memory.baseAddress, memory.count, off_t(firstBlock) * off_t(STRATA_BLOCK_SIZE)) == memory.count
    }
    public func flush() -> Bool { true } // the image tool does not need power-failure order
}

/// A mounted Strata volume on this Mac, through the kernel's own volume code.
public final class VolumeImage {
    public static let kindMask: UInt32 = 0xFFFF_0000
    public static let kindFile: UInt32 = 0x0001_0000, kindDirectory: UInt32 = 0x0002_0000
    public static let kindLink: UInt32 = 0x0003_0000, kindDevice: UInt32 = 0x0004_0000
    public static let rootNode = STRATA_ROOT_NODE

    private let medium: any VolumeStorageMedium
    private var volume: OpaquePointer?

    private static func device(for medium: any VolumeStorageMedium, time: @escaping () -> UInt32) -> (StrataDevice, Unmanaged<Context>) {
        let context = Unmanaged.passRetained(Context(medium: medium, time: time))
        var device = StrataDevice()
        device.context = context.toOpaque()
        device.blockCount = medium.blockCount
        device.readBlocks = { raw, first, count, memory in
            let context = Unmanaged<Context>.fromOpaque(raw!).takeUnretainedValue()
            return context.medium.read(firstBlock: first, into: UnsafeMutableRawBufferPointer(start: memory, count: Int(count) * Int(STRATA_BLOCK_SIZE))) ? 0 : -5
        }
        device.writeBlocks = { raw, first, count, memory in
            let context = Unmanaged<Context>.fromOpaque(raw!).takeUnretainedValue()
            return context.medium.write(firstBlock: first, from: UnsafeRawBufferPointer(start: memory, count: Int(count) * Int(STRATA_BLOCK_SIZE))) ? 0 : -5
        }
        device.flush = { raw in Unmanaged<Context>.fromOpaque(raw!).takeUnretainedValue().medium.flush() ? 0 : -5 }
        device.currentTime = { raw in Unmanaged<Context>.fromOpaque(raw!).takeUnretainedValue().time() }
        device.allocateMemory = { _, count in malloc(count) }
        device.releaseMemory = { _, memory, _ in free(memory) }
        return (device, context)
    }

    private final class Context {
        let medium: any VolumeStorageMedium, time: () -> UInt32
        init(medium: any VolumeStorageMedium, time: @escaping () -> UInt32) { self.medium = medium; self.time = time }
    }
    private let context: Unmanaged<Context>

    public static let hostTime: () -> UInt32 = { Keystone.localSeconds() }

    public static func format(_ medium: any VolumeStorageMedium, name: String, time: @escaping () -> UInt32 = hostTime) throws {
        var (device, context) = device(for: medium, time: time)
        defer { context.release() }
        try check(strataFormat(&device, name), "format")
    }

    public init(mounting medium: any VolumeStorageMedium, cacheBlocks: UInt32 = 4096, time: @escaping () -> UInt32 = hostTime) throws {
        self.medium = medium
        var (device, context) = Self.device(for: medium, time: time)
        self.context = context
        var mounted: OpaquePointer?
        let status = strataMount(&device, cacheBlocks, &mounted)
        volume = mounted
        try Self.check(status, "mount")
    }

    deinit { if let volume { strataUnmount(volume) }; context.release() }

    /// Forgets the volume without committing: what a power failure does.
    public func abandon() { volume = nil }

    @discardableResult
    static func check(_ status: Int32, _ operation: String) throws -> Int32 {
        guard status >= 0 else { throw VolumeError(code: status, operation: operation) }
        return status
    }

    public func commit() throws { try Self.check(strataCommit(volume), "commit") }

    public func lookup(_ name: String, in directory: UInt32, view: UInt32 = 0) throws -> UInt32 {
        var node: UInt32 = 0
        try Self.check(strataLookup(volume, view, directory, name, UInt32(name.utf8.count), &node), "lookup \(name)")
        return node
    }

    /// The node at a path from the root.
    public func node(at path: String, view: UInt32 = 0) throws -> UInt32 {
        try path.split(separator: "/").reduce(Self.rootNode) { try lookup(String($1), in: $0, view: view) }
    }

    public func create(_ name: String, in directory: UInt32, kind: UInt32, permissions: UInt32, owner: UInt32 = 0, device: UInt32 = 0) throws -> UInt32 {
        var node: UInt32 = 0
        try Self.check(strataCreate(volume, directory, name, UInt32(name.utf8.count), kind | permissions, owner, owner, device, &node), "create \(name)")
        return node
    }

    public func link(_ name: String, in directory: UInt32, to node: UInt32) throws {
        try Self.check(strataLink(volume, directory, name, UInt32(name.utf8.count), node), "link \(name)")
    }

    public func remove(_ name: String, from directory: UInt32) throws {
        var orphan: UInt32 = 0
        try Self.check(strataUnlink(volume, directory, name, UInt32(name.utf8.count), &orphan), "remove \(name)")
        if orphan != 0 { try Self.check(strataFreeNode(volume, orphan), "free \(name)") }
    }

    public func rename(_ name: String, in directory: UInt32, to newName: String, in newDirectory: UInt32) throws {
        var orphan: UInt32 = 0
        try Self.check(strataRename(volume, directory, name, UInt32(name.utf8.count), newDirectory, newName, UInt32(newName.utf8.count), &orphan), "rename \(name)")
        if orphan != 0 { try Self.check(strataFreeNode(volume, orphan), "free \(newName)") }
    }

    /// How many bytes went in: fewer than asked for when the volume fills up.
    @discardableResult
    public func write(_ bytes: [UInt8], to node: UInt32, at offset: UInt32 = 0) throws -> Int {
        Int(try Self.check(strataWrite(volume, node, offset, bytes, UInt32(bytes.count)), "write"))
    }

    public func resize(_ node: UInt32, to size: UInt32) throws { try Self.check(strataResize(volume, node, size), "resize") }

    public func contents(of node: UInt32, view: UInt32 = 0) throws -> [UInt8] {
        let size = try information(of: node, view: view).size
        var bytes = [UInt8](repeating: 0, count: Int(size))
        let count = try Self.check(strataRead(volume, view, node, 0, &bytes, size), "read")
        guard count == size else { throw VolumeError(code: -5, operation: "read \(count) of \(size)") }
        return bytes
    }

    public func information(of node: UInt32, view: UInt32 = 0) throws -> StrataNodeInformation {
        var information = StrataNodeInformation()
        try Self.check(strataNodeInformation(volume, view, node, &information), "stat")
        return information
    }

    public func entries(of directory: UInt32, view: UInt32 = 0) throws -> [String: UInt32] {
        var result: [String: UInt32] = [:], cursor: UInt32 = 0, node: UInt32 = 0
        var name = [CChar](repeating: 0, count: Int(STRATA_LONGEST_NAME) + 1)
        while try Self.check(strataNextEntry(volume, view, directory, &cursor, &node, &name), "list") == 1 { result[String(cString: name)] = node }
        return result
    }

    public func setAttribute(_ name: String, of node: UInt32, to value: [UInt8]) throws {
        try Self.check(strataSetAttribute(volume, node, name, value, UInt32(value.count)), "set attribute \(name)")
    }

    public func attribute(_ name: String, of node: UInt32, view: UInt32 = 0) throws -> [UInt8]? {
        var value = [UInt8](repeating: 0, count: Int(STRATA_BLOCK_SIZE))
        let length = strataGetAttribute(volume, view, node, name, &value, UInt32(value.count))
        if length == -61 { return nil }
        return Array(value.prefix(Int(try Self.check(length, "attribute \(name)"))))
    }

    public func removeAttribute(_ name: String, of node: UInt32) throws {
        try Self.check(strataRemoveAttribute(volume, node, name), "remove attribute \(name)")
    }

    public func attributeNames(of node: UInt32) throws -> [String] {
        var names = [CChar](repeating: 0, count: Int(STRATA_BLOCK_SIZE))
        let length = try Self.check(strataListAttributes(volume, 0, node, &names, UInt32(names.count)), "attributes")
        return names.prefix(Int(length)).split(separator: 0).map { String(decoding: $0.map { UInt8(bitPattern: $0) }, as: UTF8.self) }
    }

    /// Keeps what a file holds, as the kernel does before a change. Whether there was a need.
    @discardableResult
    public func keepVersion(of name: String, in directory: UInt32, _ keeping: StrataKeeping) throws -> Bool {
        var orphan: UInt32 = 0
        let status = strataKeepVersion(volume, directory, name, try lookup(name, in: directory), keeping, &orphan)
        if orphan != 0 { try Self.check(strataFreeNode(volume, orphan), "free a version") }
        return try Self.check(status, "keep \(name)") == 1
    }
    public func moveVersions(of name: String, in directory: UInt32, to newName: String, in newDirectory: UInt32) throws {
        try Self.check(strataMoveVersions(volume, directory, name, newDirectory, newName), "move the versions of \(name)")
    }
    public var isShortOfSpace: Bool { strataIsShortOfSpace(volume) != 0 }
    /// How many files and directories went.
    public func dropOldVersions() throws -> Int {
        var orphans = [UInt32](repeating: 0, count: Int(STRATA_NODES_DROPPED_AT_ONCE))
        let count = Int(try Self.check(strataDropOldVersions(volume, &orphans), "drop old versions"))
        for orphan in orphans.prefix(count) { try Self.check(strataFreeNode(volume, orphan), "free a version") }
        return count
    }

    public func createLayer(_ name: String) throws { try Self.check(strataCreateLayer(volume, name), "create layer \(name)") }
    public func deleteLayer(_ name: String) throws { try Self.check(strataDeleteLayer(volume, name), "delete layer \(name)") }
    /// The layers' names and the views their trees are read through, oldest first.
    public func layers() -> [(name: String, view: UInt32)] {
        var result: [(String, UInt32)] = [], information = StrataLayerInformation(), index: UInt32 = 0
        while strataLayerAt(volume, index, &information) == 1 {
            result.append((withUnsafeBytes(of: information.name) { String(cString: $0.bindMemory(to: CChar.self).baseAddress!) }, information.view))
            index += 1
        }
        return result
    }

    public func verify() throws -> StrataVerification {
        var result = StrataVerification()
        try Self.check(strataVerify(volume, &result), "verify")
        return result
    }

    public var volumeInformation: StrataVolumeInformation {
        var information = StrataVolumeInformation()
        strataVolumeInformation(volume, &information)
        return information
    }

    /// Takes a directory away with everything in it.
    public func removeTree(_ name: String, from directory: UInt32) throws {
        let node = try lookup(name, in: directory)
        if try information(of: node).mode & Self.kindMask == Self.kindDirectory {
            for child in try entries(of: node).keys { try removeTree(child, from: node) }
        }
        try remove(name, from: directory)
    }

    /// Copies a file or a whole directory out of another volume, attributes included.
    public func copyTree(_ name: String, from source: VolumeImage, node sourceNode: UInt32, into directory: UInt32) throws {
        let information = try source.information(of: sourceNode), kind = information.mode & Self.kindMask
        let node = try create(name, in: directory, kind: kind, permissions: information.mode & 0o7777, owner: information.owner,
                              device: kind == Self.kindDevice ? information.parentOrDevice : 0)
        if kind == Self.kindDirectory {
            for (child, childNode) in try source.entries(of: sourceNode).sorted(by: { $0.key < $1.key }) {
                try copyTree(child, from: source, node: childNode, into: node)
            }
        } else {
            let contents = try source.contents(of: sourceNode)
            guard try write(contents, to: node) == contents.count else { throw VolumeError(code: -28, operation: "copy \(name)") }
        }
        for attribute in try source.attributeNames(of: sourceNode) {
            if let value = try source.attribute(attribute, of: sourceNode) { try setAttribute(attribute, of: node, to: value) }
        }
    }

    /// Copies a folder on this Mac into a directory of the volume, permissions included.
    /// Symbolic links are kept as links.
    public func importFolder(_ folder: URL, into directory: UInt32, owner: UInt32 = 0) throws {
        let manager = FileManager.default
        for name in try manager.contentsOfDirectory(atPath: folder.path).sorted() where name != ".DS_Store" {
            let item = folder.appendingPathComponent(name)
            let attributes = try manager.attributesOfItem(atPath: item.path)
            let permissions = (attributes[.posixPermissions] as? NSNumber)?.uint32Value ?? 0o644
            switch attributes[.type] as? FileAttributeType {
            case .typeDirectory:
                let node = try (try? lookup(name, in: directory)) ?? create(name, in: directory, kind: Self.kindDirectory, permissions: permissions, owner: owner)
                try importFolder(item, into: node, owner: owner)
            case .typeSymbolicLink:
                let node = try create(name, in: directory, kind: Self.kindLink, permissions: 0o777, owner: owner)
                try write(Array(try manager.destinationOfSymbolicLink(atPath: item.path).utf8), to: node)
            default:
                let node = try create(name, in: directory, kind: Self.kindFile, permissions: permissions, owner: owner)
                let contents = [UInt8](try Data(contentsOf: item))
                guard try write(contents, to: node) == contents.count else { throw VolumeError(code: -28, operation: "import \(name)") }
            }
        }
    }
}
