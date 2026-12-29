import Foundation
import Mach5Raster
import Metal

/// What all contexts share: the GPU, and the small programs that are not the guest's.
final class FacetRenderer {
    let board: SharedGPU
    var device: MTLDevice { board.device }
    private let ownLibrary: MTLLibrary
    private var ownPipelines: [String: MTLRenderPipelineState] = [:], ownKernels: [String: MTLComputePipelineState] = [:]
    private var functions: [String: MTL4LibraryFunctionDescriptor] = [:]
    private struct SamplerKey: Hashable { let minimum, magnified, across, down, deep, least, most, compared: UInt32 }
    private var samplers: [SamplerKey: MTLSamplerState] = [:], depthStates: [String: MTLDepthStencilState] = [:]
    /// So many blocks of work may be waiting for the GPU.
    let room = DispatchSemaphore(value: 8)
    private let kernelLock = NSLock()

    init?() {
        guard let board = SharedGPU.board, let library = try? board.device.makeLibrary(source: Self.ownSource, options: nil) else { return nil }
        self.board = board; ownLibrary = library
    }

    private static let ownSource = """
    #include <metal_stdlib>
    using namespace metal;
    struct Part { uint width, first, samples, stencils; };
    vertex float4 cover(uint corner [[vertex_id]], constant float &depth [[buffer(0)]]) { return float4(corner == 1 ? 3.0 : -1.0, corner == 2 ? 3.0 : -1.0, depth, 1.0); }
    fragment float4 clearFloats(constant float4 &color [[buffer(0)]]) { return color; }
    fragment int4 clearWholes(constant int4 &color [[buffer(0)]]) { return color; }
    fragment void clearDepth() {}
    static uint placeOf(float4 at, uint sample, constant Part &part) { return ((uint(at.y) - part.first) * part.width + uint(at.x)) * part.samples + sample; }
    fragment float4 putBytes(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const uchar4 *from [[buffer(1)]]) { return float4(from[placeOf(at, sample, part)]) / 255.0; }
    fragment float4 putCurved(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const uchar4 *from [[buffer(1)]]) {
        float4 color = float4(from[placeOf(at, sample, part)]) / 255.0;
        return float4(select(pow((color.rgb + 0.055) / 1.055, 2.4), color.rgb / 12.92, color.rgb <= 0.04045), color.a);
    }
    fragment float4 putFloats(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const float4 *from [[buffer(1)]]) { return from[placeOf(at, sample, part)]; }
    fragment int4 putWholes(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const int4 *from [[buffer(1)]]) { return from[placeOf(at, sample, part)]; }
    struct Deep { float depth [[depth(any)]]; };
    struct DeepStencil { float depth [[depth(any)]]; uint stencil [[stencil]]; };
    fragment Deep putDepths(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const float *from [[buffer(1)]]) { return { from[placeOf(at, sample, part)] }; }
    fragment DeepStencil putStencils(float4 at [[position]], uint sample [[sample_id]], constant Part &part [[buffer(0)]], device const float *from [[buffer(1)]]) {
        uint place = placeOf(at, sample, part);
        return { from[place], uint(((device const uchar *)from)[part.stencils + place]) };
    }
    kernel void takeBytes(uint2 at [[thread_position_in_grid]], texture2d_ms<float, access::read> from [[texture(0)]], constant Part &part [[buffer(0)]], device uchar4 *to [[buffer(1)]]) {
        for (uint sample = 0; sample < part.samples; sample++) to[(at.y * part.width + at.x) * part.samples + sample] = uchar4(from.read(uint2(at.x, at.y + part.first), sample) * 255.0 + 0.5);
    }
    kernel void takeFloats(uint2 at [[thread_position_in_grid]], texture2d_ms<float, access::read> from [[texture(0)]], constant Part &part [[buffer(0)]], device float4 *to [[buffer(1)]]) {
        for (uint sample = 0; sample < part.samples; sample++) to[(at.y * part.width + at.x) * part.samples + sample] = from.read(uint2(at.x, at.y + part.first), sample);
    }
    kernel void takeWholes(uint2 at [[thread_position_in_grid]], texture2d_ms<int, access::read> from [[texture(0)]], constant Part &part [[buffer(0)]], device int4 *to [[buffer(1)]]) {
        for (uint sample = 0; sample < part.samples; sample++) to[(at.y * part.width + at.x) * part.samples + sample] = from.read(uint2(at.x, at.y + part.first), sample);
    }
    kernel void takeDepths(uint2 at [[thread_position_in_grid]], depth2d_ms<float, access::read> from [[texture(0)]], constant Part &part [[buffer(0)]], device float *to [[buffer(1)]]) {
        for (uint sample = 0; sample < part.samples; sample++) to[(at.y * part.width + at.x) * part.samples + sample] = from.read(uint2(at.x, at.y + part.first), sample);
    }
    kernel void takeStencils(uint2 at [[thread_position_in_grid]], texture2d_ms<uint, access::read> from [[texture(0)]], constant Part &part [[buffer(0)]], device uchar *to [[buffer(1)]]) {
        for (uint sample = 0; sample < part.samples; sample++) to[part.stencils + (at.y * part.width + at.x) * part.samples + sample] = uchar(from.read(uint2(at.x, at.y + part.first), sample).x);
    }
    // The picture for the page: from the top, 0xAARRGGBB.
    struct Shown { uint width, height, samples, hasAlpha, isWeakened, toWidth, toHeight, first; };
    static float4 weakened(float4 color, constant Shown &how) {
        float alpha = how.hasAlpha ? color.a : 1.0;
        return float4(how.isWeakened ? min(color.rgb, alpha) : color.rgb * alpha, alpha);
    }
    static float4 texel(texture2d_ms<float, access::read> from, uint2 at, constant Shown &how) {
        float4 color = 0;
        for (uint sample = 0; sample < how.samples; sample++) color += from.read(at, sample);
        return weakened(color / float(how.samples), how);
    }
    static float4 texel(texture2d<float, access::read> from, uint2 at, constant Shown &how) { return weakened(from.read(at), how); }
    // In another size each pixel is made of those around its place, nearer ones counting more, as resizedPixels in X51 does it.
    template <typename Picture> static float4 colorShown(Picture from, uint2 at, constant Shown &how) {
        at.y += how.first;
        float4 color = 0;
        if (how.width == how.toWidth && how.height == how.toHeight) color = texel(from, uint2(at.x, how.height - 1 - at.y), how);
        else {
            float2 size = float2(how.width, how.height), scale = size / float2(how.toWidth, how.toHeight), reach = max(scale, 1.0), middle = (float2(at) + 0.5) * scale;
            int2 first = int2(max(middle - reach + 0.5, 0.0)), end = min(int2(middle + reach + 0.5), int2(size));
            float all = 0;
            for (int y = first.y; y < end.y; y++) for (int x = first.x; x < end.x; x++) {
                float2 near = max(1.0 - abs(float2(x, y) + 0.5 - middle) / reach, 0.0);
                float share = near.x * near.y;
                if (share > 0) { color += share * texel(from, uint2(x, how.height - 1 - y), how); all += share; }
            }
            color /= max(all, 1e-6);
        }
        return color;
    }
    template <typename Picture> static uint shown(Picture from, uint2 at, constant Shown &how) {
        uint4 bytes = uint4(colorShown(from, at, how) * 255.0 + 0.5);
        return bytes.a << 24 | bytes.r << 16 | bytes.g << 8 | bytes.b;
    }
    kernel void showSamples(uint2 at [[thread_position_in_grid]], texture2d_ms<float, access::read> from [[texture(0)]], constant Shown &how [[buffer(0)]], device uint *to [[buffer(1)]]) {
        to[at.y * how.toWidth + at.x] = shown(from, at, how);
    }
    kernel void showPlain(uint2 at [[thread_position_in_grid]], texture2d<float, access::read> from [[texture(0)]], constant Shown &how [[buffer(0)]], device uint *to [[buffer(1)]]) {
        to[at.y * how.toWidth + at.x] = shown(from, at, how);
    }
    // FacetCanvasCommand in Facet.h.
    struct Canvas { uint command, wordCount, name, ground, hasAlpha, isWeakened, shownWidth, shownHeight; int groundPlace[2], canvasPlace[2], clip[4]; uint width, height, rowPixels, isLast, groundColor, overRow, overPlace, isAim, place; };
    // What is above the canvas, and then all of it as the window has it.
    static uchar4 withOver(float3 color, uint2 at, device const uint *over, constant Canvas &canvas) {
        if (canvas.overRow) {
            float4 above = unpack_unorm4x8_to_float(over[at.y * canvas.overRow + at.x]).bgra;
            color = above.rgb + color * (1 - above.a);
        }
        return uchar4(255, uchar3(saturate(color) * 255.0 + 0.5));
    }
    template <typename Picture> static uchar4 onGround(Picture from, texture2d<float, access::read> ground, uint2 at, constant Shown &how, device const uint *over, constant Canvas &canvas) {
        float3 color = ground.read(at + uint2(canvas.groundPlace[0], canvas.groundPlace[1])).gba;
        int2 place = int2(at) + int2(canvas.canvasPlace[0], canvas.canvasPlace[1]);
        if (int(at.x) >= canvas.clip[0] && int(at.y) >= canvas.clip[1] && int(at.x) < canvas.clip[2] && int(at.y) < canvas.clip[3] && all(place >= 0) && place.x < int(canvas.shownWidth) && place.y < int(canvas.shownHeight)) {
            float4 own = colorShown(from, uint2(place), how);
            color = own.rgb + color * (1 - own.a);
        }
        return withOver(color, at, over, canvas);
    }
    kernel void showCanvasSamples(uint2 at [[thread_position_in_grid]], texture2d_ms<float, access::read> from [[texture(0)]], texture2d<float, access::read> ground [[texture(1)]], constant Shown &how [[buffer(0)]], device uchar4 *to [[buffer(1)]], constant Canvas &canvas [[buffer(2)]], device const uint *over [[buffer(3)]]) {
        to[at.y * canvas.rowPixels + at.x] = onGround(from, ground, at, how, over, canvas);
    }
    kernel void showCanvasPlain(uint2 at [[thread_position_in_grid]], texture2d<float, access::read> from [[texture(0)]], texture2d<float, access::read> ground [[texture(1)]], constant Shown &how [[buffer(0)]], device uchar4 *to [[buffer(1)]], constant Canvas &canvas [[buffer(2)]], device const uint *over [[buffer(3)]]) {
        to[at.y * canvas.rowPixels + at.x] = onGround(from, ground, at, how, over, canvas);
    }
    // The same for one in its size or a larger one, where each pixel is of the four around its place.
    static float4 smoothColor(texture2d<float> from, float2 place, constant Canvas &canvas) {
        constexpr sampler smooth(filter::linear, address::clamp_to_edge);
        place = (place + 0.5) / float2(canvas.shownWidth, canvas.shownHeight);
        return from.sample(smooth, float2(place.x, 1 - place.y));
    }
    kernel void showCanvasSmooth(uint2 at [[thread_position_in_grid]], texture2d<float> from [[texture(0)]], texture2d<float, access::read> ground [[texture(1)]], device uchar4 *to [[buffer(1)]], constant Canvas &canvas [[buffer(2)]], device const uint *over [[buffer(3)]]) {
        int2 place = int2(at) + int2(canvas.canvasPlace[0], canvas.canvasPlace[1]);
        float4 own = 0;
        if (int(at.x) >= canvas.clip[0] && int(at.y) >= canvas.clip[1] && int(at.x) < canvas.clip[2] && int(at.y) < canvas.clip[3] && all(place >= 0) && place.x < int(canvas.shownWidth) && place.y < int(canvas.shownHeight)) {
            own = smoothColor(from, float2(place), canvas);
            own.a = canvas.hasAlpha ? own.a : 1.0;
            own.rgb = min(own.rgb, own.a);
        }
        float3 color = own.rgb;
        if (own.a < 1) color += ground.read(at + uint2(canvas.groundPlace[0], canvas.groundPlace[1])).gba * (1 - own.a);
        to[at.y * canvas.rowPixels + at.x] = withOver(color, at, over, canvas);
    }
    // One that is all there is to be seen, with a color behind it.
    kernel void showCanvasWhole(uint2 at [[thread_position_in_grid]], texture2d<float> from [[texture(0)]], device uchar4 *to [[buffer(1)]], constant Canvas &canvas [[buffer(2)]], device const uint *over [[buffer(3)]]) {
        float4 own = smoothColor(from, float2(int2(at) + int2(canvas.canvasPlace[0], canvas.canvasPlace[1])), canvas);
        own.a = canvas.hasAlpha ? own.a : 1.0;
        to[at.y * canvas.rowPixels + at.x] = withOver(min(own.rgb, own.a) + unpack_unorm4x8_to_float(canvas.groundColor).bgr * (1 - own.a), at, over, canvas);
    }
    // FacetLayersCommand in Facet.h.
    struct Layers {
        uint command, wordCount, ground, shadow, keptCount, kept[8];
        int groundPlace[2];
        uint width, height, rowPixels;
        int keptArea[8][4], shadowArea[4];
        float keptLook[8][9], shadowLook[9];
        float shape[2], across[4], down[4];
        float shadowPlace[2], shadowPart, strength[8];
        uint isAim, place;
    };
    static bool isIn(int2 at, constant int *area) { return at.x >= area[0] && at.y >= area[1] && at.x < area[2] && at.y < area[3]; }
    static float3 seenAt(constant float *look, float2 at) { return float3(look[0] * at.x + look[1] * at.y + look[2], look[3] * at.x + look[4] * at.y + look[5], look[6] * at.x + look[7] * at.y + look[8]); }
    static float4 between(texture2d<float, access::read> from, float2 at) { // the words are blue, green, red, alpha in memory
        at -= 0.5;
        if (!all(at >= 0) || at.x >= float(from.get_width() - 1) || at.y >= float(from.get_height() - 1)) return 0;
        uint2 one = uint2(at);
        float2 share = at - float2(one);
        return mix(mix(from.read(one), from.read(one + uint2(1, 0)), share.x), mix(from.read(one + uint2(0, 1)), from.read(one + uint2(1, 1)), share.x), share.y).bgra;
    }
    static float coverOf(constant Layers &how, float2 at) { // as in Backdrops.c
        float2 size = float2(how.shape[0], how.shape[1]);
        if (!all(at > 0) || !all(at < size)) return 0;
        uint first = at.y > size.y / 2 ? (at.x > size.x / 2 ? 2 : 3) : at.x > size.x / 2 ? 1 : 0;
        for (uint turn = 0; turn < 4; turn++) {
            uint corner = first ^ turn;
            float2 round = float2(how.across[corner], how.down[corner]);
            if (!all(round >= 0.5)) continue;
            float2 away = float2(corner == 1 || corner == 2 ? at.x - (size.x - round.x) : round.x - at.x, corner > 1 ? at.y - (size.y - round.y) : round.y - at.y);
            if (!all(away > 0)) continue;
            away /= round;
            float far = length(away), steep = length(away / round);
            return clamp(0.5 - (far - 1) * far / steep, 0.0, 1.0);
        }
        return 1;
    }
    kernel void showLayers(uint2 at [[thread_position_in_grid]], texture2d<float, access::read> ground [[texture(0)]], texture2d<float, access::read> shadow [[texture(1)]], array<texture2d<float, access::read>, 8> kept [[texture(2)]],
                           constant Layers &how [[buffer(0)]], device uchar4 *to [[buffer(1)]]) {
        float3 color = ground.read(at + uint2(how.groundPlace[0], how.groundPlace[1])).gba;
        float2 middle = float2(at) + 0.5;
        if (how.shadow && isIn(int2(at), how.shadowArea)) {
            float3 seen = seenAt(how.shadowLook, middle);
            if (seen.z > 1e-9) {
                float2 inside = seen.xy / seen.z;
                float4 own = between(shadow, inside * how.shadowPart + float2(how.shadowPlace[0], how.shadowPlace[1])) * how.strength[0] * (1 - coverOf(how, inside));
                color = own.rgb + color * (1 - own.a);
            }
        }
        for (uint which = 0; which < how.keptCount; which++) if (isIn(int2(at), how.keptArea[which])) {
            float3 seen = seenAt(how.keptLook[which], middle);
            if (seen.z > 1e-9) { float4 own = between(kept[which], seen.xy / seen.z) * how.strength[which]; color = own.rgb + color * (1 - own.a); }
        }
        to[at.y * how.rowPixels + at.x] = uchar4(255, uchar3(saturate(color) * 255.0 + 0.5));
    }
    """

