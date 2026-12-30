#include "Ee.h"

#define RS (code >> 21 & 31)
#define RT (code >> 16 & 31)
#define RD (code >> 11 & 31)
#define SA (code >> 6 & 31)
#define IMMEDIATE ((int32_t)(int16_t)code)
#define S cpu->r[RS]
#define T cpu->r[RT]
#define ADDRESS (S.w[0] + (uint32_t)IMMEDIATE)
#define SIGNED(value) ((uint64_t)(int64_t)(int32_t)(value))

enum { Index, Random, EntryLow0, EntryLow1, Context, PageMask, Wired, BadAddress = 8, Count, EntryHigh, Compare, Status, Cause, ExceptionPc, Revision, Config, ErrorPc = 30 };
enum { IsOn = 1, InException = 2, InError = 4, AreOn = 1 << 16, UsersToo = 1 << 17, FromRom = 1 << 22 };

void eeReset(Ee *cpu) {
    memset(cpu->r, 0, sizeof cpu->r); memset(cpu->f, 0, sizeof cpu->f); memset(cpu->cop0, 0, sizeof cpu->cop0); memset(cpu->pages, 0, sizeof cpu->pages);
    memset(&cpu->hi, 0, sizeof cpu->hi); memset(&cpu->lo, 0, sizeof cpu->lo);
    cpu->pc = 0xBFC00000u; cpu->next = cpu->pc + 4;
    cpu->sa = cpu->accumulator = 0; cpu->floatControl = 0x01000001;
    cpu->cop0[Status] = 0x70400004; cpu->cop0[Revision] = 0x2E20; cpu->cop0[Config] = 0x440; cpu->cop0[Random] = 47;
    cpu->isSlot = cpu->hasNews = 0; memset(&cpu->loop, 0, sizeof cpu->loop); cpu->cycles = cpu->notBefore = 0; cpu->stopped = NULL;
}

static void stop(Ee *cpu, uint32_t at, const char *why) { if (!cpu->stopped) { cpu->stopped = why; cpu->stoppedAt = at; } }

// `at`: the instruction that it is about; isSlot: that is behind a jump.
static void except(Ee *cpu, uint32_t reason, uint32_t at, int isSlot) {
    uint32_t vector = reason == 0 ? 0x200 : 0x180;
    cpu->cop0[Cause] = (cpu->cop0[Cause] & ~0x7Cu) | reason << 2;
    if (!(cpu->cop0[Status] & InException)) {
        cpu->cop0[ExceptionPc] = isSlot ? at - 4 : at;
        cpu->cop0[Cause] = (cpu->cop0[Cause] & 0x7FFFFFFFu) | (uint32_t)isSlot << 31;
    }
    cpu->cop0[Status] |= InException;
    cpu->pc = (cpu->cop0[Status] & FromRom ? 0xBFC00200u : 0x80000000u) + vector;
    cpu->next = cpu->pc + 4; cpu->isSlot = 0;
}
void eeInterrupt(Ee *cpu, int line, int isOn) {
    uint32_t bit = 0x400u << line;
    if (isOn) { cpu->cop0[Cause] |= bit; cpu->hasNews = 1; } else cpu->cop0[Cause] &= ~bit;
}
static void lookForInterrupt(Ee *cpu) {
    uint32_t status = cpu->cop0[Status];
    if (cpu->cycles < cpu->notBefore) return;
    cpu->hasNews = 0;
    if ((status & (IsOn | AreOn)) == (IsOn | AreOn) && !(status & (InException | InError)) && cpu->cop0[Cause] & status & 0x8C00) except(cpu, 0, cpu->pc, cpu->isSlot);
}

// MARK: - Memory

#define LOAD(name, type, bytes) static inline type name(Ee *cpu, uint32_t address) { \
    uint8_t *page = cpu->reads[address >> 16]; \
    if (page) { type value; memcpy(&value, page + (address & 0xFFFF), bytes); return value; } \
    Quad value = cpu->read(cpu->board, address, bytes); type part; memcpy(&part, &value, bytes); return part; }
#define STORE(name, type, bytes) static inline void name(Ee *cpu, uint32_t address, type value) { \
    uint8_t *page = cpu->writes[address >> 16]; \
    if (page) { memcpy(page + (address & 0xFFFF), &value, bytes); return; } \
    Quad whole = { { 0, 0 } }; memcpy(&whole, &value, bytes); cpu->write(cpu->board, address, &whole, bytes); }
LOAD(load8, uint8_t, 1) LOAD(load16, uint16_t, 2) LOAD(load32, uint32_t, 4) LOAD(load64, uint64_t, 8) LOAD(loadQuad, Quad, 16)
STORE(store8, uint8_t, 1) STORE(store16, uint16_t, 2) STORE(store32, uint32_t, 4) STORE(store64, uint64_t, 8) STORE(storeQuad, Quad, 16)

// MARK: - Multimedia instructions

static int32_t within(int64_t value, int64_t least, int64_t most) { return (int32_t)(value < least ? least : value > most ? most : value); }
static uint32_t withinUnsigned(int64_t value, int64_t most) { return (uint32_t)(value < 0 ? 0 : value > most ? most : value); }
#define EACH(count) for (int n = 0; n < (count); n++)
#define WORDS(expression) EACH(4) d.w[n] = (uint32_t)(expression); break
#define HALVES(expression) EACH(8) d.h[n] = (uint16_t)(expression); break
#define BYTES(expression) EACH(16) d.b[n] = (uint8_t)(expression); break

