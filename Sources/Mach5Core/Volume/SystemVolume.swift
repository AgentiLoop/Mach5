import Foundation

/// Makes the volume X51 starts from: a folder's contents, and the device nodes.
public enum SystemVolume {
    /// /dev, by name: device number and permissions (X51/Shared/X51System.h).
    static let devices: [(name: String, number: UInt32, permissions: UInt32)] = [
        ("null", 1, 0o666), ("zero", 2, 0o666), ("console", 3, 0o620), ("tty", 4, 0o666), ("input", 5, 0o666), ("random", 6, 0o666), ("web", 7, 0o666), ("sound", 8, 0o222), ("clipboard", 9, 0o666), ("facet", 10, 0o666), ("messages", 11, 0o444), ("controllers", 12, 0o666)
    ]
    /// The user the desktop runs as; /Home and what is in it belong to them.
    public static let desktopUser: UInt32 = 100

    /// Without `megabytes` it is as large as what is in it, and 16 MB to work with.
    public static func create(at url: URL, from folder: URL, name: String, megabytes: Int?) throws {
        guard let megabytes else {
            try create(at: url, from: folder, name: name, megabytes: 4096)      // to see what it needs
            let information = try VolumeImage(mounting: FileVolumeMedium(url: url)).volumeInformation
            return try create(at: url, from: folder, name: name, megabytes: Int(information.blockCount - information.freeBlockCount + 255) / 256 + 16)
        }
        let medium = try FileVolumeMedium(url: url, newBlockCount: UInt32(megabytes) * 256)
        try VolumeImage.format(medium, name: name)
        let volume = try VolumeImage(mounting: medium)
        let root = VolumeImage.rootNode
        for entry in try FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isDirectoryKey]).sorted(by: { $0.path < $1.path }) {
            let entryName = entry.lastPathComponent
            guard try entry.resourceValues(forKeys: [.isDirectoryKey]).isDirectory == true else {
                throw EmulationError.configuration("\(entry.path): the top of the volume holds only folders")
            }
            let owner = entryName == "Home" ? desktopUser : 0
            let node = try volume.create(entryName, in: root, kind: VolumeImage.kindDirectory, permissions: entryName == "Temporary" ? 0o777 : 0o755, owner: owner)
            try volume.importFolder(entry, into: node, owner: owner)
        }
        let deviceDirectory = try volume.create("dev", in: root, kind: VolumeImage.kindDirectory, permissions: 0o755)
        for device in devices {
            _ = try volume.create(device.name, in: deviceDirectory, kind: VolumeImage.kindDevice, permissions: device.permissions, device: device.number)
        }
        for (link, target) in [("bin", "System/Programs"), ("tmp", "Temporary")] {
            try volume.write(Array(target.utf8), to: try volume.create(link, in: root, kind: VolumeImage.kindLink, permissions: 0o777))
        }
        try volume.setAttribute(buildAttribute, of: try volume.node(at: "System"), to: Array(UUID().uuidString.utf8))
        try volume.commit()
    }

    /// On /System: which build it is.
    static let buildAttribute = "build"
    /// What belongs to the system. Everything else on a volume is its owner's.
    static let systemDirectories = ["System", "Apps", "dev"]

    /// Gives a volume the system of another one, unless it has it already. Files anywhere
    /// but in the system's own directories, and every layer, stay as they are. Whether
    /// anything was changed.
    @discardableResult
    public static func update(_ url: URL, from system: URL) throws -> Bool {
        let source = try VolumeImage(mounting: FileVolumeMedium(url: system))
        let volume = try VolumeImage(mounting: FileVolumeMedium(url: url), cacheBlocks: 32768)
        let build = try source.attribute(buildAttribute, of: source.node(at: "System"))
        if let node = try? volume.node(at: "System"), try volume.attribute(buildAttribute, of: node) == build { return false }
        let root = VolumeImage.rootNode, present = try volume.entries(of: root)
        for name in systemDirectories {
            if present[name] != nil { try volume.removeTree(name, from: root) }
            try volume.copyTree(name, from: source, node: source.node(at: name), into: root)
        }
        try volume.commit() // the old system until here, the new one after
        return true
    }
}