    func kernel(_ name: String) -> MTLComputePipelineState? {
        kernelLock.lock()        // Facet.prepare asks from a thread of its own
        defer { kernelLock.unlock() }
        if let known = ownKernels[name] { return known }
        guard let made = board.pipelines.compute(MTL4LibraryFunctionDescriptor(name, in: ownLibrary)) else { return nil }
        ownKernels[name] = made
        return made
    }

    /// One of the programs above, for a picture of this kind.
    func pipeline(_ name: String, format: MTLPixelFormat, samples: Int, mask: MTLColorWriteMask = .all) -> MTLRenderPipelineState? {
        let key = "\(name) \(format.rawValue) \(samples) \(mask.rawValue)"
        if let known = ownPipelines[key] { return known }
        let description = MTL4RenderPipelineDescriptor()
        description.vertexFunctionDescriptor = MTL4LibraryFunctionDescriptor("cover", in: ownLibrary)
        description.fragmentFunctionDescriptor = MTL4LibraryFunctionDescriptor(name, in: ownLibrary)
        description.rasterSampleCount = samples
        if format != .depth32Float && format != .depth32Float_stencil8 {
            description.colorAttachments[0].pixelFormat = format
            description.colorAttachments[0].writeMask = mask
        }
        guard let made = board.pipelines.render(description) else { return nil }
        ownPipelines[key] = made
        return made
    }