static void divide(Quad *lo, Quad *hi, int half, uint32_t over, uint32_t under, int isSigned) {
    uint32_t quotient, rest;
    if (!under) { quotient = isSigned && (int32_t)over < 0 ? 1 : 0xFFFFFFFFu; rest = over; }
    else if (isSigned && over == 0x80000000u && under == 0xFFFFFFFFu) { quotient = over; rest = 0; }
    else if (isSigned) { quotient = (uint32_t)((int32_t)over / (int32_t)under); rest = (uint32_t)((int32_t)over % (int32_t)under); }
    else { quotient = over / under; rest = over % under; }
    lo->d[half] = SIGNED(quotient); hi->d[half] = SIGNED(rest);
}
static uint64_t keepProduct(Ee *cpu, int half, uint64_t product) {
    cpu->lo.d[half] = SIGNED(product); cpu->hi.d[half] = SIGNED(product >> 32);
    return product;
}
static uint64_t sumSoFar(const Ee *cpu, int half) { return (uint64_t)cpu->hi.w[half * 2] << 32 | cpu->lo.w[half * 2]; }

static int multimedia(Ee *cpu, uint32_t code) {
    const Quad s = S, t = T;
    Quad d = { { 0, 0 } };
    int hasResult = 1;
    switch (code & 63) {
    case 0x00: case 0x20: { int half = (code & 0x20) != 0; d = cpu->r[RD]; d.d[0] = SIGNED(keepProduct(cpu, half, sumSoFar(cpu, half) + (uint64_t)((int64_t)s.sw[0] * t.sw[0]))); break; }
    case 0x01: case 0x21: { int half = (code & 0x20) != 0; d = cpu->r[RD]; d.d[0] = SIGNED(keepProduct(cpu, half, sumSoFar(cpu, half) + (uint64_t)s.w[0] * t.w[0])); break; }
    case 0x04: d = cpu->r[RD]; EACH(2) { uint32_t word = s.w[n] ^ (uint32_t)(s.sw[n] >> 31); d.w[n] = word ? (uint32_t)__builtin_clz(word) - 1 : 31; } break;
    case 0x10: d = cpu->r[RD]; d.d[0] = cpu->hi.d[1]; break;
    case 0x11: cpu->hi.d[1] = s.d[0]; hasResult = 0; break;
    case 0x12: d = cpu->r[RD]; d.d[0] = cpu->lo.d[1]; break;
    case 0x13: cpu->lo.d[1] = s.d[0]; hasResult = 0; break;
    case 0x18: d = cpu->r[RD]; d.d[0] = SIGNED(keepProduct(cpu, 1, (uint64_t)((int64_t)s.sw[0] * t.sw[0]))); break;
    case 0x19: d = cpu->r[RD]; d.d[0] = SIGNED(keepProduct(cpu, 1, (uint64_t)s.w[0] * t.w[0])); break;
    case 0x1A: case 0x1B: divide(&cpu->lo, &cpu->hi, 1, s.w[0], t.w[0], (code & 1) == 0); hasResult = 0; break;
    case 0x08: switch (SA) {
        case 0x00: WORDS(s.w[n] + t.w[n]);
        case 0x01: WORDS(s.w[n] - t.w[n]);
        case 0x02: WORDS(s.sw[n] > t.sw[n] ? -1 : 0);
        case 0x03: WORDS(s.sw[n] > t.sw[n] ? s.w[n] : t.w[n]);
        case 0x04: HALVES(s.h[n] + t.h[n]);
        case 0x05: HALVES(s.h[n] - t.h[n]);
        case 0x06: HALVES(s.sh[n] > t.sh[n] ? -1 : 0);
        case 0x07: HALVES(s.sh[n] > t.sh[n] ? s.h[n] : t.h[n]);
        case 0x08: BYTES(s.b[n] + t.b[n]);
        case 0x09: BYTES(s.b[n] - t.b[n]);
        case 0x0A: BYTES(s.sb[n] > t.sb[n] ? -1 : 0);
        case 0x10: WORDS(within((int64_t)s.sw[n] + t.sw[n], INT32_MIN, INT32_MAX));
        case 0x11: WORDS(within((int64_t)s.sw[n] - t.sw[n], INT32_MIN, INT32_MAX));
        case 0x12: WORDS(n & 1 ? s.w[n / 2] : t.w[n / 2]);
        case 0x13: WORDS(n & 2 ? s.w[(n & 1) * 2] : t.w[n * 2]);
        case 0x14: HALVES(within((int64_t)s.sh[n] + t.sh[n], -32768, 32767));
        case 0x15: HALVES(within((int64_t)s.sh[n] - t.sh[n], -32768, 32767));
        case 0x16: HALVES(n & 1 ? s.h[n / 2] : t.h[n / 2]);
        case 0x17: HALVES(n & 4 ? s.h[(n & 3) * 2] : t.h[n * 2]);
        case 0x18: BYTES(within((int64_t)s.sb[n] + t.sb[n], -128, 127));
        case 0x19: BYTES(within((int64_t)s.sb[n] - t.sb[n], -128, 127));
        case 0x1A: BYTES(n & 1 ? s.b[n / 2] : t.b[n / 2]);
        case 0x1B: BYTES(n & 8 ? s.b[(n & 7) * 2] : t.b[n * 2]);
        case 0x1E: WORDS((t.w[n] & 0x1F) << 3 | (t.w[n] & 0x3E0) << 6 | (t.w[n] & 0x7C00) << 9 | (t.w[n] & 0x8000) << 16);
        case 0x1F: WORDS((t.w[n] >> 3 & 0x1F) | (t.w[n] >> 6 & 0x3E0) | (t.w[n] >> 9 & 0x7C00) | (t.w[n] >> 16 & 0x8000));
        default: return 0;
        } break;
    case 0x28: switch (SA) {
        case 0x01: WORDS(t.w[n] == 0x80000000u ? 0x7FFFFFFFu : t.sw[n] < 0 ? 0 - t.w[n] : t.w[n]);
        case 0x02: WORDS(s.w[n] == t.w[n] ? -1 : 0);
        case 0x03: WORDS(s.sw[n] < t.sw[n] ? s.w[n] : t.w[n]);
        case 0x04: HALVES(n < 4 ? s.h[n] - t.h[n] : s.h[n] + t.h[n]);
        case 0x05: HALVES(t.h[n] == 0x8000 ? 0x7FFF : t.sh[n] < 0 ? -t.sh[n] : t.sh[n]);
        case 0x06: HALVES(s.h[n] == t.h[n] ? -1 : 0);
        case 0x07: HALVES(s.sh[n] < t.sh[n] ? s.h[n] : t.h[n]);
        case 0x0A: BYTES(s.b[n] == t.b[n] ? -1 : 0);
        case 0x10: WORDS(withinUnsigned((int64_t)s.w[n] + t.w[n], 0xFFFFFFFFll));
        case 0x11: WORDS(withinUnsigned((int64_t)s.w[n] - t.w[n], 0xFFFFFFFFll));
        case 0x12: WORDS(n & 1 ? s.w[2 + n / 2] : t.w[2 + n / 2]);
        case 0x14: HALVES(withinUnsigned((int64_t)s.h[n] + t.h[n], 0xFFFF));
        case 0x15: HALVES(withinUnsigned((int64_t)s.h[n] - t.h[n], 0xFFFF));
        case 0x16: HALVES(n & 1 ? s.h[4 + n / 2] : t.h[4 + n / 2]);
        case 0x18: BYTES(withinUnsigned((int64_t)s.b[n] + t.b[n], 0xFF));
        case 0x19: BYTES(withinUnsigned((int64_t)s.b[n] - t.b[n], 0xFF));
        case 0x1A: BYTES(n & 1 ? s.b[8 + n / 2] : t.b[8 + n / 2]);
        case 0x1B: { uint32_t shift = cpu->sa & 15; BYTES(n + shift < 16 ? t.b[n + shift] : s.b[n + shift - 16]); }
        default: return 0;
        } break;
    case 0x09: switch (SA) {
        case 0x00: EACH(2) d.d[n] = keepProduct(cpu, n, sumSoFar(cpu, n) + (uint64_t)((int64_t)s.sw[n * 2] * t.sw[n * 2])); break;
        case 0x02: EACH(2) d.d[n] = SIGNED(t.w[n * 2] << (s.w[n * 2] & 31)); break;
        case 0x03: EACH(2) d.d[n] = SIGNED(t.w[n * 2] >> (s.w[n * 2] & 31)); break;
        case 0x04: EACH(2) d.d[n] = keepProduct(cpu, n, sumSoFar(cpu, n) - (uint64_t)((int64_t)s.sw[n * 2] * t.sw[n * 2])); break;
        case 0x08: d = cpu->hi; break;
        case 0x09: d = cpu->lo; break;
        case 0x0A: HALVES(n & 1 ? s.h[4 + n / 2] : t.h[n / 2]);
        case 0x0C: EACH(2) d.d[n] = keepProduct(cpu, n, (uint64_t)((int64_t)s.sw[n * 2] * t.sw[n * 2])); break;
        case 0x0D: EACH(2) divide(&cpu->lo, &cpu->hi, n, s.w[n * 2], t.w[n * 2], 1); hasResult = 0; break;
        case 0x0E: d.d[0] = t.d[0]; d.d[1] = s.d[0]; break;
        case 0x10: case 0x14: case 0x1C:        // eight products: 0, 1, 4 and 5 go to LO, the others to HI
            EACH(8) {
                uint32_t product = (uint32_t)(s.sh[n] * t.sh[n]), *to = &(n & 2 ? &cpu->hi : &cpu->lo)->w[(n & 1) | (n & 4) >> 1];
                *to = SA == 0x1C ? product : SA == 0x10 ? *to + product : *to - product;
            }
            d.w[0] = cpu->lo.w[0]; d.w[1] = cpu->hi.w[0]; d.w[2] = cpu->lo.w[2]; d.w[3] = cpu->hi.w[2];
            break;
        case 0x11: case 0x15:
            EACH(4) {
                uint32_t one = (uint32_t)(s.sh[n * 2 + 1] * t.sh[n * 2 + 1]), other = (uint32_t)(s.sh[n * 2] * t.sh[n * 2]);
                d.w[n] = SA == 0x11 ? one + other : one - other;
                Quad *to = n & 1 ? &cpu->hi : &cpu->lo;
                to->w[n & 2] = d.w[n]; to->w[(n & 2) + 1] = SA == 0x11 ? one : ~one;
            } break;
        case 0x12: EACH(2) d.d[n] = s.d[n] & t.d[n]; break;
        case 0x13: EACH(2) d.d[n] = s.d[n] ^ t.d[n]; break;
        case 0x1A: HALVES(t.h[n & 1 ? n : n ^ 2]);
        case 0x1B: HALVES(t.h[n ^ 3]);
        case 0x1D: EACH(4) {
            int32_t under = t.sh[0];
            if (!under) { cpu->lo.w[n] = s.sw[n] < 0 ? 1 : 0xFFFFFFFFu; cpu->hi.w[n] = s.w[n]; }
            else if (s.w[n] == 0x80000000u && under == -1) { cpu->lo.w[n] = 0x80000000u; cpu->hi.w[n] = 0; }
            else { cpu->lo.sw[n] = s.sw[n] / under; cpu->hi.sw[n] = s.sw[n] % under; }
            } hasResult = 0; break;
        case 0x1E: WORDS(t.w[n & 1 ? n : n ^ 2]);
        case 0x1F: WORDS(t.w[n == 3 ? 3 : (n + 1) % 3]);
        default: return 0;
        } break;
    case 0x29: switch (SA) {
        case 0x00: EACH(2) d.d[n] = keepProduct(cpu, n, sumSoFar(cpu, n) + (uint64_t)s.w[n * 2] * t.w[n * 2]); break;
        case 0x03: EACH(2) d.d[n] = SIGNED(t.sw[n * 2] >> (s.w[n * 2] & 31)); break;
        case 0x08: cpu->hi = s; hasResult = 0; break;
        case 0x09: cpu->lo = s; hasResult = 0; break;
        case 0x0A: HALVES(n & 1 ? s.h[n - 1] : t.h[n]);
        case 0x0C: EACH(2) d.d[n] = keepProduct(cpu, n, (uint64_t)s.w[n * 2] * t.w[n * 2]); break;
        case 0x0D: EACH(2) divide(&cpu->lo, &cpu->hi, n, s.w[n * 2], t.w[n * 2], 0); hasResult = 0; break;
        case 0x0E: d.d[0] = s.d[1]; d.d[1] = t.d[1]; break;
        case 0x12: EACH(2) d.d[n] = s.d[n] | t.d[n]; break;
        case 0x13: EACH(2) d.d[n] = ~(s.d[n] | t.d[n]); break;
        case 0x1A: HALVES(t.h[(n & 3) == 1 || (n & 3) == 2 ? n ^ 3 : n]);
        case 0x1B: HALVES(t.h[n & 4]);
        case 0x1E: WORDS(t.w[n == 1 || n == 2 ? n ^ 3 : n]);
        default: return 0;
        } break;
    case 0x30: switch (SA) {
        case 0: WORDS((n & 1 ? &cpu->hi : &cpu->lo)->w[n & 2]);
        case 1: WORDS((n & 1 ? &cpu->hi : &cpu->lo)->w[(n & 2) + 1]);
        case 2: EACH(2) d.d[n] = SIGNED(within((int64_t)sumSoFar(cpu, n), INT32_MIN, INT32_MAX)); break;
        case 3: HALVES((n & 2 ? &cpu->hi : &cpu->lo)->h[(n & 4) + (n & 1) * 2]);
        case 4: HALVES(within((n & 2 ? &cpu->hi : &cpu->lo)->sw[(n & 4) / 2 + (n & 1)], -32768, 32767));
        default: return 0;
        } break;
    case 0x31: if (SA) return 0; EACH(4) (n & 1 ? &cpu->hi : &cpu->lo)->w[n & 2] = s.w[n]; hasResult = 0; break;
    case 0x34: HALVES(t.h[n] << (SA & 15));
    case 0x36: HALVES(t.h[n] >> (SA & 15));
    case 0x37: HALVES(t.sh[n] >> (SA & 15));
    case 0x3C: WORDS(t.w[n] << SA);
    case 0x3E: WORDS(t.w[n] >> SA);
    case 0x3F: WORDS(t.sw[n] >> SA);
    default: return 0;
    }
    if (hasResult && RD) cpu->r[RD] = d;
    return 1;
}

