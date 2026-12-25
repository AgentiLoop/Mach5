// Runs the programs Shader.c has read: every step for all lanes, in loops the compiler turns into
// whatever this processor can do several of at once. So there are no branches in them, and the
// functions of mathematics are here again, as short as numbers of 32 bits allow.
#include <math.h>
#include <pthread.h>
#include <string.h>
#include "Shader.h"

#ifdef __clang__
#define ALWAYS_INLINE static inline __attribute__((always_inline))
#else
#define ALWAYS_INLINE static inline
#endif

ALWAYS_INLINE uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }
ALWAYS_INLINE float floatOf(uint32_t bits) { Word word; word.u = bits; return word.f; }
ALWAYS_INLINE float positive(float x) { return floatOf(bitsOf(x) & 0x7FFFFFFF); }

#define WHOLE_FROM 8388608.0f       // from here on every number is a whole one
ALWAYS_INLINE float towardsZero(float x) { float size = positive(x), inside = size < WHOLE_FROM ? x : 0; return size < WHOLE_FROM ? (float)(int32_t)inside : x; }
ALWAYS_INLINE float lower(float x) { float whole = towardsZero(x); return whole > x ? whole - 1 : whole; }
ALWAYS_INLINE float higher(float x) { float whole = towardsZero(x); return whole < x ? whole + 1 : whole; }
ALWAYS_INLINE int32_t toWhole(float x) { float inside = x > -2147483648.0f ? x : -2147483648.0f; inside = inside < 2147483520.0f ? inside : 2147483520.0f; return (int32_t)inside; }     // of what is no number: the least
ALWAYS_INLINE uint32_t toUnsigned(float x) { float inside = x > 0 ? x : 0; inside = inside < 4294967040.0f ? inside : 4294967040.0f; return inside < 2147483648.0f ? (uint32_t)toWhole(inside) : (uint32_t)toWhole(inside - 2147483648.0f) + 0x80000000u; }

ALWAYS_INLINE float inverseRoot(float x) {
    float y = floatOf(0x5F375A86 - (bitsOf(x) >> 1)), half = x * 0.5f;
    y = y * (1.5f - half * y * y);
    y = y * (1.5f - half * y * y);
    y = y * (1.5f - half * y * y);
    return x > 1e-37f ? y : x >= 0 ? 1e19f : 0;
}
ALWAYS_INLINE float root(float x) {
    float y = x * inverseRoot(x);
    y = x > 1e-37f ? y + (x - y * y) * 0.5f * inverseRoot(x) : 0;       // once more, for the last bit
    return x < 1e37f ? y : x;
}

ALWAYS_INLINE float power2(float x) {
    float inside = x > -126 ? x : -126;
    inside = inside < 127.999f ? inside : 127.999f;
    float whole = lower(inside), t = inside - whole;
    float part = 1 + t * (0.69314718f + t * (0.24022651f + t * (0.05550411f + t * (0.00961813f + t * (0.00133336f + t * 0.00015404f)))));
    return x > -126 ? part * floatOf((uint32_t)((int32_t)whole + 127) << 23) : 0;
}
ALWAYS_INLINE float logarithm2(float x) {
    uint32_t bits = bitsOf(x), moved = bits - 0x3F3504F3;       // the root of a half
    float whole = (float)((int32_t)moved >> 23), m = floatOf((moved & 0x7FFFFF) + 0x3F3504F3);
    float t = (m - 1) / (m + 1), s = t * t;
    float result = whole + t * (2.88539008f + s * (0.96179669f + s * (0.57707802f + s * 0.43269037f)));
    return x > 1e-37f ? (x < 3e38f ? result : 128) : -1e30f;
}
ALWAYS_INLINE float power(float x, float y) { float result = power2(y * logarithm2(x)); return y == 0 ? 1 : x == 1 ? 1 : result; }

