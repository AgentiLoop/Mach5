import Foundation

/// Makes the volume X51 starts from: a folder's contents, and the device nodes.
public enum SystemVolume {
    /// /dev, by name: device number and permissions (X51/Shared/X51System.h).
    static let devices: [(name: String, number: UInt32, permissions: UInt32)] = [
        ("null", 1, 0o666), ("zero", 2, 0o666), ("console", 3, 0o620), ("tty", 4, 0o666), ("input", 5, 0o666), ("random", 6, 0o666)
    ]
    /// The user the desktop runs as; /Home and what is in it belong to them.
    public static let desktopUser: UInt32 = 100

    public static func create(at url: URL, from folder: URL, name: String, megabytes: Int) throws {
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
        try volume.commit()
    }
}