// MARK: - Coprocessors

static void setEnabled(Ee *cpu, int isEnabled) {
    uint32_t status = cpu->cop0[Status];
    if (!(status & (UsersToo | InException | InError)) && status >> 3 & 3) return;
    cpu->cop0[Status] = isEnabled ? status | AreOn : status & ~(uint32_t)AreOn;
    cpu->hasNews = 1;
}
static int system(Ee *cpu, uint32_t code) {
    switch (RS) {
    case 0:
        if (!RT) return 1;
        T.d[0] = SIGNED(RD == Count ? (uint32_t)cpu->cycles + cpu->cop0[Count] : cpu->cop0[RD]);
        return 1;
    case 4:
        if (RD == Count) cpu->cop0[Count] = T.w[0] - (uint32_t)cpu->cycles;
        else if (RD == Cause) cpu->cop0[Cause] = (cpu->cop0[Cause] & ~0x300u) | (T.w[0] & 0x300);
        else if (RD != Revision && RD != Config) cpu->cop0[RD] = T.w[0];
        if (RD == Compare) cpu->cop0[Cause] &= ~0x8000u;
        cpu->hasNews = 1;
        return 1;
    case 16: {
        uint32_t index = (code & 63) == 6 ? cpu->cop0[Random] : cpu->cop0[Index];
        switch (code & 63) {
        case 1:
            index = (index & 63) % 48;
            cpu->cop0[PageMask] = cpu->pages[index].mask; cpu->cop0[EntryHigh] = cpu->pages[index].high;
            cpu->cop0[EntryLow0] = cpu->pages[index].low[0]; cpu->cop0[EntryLow1] = cpu->pages[index].low[1];
            return 1;
        case 2: case 6:
            index = (index & 63) % 48;
            cpu->pages[index].mask = cpu->cop0[PageMask]; cpu->pages[index].high = cpu->cop0[EntryHigh];
            cpu->pages[index].low[0] = cpu->cop0[EntryLow0]; cpu->pages[index].low[1] = cpu->cop0[EntryLow1];
            return 1;
        case 8:
            cpu->cop0[Index] = 0x80000000u;
            for (uint32_t page = 48; page--;) if (!((cpu->pages[page].high ^ cpu->cop0[EntryHigh]) & ~(cpu->pages[page].mask | 0x1FFF))) cpu->cop0[Index] = page;
            return 1;
        case 0x18:
            if (cpu->cop0[Status] & InError) { cpu->pc = cpu->cop0[ErrorPc]; cpu->cop0[Status] &= ~(uint32_t)InError; }
            else { cpu->pc = cpu->cop0[ExceptionPc]; cpu->cop0[Status] &= ~(uint32_t)InException; }
            cpu->next = cpu->pc + 4; cpu->isSlot = 0; cpu->hasNews = 1;
            if (cpu->pc == cpu->watched && cpu->arrived) cpu->arrived(cpu->board);
            return 1;
        case 0x38: setEnabled(cpu, 1); return 1;
        case 0x39: setEnabled(cpu, 0); return 1;
        }
        return 0;
    } }
    return 0;
}

