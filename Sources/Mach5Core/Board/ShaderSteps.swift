import Mach5Raster

/// The steps X51 makes of a page's shader (X51/Web/Shader.h), and the Metal program with the same
/// results. The guest never hands over Metal's own language: every register, number and jump is
/// looked at here first, and only what this file writes is compiled.
struct ShaderSteps {
    /// One step as the guest keeps it: 16 bytes, in the order of the Arm64 processor.
    struct Step {
        var doing: UInt16, to: UInt16, a: UInt16, b: UInt16, c: UInt16, d: UInt16, extra: Int32
        static let size = 16
    }

    /// The numbers of `Doing` in Shader.h.
    enum Doing: UInt16, CaseIterable {
        case constant, uniform, input, held
        case uniformAt, texture, across, down
        case add, subtract, multiply, divide, multiplyAdd, negate, absolute, sign, floor, ceiling, truncate, round, fraction
        case least, most, modulo, root, inverseRoot, sine, cosine, tangent, arcSine, arcCosine, arcTangent, arcTangent2
        case sineH, cosineH, tangentH, arcSineH, arcCosineH, arcTangentH, power, exponential, logarithm, exponential2, logarithm2
        case less, lessEqual, equal, different, isNan, isInfinite
        case addWhole, subtractWhole, multiplyWhole, divideWhole, divideUnsigned, restWhole, restUnsigned, negateWhole, absoluteWhole, signWhole
        case leastWhole, mostWhole, leastUnsigned, mostUnsigned, lessWhole, lessEqualWhole, lessUnsigned, lessEqualUnsigned, equalWhole, differentWhole
        case and, or, xor, not, left, rightWhole, rightUnsigned
        case toWhole, toUnsigned, fromWhole, fromUnsigned, packHalf, unpackLow, unpackHigh
        case choose
        case `if`, end, loop, `while`, again, keep, copy, finish
        case load, store, atomic, wordCount, barrier
    }

    static let mostSteps = 200_000, mostRegisters = 65_000

    let steps: [Step], registerCount: Int, uniformCount: Int, isFragment: Bool
    /// Of one that calculates: how many buffers it has, and how many words a group has together. Others have no memory.
    var memory: (storages: Int, sharedWords: Int)?

