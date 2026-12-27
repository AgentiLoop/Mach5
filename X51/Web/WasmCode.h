// Machine code for WebAssembly on Arm64, made from Wasm.c's steps; that runs them itself until a function is called often or
// goes round a loop often, and always where there is no code. Both keep a function's places in the same frame and can go on
// for each other: at a call, and at a loop's beginning.
//
// The places that are used most have a register, those of others only if both never are in use at once. All of these are the
// caller's to keep: around a call it puts away what it still needs. Fixed are:
//   x19 the frame, x20 and x21 the memory and its size, x22 the end of all frames, x23 turns of loops until it is asked
//   whether it may go on; x0 to x3, x16, v0 to v2 for the moment; x17 the memory at a place that is used again and again.
// Where it returns to is kept in the frame, behind the variables, so calls take nothing of the program's own stack.

#ifdef __APPLE__
#include <sys/mman.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>
#endif

#ifndef WASM_HOT
#define WASM_HOT 60                 // calls, and turns of loops
#endif
#define LONGEST_CODE 200000         // instructions: conditional jumps reach 1 MB
#define KNOWN_PLACES 256            // that may have a register
#define WHOLE_REGISTERS 17
#define REGISTERS 46
static const uint8_t registers[REGISTERS] = { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
enum { Frame = 19, MemoryBytes = 20, MemorySize = 21, FramesEnd = 22, TurnsLeft = 23, Address = 16, Base = 17, Zero = 31 };
enum { Equal_ = 0, NotEqual_, NotBelow_, Below_, Minus_, NotMinus_, Overflow_, NoOverflow_, Above_, NotAbove_, NotLess_, Less_, More_, NotMore_ };
#define WIDE 0x80000000u

typedef struct WasmCode { struct WasmCode *next; uint8_t *bytes; size_t size; int loopCount; struct { int step; uint32_t at; } loops[]; } WasmCode;

enum { FormOther, FormTwo, FormTwoK, FormCompare, FormCompareK, FormJump, FormJumpK, FormOne, FormLoad, FormStore };
typedef struct { uint8_t form, takes, makes; } Form;
static const Form forms[] = {
#define X(code, name, takes, from, makes, ...) { FormTwo, takes, makes }, { FormTwoK, takes, makes },
    BINARIES(X)
#undef X
#define X(...) { FormCompare, I32, I32 },
    COMPARES(X)
#undef X
#define X(...) { FormCompareK, I32, I32 },
    COMPARES(X)
#undef X
#define X(...) { FormJump, I32, 0 },
    COMPARES(X)
#undef X
#define X(...) { FormJumpK, I32, 0 },
    COMPARES(X)
#undef X
#define X(code, name, takes, from, makes, ...) { FormOne, takes, makes },
    UNARIES(X)
#undef X
#define X(code, name, type, ...) { FormLoad, I32, type },
    LOADS(X)
#undef X
#define X(code, name, type, ...) { FormStore, type, 0 },
    STORES(X)
#undef X
#define X(name) { FormOther, 0, 0 },
    OTHERS(X)
#undef X
};

typedef struct { int at, step, isShort; } Aim;                  // a jump whose way is filled in at the end
typedef struct { int at, step; } Pause;
typedef struct {
    Function *function;
    const Body *body;
    const Step *steps;
    const Module *module;
    uint32_t *out;
    int count, room, stepCount, hasFailed;
    uint8_t *flags;                 // of each step: can be jumped to; belongs to a table of jumps
    int *places;                    // where each step's code is
    int8_t *homes;                  // of each place of the frame: its register's number in `registers`, or -1
    uint32_t *wholes, *floats;      // how much it is used as what
    uint64_t *after;                // for each step the registers whose values are needed behind it
    Aim *aims;
    int aimCount, aimRoom;
    int traps[16];                  // the last jump to each, which has the one before in its way
    Pause *pauses;
    int pauseCount, pauseRoom;
    uint64_t absent, saved;         // registers whose value is only in the frame; and also there
    int holders[REGISTERS];         // the place whose value each has now
    int known, chosen[KNOWN_PLACES], firsts[KNOWN_PLACES], lasts[KNOWN_PLACES];     // places that may have one, and from when to when they are in use: twice a step's number, and 1 more for what it makes
    int base;                       // whose place in memory x17 has, or -1
    struct { int place; uint64_t end; } checked[8];         // so much from there on is in the memory for certain
    int nextChecked;
} Coder;
enum { IsAim = 1, IsEntry = 2 };

// MARK: - Instructions

static void put(Coder *c, uint32_t instruction) {
    if (c->count == c->room) {
        int room = c->room ? c->room * 2 : 4096;
        uint32_t *grown = room > LONGEST_CODE * 2 ? NULL : realloc(c->out, (size_t)room * sizeof *grown);
        if (!grown) { c->hasFailed = 1; c->count = 0; return; }
        c->out = grown;
        c->room = room;
    }
    c->out[c->count++] = instruction;
}
#define N(register) ((uint32_t)(register) << 5)
#define M(register) ((uint32_t)(register) << 16)
#define D(register) ((uint32_t)(register))
static void putThree(Coder *c, uint32_t op, int to, int a, int b) { put(c, op | M(b) | N(a) | D(to)); }

static void putNumber(Coder *c, int to, uint64_t value) {
    int zeros = 0, ones = 0, isFirst = 1;
    for (int part = 0; part < 4; part++) { zeros += (value >> part * 16 & 0xFFFF) == 0; ones += (value >> part * 16 & 0xFFFF) == 0xFFFF; }
    uint64_t usual = ones > zeros ? 0xFFFF : 0;
    for (int part = 0; part < 4; part++) {
        uint32_t bits = value >> part * 16 & 0xFFFF;
        if (bits == usual) continue;
        put(c, (isFirst ? usual ? 0x92800000u : 0xD2800000u : 0xF2800000u) | (uint32_t)part << 21 | (isFirst && usual ? bits ^ 0xFFFF : bits) << 5 | D(to));
        isFirst = 0;
    }
    if (isFirst) put(c, (usual ? 0x92800000u : 0xD2800000u) | D(to));
}
static void putNumberOf(Coder *c, int to, uint64_t value, uint32_t wide) {
    if (!wide && (uint32_t)value >> 16 == 0xFFFF) put(c, 0x12800000u | (~(uint32_t)value & 0xFFFF) << 5 | D(to));
    else putNumber(c, to, wide ? value : (uint32_t)value);
}
static void putAdd(Coder *c, int to, int from, uint32_t value, int isLess) { // up to 24 bits
    uint32_t op = isLess ? 0xD1000000u : 0x91000000u;
    if (value >> 12) { put(c, op | 1u << 22 | (value >> 12) << 10 | N(from) | D(to)); from = to; }
    if (value & 4095 || (!(value >> 12) && to != from)) put(c, op | (value & 4095) << 10 | N(from) | D(to));
}

// The bits of an instruction with these ones in a row, repeated and turned; 0: there are none for it.
static uint32_t bitPattern(uint64_t value, uint32_t wide) {
    int size = 64;
    if (!wide) value = (value & 0xFFFFFFFF) | value << 32;
    if (!value || !~value) return 0;
    while (size > 2) { int half = size / 2; uint64_t mask = (1ull << half) - 1; if ((value & mask) != (value >> half & mask)) break; size = half; }
    uint64_t mask = size == 64 ? ~0ull : (1ull << size) - 1;
    value &= mask;
    int ones = __builtin_popcountll(value);
    for (int turn = 0; turn < size; turn++) {
        uint64_t turned = turn ? (value << turn | value >> (size - turn)) & mask : value;       // to the left, until they are at the end
        if (turned == (1ull << ones) - 1) return (size == 64 ? 1u << 22 : 0) | (uint32_t)turn << 16 | (uint32_t)((~(size * 2 - 1) & 63) | (ones - 1)) << 10;
    }
    return 0;
}

// Something in memory: an instruction for numbered places, and where from a register on. `size` is what they are counted in.
static void putReach(Coder *c, uint32_t op, int value, int from, uint64_t offset, uint32_t size) {
    if (offset % size == 0 && offset / size < 4096) put(c, op | (uint32_t)(offset / size) << 10 | N(from) | D(value));
    else if (offset < 256) put(c, (op & ~0x01000000u) | (uint32_t)offset << 12 | N(from) | D(value));
    else { putNumber(c, Address, offset); put(c, (op & ~0x01000000u) | 0x00206800u | M(Address) | N(from) | D(value)); }
}
enum { LoadPlace = (int)0xF9400000, StorePlace = (int)0xF9000000, LoadReal = (int)0xFD400000, StoreReal = (int)0xFD000000 };
static void putPlace(Coder *c, int op, int value, int place) { put(c, (uint32_t)op | (uint32_t)place << 10 | N(Frame) | D(value)); }

static void aimAt(Coder *c, uint32_t instruction, int step) { // isShort: 19 bits for the way
    if (c->aimCount == c->aimRoom) {
        int room = c->aimRoom ? c->aimRoom * 2 : 256;
        Aim *grown = realloc(c->aims, (size_t)room * sizeof *grown);
        if (!grown) { c->hasFailed = 1; return; }
        c->aims = grown;
        c->aimRoom = room;
    }
    c->aims[c->aimCount++] = (Aim){ c->count, step, instruction >> 26 != 5 };
    put(c, instruction);
}
static void trapIf(Coder *c, uint32_t instruction, int trap) { // a conditional jump
    int before = c->traps[trap];
    c->traps[trap] = c->count;
    put(c, instruction | (uint32_t)(before + 1) << 5);          // up to 19 bits, as LONGEST_CODE says
}
#define JUMP_IF(condition) (0x54000000u | (uint32_t)(condition))
#define JUMP 0x14000000u
static void putWay(uint32_t *instruction, int way) { *instruction = (*instruction & ~(0x7FFFFu << 5)) | ((uint32_t)way & 0x7FFFF) << 5; }

static void putCallOf(Coder *c, const void *what) { putNumber(c, Address, (uintptr_t)what); put(c, 0xD63F0000u | N(Address)); }

// MARK: - Places

static uint64_t bitOf(const Coder *c, int place) { return c->homes[place] < 0 ? 0 : 1ull << c->homes[place]; }
static int isReal(int home) { return home >= WHOLE_REGISTERS; }
static int isRealType(int type) { return type == F32 || type == F64; }

static void bring(Coder *c, uint64_t wanted) { // back from the frame
    wanted &= c->absent;
    if (!wanted) return;
    c->absent &= ~wanted;
    for (int home = 0; home < REGISTERS; home++) if (wanted >> home & 1) putPlace(c, isReal(home) ? LoadReal : LoadPlace, registers[home], c->holders[home]);
}

static void leave(Coder *c, uint64_t kept) { // to the frame, what is not there yet
    kept &= ~c->absent & ~c->saved;
    c->saved |= kept;
    for (int home = 0; home < REGISTERS; home++) if (kept >> home & 1) putPlace(c, isReal(home) ? StoreReal : StorePlace, registers[home], c->holders[home]);
}

static int whole(Coder *c, int place, int spare) { // the register it is in, or is now
    int home = c->homes[place];
    if (home < 0) { putPlace(c, LoadPlace, spare, place); return spare; }
    if (c->absent >> home & 1) bring(c, 1ull << home);
    if (!isReal(home)) return registers[home];
    put(c, 0x9E660000u | N(registers[home]) | D(spare));
    return spare;
}
static int real(Coder *c, int place, int spare) {
    int home = c->homes[place];
    if (home < 0) { putPlace(c, LoadReal, spare, place); return spare; }
    if (c->absent >> home & 1) bring(c, 1ull << home);
    if (isReal(home)) return registers[home];
    put(c, 0x9E670000u | N(registers[home]) | D(spare));
    return spare;
}
// Where a result is to be made, and then that it is there: nothing of what it is made from may be needed any more.
static int wholeFor(const Coder *c, int place, int spare) { return c->homes[place] >= 0 && !isReal(c->homes[place]) ? registers[c->homes[place]] : spare; }
static int realFor(const Coder *c, int place, int spare) { return isReal(c->homes[place]) ? registers[c->homes[place]] : spare; }
static void isOther(Coder *c, int place) {
    if (c->base == place) c->base = -1;
    for (int index = 0; index < 8; index++) if (c->checked[index].place == place) c->checked[index].place = -1;
}
static void made_(Coder *c, int place, int from, int isRealFrom) {
    int home = c->homes[place];
    isOther(c, place);
    if (home < 0) { putPlace(c, isRealFrom ? StoreReal : StorePlace, from, place); return; }
    c->absent &= ~(1ull << home);
    c->saved &= ~(1ull << home);
    c->holders[home] = place;
    if (isReal(home) != isRealFrom) put(c, (isRealFrom ? 0x9E660000u : 0x9E670000u) | N(from) | D(registers[home]));
    else if (from != registers[home]) put(c, isRealFrom ? 0x1E604000u | N(from) | D(registers[home]) : 0xAA0003E0u | M(from) | D(registers[home]));
}
static void madeWhole(Coder *c, int place, int from) { made_(c, place, from, 0); }
static void madeReal(Coder *c, int place, int from) { made_(c, place, from, 1); }
static void isInFrame(Coder *c, int place) { // something else has put it there
    uint64_t bit = bitOf(c, place);
    isOther(c, place);
    if (bit) { c->absent |= bit; c->saved |= bit; c->holders[c->homes[place]] = place; }
}
static void toFrame(Coder *c, int place) { leave(c, bitOf(c, place)); }
static void begin(Coder *c, int step) { // what can be come to from elsewhere
    c->absent = c->saved = 0;
    for (int number = 0; number < c->known; number++) { int place = c->chosen[number]; if (c->homes[place] >= 0 && c->firsts[number] <= step * 2 && step * 2 <= c->lasts[number]) c->holders[c->homes[place]] = place; }
    c->base = -1;
    for (int index = 0; index < 8; index++) c->checked[index].place = -1;
}

// MARK: - What each step takes and gives

typedef void Visit(Coder *c, int step, int place, int type, int isMade);         // type 0: whatever it is
static void visit(Coder *c, int step, Visit *call) {
    const Step *s = &c->steps[step];
    Form form = forms[s->op];
    switch (form.form) {
    case FormTwo: case FormCompare: call(c, step, s->a, form.takes, 0); call(c, step, s->b, form.takes, 0); call(c, step, s->to, form.makes, 1); return;
    case FormTwoK: case FormCompareK: case FormOne: case FormLoad: call(c, step, s->a, form.takes, 0); call(c, step, s->to, form.makes, 1); return;
    case FormJump: call(c, step, s->b, I32, 0); call(c, step, s->a, I32, 0); return;
    case FormJumpK: call(c, step, s->a, I32, 0); return;
    case FormStore: call(c, step, s->a, I32, 0); call(c, step, s->b, form.takes, 0); return;
    default: break;
    }
    switch (s->op) {
    case OpMove: call(c, step, s->a, 0, 0); call(c, step, s->to, 0, 1); break;
    case OpNumber: case OpMemorySize: case OpTableSize: case OpFunctionOf: call(c, step, s->to, 0, 1); break;
    case OpChoose: call(c, step, s->a, 0, 0); call(c, step, s->b, 0, 0); call(c, step, (int)s->k.u32, I32, 0); call(c, step, s->to, 0, 1); break;
    case OpJumpIf: case OpJumpIfNot: case OpJumpTable: call(c, step, s->a, I32, 0); break;
    case OpReturnOne: call(c, step, s->a, isRealType(c->function->type->results[0]) ? F64 : I64, 0); break;
    case OpReturn: for (int index = 0; index < s->b; index++) call(c, step, s->a + index, 0, 0); break;
    case OpCallIn: call(c, step, s->a, I32, 0);
    case OpCall: {
        const Type *type = s->op == OpCall ? c->module->functions[s->offset] : c->module->types[s->offset];
        for (int index = 0; index < type->argumentCount; index++) call(c, step, s->to + index, type->arguments[index], 0);
        for (int index = 0; index < type->resultCount; index++) call(c, step, s->to + index, type->results[index], 1);
        break;
    }
    case OpGetGlobal: call(c, step, s->to, c->module->globals[s->offset].type, 1); break;
    case OpSetGlobal: call(c, step, s->a, c->module->globals[s->offset].type, 0); break;
    case OpMemoryGrow: case OpTableGet: case OpIsNull: call(c, step, s->a, I32, 0); call(c, step, s->to, I32, 1); break;
    case OpTableGrow: call(c, step, s->a, I64, 0); call(c, step, s->b, I32, 0); call(c, step, s->to, I32, 1); break;
    case OpTableSet: call(c, step, s->a, I32, 0); call(c, step, s->b, I64, 0); break;
    case OpMemoryCopy: case OpMemoryFill: case OpMemoryInit: case OpTableFill: case OpTableCopy: case OpTableInit: call(c, step, s->to, I32, 0); call(c, step, s->a, I32, 0); call(c, step, s->b, I32, 0); break;
    default: break;
    }
}

// MARK: - Which places have registers

typedef struct { uint64_t bits[KNOWN_PLACES / 64]; } Set;
typedef struct { int first, last; Set comesIn, goesOut, takes, makes; } Part;           // steps that are always run one after the other
typedef struct { Set takes, makes; int16_t *numbers; uint64_t registers; const uint32_t *turns; } Finder;
static Finder *finder;          // of the visits; nothing here goes on beside or inside itself

#define HAS(set, number) ((set).bits[(number) / 64] >> (number) % 64 & 1)
#define ADD(set, number) ((set).bits[(number) / 64] |= 1ull << (number) % 64)
static void countUse(Coder *c, int step, int place, int type, int isMade) {
    uint32_t *to = isRealType(type) ? c->floats : c->wholes, more = finder->turns[step];
    if (to[place] < 0x70000000) to[place] += type ? more * 2 : more;
}
static void noteUse(Coder *c, int step, int place, int type, int isMade) {
    int number = finder->numbers[place];
    if (number < 0) return;
    if (isMade) ADD(finder->makes, number); else if (!HAS(finder->makes, number)) ADD(finder->takes, number);
    int moment = step * 2 + isMade;
    if (moment < c->firsts[number]) c->firsts[number] = moment;
    if (moment > c->lasts[number]) c->lasts[number] = moment;
}
static void dropMade(Coder *c, int step, int place, int type, int isMade) { if (isMade) finder->registers &= ~bitOf(c, place); }
static void addTaken(Coder *c, int step, int place, int type, int isMade) { if (!isMade) finder->registers |= bitOf(c, place); }

static int isEnd(int op) { return op == OpJump || op == OpJumpTable || op == OpReturn || op == OpReturnOne || op == OpUnreachable; }
static int hasWay(int op) { return op == OpJump || op == OpJumpIf || op == OpJumpIfNot || forms[op].form == FormJump || forms[op].form == FormJumpK; }

static int findHomes(Coder *c) { // 0: there is no memory for it
    int count = c->stepCount, frame = c->body->frame, partCount = 0, known = 0, isDone = 0;
    uint32_t *turns = calloc((size_t)count + 2, sizeof *turns);
    int *loops = calloc((size_t)count + 1, sizeof *loops), *partOf = malloc(((size_t)count + 1) * sizeof *partOf);
    int16_t *numbers = malloc((size_t)frame * sizeof *numbers);
    Part *parts = NULL;
    int *chosen = c->chosen, *firsts = c->firsts, *lasts = c->lasts;
    Finder own = { .numbers = numbers, .turns = turns };
    if (!turns || !loops || !partOf || !numbers) goto done;
    finder = &own;
    // How often each step is probably run: ten times as often in each loop it is in.
    for (int step = 0; step < count; step++) if (hasWay(c->steps[step].op) && c->steps[step].target <= step && loops[c->steps[step].target] < step) loops[c->steps[step].target] = step;
    for (int step = 0; step < count; step++) if (loops[step]) { turns[step]++; turns[loops[step] + 1]--; }
    for (int step = 1; step < count; step++) turns[step] += turns[step - 1];
    for (int step = 0; step < count; step++) { uint32_t depth = turns[step] > 5 ? 5 : turns[step], often = 1; while (depth--) often *= 10; turns[step] = often; }
    for (int step = 0; step < count; step++) visit(c, step, countUse);
    for (int place = 0; place < frame; place++) { // those with most, in order
        uint64_t much = (uint64_t)c->wholes[place] + c->floats[place];
        numbers[place] = c->homes[place] = -1;
        if (much < 2) continue;
        int at = known;
        while (at && (uint64_t)c->wholes[chosen[at - 1]] + c->floats[chosen[at - 1]] < much) at--;
        if (at == KNOWN_PLACES) continue;
        if (known < KNOWN_PLACES) known++;
        memmove(&chosen[at + 1], &chosen[at], (size_t)(known - at - 1) * sizeof *chosen);
        chosen[at] = place;
    }
    for (int number = 0; number < known; number++) { numbers[chosen[number]] = (int16_t)number; firsts[number] = INT32_MAX; lasts[number] = -1; }
    c->known = known;
    // What is needed where.
    for (int step = 0; step < count; step++) { if (!step || c->flags[step] || isEnd(c->steps[step - 1].op) || hasWay(c->steps[step - 1].op)) partCount++; partOf[step] = partCount - 1; }
    parts = calloc((size_t)partCount + 1, sizeof *parts);
    if (!parts) goto done;
    for (int step = 0; step < count; step++) { Part *part = &parts[partOf[step]]; if (!step || partOf[step] != partOf[step - 1]) part->first = step; part->last = step; }
    for (int index = 0; index < partCount; index++) {
        Part *part = &parts[index];
        memset(&own.takes, 0, sizeof own.takes);
        memset(&own.makes, 0, sizeof own.makes);
        for (int step = part->first; step <= part->last; step++) visit(c, step, noteUse);
        part->takes = own.takes;
        part->makes = own.makes;
    }
    for (int hasChanged = 1; hasChanged;) {
        hasChanged = 0;
        for (int index = partCount; index--;) {
            Part *part = &parts[index];
            const Step *last = &c->steps[part->last];
            Set out = { { 0 } };
            #define FROM(step) do { const Part *next = &parts[partOf[step]]; for (int word = 0; word < KNOWN_PLACES / 64; word++) out.bits[word] |= next->comesIn.bits[word]; } while (0)
            if (hasWay(last->op)) FROM(last->target);
            if (last->op == OpJumpTable) for (uint32_t one = 0; one <= last->offset; one++) FROM(last[1 + one].target);
            if (!isEnd(last->op) && part->last + 1 < count) FROM(part->last + 1);
            #undef FROM
            for (int word = 0; word < KNOWN_PLACES / 64; word++) {
                uint64_t in = part->takes.bits[word] | (out.bits[word] & ~part->makes.bits[word]);
                if (in != part->comesIn.bits[word]) { part->comesIn.bits[word] = in; hasChanged = 1; }
            }
            part->goesOut = out;
        }
    }
    for (int index = 0; index < partCount; index++) for (int number = 0; number < known; number++) {
        const Part *part = &parts[index];
        if (HAS(part->comesIn, number)) { if (part->first * 2 < firsts[number]) firsts[number] = part->first * 2; if (part->first * 2 > lasts[number]) lasts[number] = part->first * 2; }
        if (HAS(part->goesOut, number) && part->last * 2 + 1 > lasts[number]) lasts[number] = part->last * 2 + 1;
    }
    // A register for each in turn, as long as there is one that nobody has at that time.
    for (int number = 0; number < known; number++) {
        int place = chosen[number], isFloat = c->floats[place] > c->wholes[place];
        for (int home = isFloat ? WHOLE_REGISTERS : 0; home < (isFloat ? REGISTERS : WHOLE_REGISTERS); home++) {
            int isFree = 1;
            for (int other = 0; other < number && isFree; other++) if (c->homes[chosen[other]] == home && firsts[other] <= lasts[number] && firsts[number] <= lasts[other]) isFree = 0;
            if (isFree) { c->homes[place] = (int8_t)home; break; }
        }
    }
    for (int index = 0; index < partCount; index++) {
        own.registers = 0;
        for (int number = 0; number < known; number++) if (HAS(parts[index].goesOut, number)) own.registers |= bitOf(c, chosen[number]);
        for (int step = parts[index].last; step >= parts[index].first; step--) { c->after[step] = own.registers; visit(c, step, dropMade); visit(c, step, addTaken); }
        if (!index) c->after[count] = own.registers;        // what is needed at the very beginning
    }
    isDone = 1;
done:
    free(turns); free(loops); free(partOf); free(numbers); free(parts);
    return isDone;
}

// MARK: - The steps' instructions

static int addressFor(Coder *c, int place, uint64_t offset, uint32_t size) { // checks it, and gives the register it is counted from
    uint64_t end = offset + size;
    int known = -1;
    for (int index = 0; index < 8; index++) if (c->checked[index].place == place) known = index;
    if (known < 0 || c->checked[known].end < end) {
        int from = whole(c, place, 0);
        if (end < 1u << 24) putAdd(c, Address, MemorySize, (uint32_t)end, 1); else { putNumber(c, Address, end); putThree(c, 0xCB000000u, Address, MemorySize, Address); }
        putThree(c, 0xEB204000u, Zero, Address, from);          // the lower half, without a sign
        trapIf(c, JUMP_IF(Less_), TrapMemory);
        if (known < 0) known = c->nextChecked++ & 7;
        c->checked[known].place = place;
        c->checked[known].end = end;
    }
    if (c->base != place) { putThree(c, 0x8B204000u, Base, MemoryBytes, whole(c, place, 0)); c->base = place; }
    return Base;
}
static void putLoad(Coder *c, const Step *s, uint32_t op, uint32_t size, int isRealOp) {
    int from = addressFor(c, s->a, s->offset, size), to = isRealOp ? realFor(c, s->to, 0) : wholeFor(c, s->to, 0);
    putReach(c, op, to, from, s->offset, size);
    made_(c, s->to, to, isRealOp);
}

// Compares, and says how the jump has to be; or -1: it is none of these.
static int compare(Coder *c, const Step *s) {
    static const uint8_t wholeOnes[] = { Equal_, NotEqual_, Less_, NotLess_, Below_, NotBelow_, More_, NotMore_, Above_, NotAbove_ }, wideOnes[] = { Equal_, NotEqual_, Less_, Below_, More_, Above_, NotMore_, NotAbove_, NotLess_, NotBelow_ }, realOnes[] = { Equal_, NotEqual_, Minus_, More_, NotAbove_, NotLess_ };
    int form = forms[s->op].form, isNumber = form == FormTwoK || form == FormCompareK || form == FormJumpK, condition;
    uint32_t wide = 0;
    uint64_t number = form == FormJumpK ? (uint32_t)s->small : s->k.u64;
    if (form >= FormCompare && form <= FormJumpK) condition = wholeOnes[(s->op - OpEqual) % COMPARE_COUNT];
    else if (s->op >= OpEqual64 && s->op <= OpNotBelow64K) { condition = wideOnes[(s->op - OpEqual64) / 2]; wide = WIDE; }
    else if (s->op == OpIsZero64) { condition = Equal_; wide = WIDE; isNumber = 1; number = 0; }
    else if (s->op == OpIsNull) { condition = Equal_; wide = WIDE; isNumber = 1; number = 0; }
    else if (s->op >= OpEqualF && s->op <= OpNotLessDK) {
        uint32_t isDouble = s->op >= OpEqualD ? 1u << 22 : 0;
        int a = real(c, s->a, 0), b = 1;
        condition = realOnes[(s->op - (isDouble ? OpEqualD : OpEqualF)) / 2];
        if (!isNumber) b = real(c, s->b, 1);
        else if ((isDouble ? s->k.u64 : s->k.u32) == 0) { put(c, 0x1E202008u | isDouble | N(a)); return condition; }
        else { putNumberOf(c, 1, s->k.u64, isDouble ? WIDE : 0); put(c, (isDouble ? 0x9E670000u : 0x1E270000u) | N(1) | D(1)); }
        put(c, 0x1E202000u | isDouble | M(b) | N(a));
        return condition;
    } else return -1;
    int a = whole(c, s->a, 0);
    if (!isNumber) { putThree(c, 0x6B000000u | wide, Zero, a, whole(c, s->b, 1)); return condition; }
    if (!wide) number = (uint32_t)number;
    uint64_t minus = wide ? -number : (uint32_t)-number;
    if (number < 4096) put(c, 0x7100001Fu | wide | (uint32_t)number << 10 | N(a));
    else if (minus < 4096) put(c, 0x3100001Fu | wide | (uint32_t)minus << 10 | N(a));
    else { putNumberOf(c, 1, number, wide); putThree(c, 0x6B000000u | wide, Zero, a, 1); }
    return condition;
}

static void putChoice(Coder *c, const Step *s, int condition) { // the first if it is so
    if (c->homes[s->to] >= 0 ? isReal(c->homes[s->to]) : isReal(c->homes[s->a])) {
        int a = real(c, s->a, 0), b = real(c, s->b, 1), to = realFor(c, s->to, 0);
        put(c, 0x1E600C00u | M(b) | (uint32_t)condition << 12 | N(a) | D(to));
        madeReal(c, s->to, to);
    } else {
        int a = whole(c, s->a, 0), b = whole(c, s->b, 1), to = wholeFor(c, s->to, 0);
        put(c, 0x9A800000u | M(b) | (uint32_t)condition << 12 | N(a) | D(to));
        madeWhole(c, s->to, to);
    }
}

// A comparison: together with what comes next if that is what it is for. How many steps that were.
static int putComparison(Coder *c, int step) {
    const Step *s = &c->steps[step], *next = s + 1;
    int condition = compare(c, s), isTogether = step + 1 < c->stepCount && !(c->flags[step + 1] & IsAim) && s->to > c->body->placeCount;       // what is on the stack is taken only once
    uint64_t needed = isTogether ? c->after[step + 1] : 0;
    if (isTogether && (next->op == OpJumpIf || next->op == OpJumpIfNot) && next->a == s->to) { bring(c, needed); aimAt(c, JUMP_IF(next->op == OpJumpIf ? condition : condition ^ 1), next->target); return 2; }
    if (isTogether && (next->op == OpJumpEqualK || next->op == OpJumpOtherK) && next->a == s->to && !next->small) { bring(c, needed); aimAt(c, JUMP_IF(next->op == OpJumpOtherK ? condition : condition ^ 1), next->target); return 2; }
    if (isTogether && next->op == OpChoose && next->k.u32 == s->to && next->a != s->to && next->b != s->to) { putChoice(c, next, condition); return 2; }
    int to = wholeFor(c, s->to, 0);
    put(c, 0x1A9F07E0u | (uint32_t)(condition ^ 1) << 12 | D(to));
    madeWhole(c, s->to, to);
    return 1;
}

static void putTwo(Coder *c, const Step *s) {
    int isNumber = forms[s->op].form == FormTwoK, op = isNumber ? s->op - 1 : s->op;
    uint32_t wide = forms[s->op].takes == I64 ? WIDE : 0, bits = wide ? 63 : 31, instruction = 0, pattern;
    if (op >= OpAddF && op <= OpSignDK) {
        int isDouble = op >= OpAddD, which = (op - (isDouble ? OpAddD : OpAddF)) / 2;
        static const uint32_t ops[] = { 0x1E202800u, 0x1E203800u, 0x1E200800u, 0x1E201800u, 0x1E205800u, 0x1E204800u };
        if (which < 6) {
            int a = real(c, s->a, 0), b = 1, to = realFor(c, s->to, 0);
            if (!isNumber) b = real(c, s->b, 1); else { putNumberOf(c, 1, s->k.u64, isDouble ? WIDE : 0); put(c, (isDouble ? 0x9E670000u : 0x1E270000u) | N(1) | D(1)); }
            put(c, ops[which] | (uint32_t)isDouble << 22 | M(b) | N(a) | D(to));
            madeReal(c, s->to, to);
            return;
        }
        // The sign of the second one to the first.
        wide = isDouble ? WIDE : 0;
        int a = whole(c, s->a, 0), b = 1;
        if (isNumber) putNumberOf(c, 1, s->k.u64, wide); else b = whole(c, s->b, 1);
        put(c, (isDouble ? 0xD37FFC00u : 0x531F7C00u) | N(b) | D(2));
        if (a) put(c, (isDouble ? 0xAA0003E0u : 0x2A0003E0u) | M(a));
        put(c, (isDouble ? 0xB3410000u : 0x33010000u) | N(2));
        madeWhole(c, s->to, 0);
        return;
    }
    uint64_t number = wide ? s->k.u64 : s->k.u32, minus = wide ? -number : (uint32_t)-number;
    int a = whole(c, s->a, 0), to = wholeFor(c, s->to, 0), b = 1;
    if (isNumber) switch (op) { // those that fit into an instruction
    case OpAdd: case OpAdd64: case OpSubtract: case OpSubtract64: {
        int isLess = op == OpSubtract || op == OpSubtract64;
        if (minus < number) { number = minus; isLess ^= 1; }
        if (number < 4096) instruction = (isLess ? 0x51000000u : 0x11000000u) | (uint32_t)number << 10;
        else if (!(number & 4095) && number < 1u << 24) instruction = (isLess ? 0x51400000u : 0x11400000u) | (uint32_t)(number >> 12) << 10;
        else number = wide ? s->k.u64 : s->k.u32;
        break;
    }
    case OpAnd: case OpAnd64: if ((pattern = bitPattern(number, wide))) instruction = 0x12000000u | pattern; break;
    case OpOr: case OpOr64: if ((pattern = bitPattern(number, wide))) instruction = 0x32000000u | pattern; break;
    case OpXor: case OpXor64: if ((pattern = bitPattern(number, wide))) instruction = 0x52000000u | pattern; break;
    case OpLeft: case OpLeft64: number &= bits; instruction = (wide ? 0x53400000u : 0x53000000u) | (uint32_t)(-number & bits) << 16 | (uint32_t)(bits - number) << 10; break;
    case OpRightU: case OpRightU64: instruction = (wide ? 0x53400000u : 0x53000000u) | (uint32_t)(number & bits) << 16 | bits << 10; break;
    case OpRight: case OpRight64: instruction = (wide ? 0x13400000u : 0x13000000u) | (uint32_t)(number & bits) << 16 | bits << 10; break;
    case OpTurnLeft: case OpTurnLeft64: number = -number;       // falls through
    case OpTurnRight: case OpTurnRight64: instruction = (wide ? 0x13C00000u : 0x13800000u) | M(a) | (uint32_t)(number & bits) << 10; break;
    case OpMultiply: case OpMultiply64: if (number && !(number & (number - 1))) { uint32_t by = (uint32_t)__builtin_ctzll(number); instruction = (wide ? 0x53400000u : 0x53000000u) | (-by & bits) << 16 | (bits - by) << 10; } break;
    default: break;
    }
    if (instruction) { put(c, instruction | wide | N(a) | D(to)); madeWhole(c, s->to, to); return; }
    if (isNumber) putNumberOf(c, 1, number, wide); else b = whole(c, s->b, 1);
    switch (op) {
    case OpAdd: case OpAdd64: instruction = 0x0B000000u; break;
    case OpSubtract: case OpSubtract64: instruction = 0x4B000000u; break;
    case OpMultiply: case OpMultiply64: instruction = 0x1B007C00u; break;
    case OpAnd: case OpAnd64: instruction = 0x0A000000u; break;
    case OpOr: case OpOr64: instruction = 0x2A000000u; break;
    case OpXor: case OpXor64: instruction = 0x4A000000u; break;
    case OpLeft: case OpLeft64: instruction = 0x1AC02000u; break;
    case OpRightU: case OpRightU64: instruction = 0x1AC02400u; break;
    case OpRight: case OpRight64: instruction = 0x1AC02800u; break;
    case OpTurnRight: case OpTurnRight64: instruction = 0x1AC02C00u; break;
    case OpTurnLeft: case OpTurnLeft64: putThree(c, 0x4B000000u | wide, 1, Zero, b); b = 1; instruction = 0x1AC02C00u; break;
    default: { // division
        int isSigned = op == OpDivide || op == OpDivide64 || op == OpRest || op == OpRest64, isRest = op == OpRest || op == OpRest64 || op == OpRestU || op == OpRestU64;
        if (!isNumber || !number) trapIf(c, 0x34000000u | wide | D(b), TrapZero);
        if (isSigned && !isRest && (!isNumber || number == (wide ? ~0ull : 0xFFFFFFFFu))) {
            // The least number by -1. That is so if both b + 1 is 0 and a - 1 goes over.
            put(c, 0x3100041Fu | wide | N(b));
            put(c, JUMP_IF(NotEqual_) | 3u << 5);
            put(c, 0x7100041Fu | wide | N(a));
            trapIf(c, JUMP_IF(Overflow_), TrapOver);
        }
        int part = isRest ? 2 : to;
        putThree(c, (isSigned ? 0x1AC00C00u : 0x1AC00800u) | wide, part, a, b);
        if (isRest) put(c, 0x1B008000u | wide | M(b) | (uint32_t)a << 10 | N(part) | D(to));
        madeWhole(c, s->to, to);
        return;
    }
    }
    putThree(c, instruction | wide, to, a, b);
    madeWhole(c, s->to, to);
}

static void putOne(Coder *c, const Step *s) {
    Form form = forms[s->op];
    uint32_t wide = form.takes == I64 || form.makes == I64 ? WIDE : 0, isDouble = form.takes == F64 || form.makes == F64 ? 1u << 22 : 0, instruction = 0;
    int takesReal = isRealType(form.takes), makesReal = isRealType(form.makes);
    switch (s->op) {
    case OpZeros: case OpZeros64: instruction = 0x5AC01000u | wide; break;
    case OpLowZeros: case OpLowZeros64: { int a = whole(c, s->a, 0), to = wholeFor(c, s->to, 0); put(c, 0x5AC00000u | wide | N(a) | D(to)); put(c, 0x5AC01000u | wide | N(to) | D(to)); madeWhole(c, s->to, to); return; }
    case OpOnes: case OpOnes64: {
        int a = whole(c, s->a, 0), to = wholeFor(c, s->to, 0);
        put(c, (wide ? 0x9E670000u : 0x1E270000u) | N(a));
        put(c, 0x0E205800u);
        put(c, 0x0E31B800u);
        put(c, 0x1E260000u | D(to));
        madeWhole(c, s->to, to);
        return;
    }
    case OpSizeF: case OpSizeD: instruction = 0x1E20C000u | isDouble; break;
    case OpMinusF: case OpMinusD: instruction = 0x1E214000u | isDouble; break;
    case OpUpF: case OpUpD: instruction = 0x1E24C000u | isDouble; break;
    case OpDownF: case OpDownD: instruction = 0x1E254000u | isDouble; break;
    case OpCutF: case OpCutD: instruction = 0x1E25C000u | isDouble; break;
    case OpNearF: case OpNearD: instruction = 0x1E244000u | isDouble; break;
    case OpRootF: case OpRootD: instruction = 0x1E21C000u | isDouble; break;
    case OpWrap: case OpWidenU: instruction = 0x2A0003E0u; break;
    case OpWiden: case OpSign32In64: instruction = 0x93407C00u; break;
    case OpSign8: instruction = 0x13001C00u; break;
    case OpSign16: instruction = 0x13003C00u; break;
    case OpSign8In64: instruction = 0x93401C00u; break;
    case OpSign16In64: instruction = 0x93403C00u; break;
    case OpFloatOf: case OpFloatOf64: case OpDoubleOf: case OpDoubleOf64: instruction = 0x1E220000u | wide | isDouble; break;
    case OpFloatOfU: case OpFloatOfU64: case OpDoubleOfU: case OpDoubleOfU64: instruction = 0x1E230000u | wide | isDouble; break;
    case OpFloatOfD: instruction = 0x1E624000u; break;
    case OpDoubleOfF: instruction = 0x1E22C000u; break;
    case OpLimitF: case OpLimitD: case OpLimitF64: case OpLimitD64: instruction = 0x1E380000u | wide | isDouble; break;
    case OpLimitUF: case OpLimitUD: case OpLimitUF64: case OpLimitUD64: instruction = 0x1E390000u | wide | isDouble; break;
    case OpBitsOfF: { int from = real(c, s->a, 0), to = wholeFor(c, s->to, 0); put(c, 0x1E260000u | N(from) | D(to)); madeWhole(c, s->to, to); return; }
    case OpFloatOfBits: { int from = whole(c, s->a, 0), to = realFor(c, s->to, 0); put(c, 0x1E270000u | N(from) | D(to)); madeReal(c, s->to, to); return; }
    case OpBitsOfD: { int from = real(c, s->a, 0), to = wholeFor(c, s->to, 0); put(c, 0x9E660000u | N(from) | D(to)); madeWhole(c, s->to, to); return; }
    case OpDoubleOfBits: { int from = whole(c, s->a, 0), to = realFor(c, s->to, 0); put(c, 0x9E670000u | N(from) | D(to)); madeReal(c, s->to, to); return; }
    default: { // to a whole number that has to be there: from `least` on, or more than that, and less than `most`
        int isUnsigned = s->op == OpWholeUF || s->op == OpWholeUD || s->op == OpWholeUF64 || s->op == OpWholeUD64, isMore = isUnsigned || s->op == OpWholeD, from = real(c, s->a, 0), to = wholeFor(c, s->to, 0);
        double least = isUnsigned ? -1.0 : wide ? -9223372036854775808.0 : s->op == OpWholeD ? -2147483649.0 : -2147483648.0, most = wide ? isUnsigned ? 18446744073709551616.0 : 9223372036854775808.0 : isUnsigned ? 4294967296.0 : 2147483648.0;
        for (int isMost = 0; isMost < 2; isMost++) {
            Place bound = { 0 };
            if (isDouble) bound.f64 = isMost ? most : least; else bound.f32 = (float)(isMost ? most : least);
            putNumberOf(c, 1, bound.u64, isDouble ? WIDE : 0);
            put(c, (isDouble ? 0x9E670000u : 0x1E270000u) | N(1) | D(1));
            put(c, 0x1E202000u | isDouble | M(1) | N(from));
            trapIf(c, JUMP_IF(isMost ? NotMinus_ : isMore ? NotMore_ : Less_), TrapWhole);         // also if it is no number
        }
        put(c, (isUnsigned ? 0x1E390000u : 0x1E380000u) | wide | isDouble | N(from) | D(to));
        madeWhole(c, s->to, to);
        return;
    }
    }
    int from = takesReal ? real(c, s->a, 0) : whole(c, s->a, 0), to = makesReal ? realFor(c, s->to, 0) : wholeFor(c, s->to, 0);
    put(c, instruction | (instruction == 0x2A0003E0u ? M(from) : N(from)) | D(to));
    made_(c, s->to, to, makesReal);
}

static void putMemory(Coder *c) { // where it is may have changed
    if (!c->function->instance->memory) return;
    putNumber(c, Address, (uintptr_t)&c->function->instance->memory->bytes);
    put(c, 0xA9400000u | (uint32_t)MemorySize << 10 | N(Address) | D(MemoryBytes));
}
_Static_assert(offsetof(Memory, size) == offsetof(Memory, bytes) + 8, "both are fetched at once");

static uint64_t gone;           // of the visit below
static void addGone(Coder *c, int step, int place, int type, int isMade) { if (isMade) gone |= bitOf(c, place); else toFrame(c, place); }
static void addMade(Coder *c, int step, int place, int type, int isMade) { if (isMade) isInFrame(c, place); }
static void beforeCall(Coder *c, int step) { gone = 0; visit(c, step, addGone); leave(c, c->after[step] & ~gone); }
static void afterCall(Coder *c, int step) { // nothing is in registers any more
    c->absent = c->after[step] & ~gone;
    c->saved |= c->absent;
    c->base = -1;
    visit(c, step, addMade);
    c->absent &= c->after[step];
}

typedef struct { void *enter, *leave, *slowly; } Machine;
static const Machine *machine(void);
static int seldom(const Function *function, const Step *s, Place *p);
static int mayNotGoOn(const Function *function) { return mustStopScripts(function->context) ? TrapTime : TrapNone; }

static void putCall(Coder *c, int step) {
    const Step *s = &c->steps[step];
    int isDirect = s->op == OpCall, from = 0;
    const Function *own = c->function;
    if (!isDirect) from = whole(c, s->a, 0);
    beforeCall(c, step);
    if (isDirect) {
        const Function *aim = own->instance->functions[s->offset];
        putNumber(c, Base, (uintptr_t)aim);
        if (aim->instance == own->instance) put(c, 0xF9400000u | (uint32_t)(offsetof(Function, direct) / 8) << 10 | N(Base) | D(Address));
        else putNumber(c, Address, (uintptr_t)machine()->slowly);
    } else {
        putNumber(c, Address, (uintptr_t)own->instance->tables[s->extra]);
        put(c, 0xB9400000u | (uint32_t)(offsetof(Table, count) / 4) << 10 | N(Address) | D(1));
        put(c, 0xF9400000u | (uint32_t)(offsetof(Table, list) / 8) << 10 | N(Address) | D(2));
        putThree(c, 0x6B000000u, Zero, from, 1);
        trapIf(c, JUMP_IF(NotBelow_), TrapTable);
        put(c, 0xF8605800u | M(from) | N(2) | D(Base));
        trapIf(c, 0xB4000000u | D(Base), TrapNull);
        put(c, 0xF9400000u | (uint32_t)(offsetof(Function, type) / 8) << 10 | N(Base) | D(1));
        putNumber(c, 2, (uintptr_t)own->instance->module->types[s->offset]);
        putThree(c, 0xEB000000u, Zero, 1, 2);
        trapIf(c, JUMP_IF(NotEqual_), TrapOther);
        put(c, 0xF9400000u | (uint32_t)(offsetof(Function, instance) / 8) << 10 | N(Base) | D(1));
        putNumber(c, 2, (uintptr_t)own->instance);
        put(c, 0xF9400000u | (uint32_t)(offsetof(Function, direct) / 8) << 10 | N(Base) | D(Address));
        putNumber(c, 3, (uintptr_t)machine()->slowly);
        putThree(c, 0xEB000000u, Zero, 1, 2);
        put(c, 0x9A800000u | M(3) | N(Address) | D(Address));
    }
    if (s->to) putAdd(c, Frame, Frame, (uint32_t)s->to * 8, 0);
    put(c, 0xD63F0000u | N(Address));
    if (s->to) putAdd(c, Frame, Frame, (uint32_t)s->to * 8, 1);
    if (!isDirect || own->instance->functions[s->offset]->instance != own->instance) putMemory(c);
    afterCall(c, step);
}

static void putReturn(Coder *c, const Step *s) {
    int count = s->op == OpReturnOne ? 1 : s->b;
    putPlace(c, LoadPlace, 30, c->body->placeCount);        // where it returns to, which a result may be put over
    for (int index = 0; index < count; index++) {
        int place = s->a + index, home = c->homes[place], isFloat = home >= 0 && isReal(home);
        if (place == index && home < 0) continue;
        int from = isFloat ? real(c, place, 0) : whole(c, place, 0);
        putPlace(c, isFloat ? StoreReal : StorePlace, from, index);
    }
    put(c, 0xD65F03C0u);
}

static int putStep(Coder *c, int step) { // how many of them
    const Step *s = &c->steps[step];
    uint64_t needed = c->after[step];
    switch (forms[s->op].form) {
    case FormTwo: case FormTwoK: if ((s->op >= OpEqual64 && s->op <= OpNotLessDK)) return putComparison(c, step); putTwo(c, s); return 1;
    case FormCompare: case FormCompareK: return putComparison(c, step);
    case FormJump: { int condition = compare(c, s); bring(c, needed); aimAt(c, JUMP_IF(condition), s->target); return 1; }
    case FormJumpK:
        if (!s->small && (s->op == OpJumpEqualK || s->op == OpJumpOtherK)) { int a = whole(c, s->a, 0); bring(c, needed); aimAt(c, (s->op == OpJumpEqualK ? 0x34000000u : 0x35000000u) | D(a), s->target); return 1; }
        { int condition = compare(c, s); bring(c, needed); aimAt(c, JUMP_IF(condition), s->target); return 1; }
    case FormOne: if (s->op == OpIsZero64) return putComparison(c, step); putOne(c, s); return 1;
    case FormLoad: {
        int isInReal = c->homes[s->to] >= 0 && isReal(c->homes[s->to]);
        switch (s->op) {
        case OpLoad: case OpLoadF: putLoad(c, s, isInReal ? 0xBD400000u : 0xB9400000u, 4, isInReal); break;
        case OpLoad64: case OpLoadD: putLoad(c, s, isInReal ? 0xFD400000u : 0xF9400000u, 8, isInReal); break;
        case OpLoad8: putLoad(c, s, 0x39C00000u, 1, 0); break;
        case OpLoadU8: case OpLoadU8In64: putLoad(c, s, 0x39400000u, 1, 0); break;
        case OpLoad16: putLoad(c, s, 0x79C00000u, 2, 0); break;
        case OpLoadU16: case OpLoadU16In64: putLoad(c, s, 0x79400000u, 2, 0); break;
        case OpLoad8In64: putLoad(c, s, 0x39800000u, 1, 0); break;
        case OpLoad16In64: putLoad(c, s, 0x79800000u, 2, 0); break;
        case OpLoad32In64: putLoad(c, s, 0xB9800000u, 4, 0); break;
        default: putLoad(c, s, 0xB9400000u, 4, 0); break;
        }
        return 1;
    }
    case FormStore: {
        static const uint32_t ops[] = { 0xB9000000u, 0xF9000000u, 0xB9000000u, 0xF9000000u, 0x39000000u, 0x79000000u, 0x39000000u, 0x79000000u, 0xB9000000u };
        static const uint8_t sizes[] = { 4, 8, 4, 8, 1, 2, 1, 2, 4 };
        int which = s->op - OpStore, from = addressFor(c, s->a, s->offset, sizes[which]), isInReal = which < 4 && c->homes[s->b] >= 0 && isReal(c->homes[s->b]);
        int value = isInReal ? real(c, s->b, 0) : whole(c, s->b, 1);
        putReach(c, ops[which] | (isInReal ? 0x04000000u : 0), value, from, s->offset, sizes[which]);
        return 1;
    }
    default: break;
    }
    switch (s->op) {
    case OpMove: {
        int home = c->homes[s->a], isFloat = home >= 0 ? isReal(home) : c->homes[s->to] >= 0 && isReal(c->homes[s->to]);
        int to = isFloat ? realFor(c, s->to, 0) : wholeFor(c, s->to, 0), from = isFloat ? real(c, s->a, to) : whole(c, s->a, to);
        if (c->homes[s->to] < 0 || isReal(c->homes[s->to]) != isFloat) to = from; else if (to != from) put(c, isFloat ? 0x1E604000u | N(from) | D(to) : 0xAA0003E0u | M(from) | D(to));
        made_(c, s->to, to, isFloat);
        return 1;
    }
    case OpNumber: {
        int isFloat = c->homes[s->to] >= 0 && isReal(c->homes[s->to]);
        if (!s->k.u64 && (isFloat || c->homes[s->to] < 0)) { if (isFloat) { int to = realFor(c, s->to, 0); put(c, 0x9E6703E0u | D(to)); madeReal(c, s->to, to); } else madeWhole(c, s->to, Zero); return 1; }
        int to = wholeFor(c, s->to, 0);
        putNumber(c, to, s->k.u64);
        madeWhole(c, s->to, to);
        return 1;
    }
    case OpChoose: { int which = whole(c, (int)s->k.u32, 2); put(c, 0x7100001Fu | N(which)); putChoice(c, s, NotEqual_); return 1; }
    case OpJump: bring(c, needed); if (!(s->target == step + 1)) aimAt(c, JUMP, s->target); return 1;
    case OpJumpIf: case OpJumpIfNot: { int a = whole(c, s->a, 0); bring(c, needed); aimAt(c, (s->op == OpJumpIf ? 0x35000000u : 0x34000000u) | D(a), s->target); return 1; }
    case OpJumpTable: {
        int which = whole(c, s->a, 0);
        bring(c, needed);
        putNumberOf(c, 1, s->offset, 0);
        putThree(c, 0x6B000000u, Zero, which, 1);
        put(c, 0x1A800000u | M(1) | (uint32_t)Below_ << 12 | N(which) | D(2));
        put(c, 0x10000000u | 4u << 5 | D(Address));             // the table begins behind these
        put(c, 0xB8A05800u | M(2) | N(Address) | D(1));
        putThree(c, 0x8B000000u, Address, Address, 1);
        put(c, 0xD61F0000u | N(Address));
        for (uint32_t index = 0; index <= s->offset; index++) { aimAt(c, 0, s[1 + index].target); if (c->aimCount) c->aims[c->aimCount - 1].isShort = -(int)index - 1; }
        return 1;
    }
    case OpTick:
        put(c, 0x71000400u | N(TurnsLeft) | D(TurnsLeft));
        if (c->pauseCount == c->pauseRoom) {
            int room = c->pauseRoom ? c->pauseRoom * 2 : 32;
            Pause *grown = realloc(c->pauses, (size_t)room * sizeof *grown);
            if (!grown) { c->hasFailed = 1; return 1; }
            c->pauses = grown;
            c->pauseRoom = room;
        }
        c->pauses[c->pauseCount++] = (Pause){ c->count, step };
        put(c, JUMP_IF(Minus_));
        return 1;
    case OpReturn: case OpReturnOne: putReturn(c, s); return 1;
    case OpCall: case OpCallIn: putCall(c, step); return 1;
    case OpUnreachable: { int before = c->traps[TrapUnreachable]; c->traps[TrapUnreachable] = c->count; put(c, JUMP_IF(14) | (uint32_t)(before + 1) << 5); return 1; }
    case OpGetGlobal: {
        int isFloat = c->homes[s->to] >= 0 && isReal(c->homes[s->to]), to = isFloat ? realFor(c, s->to, 0) : wholeFor(c, s->to, 0);
        putNumber(c, Address, (uintptr_t)&c->function->instance->globals[s->offset]->value);
        put(c, (isFloat ? 0xFD400000u : 0xF9400000u) | N(Address) | D(to));
        made_(c, s->to, to, isFloat);
        return 1;
    }
    case OpSetGlobal: {
        int isFloat = c->homes[s->a] >= 0 && isReal(c->homes[s->a]), from = isFloat ? real(c, s->a, 0) : whole(c, s->a, 0);
        putNumber(c, Address, (uintptr_t)&c->function->instance->globals[s->offset]->value);
        put(c, (isFloat ? 0xFD000000u : 0xF9000000u) | N(Address) | D(from));
        return 1;
    }
    case OpIsNull: return putComparison(c, step);
    default:
        beforeCall(c, step);
        putNumber(c, 0, (uintptr_t)c->function);
        putNumber(c, 1, (uintptr_t)s);
        put(c, 0xAA0003E0u | M(Frame) | D(2));
        putCallOf(c, (const void *)seldom);
        trapIf(c, 0x35000000u, 0);          // it has said which
        if (s->op == OpMemoryGrow) putMemory(c);
        afterCall(c, step);
        return 1;
    }
}

// MARK: - Whole functions

static void *codeMemory(size_t size) {
#ifdef __APPLE__
    void *place = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    return place == MAP_FAILED ? NULL : place;
#else
    return malloc(size);
#endif
}
static void fillCode(void *place, const uint32_t *code, size_t size) {
#ifdef __APPLE__
    pthread_jit_write_protect_np(0);
    memcpy(place, code, size);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(place, size);
#else
    uint64_t kind;
    memcpy(place, code, size);
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(kind));
    uintptr_t dataLine = 4u << (kind >> 16 & 15), codeLine = 4u << (kind & 15), end = (uintptr_t)place + size;
    for (uintptr_t at = (uintptr_t)place & ~(dataLine - 1); at < end; at += dataLine) __asm__ volatile("dc cvau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t at = (uintptr_t)place & ~(codeLine - 1); at < end; at += codeLine) __asm__ volatile("ic ivau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish; isb" ::: "memory");
#endif
}
static void freeCode(WasmCode *code) {
#ifdef __APPLE__
    munmap(code->bytes, code->size);
#else
    free(code->bytes);
#endif
    free(code);
}

static int callFunction(JSContext *context, Wasm *wasm, Function *function, Place *places);
static int callSlowly(Function *function, Place *places) { return callFunction(function->context, wasmOf(function->context), function, places); }

// What all functions share: how C gets in (code, frame, end of all frames) and back out, with a trap's number in w0; and a call
// of what has no code or belongs to others, whose function is in x17.
static const Machine *machine(void) {
    static Machine parts;
    if (parts.enter) return &parts;
    Coder coder = { 0 }, *c = &coder;
    put(c, 0xA9B57BFDu);                                                                            // stp x29, x30, [sp, #-176]!
    for (int pair = 0; pair < 5; pair++) put(c, 0xA9010000u + ((uint32_t)pair << 16) | (uint32_t)(20 + pair * 2) << 10 | N(31) | D(19 + pair * 2));
    for (int pair = 0; pair < 4; pair++) put(c, 0x6D060000u + ((uint32_t)pair << 16) | (uint32_t)(9 + pair * 2) << 10 | N(31) | D(8 + pair * 2));
    put(c, 0xAA0003E0u | M(1) | D(Frame));
    put(c, 0xAA0003E0u | M(2) | D(FramesEnd));
    putNumber(c, TurnsLeft, TICKS);
    put(c, 0xD63F0000u | N(0));
    put(c, 0x52800000u);
    int leaves = c->count;
    for (int pair = 0; pair < 5; pair++) put(c, 0xA9410000u + ((uint32_t)pair << 16) | (uint32_t)(20 + pair * 2) << 10 | N(31) | D(19 + pair * 2));
    for (int pair = 0; pair < 4; pair++) put(c, 0x6D460000u + ((uint32_t)pair << 16) | (uint32_t)(9 + pair * 2) << 10 | N(31) | D(8 + pair * 2));
    put(c, 0xA8CB7BFDu);
    put(c, 0xD65F03C0u);
    int slowly = c->count;
    put(c, 0xA9BF7BF1u);                                                                            // stp x17, x30, [sp, #-16]!
    put(c, 0xAA0003E0u | M(Base) | D(0));
    put(c, 0xAA0003E0u | M(Frame) | D(1));
    putCallOf(c, (const void *)callSlowly);
    put(c, 0xA8C17BF1u);
    put(c, 0x34000000u | 2u << 5);
    put(c, JUMP | ((uint32_t)(leaves - c->count) & 0x3FFFFFF));
    put(c, 0xF9400000u | (uint32_t)(offsetof(Function, instance) / 8) << 10 | N(Base) | D(Address));
    put(c, 0xB4000000u | 4u << 5 | D(Address));
    put(c, 0xF9400000u | (uint32_t)(offsetof(Instance, memory) / 8) << 10 | N(Address) | D(Address));
    put(c, 0xB4000000u | 2u << 5 | D(Address));
    put(c, 0xA9400000u | (uint32_t)(offsetof(Memory, bytes) / 8) << 15 | (uint32_t)MemorySize << 10 | N(Address) | D(MemoryBytes));
    put(c, 0xD65F03C0u);
    uint32_t *place = c->hasFailed ? NULL : codeMemory((size_t)c->count * 4);
    if (place) { fillCode(place, c->out, (size_t)c->count * 4); parts.enter = place; parts.leave = place + leaves; parts.slowly = place + slowly; }
    free(c->out);
    return &parts;
}
static int enterCode(void *code, Place *places, Place *end) {
    int (*enter)(void *, Place *, Place *) = (int (*)(void *, Place *, Place *))(uintptr_t)machine()->enter;
    return enter(code, places, end);
}
static int enterLoop(const Function *function, int step, Place *places, Place *end) {
    const WasmCode *code = function->made;
    for (int index = 0; index < code->loopCount; index++) if (code->loops[index].step == step) return enterCode(code->bytes + code->loops[index].at, places, end);
    return TrapUnreachable;         // that cannot be
}

static void makeCode(Wasm *wasm, Function *function) { // or it stays without
    const Body *body = function->body;
    int count = body->count, frame = body->frame, arguments = function->type->argumentCount, isMade = 0;
    function->heat = INT32_MIN;
    if (frame > 4000 || count > LONGEST_CODE / 2 || !machine()->enter) return;
    Coder coder = { .function = function, .body = body, .steps = body->steps, .module = function->instance->module, .stepCount = count, .base = -1 }, *c = &coder;
    c->flags = calloc((size_t)count + 1, 1);
    c->places = calloc((size_t)count + 1, sizeof *c->places);
    c->homes = malloc((size_t)frame);
    c->wholes = calloc((size_t)frame, sizeof *c->wholes);
    c->floats = calloc((size_t)frame, sizeof *c->floats);
    c->after = calloc((size_t)count + 1, sizeof *c->after);
    for (int trap = 0; trap < 16; trap++) c->traps[trap] = -1;
    if (!c->flags || !c->places || !c->homes || !c->wholes || !c->floats || !c->after) goto done;
    for (int step = 0; step < count; step++) {
        const Step *s = &c->steps[step];
        if (hasWay(s->op)) c->flags[s->target] |= IsAim;
        if (s->op == OpJumpTable) for (uint32_t index = 0; index <= s->offset; index++) c->flags[step + 1 + (int)index] |= IsEntry;
    }
    if (!findHomes(c)) goto done;
    // For whoever comes from elsewhere, then for the functions of the same module.
    putMemory(c);
    int direct = c->count;
    uint32_t end = (uint32_t)frame * 8;
    putAdd(c, Address, Frame, end, 0);
    putThree(c, 0xEB000000u, Zero, Address, FramesEnd);
    trapIf(c, JUMP_IF(Above_), TrapDeep);
    putPlace(c, StorePlace, 30, body->placeCount);
    begin(c, 0);
    for (int place = 0; place < body->placeCount; place++) {
        int home = c->homes[place], isArgument = place < arguments;
        if (home < 0) { if (!isArgument && c->wholes[place] + c->floats[place]) putPlace(c, StorePlace, Zero, place); continue; }
        if (!(c->after[count] >> home & 1) || c->holders[home] != place) continue;
        if (isArgument) putPlace(c, isReal(home) ? LoadReal : LoadPlace, registers[home], place);
        else if (isReal(home)) put(c, 0x9E6703E0u | D(registers[home])); else put(c, 0xAA1F03E0u | D(registers[home]));
    }
    for (int step = 0; step < count && !c->hasFailed;) {
        if (c->flags[step] & IsAim) { if (step && !isEnd(c->steps[step - 1].op)) bring(c, c->after[step - 1]); begin(c, step); }
        c->places[step] = c->count;
        if (c->flags[step] & IsEntry) { step++; continue; }
        step += putStep(c, step);
    }
    // What is seldom gone through: loops that ask whether they may go on, and where the interpreter comes in.
    WasmCode *code = calloc(1, sizeof *code + (size_t)c->pauseCount * sizeof *code->loops);
    if (!code) goto done;
    code->loopCount = c->pauseCount;
    for (int index = 0; index < c->pauseCount && !c->hasFailed; index++) {
        int at = c->pauses[index].at, step = c->pauses[index].step;
        putWay(&c->out[at], c->count - at);
        begin(c, step);
        leave(c, c->after[step]);
        putNumber(c, 0, (uintptr_t)function);
        putCallOf(c, (const void *)mayNotGoOn);
        trapIf(c, 0x35000000u, 0);
        put(c, JUMP | 2);
        code->loops[index].step = step;
        code->loops[index].at = (uint32_t)c->count * 4;
        putPlace(c, StorePlace, 30, body->placeCount);          // the interpreter has not been where a function begins
        putNumber(c, TurnsLeft, TICKS);
        putMemory(c);
        c->absent = c->after[step];
        bring(c, c->after[step]);
        put(c, JUMP | ((uint32_t)(at + 1 - c->count) & 0x3FFFFFF));
    }
    for (int trap = 0; trap < 16 && !c->hasFailed; trap++) {
        if (c->traps[trap] < 0) continue;
        for (int at = c->traps[trap], next; at >= 0; at = next) { next = (int)(c->out[at] >> 5 & 0x7FFFF) - 1; putWay(&c->out[at], c->count - at); }
        if (trap) put(c, 0x52800000u | (uint32_t)trap << 5);
        putNumber(c, Address, (uintptr_t)machine()->leave);
        put(c, 0xD61F0000u | N(Address));
    }
    for (int index = 0; index < c->aimCount && !c->hasFailed; index++) {
        const Aim *aim = &c->aims[index];
        int way = c->places[aim->step] - aim->at;
        if (aim->isShort < 0) c->out[aim->at] = (uint32_t)(way - aim->isShort - 1) * 4;       // counted from the table's beginning
        else if (aim->isShort) putWay(&c->out[aim->at], way);
        else c->out[aim->at] |= (uint32_t)way & 0x3FFFFFF;
    }
    if (!c->hasFailed && c->count < LONGEST_CODE) { code->size = (size_t)c->count * 4; code->bytes = codeMemory(code->size); }
    if (code->bytes) {
        fillCode(code->bytes, c->out, code->size);
        code->next = wasm->code;
        wasm->code = function->made = code;
        function->direct = code->bytes + direct * 4;
        isMade = 1;
    }
    if (!isMade) free(code);
done:
    free(c->flags); free(c->places); free(c->homes); free(c->wholes); free(c->floats); free(c->after); free(c->out); free(c->aims); free(c->pauses);
}