    /// Compiles what FacetProgram wrote. The same program is often wanted again.
    func function(_ source: String) -> MTL4LibraryFunctionDescriptor? {
        if let known = functions[source] { return known }
        let options = MTLCompileOptions()
        options.fastMathEnabled = false
        options.preserveInvariance = true
        guard let library = try? device.makeLibrary(source: source, options: options), library.functionNames.contains("go") else { return nil }
        let made = MTL4LibraryFunctionDescriptor("go", in: library)
        if functions.count > 1000 { functions = [:] }
        functions[source] = made
        return made
    }

    func sampler(_ texture: FacetTexture, isCompared: Bool) -> MTLSamplerState? {
        let key = SamplerKey(minimum: texture.minimum, magnified: texture.magnified, across: texture.wrap.0, down: texture.wrap.1, deep: texture.wrap.2, least: texture.leastLevel.bitPattern, most: texture.mostLevel.bitPattern, compared: isCompared ? texture.compareFunction : 0)
        if let known = samplers[key] { return known }
        let description = MTLSamplerDescriptor()
        func way(_ wrap: UInt32) -> MTLSamplerAddressMode { wrap == 0x812F ? .clampToEdge : wrap == 0x8370 ? .mirrorRepeat : .repeat }
        description.sAddressMode = way(texture.wrap.0); description.tAddressMode = way(texture.wrap.1); description.rAddressMode = way(texture.wrap.2)
        description.magFilter = texture.magnified == 0x2600 ? .nearest : .linear
        description.minFilter = [0x2600, 0x2700, 0x2702].contains(texture.minimum) ? .nearest : .linear
        description.mipFilter = texture.minimum < 0x2700 ? .notMipmapped : texture.minimum < 0x2702 ? .nearest : .linear
        description.lodMinClamp = max(0, texture.leastLevel.isFinite ? texture.leastLevel : 0)
        description.lodMaxClamp = max(description.lodMinClamp, texture.mostLevel.isFinite ? texture.mostLevel : 1000)
        if isCompared { description.compareFunction = Self.compare(texture.compareFunction) }
        description.supportArgumentBuffers = true       // Metal 4 names it by its number
        guard let made = device.makeSamplerState(descriptor: description) else { return nil }
        if samplers.count > 500 { samplers = [:] }
        samplers[key] = made
        return made
    }