    /// What a step does with its registers, all of which are `uint`s; x, y and z are a, b and c as floats.
    private static func expression(_ doing: Doing, a: String, b: String, c: String) -> String? {
        let x = "F(\(a))", y = "F(\(b))", z = "F(\(c))"
        func float(_ value: String) -> String { "U(\(value))" }
        func truth(_ value: String) -> String { "T(\(value))" }
        let i = "int(\(a))", j = "int(\(b))"
        switch doing {
        case .add: return float("\(x) + \(y)")
        case .subtract: return float("\(x) - \(y)")
        case .multiply: return float("\(x) * \(y)")
        case .divide: return float("\(x) / \(y)")
        case .multiplyAdd: return float("\(x) * \(y) + \(z)")
        case .negate: return "\(a) ^ 0x80000000u"
        case .absolute: return "\(a) & 0x7FFFFFFFu"
        case .sign: return float("sign(\(x))")
        case .floor: return float("floor(\(x))")
        case .ceiling: return float("ceil(\(x))")
        case .truncate: return float("trunc(\(x))")
        case .round: return float("floor(\(x) + 0.5f)")
        case .fraction: return float("\(x) - floor(\(x))")
        case .least: return float("\(y) < \(x) ? \(y) : \(x)")
        case .most: return float("\(x) < \(y) ? \(y) : \(x)")
        case .modulo: return float("\(x) - \(y) * floor(\(x) / \(y))")
        case .root: return float("\(x) > 0 ? sqrt(\(x)) : 0.0f")
        case .inverseRoot: return float("\(x) > 1e-37f ? rsqrt(\(x)) : \(x) >= 0 ? 1e19f : 0.0f")
        case .sine: return float("sin(\(x))")
        case .cosine: return float("cos(\(x))")
        case .tangent: return float("tan(\(x))")
        case .arcSine: return float("asin(clamp(\(x), -1.0f, 1.0f))")
        case .arcCosine: return float("acos(clamp(\(x), -1.0f, 1.0f))")
        case .arcTangent: return float("atan(\(x))")
        case .arcTangent2: return float("arcTangent2(\(x), \(y))")
        case .sineH: return float("sinh(\(x))")
        case .cosineH: return float("cosh(\(x))")
        case .tangentH: return float("\(x) > 9 ? 1.0f : \(x) < -9 ? -1.0f : tanh(\(x))")
        case .arcSineH: return float("asinh(\(x))")
        case .arcCosineH: return float("acosh(\(x))")
        case .arcTangentH: return float("atanh(\(x))")
        case .power: return float("power(\(x), \(y))")
        case .exponential: return float("exp(\(x))")
        case .logarithm: return float("logarithm2(\(x)) * 0.69314718f")
        case .exponential2: return float("exp2(\(x))")
        case .logarithm2: return float("logarithm2(\(x))")
        case .less: return truth("\(x) < \(y)")
        case .lessEqual: return truth("\(x) <= \(y)")
        case .equal: return truth("\(x) == \(y)")
        case .different: return truth("\(x) != \(y)")
        case .isNan: return truth("(\(a) & 0x7FFFFFFFu) > 0x7F800000u")
        case .isInfinite: return truth("(\(a) & 0x7FFFFFFFu) == 0x7F800000u")
        case .addWhole: return "\(a) + \(b)"
        case .subtractWhole: return "\(a) - \(b)"
        case .multiplyWhole: return "\(a) * \(b)"
        case .divideWhole: return "divideWhole(\(a), \(b))"
        case .divideUnsigned: return "\(b) ? \(a) / \(b) : 0u"
        case .restWhole: return "restWhole(\(a), \(b))"
        case .restUnsigned: return "\(b) ? \(a) % \(b) : 0u"
        case .negateWhole: return "0u - \(a)"
        case .absoluteWhole: return "\(i) < 0 ? 0u - \(a) : \(a)"
        case .signWhole: return "uint(int(\(i) > 0) - int(\(i) < 0))"
        case .leastWhole: return "uint(min(\(i), \(j)))"
        case .mostWhole: return "uint(max(\(i), \(j)))"
        case .leastUnsigned: return "min(\(a), \(b))"
        case .mostUnsigned: return "max(\(a), \(b))"
        case .lessWhole: return truth("\(i) < \(j)")
        case .lessEqualWhole: return truth("\(i) <= \(j)")
        case .lessUnsigned: return truth("\(a) < \(b)")
        case .lessEqualUnsigned: return truth("\(a) <= \(b)")
        case .equalWhole: return truth("\(a) == \(b)")
        case .differentWhole: return truth("\(a) != \(b)")
        case .and: return "\(a) & \(b)"
        case .or: return "\(a) | \(b)"
        case .xor: return "\(a) ^ \(b)"
        case .not: return "~\(a)"
        case .left: return "\(a) << (\(b) & 31u)"
        case .rightWhole: return "uint(\(i) >> (\(b) & 31u))"
        case .rightUnsigned: return "\(a) >> (\(b) & 31u)"
        case .toWhole: return "uint(toWhole(\(x)))"
        case .toUnsigned: return "toUnsigned(\(x))"
        case .fromWhole: return float("float(\(i))")
        case .fromUnsigned: return float("float(\(a))")
        case .packHalf: return "as_type<uint>(half2(\(x), \(y)))"
        case .unpackLow: return float("float(as_type<half2>(\(a)).x)")
        case .unpackHigh: return float("float(as_type<half2>(\(a)).y)")
        case .choose: return "(\(a) & \(b)) | (~\(a) & \(c))"
        case .copy: return a
        default: return nil
        }
    }

    /// What the steps call. NaN and the infinities have to stay what they are, so the program
    /// is compiled without fast mathematics.
    static let helpers = """
    #include <metal_stdlib>
    using namespace metal;
    static inline float F(uint bits) { return as_type<float>(bits); }
    static inline uint U(float value) { return as_type<uint>(value); }
    static inline uint T(bool value) { return value ? 0xFFFFFFFFu : 0u; }
    static inline float arcTangent2(float y, float x) { return x == 0 && y == 0 ? 0.0f : atan2(y, x); }
    static inline float logarithm2(float x) { return x > 1e-37f ? (x < 3e38f ? log2(x) : 128.0f) : -1e30f; }
    static inline float power(float x, float y) { return y == 0 || x == 1 ? 1.0f : exp2(y * logarithm2(x)); }
    static inline int toWhole(float x) { return x > -2147483648.0f ? int(min(x, 2147483520.0f)) : int(0x80000000u); }
    static inline uint toUnsigned(float x) { return x > 0 ? uint(min(x, 4294967040.0f)) : 0u; }
    static inline uint divideWhole(uint a, uint b) { return b == 0 ? 0u : b == 0xFFFFFFFFu ? 0u - a : uint(int(a) / int(b)); }
    static inline uint restWhole(uint a, uint b) { return b == 0 || b == 0xFFFFFFFFu ? 0u : uint(int(a) % int(b)); }

    """

    /// The memory of that number: what it is called, and how many words it has.
    private func memory(_ number: Int32) -> (name: String, count: String, space: String)? {
        guard let memory else { return nil }
        if number == FACET_STORAGES { return ("shared", "\(memory.sharedWords)u", "threadgroup") }
        return number >= 0 && number < memory.storages ? ("m\(number)", "told[\(3 + number)]", "device") : nil
    }

