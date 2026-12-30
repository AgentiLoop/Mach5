import Pads
import XCTest
@testable import Mach5Core

/// Game controllers: what they say over USB (X51/Controllers/Pads.c), and what programs of X51 hear of them. The bytes are those
/// of Tests/controllers.py, which plugs the same ones into the Raspberry Pi's kernel.
final class ControllerTests: DesktopTestCase {
    private func bytes(_ text: String) -> [UInt8] { stride(from: 0, to: text.count, by: 2).map { let start = text.index(text.startIndex, offsetBy: $0); return UInt8(text[start..<text.index(start, offsetBy: 2)], radix: 16)! } }
    private func held(_ buttons: X51ControllerButton...) -> UInt32 { buttons.reduce(0) { $0 | 1 << $1.rawValue } }
    private func states(_ set: inout PadSet) -> [X51Controller] { withUnsafeBytes(of: &set.states) { Array($0.bindMemory(to: X51Controller.self)) } }
    private func axes(_ one: X51Controller) -> [Int32] { [one.axes.0, one.axes.1, one.axes.2, one.axes.3, one.axes.4, one.axes.5] }
    @discardableResult private func take(_ set: inout PadSet, _ report: [UInt8]) -> [UInt8] {
        var answer = [UInt8](repeating: 0, count: Int(PAD_LONGEST_MESSAGE))
        let count = takePadReport(&set, report, UInt32(report.count), &answer)
        return Array(answer.prefix(Int(count)))
    }

    func testAModernPadDescribesItself() {
        var set = PadSet()
        let text = bytes("05010905a1018501093009310932093509330934150026ff007508950681020600ff092095018102050109391500250775049501814205091901290e25017501950e81020600ff0921750695018102c0")
        XCTAssertEqual(readPadDescription(&set, 0x054C, 0x0CE6, text, UInt32(text.count)), 1)
        take(&set, bytes("01ff0000ffff0005212000"))
        var one = states(&set)[0]
        XCTAssertEqual(one.kind, X51ControllerPad.rawValue)
        XCTAssertEqual(axes(one), [32767, -32767, -32767, 32767, 32767, 0])
        XCTAssertEqual(one.buttons, held(X51ButtonSouth, X51ButtonStart, X51ButtonUp, X51ButtonRight, X51ButtonLeftTrigger))
        take(&set, [2] + [UInt8](repeating: 255, count: 10))       // a report that is not its own changes nothing, nor does half a one
        take(&set, [1])
        XCTAssertEqual(states(&set)[0].buttons, one.buttons)
        take(&set, [1, 128, 128, 128, 128, 0, 0, 0, 8, 0, 0])
        one = states(&set)[0]
        XCTAssertEqual(one.buttons, 0, "all was let go")
        XCTAssertLessThan(axes(one).map(abs).max()!, 300)
    }

    /// Two levers with their buttons behind one plug, as cabinets have them.
    func testABoardForAnArcadeHasTwoPlayers() {
        var set = PadSet()
        let text = bytes("05010904a10185010901a10009300931150026ff00750895028102c005091901290c150025017501950c810295048103c005010904a10185020901a10009300931150026ff00750895028102c005091901290c150025017501950c810295048103c0")
        XCTAssertEqual(readPadDescription(&set, 1, 2, text, UInt32(text.count)), 2)
        take(&set, [1, 0, 128, 1, 0]); take(&set, [2, 128, 255, 2, 8])
        let both = states(&set)
        XCTAssertEqual(both[0].kind, X51ControllerStick.rawValue)
        XCTAssertEqual([both[0].axes.0, both[1].axes.1], [-32767, 32767])
        XCTAssertEqual([both[0].buttons, both[1].buttons], [held(X51ButtonWest), held(X51ButtonSouth, X51ButtonRightStick)])
    }

    /// A dial in a description of its own, which only says how far it was turned.
    func testASpinnerThatIsNoMouse() {
        var set = PadSet()
        let text = bytes("05010904a1010901a1000509190129021500250175019502810295067501810305010937" + "1581257f750895018106c0c0")
        XCTAssertEqual(readPadDescription(&set, 1, 2, text, UInt32(text.count)), 1)
        for _ in 0..<10 { take(&set, [1, 0xFB]) }
        take(&set, [0, 7])
        let one = states(&set)[0]
        XCTAssertEqual(one.kind, X51ControllerPointer.rawValue)
        XCTAssertEqual([one.turned.0, one.turned.1, one.turned.2], [0, 0, -43])
        XCTAssertEqual(one.buttons, 0)
    }