    static func compare(_ function: UInt32) -> MTLCompareFunction {
        switch function {
        case 0x200: return .never
        case 0x201: return .less
        case 0x202: return .equal
        case 0x203: return .lessEqual
        case 0x204: return .greater
        case 0x205: return .notEqual
        case 0x206: return .greaterEqual
        default: return .always
        }
    }

    /// function 0: no test. The faces are the guest's front and back.
    func depthState(function: UInt32, writes: Bool, stencils: (FacetStencil, FacetStencil)?) -> MTLDepthStencilState? {
        let key = "\(function) \(writes) \(stencils.map { "\($0.0) \($0.1)" } ?? "")"
        if let known = depthStates[key] { return known }
        let description = MTLDepthStencilDescriptor()
        description.depthCompareFunction = function == 0 ? .always : Self.compare(function)
        description.isDepthWriteEnabled = function != 0 && writes
        func side(_ stencil: FacetStencil) -> MTLStencilDescriptor {
            func change(_ how: UInt32) -> MTLStencilOperation {
                switch how {
                case 0: return .zero
                case 0x1E01: return .replace
                case 0x1E02: return .incrementClamp
                case 0x1E03: return .decrementClamp
                case 0x8507: return .incrementWrap
                case 0x8508: return .decrementWrap
                case 0x150A: return .invert
                default: return .keep
                }
            }
            let made = MTLStencilDescriptor()
            made.stencilCompareFunction = Self.compare(stencil.function)
            made.readMask = stencil.reads & 255; made.writeMask = stencil.writes & 255
            made.stencilFailureOperation = change(stencil.fails); made.depthFailureOperation = change(stencil.depthFails); made.depthStencilPassOperation = change(stencil.passes)
            return made
        }
        if let stencils { description.frontFaceStencil = side(stencils.0); description.backFaceStencil = side(stencils.1) }
        guard let made = device.makeDepthStencilState(descriptor: description) else { return nil }
        if depthStates.count > 500 { depthStates = [:] }
        depthStates[key] = made
        return made
    }
}

/// Calls of a page's two shaders as Metal functions. What the draws differ in, such as how
/// attributes are kept, is written into them, so there are several of one program.
final class FacetProgram {
    struct Side { let shader: FacetShader, body: String, spread: [(same: Int, to: Int)], links: [Int], looks: [FacetLook] }
    /// The textures one shader has, by their number in a draw.
    struct Unit: Equatable { let shape: Int32, isCompared: Bool, isWhole: Bool; var access = 0 }
    /// The images come after the textures; access: 1 it is read, 2 it is written.
    static let firstImage = Int(FACET_TEXTURES)

    let corner: Side, pixel: Side
    let units: [[Int: Unit]]
    private let inputs: [[Int32]], isFlat: [Bool]
    private var vertexSources: [String: MTL4LibraryFunctionDescriptor] = [:], fragmentSources: [String: MTL4LibraryFunctionDescriptor] = [:]
    var pipelines: [String: MTLRenderPipelineState] = [:]
    private var captures: [String: MTLComputePipelineState] = [:]

    init?(_ command: FacetProgramCommand, work: UnsafeRawBufferPointer) {
        let shaders = [command.shaders.0, command.shaders.1]
        var sides: [Side] = [], units: [[Int: Unit]] = []
        for (number, shader) in shaders.enumerated() {
            guard let (side, own) = Self.read(shader, work: work, isFragment: number == 1), sides.first.map({ $0.links.count == side.links.count }) ?? true else { return nil }
            sides.append(side)
            units.append(own)
        }
        var inputs: [[Int32]] = []
        withUnsafeBytes(of: command.inputs) { bytes in
            let all = bytes.bindMemory(to: Int32.self)
            for index in 0..<Int(FACET_ATTRIBUTES) { inputs.append(Array(all[index * 4..<index * 4 + 4])) }
        }
        guard inputs.joined().allSatisfy({ $0 >= -1 && $0 < shaders[0].registerCount }) else { return nil }
        self.inputs = inputs
        isFlat = withUnsafeBytes(of: command.flat) { bytes in let words = bytes.bindMemory(to: UInt32.self); return (0..<max(0, sides[0].links.count)).map { words[$0 / 32] >> UInt32($0 % 32) & 1 != 0 } }
        corner = sides[0]; pixel = sides[1]
        self.units = units
    }

    /// One shader as the guest describes it; nil if it makes no sense.
    static func read(_ shader: FacetShader, work: UnsafeRawBufferPointer, isFragment: Bool, memory: (storages: Int, sharedWords: Int)? = nil) -> (Side, [Int: Unit])? {
        guard let steps = work.list(shader.steps, shader.stepCount, of: ShaderSteps.Step.self), shader.spreadCount >= 0, shader.linkCount >= 0, shader.linkCount <= 124, shader.lookCount >= 0,
              shader.sameCount >= 0, shader.uniformCount >= 0, shader.registerCount > 0, shader.registerCount <= ShaderSteps.mostRegisters,
              let pairs = work.list(shader.tables, shader.spreadCount * 2, of: Int32.self),
              let linked = work.list(shader.tables + shader.spreadCount * 8, shader.linkCount, of: Int32.self),
              let looks = work.list(shader.tables + shader.spreadCount * 8 + shader.linkCount * 4, shader.lookCount, of: FacetLook.self) else { return nil }
        let registers = Int32(shader.registerCount)
        func isRegister(_ value: Int32) -> Bool { value >= -1 && value < registers }
        var named = linked + [shader.place.0, shader.place.1, shader.place.2, shader.place.3, shader.pointSize, shader.depth, shader.discarded, shader.fragPlace.0, shader.fragPlace.1, shader.fragPlace.2, shader.fragPlace.3,
                              shader.isFront, shader.pointPlace.0, shader.pointPlace.1, shader.number, shader.instance]
        withUnsafeBytes(of: shader.outputs) { named += $0.bindMemory(to: Int32.self) }
        for look in looks {
            named += [look.place.0, look.place.1, look.place.2, look.place.3, look.level, look.slopes.0, look.slopes.1, look.slopes.2, look.slopes.3, look.slopes.4, look.slopes.5, look.offset.0, look.offset.1, look.offset.2, look.to.0, look.to.1, look.to.2, look.to.3]
        }
        var spread: [(same: Int, to: Int)] = [], own: [Int: Unit] = [:]
        for index in 0..<Int(shader.spreadCount) {
            guard pairs[index * 2] >= 0, pairs[index * 2] < shader.sameCount, pairs[index * 2 + 1] >= 0, pairs[index * 2 + 1] < registers else { return nil }
            spread.append((Int(pairs[index * 2]), Int(pairs[index * 2 + 1])))
        }
        for look in looks {
            let unit = Unit(shape: look.shape, isCompared: look.isShadow != 0, isWhole: look.isWhole != 0)
            if look.kind > 4 {
                guard memory != nil, look.kind <= 7, look.unit >= 0, look.unit < FACET_IMAGES, (0...3).contains(look.shape) else { return nil }
                let number = Self.firstImage + Int(look.unit), before = own[number]?.access ?? 0
                guard own[number].map({ $0.shape == look.shape && $0.isWhole == unit.isWhole }) ?? true else { return nil }
                own[number] = Unit(shape: look.shape, isCompared: false, isWhole: unit.isWhole, access: before | (look.kind == 5 ? 1 : look.kind == 6 ? 2 : 0))
                continue
            }
            guard look.unit >= 0, look.unit < FACET_TEXTURES, (0...3).contains(look.shape), (0...4).contains(look.kind), own[Int(look.unit)] == nil || own[Int(look.unit)] == unit else { return nil }
            own[Int(look.unit)] = unit
        }
        guard named.allSatisfy(isRegister) else { return nil }
        let numbered = ShaderSteps(steps: steps, registerCount: Int(registers), uniformCount: Int(shader.uniformCount), isFragment: isFragment, memory: memory)
        guard let body = numbered.metalBody(look: { index in looks.indices.contains(index) ? looks[index].kind > 4 ? Self.image(looks[index], own[Self.firstImage + Int(looks[index].unit)]!) : Self.look(looks[index], isFragment: isFragment) : nil }) else { return nil }
        return (Side(shader: shader, body: body, spread: spread, links: linked.map(Int.init), looks: looks), own)
    }

