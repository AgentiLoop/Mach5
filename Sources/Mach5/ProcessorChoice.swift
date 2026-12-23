import AppKit
import Mach5Core

/// Which of the two computers the app is: the one with the PowerPC, or the one with an Arm64
/// processor. Both have the same volume, with its owner's files and settings; at the start it is
/// given the system and the programs for the processor (SystemVolume.update).
enum ProcessorChoice: String, CaseIterable {
    case powerPC = "PowerPC", arm64 = "Arm64"

    private static let key = "processor"
    static var chosen: ProcessorChoice {
        get { UserDefaults.standard.string(forKey: key).flatMap(ProcessorChoice.init) ?? .powerPC }
        set { UserDefaults.standard.set(newValue.rawValue, forKey: key) }
    }

    var title: String { self == .powerPC ? "PowerPC 750" : "Arm64" }

    /// build.sh wrote down where the parts are; nil if this app has none for it.
    var parts: (rom: URL, disk: URL, system: URL?)? {
        func file(_ name: String) -> URL? {
            (Bundle.main.object(forInfoDictionaryKey: name + (self == .powerPC ? "" : rawValue)) as? String).map { URL(fileURLWithPath: $0) }
        }
        #if !arch(arm64)
        if self == .arm64 { return nil }
        #endif
        guard let rom = file("Mach5ROM"), let disk = Bundle.main.object(forInfoDictionaryKey: "Mach5Disk") as? String else { return nil }
        return (rom, URL(fileURLWithPath: disk), file("Mach5System"))
    }
}

/// The menu that changes it: the computer goes off as when the app is quit, and the app opens
/// again as the other one.
final class ProcessorMenu: NSObject {
    static let shared = ProcessorMenu()

    /// Nil when there is nothing to choose.
    func makeItem(running: Mach5Computer.ProcessorKind) -> NSMenuItem? {
        guard ProcessorChoice.allCases.allSatisfy({ $0.parts != nil }) else { return nil }
        let item = NSMenuItem(), menu = NSMenu(title: "Processor")
        for choice in ProcessorChoice.allCases {
            let entry = menu.addItem(withTitle: choice.title, action: #selector(choose(_:)), keyEquivalent: "")
            entry.target = self
            entry.representedObject = choice.rawValue
            entry.state = (choice == .arm64) == (running == .arm64) ? .on : .off
        }
        item.submenu = menu
        return item
    }

    @objc private func choose(_ item: NSMenuItem) {
        guard item.state == .off, let choice = (item.representedObject as? String).flatMap(ProcessorChoice.init) else { return }
        // Opens the app once this one is gone, which has its volume to save first.
        let opener = Process()
        opener.executableURL = URL(fileURLWithPath: "/bin/sh")
        opener.arguments = ["-c", "n=0; while kill -0 $1 2> /dev/null && [ $n -lt 300 ]; do sleep 0.1; n=$((n + 1)); done; open \"$2\"", "sh",
                            "\(ProcessInfo.processInfo.processIdentifier)", Bundle.main.bundlePath]
        guard (try? opener.run()) != nil else { return }
        ProcessorChoice.chosen = choice
        NSApp.terminate(nil)
    }
}