// Of an angle, `turn` quarters further on.
ALWAYS_INLINE float wave(float x, int32_t turn) {
    float inside = positive(x) < 1e6f ? x : 0, quarters = inside * 0.63661977f, count = lower(quarters + 0.5f);
    int32_t quarter = (int32_t)count + turn;
    float a = ((inside - count * 1.5703125f) - count * 4.837512969e-4f) - count * 7.549789949e-8f, s = a * a;
    float sine = a + a * s * (-0.16666655f + s * (0.0083321609f - s * 0.00019515296f)), cosine = 1 - 0.5f * s + s * s * (0.041666646f + s * (-0.0013887316f + s * 0.000024433157f));
    float result = quarter & 1 ? cosine : sine;
    return quarter & 2 ? -result : result;
}
ALWAYS_INLINE float arcTangent2(float y, float x) {
    float wide = positive(x), high = positive(y), least = wide < high ? wide : high, most = wide < high ? high : wide, t = most > 0 ? least / most : 0, s = t * t;
    float angle = t + t * s * (-0.33333145f + s * (0.19993551f + s * (-0.14208899f + s * (0.10656264f + s * (-0.07528964f + s * (0.04290961f + s * (-0.01616574f + s * 0.00286623f)))))));
    angle = high > wide ? 1.57079633f - angle : angle;
    angle = x < 0 ? 3.14159265f - angle : angle;
    return y < 0 ? -angle : angle;
}
ALWAYS_INLINE float natural(float x) { return logarithm2(x) * 0.69314718f; }
ALWAYS_INLINE float exponential(float x) { return power2(x * 1.44269504f); }
ALWAYS_INLINE float atMostOne(float x) { return x < -1 ? -1 : x > 1 ? 1 : x; }
ALWAYS_INLINE float arcSine(float x) { float inside = atMostOne(x); return arcTangent2(inside, root((1 - inside) * (1 + inside))); }
ALWAYS_INLINE float arcCosine(float x) { float inside = atMostOne(x); return arcTangent2(root((1 - inside) * (1 + inside)), inside); }

float halfToFloat(uint32_t half) {
    uint32_t sign = (half & 0x8000) << 16, rest = half & 0x7FFF;
    if (rest >= 0x7C00) return floatOf(sign | 0x7F800000 | (rest & 0x3FF) << 13);
    float value = floatOf((rest << 13) + (112u << 23)), small = (float)rest * (1.0f / 16777216);
    return floatOf(sign | bitsOf(rest < 0x400 ? small : value));
}
uint32_t floatToHalf(float value) {
    uint32_t bits = bitsOf(value), sign = bits >> 16 & 0x8000, size = bits & 0x7FFFFFFF;
    if (size > 0x7F800000) return sign | 0x7E00;
    if (size >= 0x477FF000) return sign | (size == 0x7F800000 ? 0x7C00 : 0x7BFF);
    if (size < 0x38800000) return sign | (uint32_t)(floatOf(size) * 16777216.0f + 0.5f);
    return sign | (size - 0x38000000 + 0x0FFF + (size >> 13 & 1)) >> 13;
}

// MARK: - Steps

#define EACH for (int lane = 0; lane < count; lane++)
#define FLOATS(result) { EACH { float x = a[lane].f; to[lane].f = (result); } break; }
#define FLOATS2(result) { EACH { float x = a[lane].f, y = b[lane].f; to[lane].f = (result); } break; }
#define TRUTHS2(result) { EACH { float x = a[lane].f, y = b[lane].f; to[lane].u = (result) ? 0xFFFFFFFFu : 0; } break; }
#define WHOLES(result) { EACH { int32_t x = a[lane].i; to[lane].i = (result); } break; }
#define WHOLES2(result) { EACH { int32_t x = a[lane].i, y = b[lane].i; to[lane].i = (result); } break; }
#define UNSIGNED2(result) { EACH { uint32_t x = a[lane].u, y = b[lane].u; to[lane].u = (result); } break; }