    /// What one look into a texture does; as `look` in X51/Web/GlDraw.c.
    private static func look(_ look: FacetLook, isFragment: Bool) -> String? {
        func bits(_ register: Int32) -> String { register >= 0 ? "r\(register)" : "0u" }
        func float(_ register: Int32) -> String { "F(\(bits(register)))" }
        func whole(_ register: Int32) -> String { "int(\(bits(register)))" }
        let texture = "t\(look.unit)", sampler = "s\(look.unit)", shape = Int(look.shape), isCompared = look.isShadow != 0
        let to = [look.to.0, look.to.1, look.to.2, look.to.3], place = [look.place.0, look.place.1, look.place.2]
        func give(_ values: [String]) -> String { zip(to, values).filter { $0.0 >= 0 }.map { "r\($0.0) = \($0.1);" }.joined(separator: " ") }
        if look.kind == 4 {
            let level = "uint(max(\(whole(look.level)), 0))"
            return "{ uint level = \(level); \(give(["\(texture).get_width(level)", "\(texture).get_height(level)", shape == 2 ? "\(texture).get_depth(level)" : shape == 3 ? "\(texture).get_array_size()" : "1u", "0u"])) }\n"
        }
        let part = isCompared ? "float4 color = float4(" : look.isWhole != 0 ? "int4 color = (" : "float4 color = ("
        let results = look.isWhole != 0 ? ["uint(color.x)", "uint(color.y)", "uint(color.z)", "uint(color.w)"] : ["U(color.x)", "U(color.y)", "U(color.z)", "U(color.w)"]
        if look.kind == 3 {
            guard shape != 1 else { return nil }
            let zero = look.isWhole != 0 ? "int4(0)" : "float4(0)", offset = [look.offset.0, look.offset.1, look.offset.2]
            func at(_ axis: Int) -> String { "\(whole(place[axis]))" + (offset[axis] >= 0 ? " + \(whole(offset[axis]))" : "") }
            let depth = shape == 2 ? " && at.z < int(\(texture).get_depth(uint(level)))" : shape == 3 ? " && at.z < int(\(texture).get_array_size())" : ""
            let read = shape == 2 ? "\(texture).read(uint3(at), uint(level))" : shape == 3 ? "\(texture).read(uint2(at.xy), uint(at.z), uint(level))" : "\(texture).read(uint2(at.xy), uint(level))"
            return "{ int level = \(whole(look.level)); int3 at = int3(\(at(0)), \(at(1)), \(shape == 0 ? "0" : at(2))); \(look.isWhole != 0 ? "int4" : "float4") color = \(zero); "
                + "if (level >= 0 && level < int(\(texture).get_num_mip_levels()) && all(at >= 0) && at.x < int(\(texture).get_width(uint(level))) && at.y < int(\(texture).get_height(uint(level)))\(depth)) color = \(isCompared ? "float4(\(read), 0, 0, 1)" : read); \(give(results)) }\n"
        }
        var text = "{ float3 at = float3(\(float(place[0])), \(float(place[1])), \(shape == 0 ? "0" : float(place[2]))); "
        if look.offset.0 >= 0, shape != 1 { text += "at.xy += float2(\(whole(look.offset.0)), \(whole(look.offset.1))) / float2(\(texture).get_width(), \(texture).get_height()); " }
        let coordinates = shape == 0 ? "at.xy" : shape == 3 ? "at.xy, uint(max(rint(at.z), 0.0f))" : "at"
        var how = ""
        switch look.kind {
        case 1: how = ", level(\(float(look.level)))"
        case 2:
            let slopes = [look.slopes.0, look.slopes.1, look.slopes.2, look.slopes.3, look.slopes.4, look.slopes.5]
            let name = shape == 1 ? "gradientcube" : shape == 2 ? "gradient3d" : "gradient2d"
            func side(_ from: Int) -> String { shape == 1 || shape == 2 ? "float3(\(float(slopes[from])), \(float(slopes[from + 1])), \(float(slopes[from + 2])))" : "float2(\(float(slopes[from])), \(float(slopes[from + 1])))" }
            how = ", \(name)(\(side(0)), \(side(3)))"
        default: how = !isFragment ? ", level(0)" : look.hasBias != 0 ? ", bias(\(float(look.level)))" : ""
        }
        if isCompared {
            guard shape != 2 else { return nil }
            text += part + "\(texture).sample_compare(\(sampler), \(coordinates), saturate(\(float(look.place.3)))\(how)), 0, 0, 1); "
        } else { text += part + "\(texture).sample(\(sampler), \(coordinates)\(how))); " }
        return text + give(results) + " }\n"
    }

