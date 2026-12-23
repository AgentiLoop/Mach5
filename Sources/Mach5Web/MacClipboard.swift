import AppKit
import Mach5Core

/// Makes this Mac's clipboard and X51's one, for text. All of it happens on
/// the computer's thread and at once, so that what X51 copies can be pasted there right after.
public enum MacClipboard {
    public static func attach(to satchel: Satchel, _ pasteboard: NSPasteboard = .general) {
        satchel.onPaste = { text(of: pasteboard) }
        satchel.onCopy = { take($0, into: pasteboard) }
    }

    /// With the ends of lines X51 has.
    private static func text(of pasteboard: NSPasteboard) -> [UInt8]? {
        pasteboard.string(forType: .string).map { Array($0.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n").utf8) }
    }

    private static func take(_ bytes: [UInt8], into pasteboard: NSPasteboard) {
        pasteboard.clearContents()
        pasteboard.setString(String(decoding: bytes, as: UTF8.self), forType: .string)
    }
}
