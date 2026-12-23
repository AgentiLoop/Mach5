import Mach5Raster
import XCTest

/// Prism's quick paths for whole runs of pixels against the rule for a single one.
final class RasterTests: XCTestCase {
    private func over(_ source: UInt32, _ destination: UInt32) -> UInt32 {
        let remaining = 255 - (source >> 24)
        var result: UInt32 = 0
        for shift: UInt32 in [0, 8, 16, 24] {
            let product = (destination >> shift & 255) * remaining + 128
            result |= ((source >> shift & 255) + (product + product >> 8) >> 8) << shift
        }
        return result
    }

    func testBlendingRunsOfClearSolidAndMixedPixels() {
        var state: UInt32 = 5
        func random() -> UInt32 { state = state &* 1_664_525 &+ 1_013_904_223; return state >> 8 }
        func pixel(_ alpha: UInt32) -> UInt32 { alpha << 24 | (random() % (alpha + 1)) << 16 | (random() % (alpha + 1)) << 8 | random() % (alpha + 1) }
        for width in [1, 15, 16, 17, 64, 100] {
            for kind in 0..<5 {
                let source: [UInt32] = (0..<width).map { index in
                    switch kind { case 0: return 0; case 1: return pixel(255); case 2: return pixel(random() % 256); case 3: return index % 20 < 18 ? 0 : pixel(255); default: return pixel(index % 40 < 30 ? 255 : 90) }
                }
                let destination = (0..<width).map { _ in pixel(255) }
                var memory = (source + destination).map(\.bigEndian), command = PrismCommand(), first = 0, count = 0
                command.operation = 3
                command.destinationAddress = UInt32(width * 4); command.destinationBytesPerRow = UInt32(width * 4); command.sourceBytesPerRow = UInt32(width * 4)
                command.destinationWidth = Int32(width); command.destinationHeight = 1; command.sourceWidth = Int32(width); command.sourceHeight = 1
                command.opacity = 255; command.clipWidth = 1000; command.clipHeight = 1000
                let byteCount = memory.count * 4
                memory.withUnsafeMutableBytes { XCTAssertEqual(prismExecute($0.bindMemory(to: UInt8.self).baseAddress, byteCount, &command, &first, &count), 1) }
                XCTAssertEqual(memory[width...].map { UInt32(bigEndian: $0) }, zip(source, destination).map(over), "width \(width), kind \(kind)")
            }
        }
    }

    /// The backdrop: from one small square to the next its colour changes evenly, where
    /// whole levels would show as bands.
    func testALitGradientHasNoBands() {
        let width = 1280, height = 800, square = 16
        var memory = [UInt32](repeating: 0, count: width * height), command = PrismCommand(), first = 0, count = 0
        command.operation = 5
        command.destinationBytesPerRow = UInt32(width * 4); command.destinationWidth = Int32(width); command.destinationHeight = Int32(height)
        command.firstColor = 0xFF161F35; command.secondColor = 0xFF05070C; command.opacity = 54
        command.sourceX = 1120; command.sourceY = 800; command.sourceWidth = 800
        command.clipWidth = 2000; command.clipHeight = 2000
        let byteCount = memory.count * 4
        memory.withUnsafeMutableBytes { XCTAssertEqual(prismExecute($0.bindMemory(to: UInt8.self).baseAddress, byteCount, &command, &first, &count), 1) }
        XCTAssertTrue(memory.allSatisfy { UInt32(bigEndian: $0) >> 24 == 255 })
        func level(_ column: Int, _ row: Int) -> Double {
            var sum = 0
            for y in row * square..<(row + 1) * square { for x in column * square..<(column + 1) * square { sum += Int(UInt32(bigEndian: memory[y * width + x]) >> 8 & 255) } }
            return Double(sum) / Double(square * square)
        }
        let columns = width / square, rows = height / square
        let levels = (0..<rows).map { row in (0..<columns).map { level($0, row) } }
        var largestStep = 0.0, unevenness = 0.0
        for row in 0..<rows { for column in 1..<columns { largestStep = max(largestStep, abs(levels[row][column] - levels[row][column - 1])) } }
        for row in 0..<rows { for column in 1..<columns - 1 { unevenness = max(unevenness, abs(levels[row][column - 1] + levels[row][column + 1] - 2 * levels[row][column])) } }
        XCTAssertLessThan(largestStep, 2)
        XCTAssertLessThan(unevenness, 0.25)
        XCTAssertGreaterThan(levels[rows - 1][70], levels[rows - 1][0] + 40)
    }
}