// What only depends on its registers. `to` may be one of them.
ALWAYS_INLINE void doStep(Doing doing, Word *restrict to, const Word *a, const Word *b, const Word *c, int count) {
    switch (doing) {
    case DoAdd: FLOATS2(x + y)
    case DoSubtract: FLOATS2(x - y)
    case DoMultiply: FLOATS2(x * y)
    case DoDivide: FLOATS2(x / y)
    case DoMultiplyAdd: { EACH to[lane].f = a[lane].f * b[lane].f + c[lane].f; break; }
    case DoNegate: { EACH to[lane].u = a[lane].u ^ 0x80000000u; break; }
    case DoAbsolute: { EACH to[lane].u = a[lane].u & 0x7FFFFFFF; break; }
    case DoSign: FLOATS((x > 0 ? 1.0f : 0.0f) - (x < 0 ? 1.0f : 0.0f))
    case DoFloor: FLOATS(lower(x))
    case DoCeiling: FLOATS(higher(x))
    case DoTruncate: FLOATS(towardsZero(x))
    case DoRound: FLOATS(lower(x + 0.5f))
    case DoFraction: FLOATS(x - lower(x))
    case DoLeast: FLOATS2(y < x ? y : x)
    case DoMost: FLOATS2(x < y ? y : x)
    case DoModulo: FLOATS2(x - y * lower(x / y))
    case DoRoot: FLOATS(root(x))
    case DoInverseRoot: FLOATS(inverseRoot(x))
    case DoSine: FLOATS(wave(x, 0))
    case DoCosine: FLOATS(wave(x, 1))
    case DoTangent: FLOATS(wave(x, 0) / wave(x, 1))
    case DoArcSine: FLOATS(arcSine(x))
    case DoArcCosine: FLOATS(arcCosine(x))
    case DoArcTangent: FLOATS(arcTangent2(x, 1))
    case DoArcTangent2: FLOATS2(arcTangent2(x, y))
    case DoSineH: FLOATS((exponential(x) - exponential(-x)) * 0.5f)
    case DoCosineH: FLOATS((exponential(x) + exponential(-x)) * 0.5f)
    case DoTangentH: FLOATS(x > 9 ? 1 : x < -9 ? -1 : (exponential(x) - exponential(-x)) / (exponential(x) + exponential(-x)))
    case DoArcSineH: FLOATS((x < 0 ? -1.0f : 1.0f) * natural(positive(x) + root(x * x + 1)))
    case DoArcCosineH: FLOATS(natural(x + root(x * x - 1)))
    case DoArcTangentH: FLOATS(0.5f * natural((1 + x) / (1 - x)))
    case DoPower: FLOATS2(power(x, y))
    case DoExponential: FLOATS(exponential(x))
    case DoLogarithm: FLOATS(natural(x))
    case DoExponential2: FLOATS(power2(x))
    case DoLogarithm2: FLOATS(logarithm2(x))
    case DoLess: TRUTHS2(x < y)
    case DoLessEqual: TRUTHS2(x <= y)
    case DoEqual: TRUTHS2(x == y)
    case DoDifferent: TRUTHS2(x != y)
    case DoIsNan: { EACH to[lane].u = (a[lane].u & 0x7FFFFFFF) > 0x7F800000 ? 0xFFFFFFFFu : 0; break; }
    case DoIsInfinite: { EACH to[lane].u = (a[lane].u & 0x7FFFFFFF) == 0x7F800000 ? 0xFFFFFFFFu : 0; break; }
    case DoAddWhole: UNSIGNED2(x + y)
    case DoSubtractWhole: UNSIGNED2(x - y)
    case DoMultiplyWhole: UNSIGNED2(x * y)
    case DoDivideWhole: WHOLES2(y == 0 ? 0 : y == -1 ? (int32_t)(0u - (uint32_t)x) : x / y)
    case DoDivideUnsigned: UNSIGNED2(y ? x / y : 0)
    case DoRestWhole: WHOLES2(y == 0 || y == -1 ? 0 : x % y)
    case DoRestUnsigned: UNSIGNED2(y ? x % y : 0)
    case DoNegateWhole: { EACH to[lane].u = 0u - a[lane].u; break; }
    case DoAbsoluteWhole: { EACH to[lane].u = a[lane].i < 0 ? 0u - a[lane].u : a[lane].u; break; }
    case DoSignWhole: WHOLES((x > 0) - (x < 0))
    case DoLeastWhole: WHOLES2(x < y ? x : y)
    case DoMostWhole: WHOLES2(x > y ? x : y)
    case DoLeastUnsigned: UNSIGNED2(x < y ? x : y)
    case DoMostUnsigned: UNSIGNED2(x > y ? x : y)
    case DoLessWhole: WHOLES2(x < y ? -1 : 0)
    case DoLessEqualWhole: WHOLES2(x <= y ? -1 : 0)
    case DoLessUnsigned: UNSIGNED2(x < y ? 0xFFFFFFFFu : 0)
    case DoLessEqualUnsigned: UNSIGNED2(x <= y ? 0xFFFFFFFFu : 0)
    case DoEqualWhole: UNSIGNED2(x == y ? 0xFFFFFFFFu : 0)
    case DoDifferentWhole: UNSIGNED2(x != y ? 0xFFFFFFFFu : 0)
    case DoAnd: UNSIGNED2(x & y)
    case DoOr: UNSIGNED2(x | y)
    case DoXor: UNSIGNED2(x ^ y)
    case DoNot: { EACH to[lane].u = ~a[lane].u; break; }
    case DoLeft: UNSIGNED2(x << (y & 31))
    case DoRightWhole: WHOLES2(x >> (y & 31))
    case DoRightUnsigned: UNSIGNED2(x >> (y & 31))
    case DoToWhole: { EACH to[lane].i = toWhole(a[lane].f); break; }
    case DoToUnsigned: { EACH to[lane].u = toUnsigned(a[lane].f); break; }
    case DoFromWhole: { EACH to[lane].f = (float)a[lane].i; break; }
    case DoFromUnsigned: { EACH to[lane].f = (float)a[lane].u; break; }
    case DoPackHalf: { EACH to[lane].u = floatToHalf(a[lane].f) | floatToHalf(b[lane].f) << 16; break; }
    case DoUnpackLow: { EACH to[lane].f = halfToFloat(a[lane].u & 0xFFFF); break; }
    case DoUnpackHigh: { EACH to[lane].f = halfToFloat(a[lane].u >> 16); break; }
    case DoChoose: { EACH to[lane].u = (a[lane].u & b[lane].u) | (~a[lane].u & c[lane].u); break; }
    case DoCopy: { EACH to[lane] = a[lane]; break; }
    default: break;
    }
}

