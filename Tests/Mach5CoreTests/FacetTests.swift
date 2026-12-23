import Metal
import ShaderBridge
import XCTest
@testable import Mach5Core

/// A page's shader has to give the same on the Mac's GPU (ShaderSteps) as on the processor (ShaderRun.c).
final class FacetTests: XCTestCase {
    private static let device = MTLCreateSystemDefaultDevice()

    /// The greatest difference for 64 pixels, as a share of numbers above 1; nil if they are not even the same kind of number.
    private func difference(_ body: String, line: UInt = #line) throws -> Float? {
        guard let device = Self.device, let queue = device.makeCommandQueue() else { throw XCTSkip("no GPU") }
        var shader = bridgeShader("#version 300 es\nprecision highp float; precision highp int; in vec4 v; uniform float list[5]; out vec4 o;\n" + body)
        defer { bridgeFree(&shader) }
        if let problem = shader.problem { XCTFail("\(String(cString: problem)): \(body)", line: line); return nil }
        let lanes = Int(BRIDGE_LANES), count = Int(shader.registerCount)
        let steps = ShaderSteps(steps: Array(UnsafeBufferPointer(start: shader.steps.assumingMemoryBound(to: ShaderSteps.Step.self), count: Int(shader.stepCount))), registerCount: count, uniformCount: Int(shader.uniformCount), isFragment: true)
        let metal = try XCTUnwrap(steps.metalBody(look: { _ in nil }), line: line)
        // Pixels are in squares of four, as they are for the processor.
        let source = ShaderSteps.helpers + """
        vertex float4 corner(uint n [[vertex_id]]) { return float4(n == 1 ? 3.0 : -1.0, n == 2 ? -3.0 : 1.0, 0, 1); }
        fragment float4 go(float4 p [[position]], constant uint *uniforms [[buffer(0)]], device const uint *start [[buffer(1)]], device uint *results [[buffer(2)]]) {
        uint x = uint(p.x), y = uint(p.y), lane = ((y >> 1) * 8 + (x >> 1)) * 4 + (y & 1) * 2 + (x & 1);
        \((0..<count).map { "uint r\($0) = start[\($0 * lanes) + lane];" }.joined(separator: "\n"))
        \(metal)
        \((0..<count).map { "results[\($0 * lanes) + lane] = r\($0);" }.joined(separator: "\n"))
        return 0; }
        """
        let options = MTLCompileOptions()
        options.fastMathEnabled = false
        let library = try device.makeLibrary(source: source, options: options), description = MTLRenderPipelineDescriptor()
        description.vertexFunction = library.makeFunction(name: "corner"); description.fragmentFunction = library.makeFunction(name: "go")
        description.colorAttachments[0].pixelFormat = .r8Unorm
        let picture = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .r8Unorm, width: 16, height: 4, mipmapped: false)
        picture.usage = .renderTarget; picture.storageMode = .private