    /// What is outside of a memory reads as 0 and stays as it is.
    private func atomic(_ step: Step) -> String? {
        guard let memory = memory(step.extra & 255), Int(step.d) < registerCount else { return nil }
        let to = "r\(step.to)", kind = step.extra >> 8, value = "r\(step.b)", isSigned = kind == 1 || kind == 2, type = isSigned ? "atomic_int" : "atomic_uint"
        let place = "(\(memory.space) \(type) *)(\(memory.name) + r\(step.a))"
        let names: [Int32: String] = [0: "add", 1: "min", 2: "max", 3: "min", 4: "max", 5: "and", 6: "or", 7: "xor"]
        let change: String
        if let name = names[kind] { change = "\(to) = uint(atomic_fetch_\(name)_explicit(\(place), \(isSigned ? "int(\(value))" : value), memory_order_relaxed));" }
        else if kind == 8 { change = "\(to) = atomic_exchange_explicit(\(place), \(value), memory_order_relaxed);" }
        else if kind == 9 { // it may fail though they are the same
            change = "uint was; do { was = r\(step.d); } while (!atomic_compare_exchange_weak_explicit(\(place), &was, \(value), memory_order_relaxed, memory_order_relaxed) && was == r\(step.d)); \(to) = was;"
        } else { return nil }
        return "if (r\(step.c) && r\(step.a) < \(memory.count)) { \(change) } else \(to) = 0u;\n"
    }

    /// The body of a Metal function that has `uint r1, r2, ...` and the buffer `uniforms`. Nil if
    /// the steps make no sense. `look` writes what a texture step does.
    func metalBody(look: (Int) -> String?) -> String? {
        guard !steps.isEmpty, steps.count <= Self.mostSteps, registerCount > 0, registerCount <= Self.mostRegisters else { return nil }
        var body = "", open: [Doing] = [], loopStarts: [Int] = []
        body.reserveCapacity(steps.count * 48)
        for (place, step) in steps.enumerated() {
            guard let doing = Doing(rawValue: step.doing), Int(step.to) < registerCount, Int(step.a) < registerCount else { return nil }
            let to = "r\(step.to)", a = "r\(step.a)"
            switch doing {
            case .finish: return open.isEmpty && place == steps.count - 1 ? body : nil
            case .if: open.append(.if); body += "if (\(a)) {\n"
            case .end: guard open.popLast() == .if else { return nil }; body += "}\n"
            case .loop: open.append(.loop); loopStarts.append(place); body += "for (uint turn = 0; turn < \(memory == nil ? "65536u" : "16777216u"); turn++) {\n"
            case .while: guard !loopStarts.isEmpty else { return nil }; body += "if (!\(a)) break;\n"
            case .again: guard open.popLast() == .loop, loopStarts.popLast() == Int(step.extra) else { return nil }; body += "}\n"
            case .keep: guard Int(step.b) < registerCount else { return nil }; body += "\(to) = (r\(step.b) & \(a)) | (~r\(step.b) & \(to));\n"
            case .uniformAt:
                let count = Int(step.c) | Int(step.d) << 16, first = Int(step.extra)
                guard count > 0, first >= 0, first + count <= uniformCount else { return nil }
                body += "\(to) = uniforms[\(first) + clamp(int(\(a)), 0, \(count - 1))];\n"
            case .texture: guard let text = look(Int(step.extra)) else { return nil }; body += text
            case .across, .down:
                // Corners have no neighbours.
                guard memory == nil else { return nil }
                body += isFragment ? "\(to) = U(\(doing == .across ? "dfdx" : "dfdy")(F(\(a))));\n" : "\(to) = 0;\n"
            case .load:
                guard let memory = memory(step.extra) else { return nil }
                body += "\(to) = \(a) < \(memory.count) ? \(memory.name)[\(a)] : 0u;\n"
            case .store:
                guard let memory = memory(step.extra), Int(step.b) < registerCount, Int(step.c) < registerCount else { return nil }
                body += "if (r\(step.c) && \(a) < \(memory.count)) \(memory.name)[\(a)] = r\(step.b);\n"
            case .atomic:
                guard Int(step.b) < registerCount, Int(step.c) < registerCount, let text = atomic(step) else { return nil }
                body += text
            case .wordCount:
                guard let memory = memory(step.extra) else { return nil }
                body += "\(to) = \(memory.count);\n"
            case .barrier:
                guard memory != nil else { return nil }
                body += step.extra == 0 ? "threadgroup_barrier(mem_flags::mem_threadgroup | mem_flags::mem_device | mem_flags::mem_texture);\n" : "atomic_thread_fence(mem_flags::mem_threadgroup | mem_flags::mem_device | mem_flags::mem_texture, memory_order_seq_cst, thread_scope_device);\n"
            default:
                guard Int(step.b) < registerCount, Int(step.c) < registerCount, let value = Self.expression(doing, a: a, b: "r\(step.b)", c: "r\(step.c)") else { return nil }
                body += "\(to) = \(value);\n"
            }
        }
        return nil
    }
}