Word calculate(Doing doing, Word a, Word b, Word c) {
    Word result = { .u = 0 };
    doStep(doing, &result, &a, &b, &c, 1);
    return result;
}

static uint32_t uniformAt(const Word *uniforms, const Step *step, int32_t index) { // extra: the first one; c and d: how many there are, each so far from the next
    int32_t last = (int32_t)(step->c | (uint32_t)step->d << 16) - 1;
    return uniforms[step->extra + (index < 0 ? 0 : index > last ? last : index)].u;
}

void prepareShader(const Shader *shader, const Word *uniforms, Word *same, Word (*registers)[LANES]) {
    memcpy(same, shader->sameStart, (size_t)shader->sameCount * sizeof *same);
    for (const Step *step = shader->before, *end = step + shader->beforeCount; step < end; step++) {
        if (step->doing == DoUniform) same[step->to] = uniforms[step->extra];
        else if (step->doing == DoUniformAt) same[step->to].u = uniformAt(uniforms, step, same[step->a].i);
        else same[step->to] = calculate((Doing)step->doing, same[step->a], same[step->b], same[step->c]);
    }
    for (int index = 0; index < shader->spreadCount; index++) {
        Word value = same[shader->spread[index].same], *to = registers[shader->spread[index].to];
        for (int lane = 0; lane < LANES; lane++) to[lane] = value;
    }
}

#define TURN_LIMIT 65536            // of a program that draws; one that calculates may take longer
#define LONG_TURN_LIMIT (1 << 24)

static pthread_mutex_t atomics = PTHREAD_MUTEX_INITIALIZER;      // of memory that other groups change at the same time

