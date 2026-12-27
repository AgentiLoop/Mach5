import XCTest
@testable import Mach5Core

final class GameChangerTests: DesktopTestCase {
    func testLayoutsAndLetterboxNavigation() throws {
        let computer = try startedComputer()
        let checked = try output(of: "/Apps/GameChanger --check-layout; echo status=$?", computer)
        XCTAssertTrue(checked.contains("all 38 layouts passed"), checked)
        XCTAssertTrue(checked.contains("status=0"), checked)
        _ = try output(of: "/Apps/GameChanger --letterbox & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertTrue(try windows(computer).contains { $0.title == "Game Changer" }, computer.console.transcriptText)
        let shown = try window("Game Changer", computer)
        XCTAssertEqual([shown.x, shown.y, shown.width, shown.height], [0, 0, 1280, 800])
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        func strip(_ y: Int) -> [UInt8] { let pixels = picture(computer); return Array(pixels[(y * 1280 + 100) * 4..<(y * 1280 + 1100) * 4]) }
        let black = Array(repeating: [UInt8](arrayLiteral: 255, 0, 0, 0), count: 1000).flatMap { $0 }
        XCTAssertEqual(strip(10), black)
        XCTAssertEqual(strip(790), black)
        let home = strip(350)
        XCTAssertNotEqual(home, black, "the artwork was not drawn")
        try press(0x28, computer) // Arcade
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertNotEqual(strip(350), home)
        try press(0x52, computer) // Back
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(strip(350), home)
        try press(0x0F, computer) // Widescreen
        XCTAssertNotEqual(strip(10), black)
        try press(0x0F, computer)
        XCTAssertEqual(strip(10), black)
        try press(0x14, computer)
        XCTAssertFalse(try windows(computer).contains { $0.title == "Game Changer" })
    }

    func testBrowserLaunchAndReturn() throws {
        let computer = try startedComputer()
        _ = try output(of: "/Apps/GameChanger --widescreen & true", computer)
        try computer.run(Mach5Computer.coreFrequency * 2)
        for _ in 0..<3 { try press(0x4F, computer) }
        try press(0x28, computer) // Internet
        try computer.run(Mach5Computer.coreFrequency)
        try press(0x28, computer) // Safari maps to X51 Browser
        try computer.run(Mach5Computer.coreFrequency * 2)
        XCTAssertEqual(try title(inFront: computer), "Start")
        try press(0x14, command: true, computer)
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertEqual(try title(inFront: computer), "Game Changer")
        try press(0x14, computer)
    }
}