    /// What is outside of an image reads as 0 and stays as it is.
    private static func image(_ look: FacetLook, _ unit: Unit) -> String? {
        let name = "t\(firstImage + Int(look.unit))", type = unit.isWhole ? "int4" : "float4", to = [look.to.0, look.to.1, look.to.2, look.to.3], isFlat = look.shape == 0, isDeep = look.shape == 2
        func give(_ values: [String]) -> String { zip(to, values).filter { $0.0 >= 0 }.map { "r\($0.0) = \($0.1);" }.joined(separator: " ") }
        if look.kind == 7 { return give(["\(name).get_width()", "\(name).get_height()", isDeep ? "\(name).get_depth()" : isFlat ? "1u" : "\(name).get_array_size()", "0u"]) + "\n" }
        guard look.place.0 >= 0, look.place.1 >= 0, isFlat || look.place.2 >= 0 else { return nil }
        let deep = isDeep ? " && at.z < \(name).get_depth()" : isFlat ? "" : " && at.z < \(name).get_array_size()", place = isDeep ? "at" : isFlat ? "at.xy" : "at.xy, at.z"
        let start = "{ uint3 at = uint3(r\(look.place.0), r\(look.place.1), \(isFlat ? "0u" : "r\(look.place.2)")); bool isIn = at.x < \(name).get_width() && at.y < \(name).get_height()\(deep); "
        if look.kind == 5 {
            let part = unit.isWhole ? "uint" : "U"
            return start + "\(type) color = 0; if (isIn) color = \(name).read(\(place)); " + give(["x", "y", "z", "w"].map { "\(part)(color.\($0))" }) + " }\n"
        }
        let from = [look.slopes.0, look.slopes.1, look.slopes.2, look.slopes.3]
        guard look.level >= 0, from.allSatisfy({ $0 >= 0 }) else { return nil }
        let values = from.map { unit.isWhole ? "int(r\($0))" : "F(r\($0))" }.joined(separator: ", ")
        return start + "if (isIn && r\(look.level)) { \(name).write(\(type)(\(values)), \(place)); \(unit.access == 3 ? "\(name).fence(); " : "")} }\n"
    }

    static func textures(_ units: [Int: Unit]) -> String {
        units.sorted { $0.key < $1.key }.map { number, unit in
            if number >= firstImage { // of a cube its sides are layers
                return ", \(["texture2d", "texture2d_array", "texture3d", "texture2d_array"][Int(unit.shape)])<\(unit.isWhole ? "int" : "float"), access::\(["read", "read", "write", "read_write"][unit.access])> t\(number) [[texture(\(number))]]"
            }
            let kind = unit.isCompared ? ["depth2d<float>", "depthcube<float>", "texture3d<float>", "depth2d_array<float>"][Int(unit.shape)]
                : ["texture2d", "texturecube", "texture3d", "texture2d_array"][Int(unit.shape)] + (unit.isWhole ? "<int>" : "<float>")
            return ", \(kind) t\(number) [[texture(\(number))]], sampler s\(number) [[sampler(\(number))]]"
        }.joined()
    }

    static func registers(_ side: Side) -> String {
        var text = ""
        let start = Dictionary(side.spread.map { ($0.to, $0.same) }, uniquingKeysWith: { $1 })
        for index in 0..<Int(side.shader.registerCount) { text += "uint r\(index) = \(start[index].map { "same[\($0)]" } ?? "0u");\n" }
        return text
    }

    /// What goes from corners to pixels, four numbers together.
    private var linkFields: String {
        var text = "struct Link { float4 place [[position, invariant]];\n"
        for group in 0..<(isFlat.count + 3) / 4 {
            text += "float4 link\(group) [[user(link\(group))]];\n"
            if isFlat[(group * 4)..<min(isFlat.count, group * 4 + 4)].contains(true) { text += "uint4 flat\(group) [[user(flat\(group)), flat]];\n" }
        }
        return text
    }

    /// How an attribute is kept, as far as the program depends on it.
    static func layout(_ attribute: FacetAttribute) -> String { attribute.buffer == 0 ? "-" : "\(attribute.type).\(attribute.size).\(attribute.isNormal != 0 ? 1 : 0)\(attribute.isWhole)\(isUneven(attribute) ? "u" : "")" }
    /// It is at places that are no multiple of its type, where the GPU cannot read it at once.
    private static func isUneven(_ attribute: FacetAttribute) -> Bool { byteCount(attribute.type).map { Int(attribute.offset) % $0 != 0 || Int(attribute.stride) % $0 != 0 } ?? false }
    /// The bits of a number of so many bytes, one byte after the other.
    private static func bits(_ count: Int, at place: Int) -> String { (0..<count).map { "uint(bytes[\(place + $0)]) << \($0 * 8)" }.joined(separator: " | ") }
    static func byteCount(_ type: UInt32) -> Int? { [0x1400: 1, 0x1401: 1, 0x1402: 2, 0x1403: 2, 0x1404: 4, 0x1405: 4, 0x1406: 4, 0x140B: 2, 0x8368: 4, 0x8D9F: 4][type] }
    /// All four numbers are in one word, of 10, 10, 10 and 2 bits.
    private static func isPacked(_ type: UInt32) -> Bool { type == 0x8368 || type == 0x8D9F }

    /// Something in it is the same all over a shape: what its last corner says.
    var hasFlat: Bool { isFlat.contains(true) }
    func usesAttribute(_ index: Int) -> Bool { inputs[index].contains { $0 >= 0 } }

    /// What the corner's program begins with: its attributes, and which corner of which copy it is (`number` and `copy`).
    private func cornerStart(_ attributes: [FacetAttribute]) -> String? {
        var text = ""
        for index in attributes.indices.filter(usesAttribute) {
            let attribute = attributes[index]
            text += "{ uint4 value = attributes[\(index)].fixed;\n"
            if attribute.buffer != 0, Self.isPacked(attribute.type) {
                let isSigned = attribute.type == 0x8D9F
                text += "constant Attribute &a = attributes[\(index)]; value = uint4(0);\nulong at = ulong(a.offset) + ulong(a.stride) * (a.divisor ? copy / a.divisor : number);\n"
                text += "if (at + 4 <= a.length) { device const uchar *bytes = b\(index) + at; uint all = \(Self.isUneven(attribute) ? Self.bits(4, at: 0) : "*(device const uint *)bytes");\n"
                for (part, bits) in [10, 10, 10, 2].enumerated() {
                    let number = isSigned ? "float(extract_bits(int(all), \(part * 10), \(bits)))" : "float(extract_bits(all, \(part * 10), \(bits)))", most = 1 << (isSigned ? bits - 1 : bits) - 1
                    text += "value[\(part)] = U(\(attribute.isNormal != 0 ? "max(\(number) / \(most).0f, -1.0f)" : number));\n"
                }
                text += "}\n"
            } else if attribute.buffer != 0 {
                guard let bytes = Self.byteCount(attribute.type), (1...4).contains(attribute.size) else { return nil }
                let kind = [0x1400: "char", 0x1401: "uchar", 0x1402: "short", 0x1403: "ushort", 0x1404: "int", 0x1405: "uint", 0x1406: "float", 0x140B: "half"][attribute.type]!
                let most = [0x1400: "127.0f", 0x1401: "255.0f", 0x1402: "32767.0f", 0x1403: "65535.0f", 0x1404: "2147483647.0f", 0x1405: "4294967295.0f"][attribute.type]
                text += "constant Attribute &a = attributes[\(index)]; value = uint4(0, 0, 0, \(attribute.isWhole == 1 ? "1u" : "0x3F800000u"));\n"
                text += "ulong at = ulong(a.offset) + ulong(a.stride) * (a.divisor ? copy / a.divisor : number);\nif (at + \(bytes * Int(attribute.size)) <= a.length) { device const uchar *bytes = b\(index) + at; "
                if bytes > 1 && Self.isUneven(attribute) { text += "\(kind) from[\(attribute.size)] = { \((0..<Int(attribute.size)).map { "as_type<\(kind)>(\(bytes == 2 ? "ushort" : "uint")(\(Self.bits(bytes, at: $0 * bytes))))" }.joined(separator: ", ")) };\n" }
                else { text += "device const \(kind) *from = (device const \(kind) *)bytes;\n" }
                for part in 0..<Int(attribute.size) {
                    if attribute.isWhole == 1, most != nil { text += "value[\(part)] = uint(int(from[\(part)]));\n" }
                    else if attribute.isNormal != 0, let most { text += "value[\(part)] = U(max(float(from[\(part)]) / \(most), -1.0f));\n" }
                    else { text += "value[\(part)] = U(float(from[\(part)]));\n" }
                }
                text += "}\n"
            }
            if attribute.buffer != 0 && attribute.isWhole == 2 { text += "value = uint4(int4(as_type<float4>(value)));\n" }
            for (part, register) in inputs[index].enumerated() where register >= 0 { text += "r\(register) = value[\(part)];\n" }
            text += "}\n"
        }
        let shader = corner.shader
        if shader.number >= 0 { text += "r\(shader.number) = number;\n" }
        if shader.instance >= 0 { text += "r\(shader.instance) = copy;\n" }
        return text
    }