#define FS ps2Float(cpu->f[RD])
#define FT ps2Float(cpu->f[RT])
#define FA ps2Float(cpu->accumulator)
static uint32_t noteResult(Ee *cpu, float value) { // whether it was too large or too small
    uint32_t bits, power;
    memcpy(&bits, &value, 4);
    power = bits & 0x7F800000u;
    cpu->floatControl &= ~0xC000u;
    if (power == 0x7F800000u) cpu->floatControl |= 0x8010; else if (!power && bits << 1) cpu->floatControl |= 0x4008;
    return ps2Bits(value);
}
static int floats(Ee *cpu, uint32_t code) {
    uint32_t *d = &cpu->f[SA];
    if (RS == 0) { if (RT) T.d[0] = SIGNED(cpu->f[RD]); return 1; }
    if (RS == 2) { if (RT) T.d[0] = SIGNED(RD == 31 ? cpu->floatControl : RD == 0 ? 0x2E30 : 0); return 1; }
    if (RS == 4) { cpu->f[RD] = T.w[0]; return 1; }
    if (RS == 6) { if (RD == 31) cpu->floatControl = (T.w[0] & 0x0083C078) | 0x01000001; return 1; }
    if (RS == 0x14) { if ((code & 63) != 0x20) return 0; *d = ps2Bits((float)(int32_t)cpu->f[RD]); return 1; }
    if (RS != 0x10) return 0;
    switch (code & 63) {
    case 0x00: *d = noteResult(cpu, FS + FT); break;
    case 0x01: *d = noteResult(cpu, FS - FT); break;
    case 0x02: *d = noteResult(cpu, FS * FT); break;
    case 0x03: {
        uint32_t sign = (cpu->f[RD] ^ cpu->f[RT]) & 0x80000000u;
        cpu->floatControl &= ~0x30000u;
        if (FT == 0) { cpu->floatControl |= FS == 0 ? 0x20040 : 0x10020; *d = sign | 0x7F7FFFFF; } else *d = ps2Bits(FS / FT);
        break;
    }
    case 0x04: case 0x16: {
        float under = FT, root;
        cpu->floatControl &= ~0x30000u;
        if (under < 0) { cpu->floatControl |= 0x20040; under = -under; }
        root = (float)vuRoot(under);
        if ((code & 63) == 4) *d = under == 0 ? cpu->f[RT] & 0x80000000u : ps2Bits(root);
        else if (root == 0) { cpu->floatControl |= 0x10020; *d = ((cpu->f[RD] ^ cpu->f[RT]) & 0x80000000u) | 0x7F7FFFFF; }
        else *d = ps2Bits(FS / root);
        break;
    }
    case 0x05: *d = cpu->f[RD] & 0x7FFFFFFF; cpu->floatControl &= ~0xC000u; break;
    case 0x06: *d = cpu->f[RD]; break;
    case 0x07: *d = cpu->f[RD] ^ 0x80000000u; cpu->floatControl &= ~0xC000u; break;
    case 0x18: cpu->accumulator = noteResult(cpu, FS + FT); break;
    case 0x19: cpu->accumulator = noteResult(cpu, FS - FT); break;
    case 0x1A: cpu->accumulator = noteResult(cpu, FS * FT); break;
    case 0x1C: *d = noteResult(cpu, FA + ps2Float(ps2Bits(FS * FT))); break;
    case 0x1D: *d = noteResult(cpu, FA - ps2Float(ps2Bits(FS * FT))); break;
    case 0x1E: cpu->accumulator = noteResult(cpu, FA + ps2Float(ps2Bits(FS * FT))); break;
    case 0x1F: cpu->accumulator = noteResult(cpu, FA - ps2Float(ps2Bits(FS * FT))); break;
    case 0x24: *d = (uint32_t)ps2Whole(cpu->f[RD], 1); break;
    case 0x28: *d = vuMost(cpu->f[RD], cpu->f[RT]); cpu->floatControl &= ~0xC000u; break;
    case 0x29: *d = vuLeast(cpu->f[RD], cpu->f[RT]); cpu->floatControl &= ~0xC000u; break;
    case 0x30: cpu->floatControl &= ~0x800000u; break;
    case 0x32: cpu->floatControl = (cpu->floatControl & ~0x800000u) | (FS == FT ? 0x800000u : 0); break;
    case 0x34: cpu->floatControl = (cpu->floatControl & ~0x800000u) | (FS < FT ? 0x800000u : 0); break;
    case 0x36: cpu->floatControl = (cpu->floatControl & ~0x800000u) | (FS <= FT ? 0x800000u : 0); break;
    default: return 0;
    }
    return 1;
}
static int vectors(Ee *cpu, uint32_t code) {
    if (RS >= 16) {
        if ((code & 63) == 0x38) cpu->startVu(cpu->board, code >> 6 & 0x7FFF);
        else if ((code & 63) == 0x39) cpu->startVu(cpu->board, vuControl(cpu->vu, 27));
        else return vuMacro(cpu->vu, code);
        return 1;
    }
    switch (RS) {
    case 1: if (RT) T = cpu->vu->f[RD]; return 1;
    case 2: if (RT) T.d[0] = SIGNED(vuControl(cpu->vu, (int)RD)); return 1;
    case 5: if (RD) cpu->vu->f[RD] = T; return 1;
    case 6: vuSetControl(cpu->vu, (int)RD, T.w[0]); return 1;
    }
    return 0;
}

