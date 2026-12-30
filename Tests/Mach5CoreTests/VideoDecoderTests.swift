import AVFoundation
import CoreMedia
import CoreVideo
import Mach5Raster
import Metal
import VideoToolbox
import XCTest
@testable import Mach5Core
import Mach5Network

final class VideoDecoderTests: DesktopTestCase {
    private func readVideo(_ context: FacetContext, name: UInt32 = 1) throws -> [UInt8] {
        let commandBytes = MemoryLayout<FacetTexelsCommand>.size
        let memory = UnsafeMutableRawBufferPointer.allocate(byteCount: commandBytes + 64 * 64 * 4, alignment: 16)
        defer { memory.deallocate() }
        memory.initializeMemory(as: UInt8.self, repeating: 0)
        var command = FacetTexelsCommand()
        command.command = FacetTakeTexels.rawValue; command.wordCount = UInt32(commandBytes / 4)
        command.name = name; command.rowCount = 64; command.place = UInt32(commandBytes)
        memory.storeBytes(of: command, as: FacetTexelsCommand.self)
        let result = context.run(memory, commandBytes: commandBytes, ram: nil, ramPlace: 0)
        XCTAssertEqual(result.failed, 0)
        XCTAssertTrue(result.hasWritten)
        return Array(memory[commandBytes...])
    }