    /// The buffers that corners are captured in come after those of attributes.
    static let firstPart = 20

    /// The corner's program as a kernel that puts these registers of each corner into buffers: the first partWords[0] of them into the first, and so on.
    func capture(_ attributes: [FacetAttribute], outputs: [Int32], partWords: [Int], _ renderer: FacetRenderer) -> MTLComputePipelineState? {
        let used = attributes.indices.filter(usesAttribute), all = partWords.reduce(0, +)
        guard all > 0, all <= outputs.count, outputs.prefix(all).allSatisfy({ $0 >= -1 && $0 < corner.shader.registerCount }) else { return nil }
        let key = used.map { "\($0):\(Self.layout(attributes[$0]))" }.joined(separator: " ") + " \(partWords) \(outputs.prefix(all))"
        if let known = captures[key] { return known }
        var text = ShaderSteps.helpers + "struct Attribute { uint offset, stride, divisor, length; uint4 fixed; };\n"
        text += "kernel void go(uint index [[thread_position_in_grid]], constant uint *uniforms [[buffer(0)]], constant uint *same [[buffer(1)]], constant Attribute *attributes [[buffer(2)]], constant uint *told [[buffer(3)]]"
        for index in used where attributes[index].buffer != 0 { text += ", device const uchar *b\(index) [[buffer(\(index + 4))]]" }
        for (part, words) in partWords.enumerated() where words > 0 { text += ", device uint *part\(part) [[buffer(\(Self.firstPart + part))]]" }
        guard let start = cornerStart(attributes) else { return nil }
        text += Self.textures(units[0]) + ") {\nuint number = told[0] + index % told[1], copy = index / told[1];\n" + Self.registers(corner) + start + corner.body
        var output = 0
        for (part, words) in partWords.enumerated() { for word in 0..<words { text += "part\(part)[index * \(words)u + \(word)u] = \(outputs[output] < 0 ? "0u" : "r\(outputs[output])");\n"; output += 1 } }
        guard let function = renderer.function(text + "}\n"), let made = renderer.board.pipelines.compute(function) else { return nil }
        captures[key] = made
        return made
    }

    func vertexFunction(_ attributes: [FacetAttribute], isPoints: Bool, _ renderer: FacetRenderer) -> MTL4LibraryFunctionDescriptor? {
        let used = attributes.indices.filter(usesAttribute), key = used.map { "\($0):\(Self.layout(attributes[$0]))" }.joined(separator: " ") + (isPoints ? " points" : "")
        if let known = vertexSources[key] { return known }
        var text = ShaderSteps.helpers + linkFields + (isPoints ? "float size [[point_size]];\n" : "") + "};\nstruct Attribute { uint offset, stride, divisor, length; uint4 fixed; };\n"
        text += "vertex Link go(uint number [[vertex_id]], uint copy [[instance_id]], constant uint *uniforms [[buffer(0)]], constant uint *same [[buffer(1)]], constant Attribute *attributes [[buffer(2)]], constant uint &fromZero [[buffer(3)]]"
        for index in used where attributes[index].buffer != 0 { text += ", device const uchar *b\(index) [[buffer(\(index + 4))]]" }
        text += Self.textures(units[0]) + ") {\n" + Self.registers(corner)
        guard let start = cornerStart(attributes) else { return nil }
        text += start + corner.body + "Link link;\n"
        let shader = corner.shader
        func value(_ register: Int32, _ other: String = "0.0f") -> String { register >= 0 ? "F(r\(register))" : other }
        // Rows are kept from the bottom up, and Metal counts them from the top: so it is drawn upside down.
        text += "float4 place = float4(\(value(shader.place.0)), \(value(shader.place.1)), \(value(shader.place.2)), \(value(shader.place.3)));\nlink.place = float4(place.x, -place.y, fromZero ? place.z : (place.z + place.w) * 0.5f, place.w);\n"
        if isPoints { text += "link.size = clamp(\(value(shader.pointSize, "1.0f")), 0.0f, 511.0f);\n" }
        for group in 0..<(isFlat.count + 3) / 4 {
            func number(_ part: Int, _ wanted: Bool) -> Int32 { let index = group * 4 + part; return index < isFlat.count && isFlat[index] == wanted ? Int32(corner.links[index]) : -1 }
            text += "link.link\(group) = float4(\((0..<4).map { value(number($0, false)) }.joined(separator: ", ")));\n"
            if isFlat[(group * 4)..<min(isFlat.count, group * 4 + 4)].contains(true) { text += "link.flat\(group) = uint4(\((0..<4).map { let register = number($0, true); return register >= 0 ? "r\(register)" : "0u" }.joined(separator: ", ")));\n" }
        }
        text += "return link; }\n"
        guard let made = renderer.function(text) else { return nil }
        vertexSources[key] = made
        return made
    }