static uint32_t changed(enum AtomicKind kind, uint32_t old, uint32_t value, uint32_t compared) {
    switch (kind) {
    case AtomicAdd: return old + value;
    case AtomicLeastWhole: return (int32_t)value < (int32_t)old ? value : old;
    case AtomicMostWhole: return (int32_t)value > (int32_t)old ? value : old;
    case AtomicLeastUnsigned: return value < old ? value : old;
    case AtomicMostUnsigned: return value > old ? value : old;
    case AtomicAnd: return old & value;
    case AtomicOr: return old | value;
    case AtomicXor: return old ^ value;
    case AtomicExchange: return value;
    default: return old == compared ? value : old;
    }
}

int runShaderPart(const Shader *shader, const Word *uniforms, Word (*registers)[LANES], TextureLook *look, void *context, const ShaderMemory *memories, ShaderState *state) {
    const Step *steps = shader->steps, *step = state && state->step ? state->step : steps;
    int turns = state && state->step ? state->turns : 0, most = shader->isCompute ? LONG_TURN_LIMIT : TURN_LIMIT;
    for (;; step++) {
        Word *to = registers[step->to];
        const Word *a = registers[step->a], *b = registers[step->b], *c = registers[step->c];
        switch (step->doing) {
        case DoFinish: return 0;
        case DoIf: case DoWhile: {
            uint32_t any = 0;
            for (int lane = 0; lane < LANES; lane++) any |= a[lane].u;
            if (!any) step = steps + step->extra;
            break;
        }
        case DoAgain: if (++turns < most) step = steps + step->extra; break;
        case DoEnd: case DoLoop: break;
        case DoKeep: for (int lane = 0; lane < LANES; lane++) to[lane].u = (b[lane].u & a[lane].u) | (~b[lane].u & to[lane].u); break;
        case DoUniformAt: for (int lane = 0; lane < LANES; lane++) to[lane].u = uniformAt(uniforms, step, a[lane].i); break;
        case DoTexture: look(context, &shader->textures[step->extra], registers, uniforms); break;
        case DoAcross: for (int lane = 0; lane < LANES; lane += 2) to[lane].f = to[lane + 1].f = a[lane + 1].f - a[lane].f; break;
        case DoDown: for (int lane = 0; lane < LANES; lane += 4) for (int side = 0; side < 2; side++) { float change = a[lane + side + 2].f - a[lane + side].f; to[lane + side].f = to[lane + side + 2].f = change; } break;
        // What is outside of a memory reads as 0 and stays as it is.
        case DoLoad: { const ShaderMemory *memory = &memories[step->extra]; for (int lane = 0; lane < LANES; lane++) to[lane].u = a[lane].u < memory->count ? memory->words[a[lane].u] : 0; break; }
        case DoStore: { const ShaderMemory *memory = &memories[step->extra]; for (int lane = 0; lane < LANES; lane++) if (c[lane].u && a[lane].u < memory->count) memory->words[a[lane].u] = b[lane].u; break; }
        case DoAtomic: {
            const ShaderMemory *memory = &memories[step->extra & 255];
            const Word *compared = registers[step->d];
            int isCommon = (step->extra & 255) != SHADER_SHARED;
            if (isCommon) pthread_mutex_lock(&atomics);
            for (int lane = 0; lane < LANES; lane++) {
                int isDone = c[lane].u && a[lane].u < memory->count;
                uint32_t *place = isDone ? &memory->words[a[lane].u] : NULL, old = isDone ? *place : 0;
                if (isDone) *place = changed((enum AtomicKind)(step->extra >> 8), old, b[lane].u, compared[lane].u);
                to[lane].u = old;
            }
            if (isCommon) pthread_mutex_unlock(&atomics);
            break;
        }
        case DoWordCount: for (int lane = 0; lane < LANES; lane++) to[lane].u = memories[step->extra].count; break;
        case DoBarrier: if (state && !step->extra) { *state = (ShaderState){ step + 1, turns }; return 1; } break;      // lanes that go on together have waited already
        default: doStep((Doing)step->doing, to, a, b, c, LANES); break;
        }
    }
}

void runShader(const Shader *shader, const Word *uniforms, Word (*registers)[LANES], TextureLook *look, void *context) { runShaderPart(shader, uniforms, registers, look, context, NULL, NULL); }