        var registers = [UInt32](repeating: 0, count: count * lanes)
        let uniforms = (0...Int(shader.uniformCount)).map { (Float($0) * 0.3 + 0.1).bitPattern }
        let values = (0..<4 * lanes).map { Float(($0 % lanes * 7 + $0 / lanes * 5) % 64) / 23 - 1.1 }
        bridgeStart(&shader, uniforms, values, &registers)
        let start = try XCTUnwrap(device.makeBuffer(bytes: registers, length: registers.count * 4)), results = try XCTUnwrap(device.makeBuffer(length: registers.count * 4))
        bridgeRun(&shader, uniforms, &registers)
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = device.makeTexture(descriptor: picture); pass.colorAttachments[0].loadAction = .dontCare
        let commands = try XCTUnwrap(queue.makeCommandBuffer()), encoder = try XCTUnwrap(commands.makeRenderCommandEncoder(descriptor: pass))
        encoder.setRenderPipelineState(try device.makeRenderPipelineState(descriptor: description))
        encoder.setFragmentBytes(uniforms, length: uniforms.count * 4, index: 0)
        encoder.setFragmentBuffer(start, offset: 0, index: 1); encoder.setFragmentBuffer(results, offset: 0, index: 2)
        encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        encoder.endEncoding(); commands.commit(); commands.waitUntilCompleted()
        XCTAssertNil(commands.error, line: line)
        let made = results.contents().assumingMemoryBound(to: UInt32.self)
        var most: Float = 0
        XCTAssertGreaterThan(shader.resultCount, 0, line: line)
        for register in [shader.results.0, shader.results.1, shader.results.2, shader.results.3].prefix(Int(shader.resultCount)) {
            for place in Int(register) * lanes..<(Int(register) + 1) * lanes where registers[place] != made[place] {
                let one = Float(bitPattern: registers[place]), other = Float(bitPattern: made[place])
                if one.isNaN && other.isNaN { continue }
                guard one.isFinite, other.isFinite else { return nil }
                most = max(most, abs(one - other) / max(1, abs(one)))
            }
        }
        return most
    }

    func testStepsGiveTheSameOnTheGPU() throws {
        let bodies = [
            "void main() { o = vec4(v.x + v.y, v.x - v.y, v.x * v.y, v.x / (v.y * v.y + 0.5)); }",
            "void main() { o = vec4(abs(v.x), sign(v.y), floor(v.z * 3.0), ceil(v.w * 3.0)); }",
            "void main() { o = vec4(trunc(v.x * 5.0), round(v.y * 5.0 + 0.1), fract(v.z), mod(v.w, 0.7)); }",
            "void main() { o = vec4(min(v.x, v.y), max(v.z, v.w), clamp(v.x, -0.2, 0.4), mix(v.x, v.y, 0.3)); }",
            "void main() { o = vec4(sqrt(abs(v.x)), inversesqrt(abs(v.y) + 0.1), length(v.xyz), normalize(v.xyz + 2.0).x); }",
            "void main() { o = vec4(sin(v.x * 6.0), cos(v.y * 6.0), tan(v.z), atan(v.x, v.y)); }",
            "void main() { o = vec4(asin(v.x * 0.5), acos(v.y * 0.5), atan(v.z), pow(abs(v.x) + 0.1, 2.3)); }",
            "void main() { o = vec4(sinh(v.x), cosh(v.y), tanh(v.z), asinh(v.w)); }",
            "void main() { o = vec4(acosh(abs(v.x) + 1.2), atanh(v.y * 0.4), exp(v.z), log(abs(v.w) + 0.1)); }",
            "void main() { o = vec4(exp2(v.x), log2(abs(v.y) + 0.1), smoothstep(-1.0, 1.0, v.z), step(0.1, v.w)); }",
            "void main() { int a = int(v.x * 50.0), b = int(v.y * 9.0); o = vec4(float(a + b), float(a * b), float(b == 0 ? 0 : a / b), float(b == 0 ? 0 : a % b)); }",
            "void main() { uint a = uint(v.x * 50.0 + 90.0), b = uint(v.y * 3.0 + 5.0); o = vec4(float(a / b), float(a % b), float(a << 3u), float(a >> b)); }",
            "void main() { int a = int(v.x * 99.0), b = int(v.y * 99.0); o = vec4(float(a & b), float(a | b), float(a ^ b), float(~a >> 2)); }",
            "void main() { int a = int(v.x * 9.0); o = vec4(float(min(a, 2)), float(max(a, -3)), float(abs(a)), float(sign(a))); }",
            "void main() { uint a = floatBitsToUint(v.x); vec2 p = unpackHalf2x16(packHalf2x16(v.yz)); o = vec4(uintBitsToFloat(a), p, isnan(v.w) || isinf(v.w) ? 1.0 : 0.0); }",
            "void main() { o = vec4(dFdx(v.x), dFdy(v.y), fwidth(v.z), v.x < v.y && v.z >= v.w ? 1.0 : 2.0); }",
            "void main() { o = vec4(list[int(v.x * 4.0 + 5.0) % 5], list[4], 0.0, 1.0); }",
            "void main() { float sum = 0.0; for (int i = 0; i < 100; i++) { if (i % 7 == 3) continue; if (float(i) > v.x * 20.0 + 25.0) break; sum += v.y; } o = vec4(sum); }",
            "void main() { float x = abs(v.x) + 0.01; int turns = 0; while (x < 4.0) { x *= 1.5; turns++; } do { turns += 10; } while (turns < 20); o = vec4(float(turns), x, 0.0, 1.0); }",
            "void main() { vec4 c = v; if (v.x > 0.0) { c = c.wzyx * 2.0; if (v.y > 0.5) c += 1.0; } else c.xy = sin(c.zw); o = c; }",
        ]
        for body in bodies {
            let most = try XCTUnwrap(try difference(body), "not the same kind of number: \(body)")
            XCTAssertLessThan(most, 2e-5, body)
        }
    }

    /// The guest is not believed: nothing is written for steps that reach outside of what there is.
    func testStepsThatMakeNoSense() {
        typealias Step = ShaderSteps.Step
        func body(_ steps: [Step]) -> String? { ShaderSteps(steps: steps, registerCount: 4, uniformCount: 8, isFragment: true).metalBody(look: { _ in nil }) }
        func step(_ doing: ShaderSteps.Doing, to: UInt16 = 1, a: UInt16 = 1, b: UInt16 = 1, c: UInt16 = 1, d: UInt16 = 0, extra: Int32 = 0) -> Step { Step(doing: doing.rawValue, to: to, a: a, b: b, c: c, d: d, extra: extra) }
        let end = step(.finish)
        XCTAssertNotNil(body([step(.add), end]))
        XCTAssertNil(body([step(.add)]), "no end")
        XCTAssertNil(body([step(.add, to: 4), end]))
        XCTAssertNil(body([step(.add, b: 9), end]))
        XCTAssertNil(body([step(.multiplyAdd, c: 4), end]))
        XCTAssertNil(body([Step(doing: 999, to: 1, a: 1, b: 1, c: 1, d: 0, extra: 0), end]))
        XCTAssertNil(body([step(.uniformAt, c: 5, extra: 4), end]), "beyond the uniforms")
        XCTAssertNil(body([step(.uniformAt, c: 1, extra: -1), end]))
        XCTAssertNil(body([step(.texture), end]), "a texture there is not")
        XCTAssertNil(body([step(.if), end]), "never closed")
        XCTAssertNil(body([step(.while), end]), "in no loop")
        XCTAssertNil(body([step(.loop), step(.again, extra: 7), end]), "back to another place")
    }
}