    /// kinds: of each color it draws to; nil where there is none, true for whole numbers.
    func fragmentFunction(_ kinds: [Bool?], isPoints: Bool, writesDepth: Bool, _ renderer: FacetRenderer) -> MTL4LibraryFunctionDescriptor? {
        let shader = pixel.shader, deep = writesDepth && shader.depth >= 0
        let key = kinds.map { $0.map { $0 ? "w" : "f" } ?? "-" }.joined() + (isPoints ? " points" : "") + (deep ? " deep" : "")
        if let known = fragmentSources[key] { return known }
        let hasResult = deep || kinds.contains { $0 != nil }
        // Where triangles meet, Apple's GPUs calculate the pixels of both in one square, and how fast something
        // changes is then a mixture. Not if the program may leave out pixels: so it says that it might, but
        // never does. (With early_fragment_tests they would do it again where a pixel has one sample.)
        let hasSlopes = pixel.body.contains("dfdx(") || pixel.body.contains("dfdy("), staysApart = hasSlopes && shader.discarded < 0
        var text = ShaderSteps.helpers + linkFields + "};\nstruct Made {\n"
        for (index, kind) in kinds.enumerated() { if let kind { text += "\(kind ? "int4" : "float4") color\(index) [[color(\(index))]];\n" } }
        if deep { text += "float depth [[depth(any)]];\n" }
        text += "};\nfragment \(hasResult ? "Made" : "void") go(Link link [[stage_in]]\(shader.isFront >= 0 ? ", bool isFront [[front_facing]]" : "")\(staysApart ? ", uint triangle [[primitive_id]]" : "")\(isPoints ? ", float2 inPoint [[point_coord]]" : ""), constant uint *uniforms [[buffer(0)]], constant uint *same [[buffer(1)]]"
        text += Self.textures(units[1]) + ") {\n" + Self.registers(pixel)
        for (index, register) in pixel.links.enumerated() where register >= 0 { text += "r\(register) = \(isFlat[index] ? "link.flat\(index / 4)[\(index % 4)]" : "U(link.link\(index / 4)[\(index % 4)])");\n" }
        for (register, axis) in zip([shader.fragPlace.0, shader.fragPlace.1, shader.fragPlace.2, shader.fragPlace.3], ["x", "y", "z", "w"]) where register >= 0 { text += "r\(register) = U(link.place.\(axis));\n" }
        if shader.isFront >= 0 { text += "r\(shader.isFront) = T(isFront);\n" }
        if isPoints {
            if shader.pointPlace.0 >= 0 { text += "r\(shader.pointPlace.0) = U(inPoint.x);\n" }
            if shader.pointPlace.1 >= 0 { text += "r\(shader.pointPlace.1) = U(1.0f - inPoint.y);\n" }
        }
        text += pixel.body
        if staysApart { text += "if (triangle == 0xFFFFFFFFu) discard_fragment();\n" }
        if shader.discarded >= 0 { text += "if (r\(shader.discarded)) discard_fragment();\n" }
        if hasResult {
            text += "Made made;\n"
            let outputs = withUnsafeBytes(of: shader.outputs) { Array($0.bindMemory(to: Int32.self)) }
            for (index, kind) in kinds.enumerated() {
                guard let kind else { continue }
                text += "made.color\(index) = \(kind ? "int4" : "float4")(\((0..<4).map { let register = outputs[index * 4 + $0]; return register < 0 ? "0" : kind ? "int(r\(register))" : "F(r\(register))" }.joined(separator: ", ")));\n"
            }
            if deep { text += "made.depth = saturate(F(r\(shader.depth)));\n" }
            text += "return made;\n"
        }
        text += "}\n"
        guard let made = renderer.function(text) else { return nil }
        fragmentSources[key] = made
        return made
    }
}

/// A program that only calculates, as a Metal kernel.
final class FacetKernel {
    let pipeline: MTLComputePipelineState, groupSize: MTLSize, uniformCount: Int, sameCount: Int, storageCount: Int
    let units: [Int: FacetProgram.Unit]

    init?(_ command: FacetKernelCommand, work: UnsafeRawBufferPointer, _ renderer: FacetRenderer) {
        let size = [command.groupSize.0, command.groupSize.1, command.groupSize.2], most = UInt32(FACET_LARGEST_GROUP)
        guard size.allSatisfy({ $0 >= 1 && $0 <= most }), size.reduce(1, { $0 * Int($1) }) <= Int(most), command.sharedWords <= FACET_SHARED_WORDS, command.storageCount <= FACET_STORAGES,
              let (side, units) = FacetProgram.read(command.shader, work: work, isFragment: false, memory: (Int(command.storageCount), Int(command.sharedWords))) else { return nil }
        let total = size.reduce(1) { $0 * Int($1) }, storages = Int(command.storageCount), words = Int(command.sharedWords)
        let told = [command.group.0, command.group.1, command.group.2, command.inGroup.0, command.inGroup.1, command.inGroup.2, command.groupCounts.0, command.groupCounts.1, command.groupCounts.2, command.isThere]
        guard told.allSatisfy({ $0 >= -1 && $0 < command.shader.registerCount }) else { return nil }
        var text = ShaderSteps.helpers + "kernel void go(uint3 group [[threadgroup_position_in_grid]], uint3 inGroup [[thread_position_in_threadgroup]], uint index [[thread_index_in_threadgroup]], constant uint *uniforms [[buffer(0)]], constant uint *same [[buffer(1)]], constant uint *told [[buffer(2)]]"
        for number in 0..<storages { text += ", device uint *m\(number) [[buffer(\(number + 3))]]" }
        text += FacetProgram.textures(units) + ") {\n"
        if words > 0 { text += "threadgroup uint shared[\(words)];\nfor (uint word = index; word < \(words)u; word += \(total)u) shared[word] = 0;\nthreadgroup_barrier(mem_flags::mem_threadgroup);\n" }
        text += FacetProgram.registers(side)
        for (register, value) in zip(told, ["group.x", "group.y", "group.z", "inGroup.x", "inGroup.y", "inGroup.z", "told[0]", "told[1]", "told[2]", "0xFFFFFFFFu"]) where register >= 0 { text += "r\(register) = \(value);\n" }
        text += side.body + "}\n"
        guard let function = renderer.function(text), let pipeline = renderer.board.pipelines.compute(function), pipeline.maxTotalThreadsPerThreadgroup >= total,
              pipeline.staticThreadgroupMemoryLength <= renderer.device.maxThreadgroupMemoryLength else { return nil }
        self.pipeline = pipeline; self.units = units
        groupSize = MTLSize(width: Int(size[0]), height: Int(size[1]), depth: Int(size[2]))
        uniformCount = Int(command.shader.uniformCount); sameCount = Int(command.shader.sameCount); storageCount = storages
    }
}

extension UnsafeRawBufferPointer {
    /// `count` of them from a place the guest named; nil unless all of it is inside.
    func list<Element>(_ place: Int32, _ count: Int32, of type: Element.Type) -> [Element]? {
        guard place >= 0, count >= 0, place & 3 == 0, Int(place) + Int(count) * MemoryLayout<Element>.stride <= self.count else { return nil }
        if count == 0 { return [] }
        return Array(UnsafeBufferPointer(start: (baseAddress! + Int(place)).assumingMemoryBound(to: type), count: Int(count)))
    }
}