    func testFacetVideoMatricesReplacementAndLifetime() throws {
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        let fixtures: [(UInt8, UInt8, UInt8, FacetContext.VideoMatrix, [Int])] = [
            (16, 128, 128, .bt601, [0, 0, 0, 255]),
            (235, 128, 128, .bt709, [255, 255, 255, 255]),
            (100, 90, 180, .bt601, [181, 70, 21, 255]),
            (100, 90, 180, .bt709, [191, 78, 18, 255])
        ]
        for (y, cb, cr, matrix, expected) in fixtures {
            weak var released: VideoFrameTextures?
            try autoreleasepool {
                var made: CVPixelBuffer?
                let attributes: [CFString: Any] = [kCVPixelBufferMetalCompatibilityKey: true,
                    kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]]
                XCTAssertEqual(CVPixelBufferCreate(kCFAllocatorDefault, 64, 64,
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes as CFDictionary, &made), kCVReturnSuccess)
                let pixels = try XCTUnwrap(made)
                XCTAssertEqual(CVPixelBufferLockBaseAddress(pixels, []), kCVReturnSuccess)
                let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 0))
                memset(luma, Int32(y), CVPixelBufferGetBytesPerRowOfPlane(pixels, 0) * 64)
                let chroma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 1)).assumingMemoryBound(to: UInt8.self)
                for row in 0..<32 {
                    for column in 0..<32 {
                        let offset = row * CVPixelBufferGetBytesPerRowOfPlane(pixels, 1) + column * 2
                        chroma[offset] = cb; chroma[offset + 1] = cr
                    }
                }
                XCTAssertEqual(CVPixelBufferUnlockBaseAddress(pixels, []), kCVReturnSuccess)
                let frame = VideoDecoder.Frame(pixels: pixels, time: .zero, duration: CMTime(value: 1, timescale: 30))
                let views = try VideoFrameTextures(frame: frame, cache: cache)
                released = views
                XCTAssertFalse(context.importVideo(views, name: 0, matrix: matrix))
                XCTAssertTrue(context.importVideo(views, name: 1, matrix: matrix))
            }
            // Only submitted GPU work owns the input now; readback also waits for that conversion.
            let bytes = try readVideo(context)
            for offset in stride(from: 0, to: bytes.count, by: 4) {
                for channel in 0..<4 { XCTAssertEqual(Int(bytes[offset + channel]), expected[channel], accuracy: 1) }
            }
            XCTAssertNil(released)
        }
    }
    func testVideoCanvasPreservesTopAndBottom() throws {
        let renderer = try XCTUnwrap(FacetRenderer()), context = FacetContext(renderer)
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        var made: CVPixelBuffer?
        let attributes: [CFString: Any] = [kCVPixelBufferMetalCompatibilityKey: true,
            kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]]
        XCTAssertEqual(CVPixelBufferCreate(kCFAllocatorDefault, 64, 64,
            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes as CFDictionary, &made), kCVReturnSuccess)
        let pixels = try XCTUnwrap(made)
        XCTAssertEqual(CVPixelBufferLockBaseAddress(pixels, []), kCVReturnSuccess)
        let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 0))
        let stride = CVPixelBufferGetBytesPerRowOfPlane(pixels, 0)
        for row in 0..<64 { memset(luma + row * stride, row < 32 ? 32 : 192, 64) }
        memset(try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 1)), 128,
            CVPixelBufferGetBytesPerRowOfPlane(pixels, 1) * 32)
        XCTAssertEqual(CVPixelBufferUnlockBaseAddress(pixels, []), kCVReturnSuccess)
        let frame = VideoDecoder.Frame(pixels: pixels, time: .zero, duration: CMTime(value: 1, timescale: 30))
        let views = try VideoFrameTextures(frame: frame, cache: cache)
        XCTAssertTrue(context.importVideo(views, name: 1, matrix: .bt709))
        for size in [64, 128] {
            let commandBytes = MemoryLayout<FacetCanvasCommand>.size
            let memory = UnsafeMutableRawBufferPointer.allocate(byteCount: commandBytes + size * size * 4, alignment: 16)
            defer { memory.deallocate() }
            memory.initializeMemory(as: UInt8.self, repeating: 0)
            var command = FacetCanvasCommand()
            command.command = FacetShowCanvas.rawValue; command.wordCount = UInt32(commandBytes / 4)
            command.name = 1; command.isWeakened = 1
            command.shownWidth = UInt32(size); command.shownHeight = UInt32(size)
            command.clip = (0, 0, Int32(size), Int32(size))
            command.width = UInt32(size); command.height = UInt32(size); command.rowPixels = UInt32(size)
            command.place = UInt32(commandBytes)
            memory.storeBytes(of: command, as: FacetCanvasCommand.self)
            let result = context.run(memory, commandBytes: commandBytes, ram: nil, ramPlace: 0)
            XCTAssertEqual(result.failed, 0)
            XCTAssertTrue(result.hasWritten)
            for (row, shade) in [(size / 4, 19), (size * 3 / 4, 205)] {
                let offset = commandBytes + (row * size + size / 2) * 4
                XCTAssertEqual(memory[offset], 255)
                for channel in 1...3 { XCTAssertEqual(Int(memory[offset + channel]), shade, accuracy: 2, "canvas row \(row) at size \(size)") }
            }
        }
    }

    func testFacetVideoDrainWithoutReadback() throws {
        final class WeakFrame {
            weak var value: VideoFrameTextures?
            init(_ value: VideoFrameTextures) { self.value = value }
        }
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        let frame = try XCTUnwrap(decoder.takeFrame())
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        XCTAssertTrue(context.finish())
        for useEmptyBatch in [false, true] {
            var released: [WeakFrame] = []
            // More than the tracking bound, without intervening readback or explicit drains.
            for _ in 0..<24 {
                try autoreleasepool {
                    let views = try VideoFrameTextures(frame: frame, cache: cache)
                    released.append(WeakFrame(views))
                    XCTAssertTrue(context.importVideo(views, name: 1, matrix: .bt709))
                }
            }
            if useEmptyBatch {
                let result = context.run(UnsafeMutableRawBufferPointer(start: nil, count: 0),
                    commandBytes: 0, ram: nil, ramPlace: 0)
                XCTAssertEqual(result.failed, 0)
            } else { XCTAssertTrue(context.finish()) }
            XCTAssertTrue(released.allSatisfy { $0.value == nil })
            XCTAssertTrue(context.finish())
            let bytes = try readVideo(context)
            XCTAssertEqual(Int(bytes[0]), 19, accuracy: 5)
            XCTAssertEqual(bytes[3], 255)
        }
    }

    func testFacetDeviceVideoReadbackAndLifecycle() throws {
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertEqual(decoder.backend, .hardware)
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        let frame = try XCTUnwrap(decoder.takeFrame())
        let bus = try MemoryBus(ramSize: 1 << 20, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        bus.isLittleEndian = true
        let facet = Facet(bus: bus)
        defer { facet.reset() }
        XCTAssertEqual(facet.readRegister(0), 1)
        let request = UnsafeMutableRawPointer(bus.ramPointer + 256)
        let work = UnsafeMutableRawPointer(bus.ramPointer + 16384)
        let commandBytes = MemoryLayout<FacetTexelsCommand>.size
        func batch(readback: Bool = false, context: UInt32 = 1) throws {
            let words: [UInt32] = [16384, 32768, readback ? UInt32(commandBytes) : 0, 0, 0, context, 1, 0, 0, 0, 0]
            for (index, word) in words.enumerated() { request.storeBytes(of: word.littleEndian, toByteOffset: index * 4, as: UInt32.self) }
            if readback {
                var command = FacetTexelsCommand()
                command.command = FacetTakeTexels.rawValue; command.wordCount = UInt32(commandBytes / 4)
                command.name = 7; command.rowCount = 64; command.place = UInt32(commandBytes)
                work.storeBytes(of: command, as: FacetTexelsCommand.self)
            }
            let finished = expectation(description: "Facet device batch")
            facet.onDone = { finished.fulfill() }
            facet.writeRegister(0x10, 256)
            XCTAssertTrue(facet.isBusy)
            XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            guard XCTWaiter.wait(for: [finished], timeout: 10) == .completed else {
                XCTFail("Facet device did not finish")
                throw VideoDecoder.Failure(status: kVTParameterErr)
            }
            facet.settle()
            facet.onDone = {}
            XCTAssertFalse(facet.isBusy)
            XCTAssertTrue(facet.raisesInterrupt)
            XCTAssertEqual(request.load(fromByteOffset: 24, as: UInt32.self), 0)
            XCTAssertEqual(request.load(fromByteOffset: 28, as: UInt32.self), 0)
            facet.writeRegister(0x1C, 0)
            XCTAssertFalse(facet.raisesInterrupt)
        }
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        try batch()
        XCTAssertFalse(facet.importVideo(frame, context: UInt32(Facet.contextCount), name: 7, matrix: .bt709))
        XCTAssertFalse(facet.importVideo(frame, context: 2, name: 7, matrix: .bt709))
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 0, matrix: .bt709))
        facet.isEnabled = false
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        facet.isEnabled = true
        bus.isLittleEndian = false
        XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        bus.isLittleEndian = true
        let renderer = try XCTUnwrap(FacetRenderer())
        let reference = FacetContext(renderer)
        var cache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &cache), kCVReturnSuccess)
        let views = try VideoFrameTextures(frame: frame, cache: XCTUnwrap(cache))
        XCTAssertTrue(reference.importVideo(views, name: 7, matrix: .bt709))
        let expected = try readVideo(reference, name: 7)
        for useReset in [false, true] {
            XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            try batch()
            try batch(readback: true)
            XCTAssertEqual(Array(UnsafeRawBufferPointer(start: work + commandBytes, count: expected.count)), expected)
            // Closing or resetting also drains a conversion that has not been read back.
            XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            if useReset { facet.reset() } else { facet.writeRegister(0x18, 1) }
            XCTAssertFalse(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
            try batch()
        }
        XCTAssertTrue(facet.importVideo(frame, context: 1, name: 7, matrix: .bt709))
        try batch(readback: true)
        XCTAssertEqual(Array(UnsafeRawBufferPointer(start: work + commandBytes, count: expected.count)), expected)
        XCTAssertEqual(facet.failureCount, 0)
    }
    func testFacetVideoTransfers() throws {
        XCTAssertEqual(MemoryLayout<FacetTransferCommand>.size, 40)
        let sample = try XCTUnwrap(try samples(count: 1).first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        let frame = try XCTUnwrap(decoder.takeFrame())
        let bus = try MemoryBus(ramSize: 1 << 20, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        bus.isLittleEndian = true
        let facet = Facet(bus: bus)
        defer { facet.reset() }
        let request = UnsafeMutableRawPointer(bus.ramPointer + 256)
        let work = UnsafeMutableRawBufferPointer(start: bus.ramPointer + 16384, count: 32768)
        func run(_ bytes: UInt32, context: UInt32 = 1, later: UInt32 = 0, failed: UInt32 = 0) throws {
            let words: [UInt32] = [16384, UInt32(work.count), bytes, 0, 0, context, 1, 0, later, 0, 0]
            for (index, word) in words.enumerated() { request.storeBytes(of: word.littleEndian, toByteOffset: index * 4, as: UInt32.self) }
            let finished = expectation(description: "video transfer")
            facet.onDone = { finished.fulfill() }
            facet.writeRegister(0x10, 256)
            guard XCTWaiter.wait(for: [finished], timeout: 10) == .completed else {
                XCTFail("video transfer did not finish")
                throw VideoDecoder.Failure(status: kVTInvalidSessionErr)
            }
            facet.settle(); facet.onDone = {}
            XCTAssertFalse(facet.isBusy)
            XCTAssertEqual(request.load(fromByteOffset: 24, as: UInt32.self), 0)
            XCTAssertEqual(request.load(fromByteOffset: 28, as: UInt32.self), failed)
            facet.writeRegister(0x1C, 0)
        }
        @discardableResult func send(_ operation: FacetTransferOperation, name: UInt32 = 7, token: [UInt32] = [0, 0, 0, 0],
                                    context: UInt32 = 1, later: UInt32 = 0, failed: UInt32 = 0, bytes: UInt32 = 40,
                                    change: ((inout FacetTransferCommand) -> Void)? = nil) throws -> [UInt32] {
            work.initializeMemory(as: UInt8.self, repeating: 0xA5)
            var command = FacetTransferCommand()
            command.command = FacetTransfer.rawValue; command.wordCount = 10
            command.operation = operation.rawValue; command.name = name
            command.token = (token[0], token[1], token[2], token[3])
            command.replyPlace = operation == FacetTransferExport ? 64 : 0
            change?(&command)
            work.storeBytes(of: command, as: FacetTransferCommand.self)
            try run(bytes, context: context, later: later, failed: failed)
            if failed != 0 || operation != FacetTransferExport {
                XCTAssertTrue(work[64..<80].allSatisfy { $0 == 0xA5 })
                return []
            }
            let handle = (0..<4).map { work.load(fromByteOffset: 64 + $0 * 4, as: UInt32.self) }
            XCTAssertFalse(handle.allSatisfy { $0 == 0 })
            return handle
        }
        func read(_ context: UInt32, name: UInt32 = 7, failed: UInt32 = 0) throws -> [UInt8] {
            work.initializeMemory(as: UInt8.self, repeating: 0xA5)
            var command = FacetTexelsCommand()
            command.command = FacetTakeTexels.rawValue; command.wordCount = 8
            command.name = name; command.rowCount = 64; command.place = 128
            work.storeBytes(of: command, as: FacetTexelsCommand.self)
            try run(32, context: context, failed: failed)
            return Array(work[128..<128 + 64 * 64 * 4])
        }
        func put(_ name: UInt32 = 7) {
            XCTAssertTrue(facet.importVideo(frame, context: 1, name: name, matrix: .bt709))
        }
        try run(0)
        put()
        let expected = try read(1)
        for change: (inout FacetTransferCommand) -> Void in [
            { $0.wordCount = 9 }, { $0.reserved = 1 }, { $0.replyPlace = 65 },
            { $0.replyPlace = 0 }, { $0.replyPlace = 32 }, { $0.replyPlace = 32760 },
            { $0.replyPlace = UInt32.max }, { $0.token.0 = 1 }, { $0.name = 0 }, { $0.operation = 99 }
        ] { try send(FacetTransferExport, failed: 1, change: change) }
        for bytes: UInt32 in [4, 36, 44] { try send(FacetTransferExport, failed: 1, bytes: bytes) }
        try send(FacetTransferExport, later: 1, failed: 1)
        XCTAssertEqual(try read(1), expected)
        let first = try send(FacetTransferExport)
        try send(FacetTransferExport, failed: 1)
        _ = try read(1, failed: 1)
        try send(FacetTransferAdopt, token: [0, 0, 0, 0], context: 2, failed: 1)
        try send(FacetTransferAdopt, name: 0, token: first, context: 2, failed: 1)
        try send(FacetTransferAdopt, token: first, context: 2, failed: 1, change: { $0.replyPlace = 64 })
        try send(FacetTransferAdopt, token: first, context: 2)
        try send(FacetTransferAdopt, name: 8, token: first, context: 2, failed: 1)
        try send(FacetTransferDiscard, name: 0, token: first, failed: 1)
        XCTAssertEqual(try read(2), expected)
        put()
        let second = try send(FacetTransferExport)
        try send(FacetTransferAdopt, token: second, context: 2, failed: 1)
        try send(FacetTransferAdopt, name: 8, token: second, context: 2)
        put()
        let discarded = try send(FacetTransferExport)
        try send(FacetTransferDiscard, name: 7, token: discarded, failed: 1)
        try send(FacetTransferDiscard, name: 0, token: discarded, failed: 1, change: { $0.replyPlace = 64 })
        try send(FacetTransferDiscard, name: 0, token: discarded)
        try send(FacetTransferDiscard, name: 0, token: discarded, failed: 1)
        try send(FacetTransferAdopt, token: discarded, context: 3, failed: 1)
        put()
        let revoked = try send(FacetTransferExport)
        facet.writeRegister(0x18, 1)
        try send(FacetTransferAdopt, token: revoked, context: 3, failed: 1)
        XCTAssertEqual(try read(2), expected)
        XCTAssertEqual(try read(2, name: 8), expected)
        try run(0)
        var handles: [[UInt32]] = []
        for _ in 0..<32 {
            put()
            handles.append(try send(FacetTransferExport))
        }
        XCTAssertEqual(Set(handles).count, 32)
        put()
        try send(FacetTransferExport, failed: 1)
        XCTAssertEqual(try read(1), expected)
        try send(FacetTransferDiscard, name: 0, token: handles.removeLast())
        handles.append(try send(FacetTransferExport))
        facet.reset()
        for handle in handles { try send(FacetTransferAdopt, token: handle, context: 3, failed: 1) }
        _ = try read(2, failed: 1)
        try run(0)
        put()
        let afterReset = try send(FacetTransferExport)
        try send(FacetTransferAdopt, token: afterReset, context: 2)
        XCTAssertEqual(try read(2), expected)
        var ordinary = FacetTextureCommand()
        ordinary.command = FacetMakeTexture.rawValue; ordinary.wordCount = UInt32(MemoryLayout<FacetTextureCommand>.size / 4)
        ordinary.name = 9; ordinary.format = FacetBytes.rawValue
        ordinary.width = 64; ordinary.height = 64; ordinary.depth = 1; ordinary.levels = 1; ordinary.samples = 1
        work.storeBytes(of: ordinary, as: FacetTextureCommand.self)
        try run(UInt32(MemoryLayout<FacetTextureCommand>.size))
        try send(FacetTransferExport, name: 9, failed: 1)
    }

    func testFacetVideoServiceRoutingAndLifecycle() throws {
        XCTAssertEqual(MemoryLayout<FacetVideoCommand>.size, 40)
        XCTAssertEqual(MemoryLayout<FacetVideoReply>.size, Int(FACET_VIDEO_REPLY_BYTES))
        XCTAssertEqual(MemoryLayout<FacetVideoReply>.offset(of: \.presentationTime), 16)
        XCTAssertEqual(MemoryLayout<FacetVideoReply>.offset(of: \.width), 40)
        let bus = try MemoryBus(ramSize: 1 << 20, rom: [UInt8](repeating: 0, count: MemoryBus.romSize))
        bus.isLittleEndian = true
        let facet = Facet(bus: bus)
        defer { facet.reset() }
        let request = UnsafeMutableRawPointer(bus.ramPointer + 256)
        let work = UnsafeMutableRawBufferPointer(start: bus.ramPointer + 16384, count: 32768)
        func run(_ commandBytes: UInt32, context: UInt32 = 1, later: UInt32 = 0, failed: UInt32 = 0) throws {
            let words: [UInt32] = [16384, UInt32(work.count), commandBytes, 0, 0, context, 1, 0, later, 0, 0]
            for (index, word) in words.enumerated() { request.storeBytes(of: word.littleEndian, toByteOffset: index * 4, as: UInt32.self) }
            let done = expectation(description: "video service request")
            facet.onDone = { done.fulfill() }
            facet.writeRegister(0x10, 256)
            XCTAssertTrue(facet.isBusy)
            guard XCTWaiter.wait(for: [done], timeout: 10) == .completed else {
                XCTFail("video service did not finish")
                throw VideoDecoder.Failure(status: kVTInvalidSessionErr)
            }
            facet.settle(); facet.onDone = {}
            XCTAssertFalse(facet.isBusy)
            XCTAssertTrue(facet.raisesInterrupt)
            XCTAssertEqual(request.load(fromByteOffset: 24, as: UInt32.self), 0)
            XCTAssertEqual(request.load(fromByteOffset: 28, as: UInt32.self), failed)
            facet.writeRegister(0x1C, 0)
        }
        @discardableResult func send(_ operation: FacetVideoOperation, packet: [UInt8] = [], session: UInt32 = 1,
                                    context: UInt32 = 1, expected: FacetVideoStatus = FacetVideoOK,
                                    change: ((inout FacetVideoCommand) -> Void)? = nil,
                                    later: UInt32 = 0, failed: UInt32 = 0, commandBytes: UInt32 = 40) throws -> FacetVideoReply {
            work.initializeMemory(as: UInt8.self, repeating: 0xA5)
            var command = FacetVideoCommand()
            command.command = FacetVideo.rawValue; command.wordCount = 10
            command.operation = operation.rawValue; command.session = session; command.replyPlace = 64
            if !packet.isEmpty {
                command.packetPlace = 129; command.packetBytes = UInt32(packet.count)
                packet.withUnsafeBytes { work.baseAddress!.advanced(by: 129).copyMemory(from: $0.baseAddress!, byteCount: $0.count) }
            }
            if operation == FacetVideoTake { command.texture = 7; command.matrix = 709 }
            change?(&command)
            work.storeBytes(of: command, as: FacetVideoCommand.self)
            try run(commandBytes, context: context, later: later, failed: failed)
            if failed != 0 {
                XCTAssertTrue(work[64..<112].allSatisfy { $0 == 0xA5 }, "invalid envelope must not write its reply")
                return FacetVideoReply()
            }
            let reply = work.load(fromByteOffset: 64, as: FacetVideoReply.self)
            XCTAssertEqual(reply.status, expected.rawValue)
            return reply
        }
        func readback(_ expected: [UInt8]) throws {
            var command = FacetTexelsCommand()
            command.command = FacetTakeTexels.rawValue; command.wordCount = 8
            command.name = 7; command.rowCount = 64; command.place = 128
            work.storeBytes(of: command, as: FacetTexelsCommand.self)
            try run(32)
            let pixels = work[128..<128 + 64 * 64 * 4]
            XCTAssertTrue(pixels.elementsEqual(expected))
        }
        for codec in [kCMVideoCodecType_H264, kCMVideoCodecType_HEVC] {
            let input = try samples(codec: codec, count: VideoDecoder.capacity + 1)
            let config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(input[0])))
            let packets = try input.map(framePacket)
            // Compare with the existing direct decoder/import path, not ideal pre-compression pixels.
            let referenceDecoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(input[0])), allowSoftwareFallback: false)
            defer { referenceDecoder.close() }
            let renderer = try XCTUnwrap(FacetRenderer()), reference = FacetContext(renderer)
            var cache: CVMetalTextureCache?
            XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &cache), kCVReturnSuccess)
            var expected: [[UInt8]] = []
            for sample in input {
                XCTAssertTrue(try referenceDecoder.submit(sample))
                try referenceDecoder.finish()
                let views = try VideoFrameTextures(frame: XCTUnwrap(referenceDecoder.takeFrame()), cache: XCTUnwrap(cache))
                XCTAssertTrue(reference.importVideo(views, name: 1, matrix: .bt709))
                expected.append(try readVideo(reference))
            }
            try send(FacetVideoTake, expected: FacetVideoMissing)
            let opened = try send(FacetVideoOpen, packet: config)
            XCTAssertEqual(opened.backend, FacetVideoHardware.rawValue)
            XCTAssertEqual(opened.detail, 0)
            try send(FacetVideoOpen, packet: config, expected: FacetVideoInvalid)
            try send(FacetVideoTake, expected: FacetVideoEmpty)
            try send(FacetVideoTake, context: 2, expected: FacetVideoMissing)
            try send(FacetVideoOpen, packet: config, context: 2)
            try send(FacetVideoClose, context: 2)
            for packet in packets.prefix(VideoDecoder.capacity) { try send(FacetVideoSubmit, packet: packet) }
            try send(FacetVideoSubmit, packet: packets.last!, expected: FacetVideoRetry)
            try send(FacetVideoDrain)
            // Invalid targets must not consume an output frame.
            try send(FacetVideoTake, expected: FacetVideoInvalid, change: { $0.matrix = 2020 })
            try send(FacetVideoTake, expected: FacetVideoInvalid, change: { $0.texture = 0 })
            for index in 0..<VideoDecoder.capacity {
                let reply = try send(FacetVideoTake)
                XCTAssertEqual(reply.backend, FacetVideoHardware.rawValue)
                XCTAssertEqual(reply.width, 64); XCTAssertEqual(reply.height, 64)
                XCTAssertEqual(CMTimeCompare(CMTime(value: reply.presentationTime, timescale: Int32(reply.timescale)), CMSampleBufferGetPresentationTimeStamp(input[index])), 0)
                XCTAssertEqual(reply.flags, MediaVideoHasDuration.rawValue)
                XCTAssertEqual(CMTimeCompare(CMTime(value: reply.duration, timescale: Int32(reply.durationScale)), CMSampleBufferGetDuration(input[index])), 0)
                try readback(expected[index])
            }
            try send(FacetVideoTake, expected: FacetVideoEmpty)
            try send(FacetVideoSubmit, packet: packets.last!)
            try send(FacetVideoDrain)
            let last = try send(FacetVideoTake)
            XCTAssertEqual(CMTimeCompare(CMTime(value: last.presentationTime, timescale: Int32(last.timescale)), CMSampleBufferGetPresentationTimeStamp(input.last!)), 0)
            try run(0)
            try send(FacetVideoClose)
            try readback(expected.last!)
            try send(FacetVideoTake, expected: FacetVideoMissing)
            // Bounds and unsupported envelopes do not create sessions or write replies.
            for change: (inout FacetVideoCommand) -> Void in [
                { $0.wordCount = 9 }, { $0.reserved = 1 }, { $0.replyPlace = 65 }, { $0.replyPlace = 0 },
                { $0.replyPlace = 32760 }, { $0.replyPlace = 128 }, { $0.packetPlace = 0 },
                { $0.packetPlace = UInt32.max }, { $0.packetBytes = UInt32.max }
            ] { try send(FacetVideoOpen, packet: config, change: change, failed: 1) }
            try send(FacetVideoOpen, packet: config, later: 1, failed: 1)
            try send(FacetVideoOpen, packet: config, failed: 1, commandBytes: 44)
            try send(FacetVideoClose, change: { $0.packetPlace = 128 }, failed: 1)
            try send(FacetVideoClose, session: 0, expected: FacetVideoInvalid)
            try send(FacetVideoClose, expected: FacetVideoInvalid, change: { $0.operation = 99 })
            try send(FacetVideoOpen, packet: [0], expected: FacetVideoFailed)
            try send(FacetVideoTake, expected: FacetVideoMissing)
            for session in 1...FACET_VIDEO_SESSIONS { try send(FacetVideoOpen, packet: config, session: session) }
            try send(FacetVideoOpen, packet: config, session: 5, expected: FacetVideoFull)
            try send(FacetVideoSubmit, packet: [0], expected: FacetVideoFailed)
            try send(FacetVideoSubmit, packet: packets[0])
            facet.writeRegister(0x18, 1)
            try send(FacetVideoTake, expected: FacetVideoMissing)
            try send(FacetVideoOpen, packet: config)
            try send(FacetVideoSubmit, packet: packets[0])
            facet.reset()
            try send(FacetVideoTake, expected: FacetVideoMissing)
            try send(FacetVideoOpen, packet: config)
            try send(FacetVideoSubmit, packet: packets[0])
            try send(FacetVideoClose)
            try send(FacetVideoTake, expected: FacetVideoMissing)
        }
    }

    #if arch(arm64)
    /// Samples the guest framebuffer after the real browser and window server; not physical scanout.
    func testFullResolutionVideoThroughDesktop() throws {
        try fullResolutionVideoThroughDesktop(slowMediaTimer: false)
    }

    func testVideoPresentationDoesNotWaitForScriptTimers() throws {
        try fullResolutionVideoThroughDesktop(slowMediaTimer: true)
    }

    func testFullResolutionVideoPixelsBeforeHTTPCompletion() throws {
        try fullResolutionVideoThroughDesktop(slowMediaTimer: false, phased: true)
    }

    func testThirtySecondPhasedVideoThroughDesktop() throws {
        try fullResolutionVideoThroughDesktop(slowMediaTimer: false, phased: true, seconds: 30)
    }

    private final class MovieSegments: NSObject, AVAssetWriterDelegate, @unchecked Sendable {
        let lock = NSLock()
        var bytes = Data()
        func assetWriter(_ writer: AVAssetWriter, didOutputSegmentData segmentData: Data, segmentType: AVAssetSegmentType) {
            lock.withLock { bytes.append(segmentData) }
        }
    }

    func testVideoStartupSurvivesRepeatedPlayDuringFirstPicture() throws {
        try fullResolutionVideoThroughDesktop(slowMediaTimer: false, phased: true, repeatStartupPlay: true)
    }

    private func fullResolutionVideoThroughDesktop(slowMediaTimer: Bool, phased: Bool = false, seconds: Int = 3, repeatStartupPlay: Bool = false) throws {
        guard Self.buildFolder.lastPathComponent == "Arm64" else { throw XCTSkip("run with Tests/arm64.sh VideoDecoderTests") }
        let testStart = ProcessInfo.processInfo.systemUptime
        var phaseStart = testStart
        func phase(_ name: String) {
            let now = ProcessInfo.processInfo.systemUptime
            print("DESKTOP_PHASE \(name) seconds=\(now - phaseStart) elapsed_s=\(now - testStart)")
            phaseStart = now
        }
        defer { phase("total-exit") }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("desktop-video-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer {
            try? FileManager.default.removeItem(at: folder)
            phase("temporary-cleanup")
        }
        let root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("Root"), to: root)
        for name in ["System/Programs/webpage", "Apps/StrataSphere"] {
            let target = root.appendingPathComponent(name)
            try FileManager.default.removeItem(at: target)
            let built = name.hasPrefix("System/") ? String(name.dropFirst(7)) : name
            try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent(built), to: target)
        }
        try FileManager.default.copyItem(at: Self.buildFolder.appendingPathComponent("BootROM.bin"), to: folder.appendingPathComponent("BootROM.bin"))
        phase("root-copy")
        for (width, height, rate): (Int, Int, Int32) in [(1920, 1080, 60), (3840, 2160, 30)] {
            defer { phase("\(height)-scope-exit") }
            let frameCount = Int(rate) * seconds, idBits = seconds > 3 ? 12 : 8
            let idMask = (1 << idBits) - 1
            let input = try samples(count: frameCount, width: width, height: height, rate: rate, frameIDs: true, fragmented: phased, idBits: idBits)
            phase("\(height)-encode")
            let movie = folder.appendingPathComponent("\(height).mp4")
            let segments = MovieSegments()
            let writer: AVAssetWriter
            if phased {
                writer = AVAssetWriter(contentType: .mpeg4Movie)
                writer.outputFileTypeProfile = .mpeg4AppleHLS
                writer.preferredOutputSegmentInterval = CMTime(value: 1, timescale: 2)
                writer.initialSegmentStartTime = .zero
                writer.delegate = segments
            } else { writer = try AVAssetWriter(outputURL: movie, fileType: .mp4) }
            let track = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: try XCTUnwrap(CMSampleBufferGetFormatDescription(input[0])))
            writer.add(track); XCTAssertTrue(writer.startWriting()); writer.startSession(atSourceTime: .zero)
            for sample in input {
                let deadline = Date().addingTimeInterval(10)
                while !track.isReadyForMoreMediaData && writer.status == .writing && Date() < deadline { Thread.sleep(forTimeInterval: 0.001) }
                XCTAssertTrue(track.isReadyForMoreMediaData)
                XCTAssertTrue(track.append(sample), String(describing: writer.error))
            }
            track.markAsFinished()
            let finished = expectation(description: "desktop silent MP4")
            writer.finishWriting { finished.fulfill() }
            XCTAssertEqual(XCTWaiter.wait(for: [finished], timeout: 10), .completed)
            XCTAssertEqual(writer.status, .completed, String(describing: writer.error))
            let body = try phased ? segments.lock.withLock { segments.bytes } : Data(contentsOf: movie)
            phase("\(height)-mux")
            var firstFragmentEnd = 0
            if phased {
                var sawFragment = false, sawMedia = false
                while firstFragmentEnd + 8 <= body.count {
                    let offset = firstFragmentEnd
                    var length = body[offset..<offset + 4].reduce(UInt64(0)) { ($0 << 8) | UInt64($1) }
                    let kind = String(decoding: body[offset + 4..<offset + 8], as: UTF8.self)
                    var header = 8
                    if length == 1 {
                        guard offset + 16 <= body.count else { XCTFail("short extended fixture box"); return }
                        length = body[offset + 8..<offset + 16].reduce(UInt64(0)) { ($0 << 8) | UInt64($1) }
                        header = 16
                    } else if length == 0 { length = UInt64(body.count - offset) }
                    guard length >= header && length <= body.count - offset else { XCTFail("invalid fixture box \(kind) size=\(length)"); return }
                    firstFragmentEnd += Int(length)
                    if kind == "moof" { sawFragment = true }
                    if kind == "mdat" && sawFragment && length > header { sawMedia = true; break }
                }
                XCTAssertTrue(sawFragment && sawMedia, "fixture must contain fragmented media")
                XCTAssertGreaterThan(firstFragmentEnd, 8)
                XCTAssertLessThan(firstFragmentEnd, body.count, "fixture must have later fragments")
                guard firstFragmentEnd > 8 && firstFragmentEnd < body.count else { return }
            }
            let pixelsSeen = DispatchSemaphore(value: 0), deliveryLock = NSLock()
            var released = false, releasedAfterPixels = false
            let html = """
            <html><head><title>ready</title><style>html,body{margin:0;overflow:hidden}video{display:block;width:\(width)px;height:\(height)px}</style></head><body><video id="film" src="film.mp4"></video><script>
            const film = document.getElementById('film');
            let delayedMediaTimers = 0;
            if (\(slowMediaTimer ? "true" : "false")) {
                const originalTimeout = window.setTimeout;
                window.setTimeout = (call, delay, ...args) => {
                    if (delay === 16) { delay = 250; delayedMediaTimers++; }
                    return originalTimeout(call, delay, ...args);
                };
            }
            let repeatedStartup = false;
            if (\(repeatStartupPlay ? "true" : "false")) film.addEventListener('loadedmetadata', () => {
                repeatedStartup = true;
                const until = performance.now() + 250;
                const again = () => {
                    for (let call = 0; call < 32; call++) film.play().catch(() => { document.title = 'failed'; });
                    if (performance.now() < until) setTimeout(again, 1);
                };
                again();
            });
            film.addEventListener('error', () => { document.title = 'failed'; });
            film.addEventListener('ended', () => { document.title = film.videoWidth === \(width) && film.videoHeight === \(height) && (\(slowMediaTimer ? "false" : "true") || delayedMediaTimers > 0) && (\(repeatStartupPlay ? "false" : "true") || repeatedStartup) ? 'ended' : 'failed'; });
            film.addEventListener('click', () => { film.play().catch(() => { document.title = 'failed'; }); });
            </script></body></html>
            """
            let server = try WebServer { path, _, send in
                let content = path == "/film.mp4" ? body : Data(html.utf8)
                let head = WebServer.head("200 OK", "Content-Type: \(path == "/film.mp4" ? "video/mp4" : "text/html; charset=utf-8")", "Content-Length: \(content.count)", "Connection: close")
                if phased && path == "/film.mp4" {
                    send(head + content.prefix(firstFragmentEnd))
                    let observed = pixelsSeen.wait(timeout: .now() + 5) == .success
                    deliveryLock.withLock { released = true; releasedAfterPixels = observed }
                    send(Data(content.dropFirst(firstFragmentEnd)))
                } else { send(head + content) }
            }
            defer { pixelsSeen.signal() }
            phase("\(height)-server")
            let image = folder.appendingPathComponent("X51.img")
            try SystemVolume.create(at: image, from: root, name: "Video test", megabytes: nil)
            do {
                let volume = try VolumeImage(mounting: FileVolumeMedium(url: image))
                let home = try volume.node(at: "Home")
                let desktop = try volume.entries(of: home)[".desktop"] ?? volume.create(".desktop", in: home, kind: VolumeImage.kindDirectory, permissions: 0o755, owner: SystemVolume.desktopUser)
                let settings = try volume.entries(of: desktop)["System"] ?? volume.create("System", in: desktop, kind: VolumeImage.kindFile, permissions: 0o644, owner: SystemVolume.desktopUser)
                try volume.setAttribute("displaySize", of: settings, to: Array("\(width) \(height + 256)".utf8))
                try volume.commit()
            }
            phase("\(height)-volume")
            let computer = try startedComputer(build: folder) {
                $0.causeway.cable = Gateway()
                $0.display.addSize(width: width, height: height + 256)
            }
            defer {
                computer.discardProcessor()
                phase("\(height)-processor-cleanup")
            }
            phase("\(height)-boot")
            XCTAssertEqual([computer.display.width, computer.display.height, computer.display.scale], [width, height + 256, 1])
            _ = try output(of: "network wait", computer)
            try computer.typeOnKeyboard("/Apps/StrataSphere http://10.0.51.1:\(server.port)/ &\n")
            var opened: ListedWindow?
            for _ in 0..<200 where opened == nil {
                try computer.run(Mach5Computer.coreFrequency / 100)
                Thread.sleep(forTimeInterval: 0.005)
                opened = try windows(computer).first { $0.title == "ready" }
            }
            let small = try XCTUnwrap(opened, computer.console.transcriptText)
            try click((small.x + 42, small.y + 16), computer)
            let shown = try window("ready", computer), top = shown.y + 44
            XCTAssertEqual(shown.width, width)
            XCTAssertGreaterThanOrEqual(shown.height - 44, height)
            guard shown.width == width, shown.height - 44 >= height else { return }
            computer.display.pointerIsSeparate = true
            let pixels = UnsafeMutablePointer<UInt8>.allocate(capacity: width * (height + 256) * 4)
            defer { pixels.deallocate() }
            let copied = PrismDisplay.CopiedPicture()
            phase("\(height)-navigation")
            var frames: [(id: Int, wall: Double, guest: Double)] = []
            var earlyFrames: [Int] = []
            var invalid = 0, repeats = 0, copySeconds = 0.0
            let start = ProcessInfo.processInfo.systemUptime
            let steps = (seconds + 3) * 240
            computer.input.movePointer(x: shown.x + width / 2, y: top + height / 2)
            computer.input.button(0, down: true)
            for tick in 0..<steps {
                if tick == 1 { computer.input.button(0, down: false) }
                try computer.run(Mach5Computer.coreFrequency / 240)
                let guest = Double(tick + 1) / 240
                let wait = start + guest - ProcessInfo.processInfo.systemUptime
                if wait > 0 { Thread.sleep(forTimeInterval: wait) }
                let copyStart = ProcessInfo.processInfo.systemUptime
                computer.display.copyPicture(into: pixels, since: copied)
                let now = ProcessInfo.processInfo.systemUptime
                copySeconds += now - copyStart
                func pixel(_ x: Int, _ y: Int, _ channel: Int = 1) -> Int { Int(pixels[((top + y) * width + shown.x + x) * 4 + channel]) }
                var encoded = 0, valid = true
                for bit in 0..<idBits * 2 {
                    let shade = pixel(40 + bit * 16, height / 4 + 16)
                    if shade < 10 || (shade > 60 && shade < 170) || shade > 230 { valid = false }
                    if shade > 128 { encoded |= 1 << bit }
                }
                let id = (encoded & idMask) - 1
                valid = valid && ((encoded >> idBits) ^ (encoded & idMask)) == idMask && id >= 0 && id < frameCount
                if !valid { invalid += 1; continue }
                if id == frames.last?.id { repeats += 1; continue }
                XCTAssertGreaterThan(id, frames.last?.id ?? -1, "frame order at \(height)")
                let shade = id % 2 == 0 ? 19 : 205
                for (x, y) in [(width / 2, height / 2), (4, 4), (width - 5, 4), (4, height - 5), (width - 5, height - 5)] {
                    for channel in 1...3 { XCTAssertEqual(pixel(x, y, channel), shade, accuracy: 5, "frame \(id) at \(x),\(y)") }
                }
                frames.append((id, now - start, guest))
                if phased && earlyFrames.count < 2 {
                    deliveryLock.withLock {
                        if !released { earlyFrames.append(id) }
                    }
                    if earlyFrames.count == 2 { pixelsSeen.signal() }
                }
            }
            let wall = ProcessInfo.processInfo.systemUptime - start
            phase("\(height)-playback")
            let titles = try windows(computer).map(\.title)
            XCTAssertTrue(titles.contains("ended"), "\(titles): \(computer.console.transcriptText.suffix(2000))")
            XCTAssertFalse(titles.contains("failed"))
            XCTAssertFalse(computer.console.transcriptText.contains("panic"))
            if phased {
                XCTAssertEqual(earlyFrames.count, 2, "two distinct decoded pictures must reach the desktop before HTTP completion")
                XCTAssertTrue(deliveryLock.withLock { releasedAfterPixels }, "server must not release later fragments on timeout")
                print("PHASED_DESKTOP \(width)x\(height) pre_eof_ids=\(earlyFrames)")
            }
            // Frame-delivery regression gates, not physical-display presentation measurements.
            XCTAssertGreaterThanOrEqual(frames.count, frameCount * 9 / 10, "at least 90% of source frames must reach the desktop")
            let first = try XCTUnwrap(frames.first), last = try XCTUnwrap(frames.last)
            XCTAssertLessThanOrEqual(first.id, 2)
            XCTAssertEqual(last.id, frameCount - 1)
            XCTAssertEqual(wall, Double(seconds + 3), accuracy: 0.5, "the paced guest must keep up")
            XCTAssertEqual(last.wall - first.wall, Double(last.id - first.id) / Double(rate), accuracy: 0.2)
            let gaps = zip(frames, frames.dropFirst()).map { $1.wall - $0.wall }
            XCTAssertLessThan(gaps.max() ?? 0, 0.1, "native presentation must not stall between observed frames")
            for second in 0..<seconds {
                let delivered = frames.filter { $0.id / Int(rate) == second }.count
                XCTAssertGreaterThanOrEqual(delivered, Int(rate) * 9 / 10, "frame coverage in source second \(second) at \(height)")
            }
            print("DESKTOP_VIDEO \(width)x\(height) slow_timer=\(slowMediaTimer) phased=\(phased) seconds=\(seconds) target=\(rate) unique=\(frames.count) unobserved=\(frameCount - frames.count) repeated_samples=\(repeats) invalid_samples=\(invalid) span_s=\(last.wall - first.wall) gap_max_s=\(gaps.max() ?? 0) wall_s=\(wall) copy_s=\(copySeconds)")
            print("DESKTOP_IDS \(height) " + frames.map { "\($0.id):\($0.wall):\($0.guest)" }.joined(separator: " "))
            phase("\(height)-assertions")
            computer.discardProcessor()
            if let disk { try FileManager.default.removeItem(at: disk); self.disk = nil }
            phase("\(height)-discard-disk")
        }
    }

    func testFullResolutionBrowserVideoPictures() throws {
        let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let build = project.appendingPathComponent("X51/Build/Arm64")
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("browser-video-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        var arrivals: [Int: [(id: Int, time: Double)]] = [:]
        func start(_ program: URL, _ arguments: [String]) throws -> String {
            let process = Process(), pipe = Pipe()
            process.executableURL = program; process.arguments = arguments
            process.currentDirectoryURL = folder
            process.standardOutput = pipe; process.standardError = pipe
            try process.run()
            let limit = DispatchWorkItem { process.terminate() }
            DispatchQueue.global().asyncAfter(deadline: .now() + 120, execute: limit)
            var bytes = Data(), pending = Data()
            while true {
                let chunk = pipe.fileHandleForReading.availableData
                if chunk.isEmpty { break }
                let now = ProcessInfo.processInfo.systemUptime
                bytes.append(chunk); pending.append(chunk)
                while let newline = pending.firstIndex(of: 10) {
                    let line = String(decoding: pending[..<newline], as: UTF8.self)
                    pending.removeSubrange(...newline)
                    let fields = line.split(whereSeparator: { $0.isWhitespace })
                    if fields.count == 4 && fields[0] == "BROWSER_FRAME",
                       let height = Int(fields[1]), let id = Int(fields[2]) {
                        arrivals[height, default: []].append((id, now))
                    }
                }
            }
            process.waitUntilExit(); limit.cancel()
            let output = String(decoding: bytes, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            XCTAssertEqual(process.terminationStatus, 0, output)
            return output
        }
        let program = folder.appendingPathComponent("Mach5"), root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Bundle(for: Self.self).bundleURL.deletingLastPathComponent().appendingPathComponent("Mach5"), to: program)
        _ = try start(URL(fileURLWithPath: "/usr/bin/codesign"), ["--force", "--sign", "-", "--entitlements", project.appendingPathComponent("Mach5.entitlements").path, program.path])
        try FileManager.default.copyItem(at: build.appendingPathComponent("Root"), to: root)
        let webpage = root.appendingPathComponent("System/Programs/webpage")
        try FileManager.default.removeItem(at: webpage)
        try FileManager.default.copyItem(at: build.appendingPathComponent("Programs/webpage"), to: webpage)
        let home = root.appendingPathComponent("Home")
        // Exercise the production webpage process through the same picture protocol as Browser.c.
        // Only the test reads pixels. This excludes the window server and physical scanout.
        let source = #"""
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <unistd.h>
        #include <signal.h>
        #include <sys/wait.h>
        #include "X51.h"
        #define CHECK(x) do { if (!(x)) { printf("browser picture failed at %d\n", __LINE__); exit(1); } } while (0)
        static void sendMessage(int channel, struct X51WebMessage *message) {
            CHECK(write(channel, message, sizeof *message) == sizeof *message);
        }
        int main(int count, char **arguments) {
            CHECK(count == 4);
            int width = atoi(arguments[2]), height = atoi(arguments[3]);
            uint32_t share;
            unsigned char *pixels = x51CreateShare(width * height * 4, X51ShareVideo, &share);
            CHECK(pixels);
            char port[40]; snprintf(port, sizeof port, "video-pictures-%d", (int)getpid());
            int published = x51PublishPort(port); CHECK(published >= 0);
            int child = fork(); CHECK(child >= 0);
            if (!child) {
                close(published);
                char *args[] = { "webpage", port, NULL };
                execve("/System/Programs/webpage", args, environ); _exit(1);
            }
            struct X51PollEntry entry = { published, X51_POLL_READ, 0 };
            CHECK(x51Poll(&entry, 1, 5000) > 0);
            int channel = x51AcceptPort(published, 0); CHECK(channel >= 0); close(published);
            struct X51WebMessage message = { .kind = X51WebSetSize, .width = width, .height = height, .value = 1 };
            sendMessage(channel, &message);
            memset(&message, 0, sizeof message); message.kind = X51WebGo;
            message.textLength = strlen(arguments[1]); memcpy(message.text, arguments[1], message.textLength);
            sendMessage(channel, &message);
            uint32_t begin = x51Milliseconds(), first = 0, last = 0, longest = 0, requested = 0, latency = 0;
            int changes = 0, pictures = 0, previous = -1, ended = 0, pending = 0, ready = 0;
            int repeated = 0, seen[256] = {0};
            while (x51Milliseconds() - begin < 20000 && !ended) {
                entry = (struct X51PollEntry){ channel, X51_POLL_READ, 0 };
                if (x51Poll(&entry, 1, 100) <= 0) continue;
                CHECK(read(channel, &message, sizeof message) == sizeof message);
                if (message.kind == X51WebTitle) {
                    CHECK(message.textLength < sizeof message.text);
                    message.text[message.textLength] = 0;
                    CHECK(strcmp(message.text, "failed"));
                    if (!strcmp(message.text, "ended")) ended = 1;
                }
                if (message.kind == X51WebPictureReady) ready = 1;
                if (message.kind == X51WebPictureTaken) {
                    CHECK(pending && message.share == share); pending = 0;
                    uint32_t now = x51Milliseconds(), took = now - requested;
                    if (took > latency) latency = took;
                    pictures++;
                    unsigned char *center = pixels + ((height / 2) * width + width / 2) * 4;
                    int shade = center[1] < 60 ? 0 : center[1] > 170 && center[1] < 230 ? 1 : -1;
                    int encoded = 0, valid = 1;
                    for (int bit = 0; bit < 16; bit++) {
                        unsigned char *cell = pixels + ((height / 4 + 16) * width + 40 + bit * 16) * 4;
                        if (cell[1] < 10 || (cell[1] > 60 && cell[1] < 170) || cell[1] > 230) valid = 0;
                        if (cell[1] > 128) encoded |= 1 << bit;
                    }
                    int id = (encoded & 255) - 1;
                    valid = valid && ((encoded >> 8) ^ (encoded & 255)) == 255 && id >= 0;
                    if (shade >= 0 && valid) {
                        CHECK(id < (height == 1080 ? 180 : 90));
                        CHECK(id >= previous);
                        if (seen[id]) repeated++;
                        else {
                            seen[id] = 1;
                            CHECK(center[0] == 255 && abs(center[1] - center[2]) < 4 && abs(center[1] - center[3]) < 4);
                            int places[] = { width + 1, width * 2 - 2, (height - 2) * width + 1, (height - 1) * width - 2 };
                            for (int i = 0; i < 4; i++) CHECK(abs(pixels[places[i] * 4 + 1] - center[1]) < 4);
                            if (!changes) first = now;
                            else if (now - last > longest) longest = now - last;
                            changes++; last = now; previous = id;
                            printf("BROWSER_FRAME %d %d %u\n", height, id, now);
                            fflush(stdout);
                        }
                    }
                }
                if (ready && !pending && !ended) {
                    message = (struct X51WebMessage){ .kind = X51WebTakePicture, .width = width, .height = height,
                        .share = share, .bytesPerRow = width * 4 };
                    sendMessage(channel, &message); pending = 1; ready = 0; requested = x51Milliseconds();
                }
            }
            close(channel); kill(child, SIGTERM); waitpid(child, NULL, 0); x51UnmapShare(pixels);
            printf("BROWSER_PICTURES %dx%d pictures=%d unique=%d unobserved=%d repeated=%d span_ms=%u longest_ms=%u request_max_ms=%u ended=%d\n",
                width, height, pictures, changes, (height == 1080 ? 180 : 90) - changes, repeated, last - first, longest, latency, ended);
            CHECK(ended && changes >= 2 && last > first);
            return 0;
        }
        """#
        let sourceURL = folder.appendingPathComponent("pictures.c")
        try source.write(to: sourceURL, atomically: true, encoding: .utf8)
        XCTAssertEqual(try start(build.appendingPathComponent("cc"), ["-I", project.appendingPathComponent("X51/Shared").path,
            "-o", home.appendingPathComponent("pictures").path, sourceURL.path]), "")
        for (width, height, rate): (Int, Int, Int32) in [(1920, 1080, 60), (3840, 2160, 30)] {
            let input = try samples(count: Int(rate) * 3, width: width, height: height, rate: rate, frameIDs: true)
            let format = try XCTUnwrap(CMSampleBufferGetFormatDescription(input[0]))
            let writer = try AVAssetWriter(outputURL: home.appendingPathComponent("\(height).mp4"), fileType: .mp4)
            let track = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: format)
            writer.add(track); XCTAssertTrue(writer.startWriting()); writer.startSession(atSourceTime: .zero)
            for sample in input {
                let deadline = Date().addingTimeInterval(10)
                while !track.isReadyForMoreMediaData && writer.status == .writing && Date() < deadline { Thread.sleep(forTimeInterval: 0.001) }
                XCTAssertTrue(track.isReadyForMoreMediaData)
                XCTAssertTrue(track.append(sample), String(describing: writer.error))
            }
            track.markAsFinished()
            let finished = expectation(description: "full-resolution silent MP4")
            writer.finishWriting { finished.fulfill() }
            XCTAssertEqual(XCTWaiter.wait(for: [finished], timeout: 10), .completed)
            XCTAssertEqual(writer.status, .completed, String(describing: writer.error))
            let html = """
            <html><head><title>playing</title><style>html,body{margin:0;overflow:hidden}video{display:block;width:\(width)px;height:\(height)px}</style></head><body><video id="film" src="\(height).mp4"></video><script>
            const film = document.getElementById('film');
            film.addEventListener('error', () => { document.title = 'failed'; });
            film.addEventListener('ended', () => { document.title = film.videoWidth === \(width) && film.videoHeight === \(height) ? 'ended' : 'failed'; });
            film.play().catch(() => { document.title = 'failed'; });
            </script></body></html>
            """
            try html.write(to: home.appendingPathComponent("\(height).html"), atomically: true, encoding: .utf8)
        }
        let server = try WebServer { path, _, send in
            let name = String(path.dropFirst())
            guard ["1080.html", "2160.html", "1080.mp4", "2160.mp4"].contains(name),
                  let body = try? Data(contentsOf: home.appendingPathComponent(name)) else {
                send(WebServer.head("404 Not Found", "Content-Length: 0", "Connection: close")); return
            }
            send(WebServer.head("200 OK", "Content-Type: \(name.hasSuffix(".mp4") ? "video/mp4" : "text/html; charset=utf-8")", "Content-Length: \(body.count)", "Connection: close") + body)
        }
        let address = "http://10.0.51.1:\(server.port)", disk = folder.appendingPathComponent("X51.img")
        _ = try start(program, ["create-volume", "--from", root.path, "--image", disk.path])
        let output = try start(program, ["run", "--rom", build.appendingPathComponent("BootROM.bin").path, "--disk", disk.path,
            "--real-time", "--seconds", "60", "--type", "cd /Home; ./pictures \(address)/1080.html 1920 1080; echo pictures-1080 $?; ./pictures \(address)/2160.html 3840 2160; echo pictures-2160 $?; shutdown\\n", "--processors", "1"])
        print(output)
        XCTAssertFalse(output.contains("panic") || output.contains("browser picture failed"), output)
        for height in [1080, 2160] { XCTAssertTrue(output.contains("\npictures-\(height) 0\n"), output) }
        let timing = try XCTUnwrap(output.split(separator: "\n").first { $0.contains("guest seconds in") })
        let fields = timing.split(separator: " ")
        let guest = try XCTUnwrap(Double(fields[0])), wall = try XCTUnwrap(Double(fields[4]))
        XCTAssertGreaterThanOrEqual(wall + 0.02, guest, "guest must not outrun wall time")
        XCTAssertLessThan(abs(wall - guest), 0.5, "this run must keep up for pacing measurements")
        for (height, rate) in [(1080, 60), (2160, 30)] {
            let frames = try XCTUnwrap(arrivals[height])
            XCTAssertGreaterThanOrEqual(frames.count, rate * 3 * 9 / 10, "at least 90% of source frames must reach the browser picture client")
            let first = try XCTUnwrap(frames.first), last = try XCTUnwrap(frames.last)
            XCTAssertLessThanOrEqual(first.id, 2)
            XCTAssertEqual(last.id, rate * 3 - 1)
            XCTAssertEqual(Set(frames.map(\.id)).count, frames.count)
            let span = last.time - first.time
            let gaps = zip(frames, frames.dropFirst()).map { $1.time - $0.time }
            // Serial-report receipt times, not display presentation timestamps.
            XCTAssertLessThan(gaps.max() ?? 0, 0.1, "browser picture delivery must not stall between observed frames")
            XCTAssertEqual(span, Double(last.id - first.id) / Double(rate), accuracy: 0.2)
            print("BROWSER_HOST \(height) unique=\(frames.count) unobserved=\(rate * 3 - frames.count) span_s=\(span) receipt_gap_max_s=\(gaps.max() ?? 0)")
        }
    }

    func testVideoFromAnArm64Guest() throws {
        let project = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let build = project.appendingPathComponent("X51/Build/Arm64")
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("guest-video-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        func start(_ program: URL, _ arguments: [String]) throws -> String {
            let process = Process(), pipe = Pipe()
            process.executableURL = program; process.arguments = arguments
            process.currentDirectoryURL = folder
            process.standardOutput = pipe; process.standardError = pipe
            try process.run()
            let limit = DispatchWorkItem { process.terminate() }
            DispatchQueue.global().asyncAfter(deadline: .now() + 120, execute: limit)
            let bytes = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit(); limit.cancel()
            let output = String(decoding: bytes, as: UTF8.self).replacingOccurrences(of: "\r", with: "")
            XCTAssertEqual(process.terminationStatus, 0, output)
            return output
        }
        let program = folder.appendingPathComponent("Mach5"), root = folder.appendingPathComponent("Root")
        try FileManager.default.copyItem(at: Bundle(for: Self.self).bundleURL.deletingLastPathComponent().appendingPathComponent("Mach5"), to: program)
        _ = try start(URL(fileURLWithPath: "/usr/bin/codesign"), ["--force", "--sign", "-", "--entitlements", project.appendingPathComponent("Mach5.entitlements").path, program.path])
        try FileManager.default.copyItem(at: build.appendingPathComponent("Root"), to: root)
        let webpage = root.appendingPathComponent("System/Programs/webpage")
        try FileManager.default.removeItem(at: webpage)
        try FileManager.default.copyItem(at: build.appendingPathComponent("Programs/webpage"), to: webpage)
        let home = root.appendingPathComponent("Home")
        XCTAssertEqual(try start(build.appendingPathComponent("cc"), ["-I", project.appendingPathComponent("X51/Shared").path,
            "-I", project.appendingPathComponent("X51/Toolkit").path, "-o", home.appendingPathComponent("browser-picture").path,
            project.appendingPathComponent("Tests/Compiler/browser-picture.c").path]), "")
        let compiled = try start(build.appendingPathComponent("cc"), ["-I", project.appendingPathComponent("X51/Shared").path,
            "-I", project.appendingPathComponent("X51/Web").path, "-o", home.appendingPathComponent("video").path,
            project.appendingPathComponent("Tests/Compiler/video.c").path])
        XCTAssertEqual(compiled, "")
        let includes = ["-I", project.appendingPathComponent("X51/Shared").path, "-I", project.appendingPathComponent("X51/Web").path]
        let source = project.appendingPathComponent("Tests/Compiler/mp4.c").path
        XCTAssertEqual(try start(build.appendingPathComponent("cc"), includes + ["-o", home.appendingPathComponent("mp4").path, source]), "")
        let checked = folder.appendingPathComponent("mp4-checked")
        _ = try start(URL(fileURLWithPath: "/usr/bin/clang"), ["-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined"] + includes + [source, "-o", checked.path])
        for (name, codec) in [("h264", kCMVideoCodecType_H264), ("hevc", kCMVideoCodecType_HEVC)] {
            let input = try samples(codec: codec, count: 9, distinctFrames: true)
            let format = try XCTUnwrap(CMSampleBufferGetFormatDescription(input[0]))
            let decoder = try VideoDecoder(format: format, allowSoftwareFallback: false)
            defer { decoder.close() }
            let renderer = try XCTUnwrap(FacetRenderer()), reference = FacetContext(renderer)
            var madeCache: CVMetalTextureCache?
            XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
            let cache = try XCTUnwrap(madeCache)
            var fixture = Data(), referencePictures = Set<Data>()
            func append(_ bytes: [UInt8]) {
                var size = UInt32(bytes.count).littleEndian
                withUnsafeBytes(of: &size) { fixture.append(contentsOf: $0) }
                fixture.append(contentsOf: bytes)
            }
            append(try configurationPacket(format))
            for sample in input {
                append(try framePacket(sample))
                XCTAssertTrue(try decoder.submit(sample))
                try decoder.finish()
                let views = try VideoFrameTextures(frame: XCTUnwrap(decoder.takeFrame()), cache: cache)
                XCTAssertTrue(reference.importVideo(views, name: 1, matrix: .bt709))
                let pixels = try readVideo(reference)
                XCTAssertTrue(referencePictures.insert(Data(pixels)).inserted, "guest frame ordering requires unique reference pixels")
                append(pixels)
            }
            try fixture.write(to: home.appendingPathComponent(name))
            let movie = home.appendingPathComponent(name + ".mp4")
            let writer = try AVAssetWriter(outputURL: movie, fileType: .mp4)
            let track = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: format)
            writer.add(track)
            XCTAssertTrue(writer.startWriting())
            writer.startSession(atSourceTime: .zero)
            for sample in input {
                let deadline = Date().addingTimeInterval(10)
                while !track.isReadyForMoreMediaData && writer.status == .writing && Date() < deadline { Thread.sleep(forTimeInterval: 0.001) }
                XCTAssertTrue(track.isReadyForMoreMediaData)
                XCTAssertTrue(track.append(sample), String(describing: writer.error))
            }
            track.markAsFinished()
            let finished = expectation(description: "silent MP4 written")
            writer.finishWriting { finished.fulfill() }
            XCTAssertEqual(XCTWaiter.wait(for: [finished], timeout: 10), .completed)
            XCTAssertEqual(writer.status, .completed, String(describing: writer.error))
            let fragmented = home.appendingPathComponent(name + "-fragmented.mp4")
            let result = try start(checked, [movie.path, home.appendingPathComponent(name).path, folder.appendingPathComponent(name + ".packets").path, fragmented.path])
            XCTAssertTrue(result.contains("mp4: bounds, malformed input, configuration, samples, timestamps OK"), result)
            XCTAssertTrue(result.contains("mp4: fragments, defaults, multiple runs, signed timestamps, malformed input OK"), result)
            XCTAssertTrue(result.contains("mp4: incremental splits, packets, backpressure, ordering, truncation, bounded storage OK"), result)
            let page = """
            <html><body><p id="result">browser video pending</p><video id="film" src="\(name).mp4"></video><script>
            const film = document.getElementById('film'), result = document.getElementById('result');
            let ended = 0, played = 0, reported = false;
            function fail(error) { result.textContent = 'browser video failed: ' + (error && error.message) + ' code=' + (film.error && film.error.code) + ' ended=' + ended + ' played=' + played + ' ready=' + film.readyState; }
            film.addEventListener('error', fail);
            film.addEventListener('timeupdate', () => {
                if (ended === 1 && !reported && film.currentTime > 0 && film.readyState >= 2) {
                    reported = true;
                    fetch('\(name)-progress').catch(fail);
                }
            });
            film.addEventListener('ended', () => {
                if (film.videoWidth !== 64 || film.videoHeight !== 64 || film.readyState < 2 || !film.paused) { fail(); return; }
                if (++ended === 1) { film.src = '\(name)-fragmented.mp4'; film.play().then(() => ++played, fail); }
                else if (played === 2 && reported) { film.removeAttribute('src'); film.load(); result.textContent = 'browser \(name): playback, fragmented replacement, close OK'; }
                else fail();
            });
            film.play().then(() => ++played, fail);
            </script></body></html>
            """
            try page.write(to: home.appendingPathComponent(name + ".html"), atomically: true, encoding: .utf8)
        }
        let progress = ["h264": DispatchSemaphore(value: 0), "hevc": DispatchSemaphore(value: 0)]
        let deliveryLock = NSLock()
        var earlyPlayback: [String: Double] = [:]
        let server = try WebServer { path, _, send in
            let name = String(path.split(separator: "?")[0].dropFirst())
            if name.hasSuffix("-progress"), let gate = progress[String(name.dropLast(9))] {
                gate.signal()
                send(WebServer.head("200 OK", "Content-Length: 0", "Connection: close")); return
            }
            guard ["h264.html", "hevc.html", "h264.mp4", "hevc.mp4", "h264-fragmented.mp4", "hevc-fragmented.mp4"].contains(name),
                  let body = try? Data(contentsOf: home.appendingPathComponent(name)) else {
                send(WebServer.head("404 Not Found", "Content-Length: 0", "Connection: close")); return
            }
            let head = WebServer.head("200 OK", "Content-Type: \(name.hasSuffix(".mp4") ? "video/mp4" : "text/html")", "Content-Length: \(body.count)", "Connection: close")
            guard name.hasSuffix("-fragmented.mp4") else { send(head + body); return }
            // Keep later fragments off the wire until the real decoder advances the page clock.
            // A whole-response implementation must time out here, even if it eventually plays.
            var end = 0
            while end + 8 <= body.count {
                let length = body[end..<end + 4].reduce(0) { ($0 << 8) | Int($1) }
                guard length >= 8 && length <= body.count - end else { XCTFail("invalid fixture box"); return }
                let kind = String(decoding: body[end + 4..<end + 8], as: UTF8.self)
                end += length
                if kind == "mdat" { break }
            }
            guard end > 11 && end < body.count else { XCTFail("fixture needs later fragments"); return }
            let codec = String(name.prefix { $0 != "-" }), began = ProcessInfo.processInfo.systemUptime
            send(head + body.prefix(11))
            send(Data(body[11..<end]))
            let advanced = progress[codec]!.wait(timeout: .now() + 5) == .success
            let elapsed = ProcessInfo.processInfo.systemUptime - began
            if advanced { deliveryLock.withLock { earlyPlayback[codec] = elapsed } }
            send(Data(body.dropFirst(end)))
        }
        let address = "http://10.0.51.1:\(server.port)"
        let disk = folder.appendingPathComponent("X51.img")
        _ = try start(program, ["create-volume", "--from", root.path, "--image", disk.path])
        let output = try start(program, ["run", "--rom", build.appendingPathComponent("BootROM.bin").path, "--disk", disk.path,
            "--seconds", "90", "--type", "cd /Home; ./browser-picture; echo browser-picture $?; ./video h264 h264.mp4; echo h264 $?; ./video hevc hevc.mp4; echo hevc $?; ./video h264 h264-fragmented.mp4; echo fragmented-h264 $?; ./video hevc hevc-fragmented.mp4; echo fragmented-hevc $?; ./mp4 h264.mp4 h264 h264-demux && ./video h264-demux; echo mp4-h264 $?; ./mp4 hevc.mp4 hevc hevc-demux && ./video hevc-demux; echo mp4-hevc $?; webpage -t \(address)/h264.html; webpage -t \(address)/hevc.html; shutdown\\n", "--processors", "1"])
        XCTAssertTrue(output.contains("\nbrowser-picture 0\n"), output)
        XCTAssertEqual(output.components(separatedBy: "browser picture: single-share ownership, coalescing, pending redraw, spare pipeline OK").count, 2, output)
        XCTAssertFalse(output.contains("panic") || output.contains("video failed") || output.contains("mp4 failed"), output)
        for name in ["h264", "hevc"] {
            XCTAssertTrue(output.contains("browser \(name): playback, fragmented replacement, close OK"), output)
            let elapsed = deliveryLock.withLock { earlyPlayback[name] }
            XCTAssertNotNil(elapsed, "\(name) must advance before the server releases later fragments")
            if let elapsed { print("PHASED_VIDEO \(name) progress_before_eof_s=\(elapsed)") }
        }
        for name in ["h264", "hevc", "fragmented-h264", "fragmented-hevc", "mp4-h264", "mp4-hevc"] { XCTAssertTrue(output.contains("\n\(name) 0\n"), output) }
        XCTAssertEqual(output.components(separatedBy: "guest video: hardware, 9 frames, timestamps, retry, pixels, cleanup OK").count, 7, output)
        XCTAssertEqual(output.components(separatedBy: "mp4: bounds, malformed input, configuration, samples, timestamps OK").count, 3, output)



        let startupPublications = output.components(separatedBy: "guest startup publication: exact first frame, repeated play, delayed pickup, single transfer OK").count - 1
        XCTAssertEqual(startupPublications, 4, output)
        print("STARTUP_PUBLICATION completed_runs=\(startupPublications) exact_first_frame=0 repeated_play_calls=32")

let longStreamRuns = output.components(separatedBy: "guest long stream: 96 fragments, 288 exact pictures, stable buffers, bounded queues, starvation, cleanup OK").count - 1
        XCTAssertEqual(longStreamRuns, 2, output)
        print("LONG_STREAM completed_codec_runs=\(longStreamRuns) fragments_per_run=96 exact_pictures_per_run=288")
        let longPrefetchRuns = output.components(separatedBy: "guest long prefetch: 96 fragments, 288 exact pictures, stable dual buffers, full/partial swaps, cleanup OK").count - 1
        XCTAssertEqual(longPrefetchRuns, 2, output)
        print("LONG_PREFETCH completed_codec_runs=\(longPrefetchRuns) fragments_per_run=96 exact_pictures_per_run=288")
        let longWorkerRuns = output.components(separatedBy: "guest long worker: 96 fragments, mailbox bounds, GPU pixels, pause, starvation recovery, EOF OK").count - 1
        XCTAssertEqual(longWorkerRuns, 2, output)
        print("LONG_WORKER completed_codec_runs=\(longWorkerRuns) fragments_per_run=96")
        for line in output.split(separator: "\n") where line.hasPrefix("THREADED_STREAM ") { print(line) }

        XCTAssertEqual(output.components(separatedBy: "guest streaming worker: chunks, owned input, backpressure, pixels, pause, starvation, EOF, cancellation OK").count, 3, output)

        XCTAssertEqual(output.components(separatedBy: "mp4: incremental splits, packets, backpressure, ordering, truncation, bounded storage OK").count, 3, output)
        XCTAssertEqual(output.components(separatedBy: "mp4: fragments, defaults, multiple runs, signed timestamps, malformed input OK").count, 3, output)
        XCTAssertEqual(output.components(separatedBy: "guest publication: retained context, ownership, GPU pixels, release, cancellation OK").count, 5, output)
        XCTAssertEqual(output.components(separatedBy: "guest streaming: chunks, owned input, pixels, backpressure, starvation, pause, EOF, cancellation OK").count, 3, output)
        XCTAssertEqual(output.components(separatedBy: "guest player: clock, pause, resume, deadlines, pixels, end, cleanup OK").count, 5, output)
    }
    #endif




    private func packetWord<T: FixedWidthInteger>(_ value: T, at offset: Int, in bytes: inout [UInt8]) {
        var value = value.littleEndian
        withUnsafeBytes(of: &value) { bytes.replaceSubrange(offset..<offset + $0.count, with: $0) }
    }

    private func configurationPacket(_ format: CMVideoFormatDescription) throws -> [UInt8] {
        let h264 = CMFormatDescriptionGetMediaSubType(format) == kCMVideoCodecType_H264
        var bytes = [UInt8](repeating: 0, count: Int(MEDIA_VIDEO_CONFIG_BYTES))
        var count = 0, length: Int32 = 0, index = 0
        repeat {
            var pointer: UnsafePointer<UInt8>?, size = 0
            let status = h264
                ? CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size, parameterSetCountOut: &count, nalUnitHeaderLengthOut: &length)
                : CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &size, parameterSetCountOut: &count, nalUnitHeaderLengthOut: &length)
            XCTAssertEqual(status, noErr)
            let start = bytes.count
            bytes += [UInt8](repeating: 0, count: 4)
            packetWord(UInt32(size), at: start, in: &bytes)
            bytes += UnsafeBufferPointer(start: try XCTUnwrap(pointer), count: size)
            index += 1
        } while index < count
        for (index, value) in [MEDIA_VIDEO_VERSION, UInt32(bytes.count), h264 ? MediaVideoH264.rawValue : MediaVideoHEVC.rawValue,
            UInt32(length), UInt32(count), UInt32(0)].enumerated() { packetWord(value, at: index * 4, in: &bytes) }
        return bytes
    }

    private func framePacket(_ sample: CMSampleBuffer) throws -> [UInt8] {
        let block = try XCTUnwrap(CMSampleBufferGetDataBuffer(sample)), header = Int(MEDIA_VIDEO_FRAME_BYTES)
        let size = CMBlockBufferGetDataLength(block)
        var bytes = [UInt8](repeating: 0, count: header + size)
        let status = bytes.withUnsafeMutableBytes { CMBlockBufferCopyDataBytes(block, atOffset: 0, dataLength: size, destination: $0.baseAddress! + header) }
        XCTAssertEqual(status, noErr)
        let time = CMSampleBufferGetPresentationTimeStamp(sample)
        let duration = CMTimeConvertScale(CMSampleBufferGetDuration(sample), timescale: time.timescale, method: .default)
        packetWord(MEDIA_VIDEO_VERSION, at: 0, in: &bytes)
        packetWord(UInt32(bytes.count), at: 4, in: &bytes)
        packetWord(time.value, at: 8, in: &bytes)
        packetWord(duration.value, at: 24, in: &bytes)
        packetWord(UInt32(time.timescale), at: 32, in: &bytes)
        packetWord(MediaVideoHasDuration.rawValue, at: 36, in: &bytes)
        return bytes
    }

    func testVideoPacketsDecodeOwnedBytesAndBackpressure() throws {
        XCTAssertEqual(MemoryLayout<MediaVideoConfig>.size, Int(MEDIA_VIDEO_CONFIG_BYTES))
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.size, Int(MEDIA_VIDEO_FRAME_BYTES))
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.offset(of: \.presentationTime), 8)
        XCTAssertEqual(MemoryLayout<MediaVideoFrame>.offset(of: \.timescale), 32)
        for codec in [kCMVideoCodecType_H264, kCMVideoCodecType_HEVC] {
            let input = try samples(codec: codec, count: VideoDecoder.capacity + 1)
            var config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(input[0])))
            let decoder = try config.withUnsafeBytes { try VideoPacketDecoder(configuration: $0) }
            defer { decoder.close() }
            config = [UInt8](repeating: 0, count: config.count)
            XCTAssertEqual(decoder.backend, .hardware)
            XCTAssertNil(decoder.hardwareFailure)
            for sample in input.prefix(VideoDecoder.capacity) {
                var packet = try framePacket(sample)
                XCTAssertTrue(try packet.withUnsafeBytes { try decoder.submit($0) })
                // Neither the asynchronous decoder nor its format can borrow the caller's bytes.
                packet.withUnsafeMutableBytes { _ = $0.initializeMemory(as: UInt8.self, repeating: 0) }
            }
            let last = try framePacket(input.last!)
            XCTAssertFalse(try last.withUnsafeBytes { try decoder.submit($0) })
            try decoder.finish()
            var frames: [VideoDecoder.Frame] = []
            while let frame = try decoder.takeFrame() { frames.append(frame) }
            XCTAssertEqual(frames.count, VideoDecoder.capacity)
            XCTAssertTrue(try last.withUnsafeBytes { try decoder.submit($0) })
            try decoder.finish()
            frames.append(try XCTUnwrap(decoder.takeFrame()))
            XCTAssertNil(try decoder.takeFrame())
            frames.sort { $0.time < $1.time }
            for (index, frame) in frames.enumerated() {
                XCTAssertEqual(CMTimeCompare(frame.time, CMSampleBufferGetPresentationTimeStamp(input[index])), 0)
                XCTAssertEqual(CMTimeCompare(frame.duration, CMSampleBufferGetDuration(input[index])), 0)
                XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
                let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).load(as: UInt8.self)
                XCTAssertEqual(Int(luma), index % 2 == 0 ? 32 : 192, accuracy: 4)
                XCTAssertEqual(CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            }
            decoder.close()
            XCTAssertThrowsError(try last.withUnsafeBytes { try decoder.submit($0) })
        }
    }

    func testVideoPacketsRejectMalformedInput() throws {
        let sample = try XCTUnwrap(try samples(count: 1).first)
        let config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(sample)))
        func rejectConfig(_ bytes: [UInt8]) {
            XCTAssertThrowsError(try bytes.withUnsafeBytes { try VideoPacketDecoder(configuration: $0) })
        }
        for size in 0..<config.count { rejectConfig(Array(config.prefix(size))) }
        for (offset, value): (Int, UInt32) in [(0, 2), (4, 0), (8, 99), (12, 3), (16, 0), (16, 17), (20, 2), (24, 0), (24, UInt32.max)] {
            var bytes = config
            packetWord(value, at: offset, in: &bytes)
            rejectConfig(bytes)
        }
        var extra = config + [0]
        packetWord(UInt32(extra.count), at: 4, in: &extra)
        rejectConfig(extra)
        rejectConfig([UInt8](repeating: 0, count: Int(MEDIA_VIDEO_LONGEST_CONFIG) + 1))
        // Byte-aligned shared-memory views must work too.
        let unaligned = [UInt8(0)] + config
        let decoder = try unaligned.withUnsafeBytes { try VideoPacketDecoder(configuration: UnsafeRawBufferPointer(rebasing: $0[1...])) }
        defer { decoder.close() }
        let packet = try framePacket(sample)
        func rejectFrame(_ bytes: [UInt8]) {
            XCTAssertThrowsError(try bytes.withUnsafeBytes { try decoder.submit($0) })
        }
        for size in 0..<packet.count { rejectFrame(Array(packet.prefix(size))) }
        for (offset, value): (Int, UInt32) in [(0, 2), (4, 0), (32, 0), (32, UInt32.max), (36, 4), (16, 1), (40, 0), (40, UInt32.max)] {
            var bytes = packet
            packetWord(value, at: offset, in: &bytes)
            rejectFrame(bytes)
        }
        var negative = packet
        packetWord(Int64(-1), at: 24, in: &negative)
        rejectFrame(negative)
        var absentDuration = packet
        packetWord(UInt32(0), at: 36, in: &absentDuration)
        rejectFrame(absentDuration)
        extra = packet + [0]
        packetWord(UInt32(extra.count), at: 4, in: &extra)
        rejectFrame(extra)
        rejectFrame([UInt8](repeating: 0, count: Int(MEDIA_VIDEO_LONGEST_FRAME) + 1))
        var valid = [UInt8(0)] + packet
        packetWord(Int64(-1), at: 9, in: &valid)
        packetWord(Int64(-2), at: 17, in: &valid)
        packetWord(MediaVideoHasDuration.rawValue | MediaVideoHasDecodeTime.rawValue, at: 37, in: &valid)
        XCTAssertTrue(try valid.withUnsafeBytes { try decoder.submit(UnsafeRawBufferPointer(rebasing: $0[1...])) })
        try decoder.finish()
        XCTAssertEqual(try XCTUnwrap(decoder.takeFrame()).time.value, -1)
    }

    private final class Encoded {
        enum Failure: Error { case incomplete, timeline }
        let lock = NSLock()
        var samples: [CMSampleBuffer] = []
        var failure: OSStatus?
        var dropped: Set<Int> = []
        var missing: Set<Int> = []

        func record(index: Int, status: OSStatus, flags: VTEncodeInfoFlags, sample: CMSampleBuffer?) {
            lock.withLock {
                if flags.contains(.frameDropped) { dropped.insert(index) }
                if status != noErr { failure = status }
                else if let sample { samples.append(sample) }
                else { missing.insert(index) }
            }
        }

        func validated(count: Int, rate: Int32) throws -> [CMSampleBuffer] {
            try lock.withLock {
                if let failure { throw VideoDecoder.Failure(status: failure) }
                guard samples.count == count, dropped.isEmpty, missing.isEmpty else { throw Failure.incomplete }
                let sorted = samples.sorted { CMSampleBufferGetPresentationTimeStamp($0) < CMSampleBufferGetPresentationTimeStamp($1) }
                for (index, sample) in sorted.enumerated() {
                    guard CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(sample), CMTime(value: Int64(index), timescale: rate)) == 0,
                          CMTimeCompare(CMSampleBufferGetDuration(sample), CMTime(value: 1, timescale: rate)) == 0 else { throw Failure.timeline }
                }
                return sorted
            }
        }
    }

    func testEncodedFixtureRejectsIncompleteOutput() throws {
        let input = try samples(count: 3)
        let output = Encoded()
        output.record(index: 2, status: noErr, flags: [], sample: input[2])
        output.record(index: 0, status: noErr, flags: [], sample: input[0])
        XCTAssertThrowsError(try output.validated(count: 3, rate: 30))
        output.record(index: 1, status: noErr, flags: [], sample: input[1])
        let sorted = try output.validated(count: 3, rate: 30)
        XCTAssertEqual(sorted.map { CMSampleBufferGetPresentationTimeStamp($0).seconds }, [0, 1.0 / 30, 2.0 / 30])
        XCTAssertThrowsError(try output.validated(count: 3, rate: 60))
        let failures: [(OSStatus, VTEncodeInfoFlags)] = [(noErr, .frameDropped), (noErr, []), (-1, [])]
        for (status, flags) in failures {
            let invalid = Encoded()
            for (index, sample) in input.enumerated() { invalid.record(index: index, status: noErr, flags: [], sample: sample) }
            invalid.record(index: 3, status: status, flags: flags, sample: nil)
            XCTAssertThrowsError(try invalid.validated(count: 3, rate: 30))
            XCTAssertEqual(invalid.dropped, flags.contains(.frameDropped) ? [3] : [])
        }
        let duplicate = Encoded()
        for index in 0..<3 { duplicate.record(index: index, status: noErr, flags: [], sample: input[0]) }
        XCTAssertThrowsError(try duplicate.validated(count: 3, rate: 30))
    }

    /// Original silent footage, compressed locally; distinct levels identify short guest sequences.
    private func samples(codec: CMVideoCodecType = kCMVideoCodecType_H264, count: Int = 12,
                         width: Int = 64, height: Int = 64, rate: Int32 = 30, frameIDs: Bool = false,
                         distinctFrames: Bool = false, fragmented: Bool = false, idBits: Int = 8) throws -> [CMSampleBuffer] {
        if frameIDs { precondition((8...12).contains(idBits) && count < (1 << idBits) && width >= 32 + idBits * 32 && height >= 128) }
        if distinctFrames { precondition(count <= 10) }
        let start = ProcessInfo.processInfo.systemUptime
        let output = Encoded()
        var synchronousDrops: [Int] = []
        var made: VTCompressionSession?
        XCTAssertEqual(VTCompressionSessionCreate(allocator: kCFAllocatorDefault, width: Int32(width), height: Int32(height),
            codecType: codec, encoderSpecification: nil, imageBufferAttributes: nil,
            compressedDataAllocator: nil, outputCallback: nil, refcon: nil, compressionSessionOut: &made), noErr)
        let session = try XCTUnwrap(made)
        defer {
            let before = ProcessInfo.processInfo.systemUptime
            VTCompressionSessionInvalidate(session)
            print("FIXTURE_INVALIDATE \(width)x\(height) seconds=\(ProcessInfo.processInfo.systemUptime - before)")
        }
        XCTAssertEqual(VTSessionSetProperty(session, key: kVTCompressionPropertyKey_AllowFrameReordering, value: kCFBooleanFalse), noErr)
        XCTAssertEqual(VTSessionSetProperty(session, key: kVTCompressionPropertyKey_RealTime, value: kCFBooleanTrue), noErr)
        XCTAssertEqual(VTCompressionSessionPrepareToEncodeFrames(session), noErr)
        for index in 0..<count {
            var madePixels: CVPixelBuffer?
            let attributes: [CFString: Any] = [kCVPixelBufferIOSurfacePropertiesKey: [:] as [String: Any]]
            XCTAssertEqual(CVPixelBufferCreate(kCFAllocatorDefault, width, height,
                kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, attributes as CFDictionary, &madePixels), kCVReturnSuccess)
            let pixels = try XCTUnwrap(madePixels)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(pixels, []), kCVReturnSuccess)
            let luma = distinctFrames ? 32 + index * 20 : (index % 2 == 0 ? 32 : 192)
            for plane in 0..<2 {
                let address = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, plane))
                memset(address, plane == 0 ? Int32(luma) : 128,
                    CVPixelBufferGetBytesPerRowOfPlane(pixels, plane) * CVPixelBufferGetHeightOfPlane(pixels, plane))
            }
            if frameIDs {
                // ID bits and their complement distinguish frames from a blank page.
                let address = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(pixels, 0))
                let stride = CVPixelBufferGetBytesPerRowOfPlane(pixels, 0)
                let encoded = (index + 1) | (((index + 1) ^ ((1 << idBits) - 1)) << idBits)
                for row in height / 4..<height / 4 + 32 {
                    for bit in 0..<idBits * 2 {
                        memset(address + row * stride + 32 + bit * 16, encoded & (1 << bit) == 0 ? 32 : 192, 16)
                    }
                }
            }
            XCTAssertEqual(CVPixelBufferUnlockBaseAddress(pixels, []), kCVReturnSuccess)
            var flags: VTEncodeInfoFlags = []
            let status = VTCompressionSessionEncodeFrame(session, imageBuffer: pixels,
                presentationTimeStamp: CMTime(value: Int64(index), timescale: rate), duration: CMTime(value: 1, timescale: rate),
                frameProperties: fragmented && index % Int(rate / 2) == 0
                    ? [kVTEncodeFrameOptionKey_ForceKeyFrame: true] as CFDictionary : nil, infoFlagsOut: &flags) { status, flags, sample in
                output.record(index: index, status: status, flags: flags, sample: sample)
            }
            if flags.contains(.frameDropped) { synchronousDrops.append(index) }
            guard status == noErr else { throw VideoDecoder.Failure(status: status) }
        }
        let submitted = ProcessInfo.processInfo.systemUptime
        let status = VTCompressionSessionCompleteFrames(session, untilPresentationTimeStamp: .invalid)
        output.lock.withLock {
            print("FIXTURE_ENCODE \(width)x\(height) requested=\(count) received=\(output.samples.count) synchronous_drops=\(synchronousDrops) callback_drops=\(output.dropped.sorted()) missing_samples=\(output.missing.sorted()) failure=\(String(describing: output.failure)) submit_s=\(submitted - start) drain_s=\(ProcessInfo.processInfo.systemUptime - submitted)")
        }
        guard status == noErr else { throw VideoDecoder.Failure(status: status) }
        guard synchronousDrops.isEmpty else { throw Encoded.Failure.incomplete }
        return try output.validated(count: count, rate: rate)
    }

    private func hardwareFrames(codec: CMVideoCodecType) throws {
        let input = try samples(codec: codec)
        let first = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(first)), allowSoftwareFallback: false)
        defer { decoder.close() }
        XCTAssertEqual(decoder.backend, .hardware)
        XCTAssertNil(decoder.hardwareFailure)
        for sample in input.prefix(VideoDecoder.capacity) { XCTAssertTrue(try decoder.submit(sample)) }
        XCTAssertFalse(try decoder.submit(input[VideoDecoder.capacity]), "queue must apply backpressure, not lose a frame")
        try decoder.finish()
        var frames: [VideoDecoder.Frame] = []
        while let frame = try decoder.takeFrame() { frames.append(frame) }
        XCTAssertEqual(frames.count, VideoDecoder.capacity)
        for sample in input.dropFirst(VideoDecoder.capacity) { XCTAssertTrue(try decoder.submit(sample)) }
        try decoder.finish()
        while let frame = try decoder.takeFrame() { frames.append(frame) }
        frames.sort { $0.time < $1.time }
        XCTAssertEqual(frames.count, input.count)
        for (index, frame) in frames.enumerated() {
            XCTAssertEqual(CMTimeCompare(frame.time, CMTime(value: Int64(index), timescale: 30)), 0)
            XCTAssertEqual(CVPixelBufferGetWidth(frame.pixels), 64)
            XCTAssertEqual(CVPixelBufferGetHeight(frame.pixels), 64)
            XCTAssertEqual(CVPixelBufferGetPixelFormatType(frame.pixels), kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            let luma = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).load(as: UInt8.self)
            XCTAssertEqual(Int(luma), index % 2 == 0 ? 32 : 192, accuracy: 4)
            XCTAssertEqual(CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
        }
        let device = try XCTUnwrap(MTLCreateSystemDefaultDevice())
        var madeCache: CVMetalTextureCache?
        XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, device, nil, &madeCache), kCVReturnSuccess)
        let cache = try XCTUnwrap(madeCache)
        let views = try VideoFrameTextures(frame: XCTUnwrap(frames.first), cache: cache)
        XCTAssertEqual(views.luma.pixelFormat, .r8Unorm)
        XCTAssertEqual(views.chroma.pixelFormat, .rg8Unorm)
        XCTAssertEqual(views.luma.width, 64)
        XCTAssertEqual(views.chroma.width, 32)
        let queue = try XCTUnwrap(device.makeCommandQueue())
        let command = try XCTUnwrap(queue.makeCommandBuffer())
        let blit = try XCTUnwrap(command.makeBlitCommandEncoder())
        let readback = try XCTUnwrap(device.makeBuffer(length: 256 * 64, options: .storageModeShared))
        blit.copy(from: views.luma, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0),
            sourceSize: MTLSize(width: 64, height: 64, depth: 1), to: readback, destinationOffset: 0,
            destinationBytesPerRow: 256, destinationBytesPerImage: 256 * 64)
        blit.endEncoding()
        command.commit(); command.waitUntilCompleted()
        XCTAssertEqual(command.status, .completed)
        XCTAssertNil(command.error)
        XCTAssertEqual(Int(readback.contents().load(as: UInt8.self)), 32, accuracy: 4)
        withExtendedLifetime(views) {}
        let renderer = try XCTUnwrap(FacetRenderer())
        let context = FacetContext(renderer)
        for frame in frames {
            let converted = try VideoFrameTextures(frame: frame, cache: cache)
            XCTAssertTrue(context.importVideo(converted, name: 1, matrix: .bt709))
            let bytes = try readVideo(context)
            XCTAssertEqual(CVPixelBufferLockBaseAddress(frame.pixels, .readOnly), kCVReturnSuccess)
            defer { CVPixelBufferUnlockBaseAddress(frame.pixels, .readOnly) }
            let yPlane = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 0)).assumingMemoryBound(to: UInt8.self)
            let uvPlane = try XCTUnwrap(CVPixelBufferGetBaseAddressOfPlane(frame.pixels, 1)).assumingMemoryBound(to: UInt8.self)
            for row in 0..<64 {
                for column in 0..<64 {
                    let y = (Double(yPlane[row * CVPixelBufferGetBytesPerRowOfPlane(frame.pixels, 0) + column]) - 16) / 219
                    let uv = row / 2 * CVPixelBufferGetBytesPerRowOfPlane(frame.pixels, 1) + column / 2 * 2
                    let cb = (Double(uvPlane[uv]) - 128) / 224, cr = (Double(uvPlane[uv + 1]) - 128) / 224
                    let expected = [y + 1.5748 * cr, y - 0.187324 * cb - 0.468124 * cr, y + 1.8556 * cb]
                    let offset = ((63 - row) * 64 + column) * 4
                    for channel in 0..<3 {
                        XCTAssertEqual(Int(bytes[offset + channel]), Int((min(1, max(0, expected[channel])) * 255).rounded()), accuracy: 1)
                    }
                    XCTAssertEqual(bytes[offset + 3], 255)
                }
            }
        }
    }
    /// Throughput of packet decoding and GPU conversion, not browser or display frame pacing.
    func testFullResolutionVideoDecodeAndGPUThroughput() throws {
        for codec in [kCMVideoCodecType_H264, kCMVideoCodecType_HEVC] {
            for (width, height, rate): (Int, Int, Int32) in [(1920, 1080, 60), (3840, 2160, 30)] {
                try autoreleasepool {
                    let count = Int(rate) * 3
                    let input = try samples(codec: codec, count: count, width: width, height: height, rate: rate)
                    let firstSample = try XCTUnwrap(input.first)
                    let config = try configurationPacket(XCTUnwrap(CMSampleBufferGetFormatDescription(firstSample)))
                    let packets = try input.map(framePacket)
                    let decoder = try config.withUnsafeBytes { try VideoPacketDecoder(configuration: $0) }
                    defer { decoder.close() }
                    XCTAssertEqual(decoder.backend, .hardware)
                    let renderer = try XCTUnwrap(FacetRenderer()), context = FacetContext(renderer)
                    var madeCache: CVMetalTextureCache?
                    XCTAssertEqual(CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, renderer.device, nil, &madeCache), kCVReturnSuccess)
                    let cache = try XCTUnwrap(madeCache)
                    var timestamps = Set<Int64>(), converted = 0
                    let start = DispatchTime.now().uptimeNanoseconds
                    for first in stride(from: 0, to: packets.count, by: VideoDecoder.capacity) {
                        let end = min(packets.count, first + VideoDecoder.capacity)
                        for packet in packets[first..<end] {
                            XCTAssertTrue(try packet.withUnsafeBytes { try decoder.submit($0) })
                        }
                        try decoder.finish()
                        var received = 0
                        while let frame = try decoder.takeFrame() {
                            XCTAssertEqual(CVPixelBufferGetWidth(frame.pixels), width)
                            XCTAssertEqual(CVPixelBufferGetHeight(frame.pixels), height)
                            let tick = CMTimeConvertScale(frame.time, timescale: rate, method: .default)
                            XCTAssertEqual(CMTimeCompare(tick, frame.time), 0)
                            XCTAssertTrue((0..<Int64(count)).contains(tick.value))
                            XCTAssertTrue(timestamps.insert(tick.value).inserted)
                            XCTAssertEqual(CMTimeCompare(frame.duration, CMTime(value: 1, timescale: rate)), 0)
                            let views = try VideoFrameTextures(frame: frame, cache: cache)
                            XCTAssertTrue(context.importVideo(views, name: 1, matrix: .bt709))
                            received += 1; converted += 1
                        }
                        XCTAssertEqual(received, end - first)
                        // Include GPU completion, not just submission, with bounded in-flight work.
                        XCTAssertTrue(context.finish())
                    }
                    let seconds = Double(DispatchTime.now().uptimeNanoseconds - start) / 1e9
                    XCTAssertEqual(converted, count)
                    XCTAssertEqual(timestamps.count, count)
                    let name = codec == kCMVideoCodecType_H264 ? "H264" : "HEVC"
                    print("VIDEO_THROUGHPUT \(name) \(width)x\(height) target=\(rate) frames=\(converted) seconds=\(seconds) fps=\(Double(converted) / seconds)")
                    XCTAssertLessThanOrEqual(seconds, Double(count) / Double(rate), "decode + GPU conversion must sustain the fixture rate")
                }
            }
        }
    }



    func testH264HardwareDecodeAndMetalPlanes() throws { try hardwareFrames(codec: kCMVideoCodecType_H264) }
    func testHEVCHardwareDecodeAndMetalPlanes() throws { try hardwareFrames(codec: kCMVideoCodecType_HEVC) }

    func testInvalidTimeAndClosedSession() throws {
        let input = try samples(count: 1)
        let sample = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(sample)))
        var invalid: CMSampleBuffer?
        var timing = CMSampleTimingInfo(duration: .invalid, presentationTimeStamp: .invalid, decodeTimeStamp: .invalid)
        XCTAssertEqual(CMSampleBufferCreateCopyWithNewTiming(allocator: kCFAllocatorDefault, sampleBuffer: sample,
            sampleTimingEntryCount: 1, sampleTimingArray: &timing, sampleBufferOut: &invalid), noErr)
        XCTAssertThrowsError(try decoder.submit(XCTUnwrap(invalid))) { error in
            XCTAssertEqual((error as? VideoDecoder.Failure)?.status, kVTParameterErr)
        }
        XCTAssertTrue(try decoder.submit(sample))
        try decoder.finish()
        XCTAssertNotNil(try decoder.takeFrame())
        XCTAssertNil(try decoder.takeFrame())
        decoder.close(); decoder.close()
        XCTAssertThrowsError(try decoder.submit(sample)) { error in
            XCTAssertEqual((error as? VideoDecoder.Failure)?.status, kVTInvalidSessionErr)
        }
        XCTAssertThrowsError(try decoder.finish())
        XCTAssertNil(try decoder.takeFrame())
    }

    func testCloseWhileFramesArePending() throws {
        let input = try samples(count: VideoDecoder.capacity)
        let first = try XCTUnwrap(input.first)
        let decoder = try VideoDecoder(format: XCTUnwrap(CMSampleBufferGetFormatDescription(first)))
        for sample in input { XCTAssertTrue(try decoder.submit(sample)) }
        decoder.close()
        XCTAssertNil(try decoder.takeFrame())
    }
}
