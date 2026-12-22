/// Someone at the keyboard and mouse, for tests and runs without a window.
extension Mach5Computer {
    /// The key and shift state that give `character` on a US keyboard, as a USB HID usage.
    static func key(for character: Character) -> (usage: UInt32, shifted: Bool)? {
        let rows: [(first: UInt32, plain: String, shifted: String)] = [
            (0x04, "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ"), (0x1E, "1234567890", "!@#$%^&*()"),
            (0x2C, " -=[]\\", " _+{}|"), (0x33, ";'`,./", ":\"~<>?"), (0x28, "\n", "\n")
        ]
        for row in rows {
            for (characters, shifted) in [(row.plain, false), (row.shifted, true)] {
                if let index = characters.firstIndex(of: character) {
                    return (row.first + UInt32(characters.distance(from: characters.startIndex, to: index)), shifted)
                }
            }
        }
        return nil
    }

    private static let cyclesPerAction = coreFrequency / 100

    /// Presses and lets go of the keys for `text`, a hundredth of a second for each.
    public func typeOnKeyboard(_ text: String) throws {
        for character in text {
            guard let key = Self.key(for: character) else { throw EmulationError.configuration("No key types \(character)") }
            input.key(usage: key.usage, down: true, modifiers: key.shifted ? 1 : 0)
            input.key(usage: key.usage, down: false, modifiers: key.shifted ? 1 : 0)
            try run(Self.cyclesPerAction)
        }
    }

    public func dragPointer(from start: (x: Int, y: Int), to end: (x: Int, y: Int), button: UInt32 = 0) throws {
        input.movePointer(x: start.x, y: start.y)
        try run(Self.cyclesPerAction)
        input.button(button, down: true)
        for step in 1...20 {
            input.movePointer(x: start.x + (end.x - start.x) * step / 20, y: start.y + (end.y - start.y) * step / 20)
            try run(Self.cyclesPerAction)
        }
        input.button(button, down: false)
        try run(Self.cyclesPerAction * 10)
    }

    public func click(x: Int, y: Int) throws { try dragPointer(from: (x, y), to: (x, y)) }
}