// MARK: - The others

#define JUMP(to) do { cpu->next = (to); cpu->isSlot = 1; } while (0)
#define BRANCH(isTaken) do { if (isTaken) { cpu->next = at + 4 + ((uint32_t)IMMEDIATE << 2); if (IMMEDIATE < 0 && IMMEDIATE >= -16) lookForLoop(cpu, at, code, cpu->next); } cpu->isSlot = 1; } while (0)
#define BRANCH_LIKELY(isTaken) do { if (isTaken) BRANCH(1); else { cpu->pc = cpu->next; cpu->next += 4; } } while (0)
#define RESULT(place, value) do { uint64_t result = (value); if (place) cpu->r[place].d[0] = result; } while (0)

// Programs wait in short loops that only look at something. Where all registers are as they were one round before, and nothing was
// written, it goes on like that until somebody else does something, which is not before eeRun ends: the time until then is over at once.
static int onlyLooks(Ee *cpu, uint32_t from, uint32_t to) { // to: the jump back, which has one more instruction behind it
    for (uint32_t at = from; at <= to + 4; at += 4) {
        const uint8_t *page = cpu->reads[at >> 16];
        uint32_t code;
        if (!page) return 0;
        memcpy(&code, page + (at & 0xFFFC), 4);
        uint32_t group = code >> 26, number = code & 63;
        if (at == to) continue;
        if (group == 0 ? !(number < 8 || number == 0x0F || (number >= 0x20 && number < 0x28) || (number >= 0x2A && number < 0x30) || number >= 0x38) : !((group >= 8 && group < 16) || (group >= 0x20 && group < 0x28) || group == 0x37)) return 0;
    }
    return 1;
}
static void lookForLoop(Ee *cpu, uint32_t at, uint32_t code, uint32_t to) {
    if (cpu->loop.at != at || cpu->loop.code != code) { cpu->loop.at = at; cpu->loop.code = code; cpu->loop.isWaiting = onlyLooks(cpu, to, at); cpu->loop.seen[0] = 1; }
    if (!cpu->loop.isWaiting) return;
    uint64_t change = cpu->loop.seen[0];
    cpu->loop.seen[0] = 0;
    for (int number = 1; number < 32; number++) { change |= cpu->loop.seen[number] ^ cpu->r[number].d[0]; cpu->loop.seen[number] = cpu->r[number].d[0]; }
    if (!change && !cpu->hasNews && cpu->cycles < cpu->until) cpu->cycles = cpu->until - EE_CYCLES;
}

