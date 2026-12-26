import XCTest
@testable import Mach5Core

/// What a game's sound goes through on its way to the Mac's loudspeaker.
final class SoundStreamTests: XCTestCase {
    private static let piece = 364      // samples of one of Pac-Man's pictures

    /// A tone given `rate` times as fast as it is taken, for so many seconds; what came out.
    private func play(_ stream: SoundStream, seconds: Double, rate: Double = 1) -> [Float] {
        var out: [Float] = [], given = 0.0, phase = 0, levels = [Float](repeating: 0, count: 235)
        while out.count < Int(seconds * 22050) {
            while given <= Double(out.count) * rate {
                stream.add((0..<Self.piece).map { Int16(10000 * sin(Double(phase + $0) * 2 * .pi * 439 / 22050)) })
                phase += Self.piece; given += Double(Self.piece)
            }
            stream.take(into: &levels, count: levels.count)
            out += levels
        }
        return out
    }
    private func largestStep(_ levels: ArraySlice<Float>) -> Float { zip(levels, levels.dropFirst()).map { abs($0 - $1) }.max() ?? 0 }

    func testClocksThatDifferNeverCutTheSound() {
        for rate in [0.997, 1, 1.003] {
            let stream = SoundStream(), out = play(stream, seconds: 600, rate: rate)
            XCTAssertEqual(stream.gapCount, 0, "\(rate)")
            XCTAssertLessThan(largestStep(out.dropFirst(4000)), 0.045, "\(rate): something is left out")    // the tone's own is 0.038
            XCTAssertLessThan(stream.waitingCount, SoundStream.mostWaiting)
        }
    }

    func testItGoesOnAfterAnyInterruption() {
        let stream = SoundStream()
        _ = play(stream, seconds: 1)
        for _ in 0..<500 { stream.add([Int16](repeating: 5000, count: Self.piece)) }      // nobody took any
        XCTAssertLessThanOrEqual(stream.waitingCount, SoundStream.mostWaiting)
        XCTAssertGreaterThan(play(stream, seconds: 1).suffix(5000).max()!, 0.29)
        var silence = [Float](repeating: 1, count: 22050)
        for _ in 0..<5 {                // and nobody gave any
            stream.take(into: &silence, count: silence.count)
            XCTAssertEqual(silence.last!, 0, accuracy: 0.0001)
            let out = play(stream, seconds: 1)
            XCTAssertGreaterThan(out.suffix(5000).max()!, 0.29)
            XCTAssertLessThan(largestStep(out[...]), 0.06, "it cracks")
        }
    }
}
