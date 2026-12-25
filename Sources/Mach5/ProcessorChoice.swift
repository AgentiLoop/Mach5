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

    /// How many processors the Arm64 computer has: 1, 2 or 4. The PowerPC one always has one.
    private static let countKey = "processorCount"
    static var chosenCount: Int {
        get {
            let count = UserDefaults.standard.integer(forKey: countKey)
            return Mach5Computer.arm64ProcessorCounts.contains(count) ? count : 1
        }
        set { UserDefaults.standard.set(newValue, forKey: countKey) }
    }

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

/// The menu that changes it, and how many processors the Arm64 one has: the computer goes off as
/// when the app is quit, and the app opens again as the other one.
final class ProcessorMenu: NSObject {
    static let shared = ProcessorMenu()

    /// Nil when there is nothing to choose.
    func makeItem(running: Mach5Computer.ProcessorKind, processorCount: Int) -> NSMenuItem? {
        guard ProcessorChoice.allCases.allSatisfy({ $0.parts != nil }) else { return nil }
        let item = NSMenuItem(), menu = NSMenu(title: "Processor")
        menu.autoenablesItems = false
        for choice in ProcessorChoice.allCases {
            let entry = menu.addItem(withTitle: choice.title, action: #selector(choose(_:)), keyEquivalent: "")
            entry.target = self
            entry.representedObject = choice.rawValue
            entry.state = (choice == .arm64) == (running == .arm64) ? .on : .off
        }
        menu.addItem(.separator())
        for count in Mach5Computer.arm64ProcessorCounts {
            let entry = menu.addItem(withTitle: count == 1 ? "1 Processor" : "\(count) Processors", action: #selector(chooseCount(_:)), keyEquivalent: "")
            entry.target = self
            entry.tag = count
            entry.state = count == processorCount ? .on : .off
            entry.isEnabled = running == .arm64     // the PowerPC is one
        }
        item.submenu = menu
        return item
    }

    @objc private func choose(_ item: NSMenuItem) {
        guard item.state == .off, let choice = (item.representedObject as? String).flatMap(ProcessorChoice.init) else { return }
        openAgain { ProcessorChoice.chosen = choice }
    }

    @objc private func chooseCount(_ item: NSMenuItem) {
        guard item.state == .off else { return }
        openAgain { ProcessorChoice.chosenCount = item.tag }
    }

    /// Opens the app once this one is gone, which has its volume to save first; `keep` notes what the next is to be.
    private func openAgain(_ keep: () -> Void) {
        let opener = Process()
        opener.executableURL = URL(fileURLWithPath: "/bin/sh")
        opener.arguments = ["-c", "n=0; while kill -0 $1 2> /dev/null && [ $n -lt 300 ]; do sleep 0.1; n=$((n + 1)); done; open \"$2\"", "sh",
                            "\(ProcessInfo.processInfo.processIdentifier)", Bundle.main.bundlePath]
        guard (try? opener.run()) != nil else { return }
        keep()
        NSApp.terminate(nil)
    }
}