    func testMicrosoftsAndNintendosHaveTheirOwnLanguages() {
        var set = PadSet(), message = [UInt8](repeating: 0, count: Int(PAD_LONGEST_MESSAGE))
        XCTAssertEqual(knowPad(&set, 0x045E, 0x028E, 0xFF, 0x5D, 1), 1)
        XCTAssertEqual(startPad(&set, 0, &message), 0)
        take(&set, bytes("00141110ff000080ff7f640038ff000000000000"))
        XCTAssertEqual(axes(states(&set)[0]), [-32767, -32767, 100, 200, 32767, 0])
        XCTAssertEqual(states(&set)[0].buttons, held(X51ButtonSouth, X51ButtonStart, X51ButtonUp, X51ButtonLeftTrigger))

        XCTAssertEqual(knowPad(&set, 0x045E, 0x0B12, 0xFF, 0x47, 0xD0), 1)
        XCTAssertEqual(startPad(&set, 0, &message), 5)
        XCTAssertEqual(Array(message.prefix(5)), [0x05, 0x20, 0, 1, 0])
        XCTAssertEqual(startPad(&set, 1, &message), 0)
        XCTAssertEqual(take(&set, bytes("2000010e1420ff030000ff7f000000000080")), [])
        XCTAssertEqual(axes(states(&set)[0]), [32767, 0, 0, 32767, 32767, 0])
        let answer = take(&set, bytes("07300202015b"))
        XCTAssertEqual(answer.prefix(8), [0x01, 0x20, 2, 0x09, 0, 0x07, 0x20, 2], "it would say so again and again")
        XCTAssertEqual(states(&set)[0].buttons, held(X51ButtonSouth, X51ButtonStart, X51ButtonRightShoulder, X51ButtonLeftTrigger, X51ButtonGuide))

        XCTAssertEqual(knowPad(&set, 0x057E, 0x2009, 3, 0, 0), 1)
        XCTAssertEqual((0..<6).map { startPad(&set, $0, &message) }, [64, 64, 64, 64, 64, 0])
        take(&set, bytes("300191880202780d8000088000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"))
        XCTAssertEqual(axes(states(&set)[0]), [32767, 0, 0, 0, 0, 32767])
        XCTAssertEqual(states(&set)[0].buttons, held(X51ButtonEast, X51ButtonRightTrigger, X51ButtonStart, X51ButtonUp))
        XCTAssertEqual(knowPad(&set, 1, 2, 3, 1, 1), 0)
    }

    func testMotorsAreToldInTheirLanguage() {
        var set = PadSet(), message = [UInt8](repeating: 0, count: Int(PAD_LONGEST_MESSAGE))
        XCTAssertEqual(knowPad(&set, 0x045E, 0x028E, 0xFF, 0x5D, 1), 1)
        XCTAssertEqual(rumblePad(&set, 65535, 0x8000, 0, &message), 8)
        XCTAssertEqual(Array(message.prefix(8)), [0, 8, 0, 255, 128, 0, 0, 0])
        XCTAssertEqual(knowPad(&set, 0x045E, 0x0B12, 0xFF, 0x47, 0xD0), 1)
        XCTAssertEqual(rumblePad(&set, 65535, 0, 7, &message), 13)
        XCTAssertEqual(Array(message.prefix(13)), [0x09, 0, 7, 0x09, 0, 3, 0, 0, 100, 0, 0xFF, 0, 0xEB])
        XCTAssertEqual(rumblePad(&set, 0, 0, 8, &message), 13)
        XCTAssertEqual(Array(message[8...9]), [0, 0])
        XCTAssertEqual(knowPad(&set, 0x057E, 0x2009, 3, 0, 0), 1)
        XCTAssertEqual(rumblePad(&set, 1, 1, 0, &message), 0, "not known yet")
    }

    /// Three times, and then an end as the program closes the device.
    func testProgramsRunMotors() throws {
        let computer = try startedComputer(), lock = NSLock()
        var told: [String] = []
        let first = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "A pad"))
        computer.input.onRumble = { place, low, high, seconds in lock.withLock { told.append("\(place) \(low) \(high) \(seconds)") } }
        XCTAssertFalse(try output(of: "controllers -r", computer).contains("cannot"))
        XCTAssertEqual(lock.withLock { told }, ["\(first) 1.0 0.0 1.0", "\(first) 0.0 1.0 1.0", "\(first) 1.0 1.0 1.0", "\(first) 0.0 0.0 0.0"])
    }

    /// The same on both processors, though they have their bytes in another order.
    func testProgramsHearOfControllers() throws {
        let computer = try startedComputer()
        XCTAssertTrue(try output(of: "controllers", computer).contains("There is no game controller."))
        let pad = try XCTUnwrap(computer.input.addController(X51ControllerPad, name: "A pad", maker: 0x54C, model: 0xCE6)), ball = try XCTUnwrap(computer.input.addController(X51ControllerPointer, name: "A trackball with a very long name that is cut off"))
        computer.input.changeController(pad) { $0.buttons = 1 | 1 << 9; $0.axes = (-32767, 5, 0, 1000, 32767, 0) }
        computer.input.changeController(ball) { $0.turned = (-70000, 3, 0); $0.buttons = 2 }
        var shown = try output(of: "controllers", computer)
        XCTAssertTrue(shown.contains("1 pad      054c:0ce6 A pad\n  left -32767 5  right 0 1000  triggers 32767 0  buttons south start\n"), shown)
        XCTAssertTrue(shown.contains("2 pointer  0000:0000 A trackball with a very long name t\n  turned -70000 3 0  buttons 2\n"), shown)
        computer.input.removeController(pad)
        shown = try output(of: "controllers", computer)
        XCTAssertFalse(shown.contains("pad"), shown)
        XCTAssertTrue(shown.contains("2 pointer"), shown)
        XCTAssertEqual((0..<8).compactMap { _ in computer.input.addController(X51ControllerStick, name: "more") }.count, 7, "there are eight places")
    }
}