static void step(Ee *cpu) {
    uint32_t at = cpu->pc;
    int isSlot = cpu->isSlot;
    uint8_t *page = cpu->reads[at >> 16];
    if (!page) { stop(cpu, at, "There is no program"); return; }
    uint32_t code;
    memcpy(&code, page + (at & 0xFFFC), 4);
    cpu->pc = cpu->next; cpu->next += 4; cpu->isSlot = 0;
    switch (code >> 26) {
    case 0x00: switch (code & 63) {
        case 0x00: RESULT(RD, SIGNED(T.w[0] << SA)); break;
        case 0x02: RESULT(RD, SIGNED(T.w[0] >> SA)); break;
        case 0x03: RESULT(RD, SIGNED(T.sw[0] >> SA)); break;
        case 0x04: RESULT(RD, SIGNED(T.w[0] << (S.w[0] & 31))); break;
        case 0x06: RESULT(RD, SIGNED(T.w[0] >> (S.w[0] & 31))); break;
        case 0x07: RESULT(RD, SIGNED(T.sw[0] >> (S.w[0] & 31))); break;
        case 0x08: JUMP(S.w[0]); break;
        case 0x09: { uint32_t to = S.w[0]; RESULT(RD, at + 8); JUMP(to); break; }
        case 0x0A: if (!T.d[0]) RESULT(RD, S.d[0]); break;
        case 0x0B: if (T.d[0]) RESULT(RD, S.d[0]); break;
        case 0x0C: except(cpu, 8, at, isSlot); break;
        case 0x0D: except(cpu, 9, at, isSlot); break;
        case 0x0F: break;
        case 0x10: RESULT(RD, cpu->hi.d[0]); break;
        case 0x11: cpu->hi.d[0] = S.d[0]; break;
        case 0x12: RESULT(RD, cpu->lo.d[0]); break;
        case 0x13: cpu->lo.d[0] = S.d[0]; break;
        case 0x14: RESULT(RD, T.d[0] << (S.w[0] & 63)); break;
        case 0x16: RESULT(RD, T.d[0] >> (S.w[0] & 63)); break;
        case 0x17: RESULT(RD, (uint64_t)(T.sd[0] >> (S.w[0] & 63))); break;
        case 0x18: RESULT(RD, SIGNED(keepProduct(cpu, 0, (uint64_t)((int64_t)S.sw[0] * T.sw[0])))); break;
        case 0x19: RESULT(RD, SIGNED(keepProduct(cpu, 0, (uint64_t)S.w[0] * T.w[0]))); break;
        case 0x1A: case 0x1B: divide(&cpu->lo, &cpu->hi, 0, S.w[0], T.w[0], (code & 1) == 0); break;
        case 0x20: { int32_t sum; if (__builtin_add_overflow(S.sw[0], T.sw[0], &sum)) except(cpu, 12, at, isSlot); else RESULT(RD, SIGNED(sum)); break; }
        case 0x21: RESULT(RD, SIGNED(S.w[0] + T.w[0])); break;
        case 0x22: { int32_t rest; if (__builtin_sub_overflow(S.sw[0], T.sw[0], &rest)) except(cpu, 12, at, isSlot); else RESULT(RD, SIGNED(rest)); break; }
        case 0x23: RESULT(RD, SIGNED(S.w[0] - T.w[0])); break;
        case 0x24: RESULT(RD, S.d[0] & T.d[0]); break;
        case 0x25: RESULT(RD, S.d[0] | T.d[0]); break;
        case 0x26: RESULT(RD, S.d[0] ^ T.d[0]); break;
        case 0x27: RESULT(RD, ~(S.d[0] | T.d[0])); break;
        case 0x28: RESULT(RD, cpu->sa); break;
        case 0x29: cpu->sa = S.w[0] & 15; break;
        case 0x2A: RESULT(RD, S.sd[0] < T.sd[0]); break;
        case 0x2B: RESULT(RD, S.d[0] < T.d[0]); break;
        case 0x2C: { int64_t sum; if (__builtin_add_overflow(S.sd[0], T.sd[0], &sum)) except(cpu, 12, at, isSlot); else RESULT(RD, (uint64_t)sum); break; }
        case 0x2D: RESULT(RD, S.d[0] + T.d[0]); break;
        case 0x2E: { int64_t rest; if (__builtin_sub_overflow(S.sd[0], T.sd[0], &rest)) except(cpu, 12, at, isSlot); else RESULT(RD, (uint64_t)rest); break; }
        case 0x2F: RESULT(RD, S.d[0] - T.d[0]); break;
        case 0x30: if (S.sd[0] >= T.sd[0]) except(cpu, 13, at, isSlot); break;
        case 0x31: if (S.d[0] >= T.d[0]) except(cpu, 13, at, isSlot); break;
        case 0x32: if (S.sd[0] < T.sd[0]) except(cpu, 13, at, isSlot); break;
        case 0x33: if (S.d[0] < T.d[0]) except(cpu, 13, at, isSlot); break;
        case 0x34: if (S.d[0] == T.d[0]) except(cpu, 13, at, isSlot); break;
        case 0x36: if (S.d[0] != T.d[0]) except(cpu, 13, at, isSlot); break;
        case 0x38: RESULT(RD, T.d[0] << SA); break;
        case 0x3A: RESULT(RD, T.d[0] >> SA); break;
        case 0x3B: RESULT(RD, (uint64_t)(T.sd[0] >> SA)); break;
        case 0x3C: RESULT(RD, T.d[0] << (SA + 32)); break;
        case 0x3E: RESULT(RD, T.d[0] >> (SA + 32)); break;
        case 0x3F: RESULT(RD, (uint64_t)(T.sd[0] >> (SA + 32))); break;
        default: except(cpu, 10, at, isSlot); break;
        } break;
    case 0x01: {
        int isNegative = S.sd[0] < 0;
        int64_t value = IMMEDIATE;
        switch (RT) {
        case 0x00: BRANCH(isNegative); break;
        case 0x01: BRANCH(!isNegative); break;
        case 0x02: BRANCH_LIKELY(isNegative); break;
        case 0x03: BRANCH_LIKELY(!isNegative); break;
        case 0x08: if (S.sd[0] >= value) except(cpu, 13, at, isSlot); break;
        case 0x09: if (S.d[0] >= (uint64_t)value) except(cpu, 13, at, isSlot); break;
        case 0x0A: if (S.sd[0] < value) except(cpu, 13, at, isSlot); break;
        case 0x0B: if (S.d[0] < (uint64_t)value) except(cpu, 13, at, isSlot); break;
        case 0x0C: if (S.sd[0] == value) except(cpu, 13, at, isSlot); break;
        case 0x0E: if (S.sd[0] != value) except(cpu, 13, at, isSlot); break;
        case 0x10: cpu->r[31].d[0] = at + 8; BRANCH(isNegative); break;
        case 0x11: cpu->r[31].d[0] = at + 8; BRANCH(!isNegative); break;
        case 0x12: cpu->r[31].d[0] = at + 8; BRANCH_LIKELY(isNegative); break;
        case 0x13: cpu->r[31].d[0] = at + 8; BRANCH_LIKELY(!isNegative); break;
        case 0x18: cpu->sa = (S.w[0] ^ code) & 15; break;
        case 0x19: cpu->sa = ((S.w[0] ^ code) & 7) * 2; break;
        default: except(cpu, 10, at, isSlot); break;
        } break;
    }
    case 0x02: { uint32_t to = ((at + 4) & 0xF0000000u) | (code & 0x3FFFFFF) << 2; JUMP(to); if (to <= at && at - to <= 64) lookForLoop(cpu, at, code, to); break; }
    case 0x03: cpu->r[31].d[0] = at + 8; JUMP(((at + 4) & 0xF0000000u) | (code & 0x3FFFFFF) << 2); break;
    case 0x04: BRANCH(S.d[0] == T.d[0]); break;
    case 0x05: BRANCH(S.d[0] != T.d[0]); break;
    case 0x06: BRANCH(S.sd[0] <= 0); break;
    case 0x07: BRANCH(S.sd[0] > 0); break;
    case 0x08: { int32_t sum; if (__builtin_add_overflow(S.sw[0], IMMEDIATE, &sum)) except(cpu, 12, at, isSlot); else RESULT(RT, SIGNED(sum)); break; }
    case 0x09: RESULT(RT, SIGNED(S.w[0] + (uint32_t)IMMEDIATE)); break;
    case 0x0A: RESULT(RT, S.sd[0] < (int64_t)IMMEDIATE); break;
    case 0x0B: RESULT(RT, S.d[0] < (uint64_t)(int64_t)IMMEDIATE); break;
    case 0x0C: RESULT(RT, S.d[0] & (code & 0xFFFF)); break;
    case 0x0D: RESULT(RT, S.d[0] | (code & 0xFFFF)); break;
    case 0x0E: RESULT(RT, S.d[0] ^ (code & 0xFFFF)); break;
    case 0x0F: RESULT(RT, SIGNED(code << 16)); break;
    case 0x10:
        if (RS == 8) { int isTrue = cpu->isTrue(cpu->board) == (int)(RT & 1); if (RT & 2) BRANCH_LIKELY(isTrue); else BRANCH(isTrue); }
        else if (!system(cpu, code)) except(cpu, 10, at, isSlot);
        break;
    case 0x11:
        if (RS == 8) { int isTrue = (cpu->floatControl >> 23 & 1) == (RT & 1); if (RT & 2) BRANCH_LIKELY(isTrue); else BRANCH(isTrue); }
        else if (!floats(cpu, code)) except(cpu, 10, at, isSlot);
        break;
    case 0x12:
        if (RS == 8) { int isTrue = !(RT & 1); if (RT & 2) BRANCH_LIKELY(isTrue); else BRANCH(isTrue); }       // VU1 is never seen busy
        else if (!vectors(cpu, code)) except(cpu, 10, at, isSlot);
        break;
    case 0x14: BRANCH_LIKELY(S.d[0] == T.d[0]); break;
    case 0x15: BRANCH_LIKELY(S.d[0] != T.d[0]); break;
    case 0x16: BRANCH_LIKELY(S.sd[0] <= 0); break;
    case 0x17: BRANCH_LIKELY(S.sd[0] > 0); break;
    case 0x18: { int64_t sum; if (__builtin_add_overflow(S.sd[0], (int64_t)IMMEDIATE, &sum)) except(cpu, 12, at, isSlot); else RESULT(RT, (uint64_t)sum); break; }
    case 0x19: RESULT(RT, S.d[0] + (uint64_t)(int64_t)IMMEDIATE); break;
    case 0x1A: { uint32_t address = ADDRESS, shift = (7 - (address & 7)) * 8; uint64_t memory = load64(cpu, address & ~7u); RESULT(RT, shift ? memory << shift | (T.d[0] & ((1ull << shift) - 1)) : memory); break; }
    case 0x1B: { uint32_t address = ADDRESS, shift = (address & 7) * 8; uint64_t memory = load64(cpu, address & ~7u); RESULT(RT, shift ? memory >> shift | (T.d[0] & ~(~0ull >> shift)) : memory); break; }
    case 0x1C: if (!multimedia(cpu, code)) except(cpu, 10, at, isSlot); break;
    case 0x1E: { Quad value = loadQuad(cpu, ADDRESS & ~15u); if (RT) T = value; break; }
    case 0x1F: storeQuad(cpu, ADDRESS & ~15u, T); break;
    case 0x20: RESULT(RT, (uint64_t)(int64_t)(int8_t)load8(cpu, ADDRESS)); break;
    case 0x21: RESULT(RT, (uint64_t)(int64_t)(int16_t)load16(cpu, ADDRESS)); break;
    case 0x22: { uint32_t address = ADDRESS, shift = (3 - (address & 3)) * 8, memory = load32(cpu, address & ~3u); RESULT(RT, SIGNED(memory << shift | (shift ? T.w[0] & ((1u << shift) - 1) : 0))); break; }
    case 0x23: RESULT(RT, SIGNED(load32(cpu, ADDRESS))); break;
    case 0x24: RESULT(RT, load8(cpu, ADDRESS)); break;
    case 0x25: RESULT(RT, load16(cpu, ADDRESS)); break;
    case 0x26: {        // the register's upper half only changes with a whole word
        uint32_t address = ADDRESS, shift = (address & 3) * 8, memory = load32(cpu, address & ~3u);
        if (!shift) RESULT(RT, SIGNED(memory)); else if (RT) T.w[0] = memory >> shift | (T.w[0] & ~(0xFFFFFFFFu >> shift));
        break;
    }
    case 0x27: RESULT(RT, load32(cpu, ADDRESS)); break;
    case 0x28: store8(cpu, ADDRESS, T.b[0]); break;
    case 0x29: store16(cpu, ADDRESS, T.h[0]); break;
    case 0x2A: { uint32_t address = ADDRESS, shift = (3 - (address & 3)) * 8, memory = load32(cpu, address & ~3u); store32(cpu, address & ~3u, T.w[0] >> shift | (shift ? memory & ~(0xFFFFFFFFu >> shift) : 0)); break; }
    case 0x2B: store32(cpu, ADDRESS, T.w[0]); break;
    case 0x2C: { uint32_t address = ADDRESS, shift = (7 - (address & 7)) * 8; uint64_t memory = load64(cpu, address & ~7u); store64(cpu, address & ~7u, T.d[0] >> shift | (shift ? memory & ~(~0ull >> shift) : 0)); break; }
    case 0x2D: { uint32_t address = ADDRESS, shift = (address & 7) * 8; uint64_t memory = load64(cpu, address & ~7u); store64(cpu, address & ~7u, T.d[0] << shift | (shift ? memory & ((1ull << shift) - 1) : 0)); break; }
    case 0x2E: { uint32_t address = ADDRESS, shift = (address & 3) * 8, memory = load32(cpu, address & ~3u); store32(cpu, address & ~3u, T.w[0] << shift | (shift ? memory & ((1u << shift) - 1) : 0)); break; }
    case 0x2F: case 0x33: break;
    case 0x31: cpu->f[RT] = load32(cpu, ADDRESS); break;
    case 0x36: { Quad value = loadQuad(cpu, ADDRESS & ~15u); if (RT) cpu->vu->f[RT] = value; break; }
    case 0x37: RESULT(RT, load64(cpu, ADDRESS)); break;
    case 0x39: store32(cpu, ADDRESS, cpu->f[RT]); break;
    case 0x3E: storeQuad(cpu, ADDRESS & ~15u, cpu->vu->f[RT]); break;
    case 0x3F: store64(cpu, ADDRESS, T.d[0]); break;
    default: except(cpu, 10, at, isSlot); break;
    }
}

void eeRun(Ee *cpu, uint64_t until) {
    uint64_t before = ps2Round();
    uint32_t started = (uint32_t)cpu->cycles + cpu->cop0[Count];
    cpu->until = until;
    while (cpu->cycles < cpu->until && !cpu->stopped) {
        if (cpu->hasNews) lookForInterrupt(cpu);
        step(cpu);
        cpu->cycles += EE_CYCLES;
    }
    if ((uint32_t)cpu->cycles + cpu->cop0[Count] - started >= cpu->cop0[Compare] - started && cpu->cop0[Compare] != started) { cpu->cop0[Cause] |= 0x8000; cpu->hasNews = 1; }
    ps2RoundAsBefore(before);
}
