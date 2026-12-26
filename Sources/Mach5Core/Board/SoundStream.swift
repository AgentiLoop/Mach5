import Foundation

/// A sound that goes on for as long as a program likes, between the computer, which adds to it in
/// pieces, and the Mac's loudspeaker, which takes what it needs when it needs it. Neither is quite
/// on time, and their clocks differ a little: so some is always kept in between, and it is played
/// up to half a percent faster or slower, which nobody hears, to keep it that much.
public final class SoundStream: @unchecked Sendable {
    public static let samplesPerSecond = Chime.samplesPerSecond
    /// Kept in between: at first, and at most, as it grows when it was too little.
    static let leastCushion = samplesPerSecond * 8 / 100, mostCushion = samplesPerSecond * 16 / 100
    /// More than this would be heard far too late.
    static let mostWaiting = samplesPerSecond * 3 / 10
    private static let capacity = 16384, longestFade = 64

    private let lock: os_unfair_lock_t
    private let ring: UnsafeMutablePointer<Float>
    private var start = 0, count = 0            // what waits
    private var place = 0.0                     // between the first that waits and the next
    private var cushion = SoundStream.leastCushion
    private var usualCount = Double(SoundStream.leastCushion)   // how much waited lately, on average
    private var isGathering = true              // nothing is heard until there is a cushion again
    private var fade = 0                        // how far it has come in, so that it does not crack
    private var last: Float = 0
    private var takings = 0, gaps = 0

    public init() {
        lock = .allocate(capacity: 1)
        lock.initialize(to: os_unfair_lock())
        ring = .allocate(capacity: Self.capacity)
        ring.initialize(repeating: 0, count: Self.capacity)
    }
    deinit { lock.deallocate(); ring.deallocate() }

    private func locked<Result>(_ work: () -> Result) -> Result { os_unfair_lock_lock(lock); defer { os_unfair_lock_unlock(lock) }; return work() }

    /// How often something was taken, and how often there was not enough. For whoever looks whether it is played at all.
    public var takingCount: Int { locked { takings } }
    public var gapCount: Int { locked { gaps } }
    public var waitingCount: Int { locked { count } }

    public func add(_ samples: [Int16]) {
        locked {
            for sample in samples.suffix(Self.mostWaiting) {
                ring[(start + count) % Self.capacity] = Float(sample) / 32768
                count += 1
            }
            guard count > Self.mostWaiting else { return }
            start = (start + count - cushion) % Self.capacity
            count = cushion
            usualCount = Double(cushion)
            fade = 0
        }
    }

    /// Always gives as many as are wanted, silence if there is nothing. Called where the Mac plays sound: it must not wait for long.
    public func take(into levels: UnsafeMutablePointer<Float>, count wanted: Int) {
        locked {
            takings += 1
            if isGathering, count >= cushion { isGathering = false; fade = 0; usualCount = Double(count) }
            usualCount += (Double(count) - usualCount) * 0.02
            let speed = 1 + min(max((usualCount - Double(cushion)) / Double(cushion) * 0.01, -0.005), 0.005)
            for index in 0..<wanted {
                if !isGathering, count < 2 {
                    isGathering = true
                    gaps += 1
                    cushion = min(cushion * 5 / 4, Self.mostCushion)
                }
                if isGathering { last *= 0.95; levels[index] = last; continue }
                let first = ring[start], next = ring[(start + 1) % Self.capacity]
                last = first + (next - first) * Float(place)
                if fade < Self.longestFade { last *= Float(fade) / Float(Self.longestFade); fade += 1 }
                levels[index] = last
                place += speed
                let passed = min(Int(place), count)
                place -= Double(Int(place))
                start = (start + passed) % Self.capacity
                count -= passed
            }
        }
    }
}
