import Foundation

/// PowerPC floating-point unit (MPCFPE32B chapters 3 and 4; MPC750UM 2.3.4).
/// FPRs hold IEEE double bit patterns. Arithmetic runs on the host IEEE-754 FPU under
/// the rounding mode in FPSCR[RN]; single-precision results are rounded once. FPSCR
/// records FPRF, FPCC, FX, FI and the sticky exception flags (FR is not modeled).
/// Enabled FP exceptions (FE0/FE1) are not delivered.
extension PowerPC750 {
    @inline(__always) func f(_ r: Int) -> Double { Double(bitPattern: fpr[r]) }
    @inline(__always) func setF(_ r: Int, _ value: Double) { fpr[r] = value.bitPattern }

    func requireFP() throws { if msr & Self.msrFP == 0 { throw PPCInterrupt.fpUnavailable } }

    func floatingLoadStore(_ i: UInt32, op: UInt32, d: Int, a: Int, ea: UInt32) throws {
        try requireFP()
        let update = op & 1 != 0
        if update && a == 0 { throw PPCInterrupt.program(0x80000) }
        if ea & 3 != 0 { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
        switch op {
        case 48, 49: fpr[d] = Self.singleToDouble(try load(ea, 4))
        case 50, 51: fpr[d] = UInt64(try load(ea, 4)) << 32 | UInt64(try load(ea &+ 4, 4))
        case 52, 53: try store(ea, 4, Self.doubleToSingle(fpr[d]))
        default:
            try store(ea, 4, UInt32(fpr[d] >> 32))
            try store(ea &+ 4, 4, UInt32(truncatingIfNeeded: fpr[d]))
        }
        if update { gpr[a] = ea }
    }

    func floatingIndexed(_ i: UInt32, xo: Int, d: Int, a: Int, ea: UInt32) throws {
        try requireFP()
        let update = [567, 631, 695, 759].contains(xo)
        if update && a == 0 { throw PPCInterrupt.program(0x80000) }
        if ea & 3 != 0 { throw PPCInterrupt.alignment(dar: ea, dsisr: alignmentDSISR(i)) }
        switch xo {
        case 535, 567: fpr[d] = Self.singleToDouble(try load(ea, 4))
        case 599, 631: fpr[d] = UInt64(try load(ea, 4)) << 32 | UInt64(try load(ea &+ 4, 4))
        case 663, 695: try store(ea, 4, Self.doubleToSingle(fpr[d]))
        case 983: try store(ea, 4, UInt32(truncatingIfNeeded: fpr[d])) // stfiwx
        default:
            try store(ea, 4, UInt32(fpr[d] >> 32))
            try store(ea &+ 4, 4, UInt32(truncatingIfNeeded: fpr[d]))
        }
        if update { gpr[a] = ea }
    }

    /// MPCFPE32B D.6: exact single → double conversion including denormals/NaNs.
    static func singleToDouble(_ word: UInt32) -> UInt64 {
        let sign = UInt64(word >> 31) << 63
        let exponent = (word >> 23) & 0xFF
        var fraction = UInt64(word & 0x7F_FFFF)
        if exponent == 0xFF { return sign | 0x7FF0_0000_0000_0000 | fraction << 29 }
        if exponent == 0 {
            if fraction == 0 { return sign }
            var e: Int64 = 1 - 127
            while fraction & 0x80_0000 == 0 { fraction <<= 1; e -= 1 }
            fraction &= 0x7F_FFFF
            return sign | UInt64(e + 1023) << 52 | fraction << 29
        }
        return sign | UInt64(Int64(exponent) - 127 + 1023) << 52 | fraction << 29
    }

    /// stfs conversion (MPCFPE32B appendix, "Floating-Point Store"): the bits are moved
    /// without rounding; operands below the single-precision normal range are denormalized
    /// by truncation.
    static func doubleToSingle(_ bits: UInt64) -> UInt32 {
        let exponent = Int((bits >> 52) & 0x7FF)
        if exponent > 896 || bits << 1 == 0 {
            return UInt32(bits >> 62) << 30 | UInt32(truncatingIfNeeded: bits >> 29) & 0x3FFF_FFFF
        }
        let sign = UInt32(bits >> 63) << 31
        guard exponent >= 874 else { return sign } // result undefined by the architecture
        let fraction = (UInt64(1) << 52 | bits & 0x000F_FFFF_FFFF_FFFF) >> UInt64(897 - exponent)
        return sign | UInt32(truncatingIfNeeded: fraction >> 29)
    }


    /// FPRF classification (MPCFPE32B Table 2-4) and FPCC.
    private func setFPRF(_ value: Double) {
        let fprf: UInt32
        if value.isNaN { fprf = 0x11 }
        else if value.isInfinite { fprf = value < 0 ? 0x09 : 0x05 }
        else if value == 0 { fprf = value.sign == .minus ? 0x12 : 0x02 }
        else if value.isSubnormal { fprf = value < 0 ? 0x18 : 0x14 }
        else { fprf = value < 0 ? 0x08 : 0x04 }
        fpscr = (fpscr & ~0x0001_F000) | fprf << 12
    }

    private func raise(_ bits: UInt32) {
        let newBits = bits & ~fpscr
        fpscr |= bits
        if newBits & 0x1FF8_0700 != 0 { fpscr |= 0x8000_0000 }
        // VX summary.
        if fpscr & 0x01F8_0700 != 0 { fpscr |= 0x2000_0000 }
    }

    private static let hostRounding = [FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD]

    private enum Operation { case divide, subtract, add, multiply, multiplyAdd, multiplySubtract, reciprocal, reciprocalSquareRoot, round }

    /// The host arithmetic itself. Not optimized, and no closures: under optimization the
    /// compiler evaluates both arms of a choice and moves arithmetic across the host
    /// floating-point environment calls, which changes results and raises spurious flags.
    @inline(never) @_optimize(none)
    private func hostOperation(_ operation: Operation, _ a: Double, _ b: Double, _ c: Double) -> Double {
        switch operation {
        case .divide: return a / b
        case .subtract: return a - b
        case .add: return a + b
        case .multiply: return a * c
        case .multiplyAdd: return b.addingProduct(a, c)
        case .multiplySubtract: return (-b).addingProduct(a, c)
        case .reciprocal: return 1.0 / b
        case .reciprocalSquareRoot: return 1.0 / b.squareRoot()
        case .round: return b
        }
    }

    /// Evaluates one operation on the host FPU under rounding mode `rn` (FPSCR[RN] encoding)
    /// and returns the host exception flags it raised. For single precision the double
    /// result is formed truncated with a sticky bit (round to odd) and then rounded to
    /// single, so the result is rounded exactly once.
    @inline(never) @_optimize(none)
    private func hostEvaluate(rn: UInt32, single: Bool, _ operation: Operation, _ a: Double, _ b: Double, _ c: Double) -> (Double, Int32) {
        feclearexcept(FE_ALL_EXCEPT)
        var result: Double
        if single {
            fesetround(FE_TOWARDZERO)
            result = hostOperation(operation, a, b, c)
            let inexact = fetestexcept(FE_INEXACT) != 0
            if inexact && result.isFinite { result = Double(bitPattern: result.bitPattern | 1) }
            fesetround(Self.hostRounding[Int(rn)])
            if !inexact { result = hostOperation(operation, a, b, c) } // exact: only the sign of a zero sum depends on the mode
            result = Double(Float(result))
        } else {
            fesetround(Self.hostRounding[Int(rn)])
            result = hostOperation(operation, a, b, c)
        }
        let flags = fetestexcept(FE_ALL_EXCEPT)
        fesetround(FE_TONEAREST)
        return (result, flags)
    }

    /// One arithmetic operation on (frA, frB, frC). A NaN among `operands` is returned
    /// quieted, taken in that order (MPCFPE32B 3.3.6.2); otherwise the host result under
    /// FPSCR[RN], negated after rounding for fnmadd/fnmsub. `invalid` is the VX bit of an
    /// invalid operation.
    private func arithmetic(_ i: UInt32, _ operation: Operation, _ fa: Double, _ fb: Double, _ fc: Double, operands: [Double],
                            single: Bool, negate: Bool = false, invalid: UInt32 = 0) {
        var result: Double
        fpscr &= ~0x0006_0000 // FR, FI
        if operands.contains(where: { $0.isSignalingNaN }) { raise(0x0100_0000) } // VXSNAN
        if let nan = operands.first(where: { $0.isNaN }) {
            result = Double(bitPattern: (nan.bitPattern | 0x0008_0000_0000_0000) & (single ? ~0x1FFF_FFFF : ~0))
        } else {
            let (value, flags) = hostEvaluate(rn: fpscr & 3, single: single, operation, fa, fb, fc)
            if flags & FE_INVALID != 0 {
                raise(invalid)
                result = Double(bitPattern: 0x7FF8_0000_0000_0000)
            } else {
                result = negate ? -value : value
                if flags & FE_INEXACT != 0 { fpscr |= 0x0002_0000 } // FI
                raise((flags & FE_DIVBYZERO != 0 ? 0x0400_0000 : 0) | (flags & FE_OVERFLOW != 0 ? 0x1000_0000 : 0) |
                      (flags & FE_UNDERFLOW != 0 ? 0x0800_0000 : 0) | (flags & FE_INEXACT != 0 ? 0x0200_0000 : 0))
            }
        }
        setF(Int((i >> 21) & 31), result)
        setFPRF(result)
        if i & 1 != 0 { setField(1, fpscr >> 28) }
    }

    /// The A-form operations shared by opcodes 59 (single) and 63 (double).
    private func arithmeticForm(_ i: UInt32, single: Bool) throws {
        let fa = f(Int((i >> 16) & 31)), fb = f(Int((i >> 11) & 31)), fc = f(Int((i >> 6) & 31))
        switch (i >> 1) & 31 {
        case 18: arithmetic(i, .divide, fa, fb, fc, operands: [fa, fb], single: single, invalid: fa == 0 ? 0x0020_0000 : 0x0040_0000)
        case 20: arithmetic(i, .subtract, fa, fb, fc, operands: [fa, fb], single: single, invalid: 0x0080_0000)
        case 21: arithmetic(i, .add, fa, fb, fc, operands: [fa, fb], single: single, invalid: 0x0080_0000)
        case 24 where single: arithmetic(i, .reciprocal, fa, fb, fc, operands: [fb], single: true) // fres: the exact reciprocal satisfies the estimate bound
        case 26 where !single: arithmetic(i, .reciprocalSquareRoot, fa, fb, fc, operands: [fb], single: false, invalid: 0x0000_0200) // frsqrte
        case 25: arithmetic(i, .multiply, fa, fb, fc, operands: [fa, fc], single: single, invalid: 0x0010_0000)
        case 28, 29, 30, 31:
            let product = (fa.isInfinite && fc == 0) || (fa == 0 && fc.isInfinite)
            arithmetic(i, (i >> 1) & 1 == 0 ? .multiplySubtract : .multiplyAdd, fa, fb, fc, operands: [fa, fb, fc], single: single,
                       negate: (i >> 1) & 31 >= 30, invalid: product ? 0x0010_0000 : 0x0080_0000)
        default: throw PPCInterrupt.program(0x80000)
        }
    }

    func floatingSingle(_ i: UInt32) throws {
        try requireFP()
        try arithmeticForm(i, single: true)
    }

    func floatingDouble(_ i: UInt32) throws {
        try requireFP()
        let d = Int((i >> 21) & 31), a = Int((i >> 16) & 31), b = Int((i >> 11) & 31), c = Int((i >> 6) & 31)
        let fa = f(a), fb = f(b), fc = f(c)
        let short = (i >> 1) & 31
        if short == 23 { // fsel: no FPSCR/FPRF update
            setF(d, (fa >= 0 && !fa.isNaN) ? fc : fb)
            if i & 1 != 0 { setField(1, fpscr >> 28) }
            return
        }
        if short >= 18 && short != 22 && short != 24 && short != 27 && short != 19 {
            try arithmeticForm(i, single: false)
            return
        }
        switch (i >> 1) & 1023 {
        case 0, 32: // fcmpu, fcmpo
            let field = d >> 2
            let code: UInt32 = fa.isNaN || fb.isNaN ? 1 : (fa < fb ? 8 : (fa > fb ? 4 : 2))
            fpscr = (fpscr & ~0xF000) | code << 12
            setField(field, code)
            if fa.isSignalingNaN || fb.isSignalingNaN { raise(0x0100_0000) }
            else if (i >> 1) & 1023 == 32 && code == 1 { raise(0x0008_0000) } // VXVC
        case 12: arithmetic(i, .round, fa, fb, fc, operands: [fb], single: true) // frsp
        case 14, 15: // fctiw, fctiwz
            let mode = (i >> 1) & 1023 == 15 ? 1 : fpscr & 3
            var result: UInt32
            if fb.isNaN { result = 0x8000_0000; raise(0x0000_0100 | (fb.isSignalingNaN ? 0x0100_0000 : 0)) }
            else {
                let rounded: Double
                switch mode {
                case 0: rounded = fb.rounded(.toNearestOrEven)
                case 1: rounded = fb.rounded(.towardZero)
                case 2: rounded = fb.rounded(.up)
                default: rounded = fb.rounded(.down)
                }
                if rounded > 2147483647 { result = 0x7FFF_FFFF; raise(0x0000_0100) }
                else if rounded < -2147483648 { result = 0x8000_0000; raise(0x0000_0100) }
                else { result = UInt32(bitPattern: Int32(rounded)); if rounded != fb { raise(0x0200_0000) } }
            }
            fpr[d] = 0xFFF8_0000_0000_0000 | UInt64(result)
            if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 38: fpscr |= 0x8000_0000 >> UInt32(d); if i & 1 != 0 { setField(1, fpscr >> 28) } // mtfsb1
        case 70: fpscr &= ~(0x8000_0000 >> UInt32(d)); if i & 1 != 0 { setField(1, fpscr >> 28) } // mtfsb0
        case 40: fpr[d] = fpr[b] ^ 0x8000_0000_0000_0000; if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 72: fpr[d] = fpr[b]; if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 136: fpr[d] = fpr[b] | 0x8000_0000_0000_0000; if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 264: fpr[d] = fpr[b] & ~0x8000_0000_0000_0000; if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 64: // mcrfs
            let shift = UInt32(28 - (a >> 2) * 4)
            let bits = (fpscr >> shift) & 15
            setField(d >> 2, bits)
            fpscr &= ~((bits & 0x9FF8_0700 >> shift) << shift & 0x9FF8_0700)
            if fpscr & 0x01F8_0700 == 0 { fpscr &= ~0x2000_0000 } // VX summary
        case 134: // mtfsfi
            let shift = UInt32(28 - (d >> 2) * 4)
            fpscr = (fpscr & ~(15 << shift)) | ((i >> 12) & 15) << shift
            if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 583: fpr[d] = 0xFFF8_0000_0000_0000 | UInt64(fpscr); if i & 1 != 0 { setField(1, fpscr >> 28) }
        case 711: // mtfsf
            let fields = (i >> 17) & 255
            var mask: UInt32 = 0
            for k in 0..<8 where fields & (0x80 >> UInt32(k)) != 0 { mask |= 0xF000_0000 >> UInt32(k * 4) }
            fpscr = (fpscr & ~mask) | (UInt32(truncatingIfNeeded: fpr[b]) & mask)
            if fpscr & 0x01F8_0700 != 0 { fpscr |= 0x2000_0000 } else { fpscr &= ~0x2000_0000 }
            if i & 1 != 0 { setField(1, fpscr >> 28) }
        default: throw PPCInterrupt.program(0x80000)
        }
    }
}
