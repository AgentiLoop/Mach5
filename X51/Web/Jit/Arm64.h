// The JIT's translator: QuickJS's bytecode to instructions for 64-bit Arm, once through from the first to the last.
//
// What the bytecode has on its stack is known here as Entries: a value may still be in its variable, or in a register, or
// be known. Only what somebody else is to see is written to the stack. Every place a jump leads to begins with everything
// written. References are counted as in QuickJS: an entry on the stack or in a Pair of registers has one, the others have not.

// MARK: - Registers

// x19-x28 stay as they are for the whole function; x0-x4, x16, x17 and d0-d7 are for a moment; x5-x15 and d16-d23 hold values.
enum { Frame = 19, Context = 20, Stack = 21, Variables = 22, Arguments = 23, Closures = 24, Guesses = 25, Bytecode = 26, Runtime = 27, TagDouble = 28, Zero = 31 };
enum { FirstRegister = 5, LastRegister = 15, FirstDouble = 16, LastDouble = 23, None = 255 };
enum { Equal = 0, NotEqual = 1, CarrySet = 2, CarryClear = 3, Minus = 4, Overflow = 6, Higher = 8, LowerOrSame = 9, GreaterOrEqual = 10, Less = 11, Greater = 12, LessOrEqual = 13, Always = 14 };

// Kinds of an entry. Known: `value` with the tag in `reg`. Pooled: a constant of the function's.
enum { OnStack, Known, InVariable, Pooled, InRegister, InDouble, Pair };
// What is known of a value.
enum { Anything, Integer, Double, Boolean, Nothing, Object, OtherReference };

typedef struct { uint8_t kind, type, reg, reg2; int32_t value; } Entry;
typedef struct { uint8_t type, reg, isDouble, isCaptured, isInitialized; } VariableState;
typedef struct { uint32_t at, target; } Branch;             // an instruction, and the bytecode or the stop it leads to
typedef struct {                                            // away from the straight way
    uint8_t reason, opcode, resultLow, resultHigh, isCall;  // stops; or does the instruction by QuickJS's source and comes back
    uint32_t place, back;
    int depth, depthAfter;
    Entry *entries;
} Stop;

#define MOST_ON_STACK 200
#define MOST_VARIABLES 1000
#define MOST_INSTRUCTIONS 200000

typedef struct {
    JSRuntime *rt;
    JSFunctionBytecode *b;
    JitCode *jit;
    const uint8_t *code;
    uint32_t *out, count, capacity;
    Entry entries[MOST_ON_STACK + 8], before[MOST_ON_STACK + 8];    // now; and when the instruction began
    int depth, depthBefore, variableCount, stopHere, leaveHere;
    uint8_t uses[32], doubleUses[32], held[32], doubleHeld[32];     // held: by an instruction, for the case that it has to stop
    VariableState *variables;
    Branch *jumps, *stops;
    uint32_t jumpCount, jumpCapacity, stopCount, stopCapacity;
    Stop *aside;
    uint32_t asideCount, asideCapacity;
    uint32_t place, leaving, failing, freeing;      // the instruction being translated; and pieces of machine code all use
    int hasFailed, hasLoop, instructionCount;
} Translator;

static bool jitGrow(Translator *t, void *list, uint32_t count, uint32_t *capacity, size_t size)
{
    void **pointer = list, *moved;
    if (count < *capacity) return true;
    uint32_t wanted = *capacity ? *capacity * 2 : 64;
    moved = js_realloc_rt(t->rt, *pointer, wanted * size);
    if (!moved) { t->hasFailed = 1; return false; }
    *pointer = moved;
    *capacity = wanted;
    return true;
}

static void emit(Translator *t, uint32_t instruction)
{
    if (t->count >= MOST_INSTRUCTIONS) t->hasFailed = 1;
    if (!t->hasFailed && jitGrow(t, &t->out, t->count, &t->capacity, sizeof *t->out)) t->out[t->count++] = instruction;
}

// MARK: - Instructions

#define R3(d, n, m) ((uint32_t)(d) | (uint32_t)(n) << 5 | (uint32_t)(m) << 16)
static void emitConstant(Translator *t, int d, uint64_t value)
{
    int isFirst = 1;
    for (int part = 0; part < 4; part++) {
        uint32_t bits = (uint32_t)(value >> part * 16) & 0xFFFF;
        if (!bits && !(part == 3 && isFirst)) continue;
        emit(t, (isFirst ? 0xD2800000u : 0xF2800000u) | (uint32_t)part << 21 | bits << 5 | (uint32_t)d);
        isFirst = 0;
    }
}
static void emitCall(Translator *t, const void *function) { emitConstant(t, 16, (uintptr_t)function); emit(t, 0xD63F0000u | 16 << 5); }
static void emitMove(Translator *t, int d, int n) { if (d != n) emit(t, 0xAA0003E0u | (uint32_t)n << 16 | (uint32_t)d); }
static void emitMoveWord(Translator *t, int d, int n) { emit(t, 0x2A0003E0u | (uint32_t)n << 16 | (uint32_t)d); }
static void emitMoveDouble(Translator *t, int d, int n) { if (d != n) emit(t, 0x1E604000u | R3(d, n, 0)); }
// At a multiple of the size, up to 4095 times it.
static void emitLoad(Translator *t, int d, int n, size_t offset) { emit(t, 0xF9400000u | R3(d, n, 0) | (uint32_t)(offset / 8) << 10); }
static void emitStore(Translator *t, int d, int n, size_t offset) { emit(t, 0xF9000000u | R3(d, n, 0) | (uint32_t)(offset / 8) << 10); }
static void emitLoadWord(Translator *t, int d, int n, size_t offset) { emit(t, 0xB9400000u | R3(d, n, 0) | (uint32_t)(offset / 4) << 10); }
static void emitStoreWord(Translator *t, int d, int n, size_t offset) { emit(t, 0xB9000000u | R3(d, n, 0) | (uint32_t)(offset / 4) << 10); }
static void emitLoadHalf(Translator *t, int d, int n, size_t offset) { emit(t, 0x79400000u | R3(d, n, 0) | (uint32_t)(offset / 2) << 10); }
static void emitLoadByte(Translator *t, int d, int n, size_t offset) { emit(t, 0x39400000u | R3(d, n, 0) | (uint32_t)offset << 10); }
static void emitLoadDouble(Translator *t, int d, int n, size_t offset) { emit(t, 0xFD400000u | R3(d, n, 0) | (uint32_t)(offset / 8) << 10); }
static void emitStoreDouble(Translator *t, int d, int n, size_t offset) { emit(t, 0xFD000000u | R3(d, n, 0) | (uint32_t)(offset / 8) << 10); }
static void emitLoadTwo(Translator *t, int d, int d2, int n, size_t offset)
{
    if (offset <= 504) emit(t, 0xA9400000u | R3(d, n, 0) | (uint32_t)d2 << 10 | (uint32_t)(offset / 8) << 15);
    else { emitLoad(t, d, n, offset); emitLoad(t, d2, n, offset + 8); }        // d is not n
}
static void emitStoreTwo(Translator *t, int d, int d2, int n, size_t offset)
{
    if (offset <= 504) emit(t, 0xA9000000u | R3(d, n, 0) | (uint32_t)d2 << 10 | (uint32_t)(offset / 8) << 15);
    else { emitStore(t, d, n, offset); emitStore(t, d2, n, offset + 8); }
}
static void emitAddConstant(Translator *t, int d, int n, uint32_t value)
{
    if (value >> 12) { emit(t, 0x91400000u | R3(d, n, 0) | (value >> 12) << 10); n = d; }
    if (value & 4095 || d != n) emit(t, 0x91000000u | R3(d, n, 0) | (value & 4095) << 10);
}
static void emitCompareWord(Translator *t, int n, uint32_t value) { emit(t, 0x7100001Fu | (uint32_t)n << 5 | value << 10); }   // up to 4095
static void emitCompareWords(Translator *t, int n, int m) { emit(t, 0x6B00001Fu | R3(0, n, m)); }
static void emitSetIf(Translator *t, int d, int condition) { emit(t, 0x1A9F07E0u | (uint32_t)(condition ^ 1) << 12 | (uint32_t)d); }

static uint32_t emitHole(Translator *t) { emit(t, 0); return t->count - 1; }
static void fillBranch(Translator *t, uint32_t at, uint32_t instruction, uint32_t target)
{
    int32_t distance = (int32_t)(target - at);
    if (t->hasFailed) return;
    if ((instruction & 0x7C000000u) == 0x14000000u) t->out[at] = instruction | ((uint32_t)distance & 0x3FFFFFF);
    else if ((instruction & 0x7E000000u) == 0x36000000u) t->out[at] = instruction | ((uint32_t)distance & 0x3FFF) << 5;
    else t->out[at] = instruction | ((uint32_t)distance & 0x7FFFF) << 5;
}
#define BRANCH 0x14000000u
#define BRANCH_LINK 0x94000000u
#define BRANCH_IF(condition) (0x54000000u | (uint32_t)(condition))
#define BRANCH_ZERO(n) (0x34000000u | (uint32_t)(n))            // the lower half of it
#define BRANCH_NOT_ZERO(n) (0x35000000u | (uint32_t)(n))
#define BRANCH_NOT_NEGATIVE(n) (0xB6F80000u | (uint32_t)(n))    // all 64 bits
static void emitBranchBack(Translator *t, uint32_t instruction, uint32_t target) { uint32_t at = emitHole(t); fillBranch(t, at, instruction, target); }
static void fillHere(Translator *t, uint32_t at, uint32_t instruction) { fillBranch(t, at, instruction, t->count); }

// MARK: - References

#define COUNT_OFFSET ((int)offsetof(JSMallocBlockHeader, ref_count) - (int)offsetof(JSMallocBlockHeader, user_data))
static void emitCountWord(Translator *t, uint32_t instruction, int n) { emit(t, instruction | 4 | (uint32_t)n << 5 | ((uint32_t)COUNT_OFFSET & 511) << 12); }
static int isPlain(int type) { return type == Integer || type == Double || type == Boolean || type == Nothing; }

// One more, or one less, for the value in these registers, which are not x4; `low` is not x2.
static void emitHold(Translator *t, int low, int tag, int type)
{
    if (isPlain(type)) return;
    uint32_t over = type >= Object ? 0 : emitHole(t);
    emitCountWord(t, 0xB8400000u, low);
    emit(t, 0x11000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, low);
    if (type < Object) fillHere(t, over, BRANCH_NOT_NEGATIVE(tag));
}
static void emitRelease(Translator *t, int low, int tag, int type)
{
    if (isPlain(type)) return;
    uint32_t over = type >= Object ? 0 : emitHole(t), stillHeld;
    emitCountWord(t, 0xB8400000u, low);
    emit(t, 0x71000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, low);
    stillHeld = emitHole(t);
    emitMove(t, 2, tag);
    emitMove(t, 1, low);
    emitBranchBack(t, BRANCH_LINK, t->freeing);
    fillHere(t, stillHeld, BRANCH_IF(Greater));
    if (type < Object) fillHere(t, over, BRANCH_NOT_NEGATIVE(tag));
}

// MARK: - Entries

static int typeOfTag(int64_t tag)
{
    switch (tag) {
    case JS_TAG_INT: return Integer;
    case JS_TAG_BOOL: return Boolean;
    case JS_TAG_FLOAT64: return Double;
    case JS_TAG_NULL: case JS_TAG_UNDEFINED: return Nothing;
    case JS_TAG_OBJECT: return Object;
    default: return tag < 0 ? OtherReference : Anything;
    }
}
static void placeOfVariable(const Translator *t, int variable, int *base, size_t *offset)
{
    int isLocal = variable >= t->b->arg_count;
    *base = isLocal ? Variables : Arguments;
    *offset = sizeof(JSValue) * (size_t)(isLocal ? variable - t->b->arg_count : variable);
}
static void useOf(Translator *t, const Entry *entry, int change)
{
    if (entry->kind == InRegister || entry->kind == Pair) t->uses[entry->reg] += change;
    if (entry->kind == Pair) t->uses[entry->reg2] += change;
    if (entry->kind == InDouble) t->doubleUses[entry->reg] += change;
}
static void forgetRegister(Translator *t, VariableState *variable)
{
    if (variable->reg == None) return;
    if (variable->isDouble) t->doubleUses[variable->reg]--; else t->uses[variable->reg]--;
    variable->reg = None;
}
static void forgetRegisters(Translator *t) { for (int index = 0; index < t->variableCount; index++) forgetRegister(t, &t->variables[index]); }
// Somebody else has had a chance to change what variables hold.
static void forgetVariables(Translator *t, int all)
{
    for (int index = 0; index < t->variableCount; index++) {
        VariableState *variable = &t->variables[index];
        forgetRegister(t, variable);
        if (all || variable->isCaptured) variable->type = Anything, variable->isInitialized = 0;
    }
}

// Writes an entry to its place on the stack, with a reference.
static void emitWriteEntry(Translator *t, const Entry *entry, int index)
{
    size_t offset = sizeof(JSValue) * (size_t)index, from;
    int base;
    switch (entry->kind) {
    case OnStack: return;
    case Known:
        if (entry->value) emitConstant(t, 0, (uint32_t)entry->value);
        if (entry->reg) emitConstant(t, 1, entry->reg);
        emitStoreTwo(t, entry->value ? 0 : Zero, entry->reg ? 1 : Zero, Stack, offset);
        return;
    case InRegister:
        if (entry->type == Boolean) emitConstant(t, 1, JS_TAG_BOOL);
        emitStoreTwo(t, entry->reg, entry->type == Boolean ? 1 : Zero, Stack, offset);
        return;
    case InDouble:
        emitStoreDouble(t, entry->reg, Stack, offset);
        emitStore(t, TagDouble, Stack, offset + 8);
        return;
    case Pair:
        emitStoreTwo(t, entry->reg, entry->reg2, Stack, offset);
        return;
    case InVariable:
        placeOfVariable(t, entry->value, &base, &from);
        emitLoadTwo(t, 0, 1, base, from);
        break;
    default:
        emitConstant(t, 3, (uintptr_t)&t->b->cpool[entry->value]);
        emitLoadTwo(t, 0, 1, 3, 0);
        break;
    }
    emitHold(t, 0, 1, entry->type);
    emitStoreTwo(t, 0, 1, Stack, offset);
}
static void writeEntry(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    emitWriteEntry(t, entry, index);
    useOf(t, entry, -1);
    entry->kind = OnStack;
}
static void writeEntries(Translator *t, int count) { for (int index = 0; index < count; index++) writeEntry(t, index); }

static int takeRegister(Translator *t)
{
    for (int number = FirstRegister; number <= LastRegister; number++) if (!t->uses[number]) { t->uses[number] = 1; return number; }
    t->hasFailed = 1;       // freeRegisters has not been asked for enough
    return FirstRegister;
}
static int takeDouble(Translator *t)
{
    for (int number = FirstDouble; number <= LastDouble; number++) if (!t->doubleUses[number]) { t->doubleUses[number] = 1; return number; }
    t->hasFailed = 1;
    return FirstDouble;
}
static int countFree(const uint8_t *uses, int first, int last) { int count = 0; for (int number = first; number <= last; number++) count += !uses[number]; return count; }
// Before an instruction, so that nothing has to leave its register in the middle of it.
static void freeRegisters(Translator *t)
{
    if (countFree(t->uses, FirstRegister, LastRegister) >= 7 && countFree(t->doubleUses, FirstDouble, LastDouble) >= 4) return;
    forgetRegisters(t);
    for (int index = 0; index < t->depth && (countFree(t->uses, FirstRegister, LastRegister) < 7 || countFree(t->doubleUses, FirstDouble, LastDouble) < 4); index++) writeEntry(t, index);
}

// What the entries had when an instruction began must still be there if it stops, whatever they have become in it.
static void holdRegisters(Translator *t)
{
    memset(t->held, 0, sizeof t->held);
    memset(t->doubleHeld, 0, sizeof t->doubleHeld);
    for (int index = 0; index < t->depth; index++) {
        const Entry *entry = &t->entries[index];
        if (entry->kind == InRegister || entry->kind == Pair) t->held[entry->reg] = 1;
        if (entry->kind == Pair) t->held[entry->reg2] = 1;
        if (entry->kind == InDouble) t->doubleHeld[entry->reg] = 1;
    }
    for (int number = 0; number < 32; number++) { t->uses[number] += t->held[number]; t->doubleUses[number] += t->doubleHeld[number]; }
}
static void letGoOfRegisters(Translator *t) { for (int number = 0; number < 32; number++) { t->uses[number] -= t->held[number]; t->doubleUses[number] -= t->doubleHeld[number]; } }

static Entry *push(Translator *t, int kind, int type)
{
    Entry *entry = &t->entries[t->depth++];
    *entry = (Entry){ .kind = (uint8_t)kind, .type = (uint8_t)type };
    return entry;
}
static void pushKnown(Translator *t, int tag, int32_t value) { Entry *entry = push(t, Known, typeOfTag(tag)); entry->reg = (uint8_t)tag; entry->value = value; }
static void pushRegister(Translator *t, int type, int reg) { push(t, InRegister, type)->reg = (uint8_t)reg; }
static void pushDouble(Translator *t, int reg) { push(t, InDouble, Double)->reg = (uint8_t)reg; }
static void pushPair(Translator *t, int low, int high) { Entry *entry = push(t, Pair, Anything); entry->reg = (uint8_t)low; entry->reg2 = (uint8_t)high; }
static void pushVariable(Translator *t, int variable) { push(t, InVariable, t->variables[variable].type)->value = variable; }
// Its value has gone elsewhere, or needs no counting.
static void pop(Translator *t) { useOf(t, &t->entries[--t->depth], -1); }

// MARK: - Aside

static int newStop(Translator *t, int reason)
{
    if (!jitGrow(t, &t->aside, t->asideCount, &t->asideCapacity, sizeof *t->aside)) return 0;
    Stop *stop = &t->aside[t->asideCount];
    *stop = (Stop){ .reason = (uint8_t)reason, .place = t->place, .depth = t->depthBefore };
    stop->entries = js_malloc_rt(t->rt, sizeof(Entry) * (size_t)(t->depthBefore + 1));
    if (!stop->entries) { t->hasFailed = 1; return 0; }
    memcpy(stop->entries, t->before, sizeof(Entry) * (size_t)t->depthBefore);
    return (int)t->asideCount++;
}
// There is none if memory has run out; what is made then is thrown away.
static Stop *stopAt(Translator *t, int stop) { static Stop spare; return t->hasFailed || (uint32_t)stop >= t->asideCount ? &spare : &t->aside[stop]; }
static void branchTo(Translator *t, uint32_t instruction, int stop)
{
    if (!jitGrow(t, &t->stops, t->stopCount, &t->stopCapacity, sizeof *t->stops)) return;
    t->stops[t->stopCount++] = (Branch){ t->count, (uint32_t)stop };
    emit(t, instruction);
}
// If so, this is not what was expected: the interpreter does the instruction, from its beginning.
static void stopIf(Translator *t, uint32_t instruction)
{
    if (t->stopHere < 0) t->stopHere = newStop(t, StoppedByGuess);
    branchTo(t, instruction, t->stopHere);
}
static void jumpTo(Translator *t, uint32_t instruction, uint32_t place)
{
    if (!jitGrow(t, &t->jumps, t->jumpCount, &t->jumpCapacity, sizeof *t->jumps)) return;
    t->jumps[t->jumpCount++] = (Branch){ t->count, place };
    emit(t, instruction);
}
static void emitLeave(Translator *t, int reason, int depth, uint32_t place)
{
    emitConstant(t, 0, (uint64_t)reason);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
    emitAddConstant(t, 2, Bytecode, place);
    emitBranchBack(t, BRANCH, t->leaving);
}
// Machine code for the instruction by QuickJS's own source. Everything is on the stack.
static void emitCase(Translator *t, uint32_t place, int depth)
{
    int opcode = t->code[place];
    emitMove(t, 0, Frame);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
    emitAddConstant(t, 2, Bytecode, place);
    emitConstant(t, 3, (uint64_t)opcode);
    if (opcode == OP_get_field || opcode == OP_get_field2 || opcode == OP_put_field) {
        if (t->jit->ways[place] != WayQuickJS && JIT_KNOWS(opcode)) {
            emitAddConstant(t, 4, Guesses, place * 4);
            emitCall(t, (const void *)jitProperty);
            goto called;
        }
    }
    emitCall(t, (const void *)jitCases[opcode]);
called:
    emitBranchBack(t, BRANCH_NOT_ZERO(0), t->failing);
}

// This way of this instruction has been gone. Changes no flags.
static void emitReached(Translator *t, int opcode, int way)
{
#ifdef JIT_LEARN
    emitConstant(t, 16, (uintptr_t)&jitReached[opcode][way]);
    emitLoad(t, 17, 16, 0);
    emitAddConstant(t, 17, 17, 1);
    emitStore(t, 17, 16, 0);
#endif
}

// MARK: - Values

// The two halves of an entry; in x`low` and x`high`, unless it has registers.
static void readEntry(Translator *t, int index, int *low, int *high)
{
    const Entry *entry = &t->entries[index];
    size_t offset;
    int base;
    switch (entry->kind) {
    case OnStack: emitLoadTwo(t, *low, *high, Stack, sizeof(JSValue) * (size_t)index); return;
    case InVariable: placeOfVariable(t, entry->value, &base, &offset); emitLoadTwo(t, *low, *high, base, offset); return;
    case Pooled: emitConstant(t, 3, (uintptr_t)&t->b->cpool[entry->value]); emitLoadTwo(t, *low, *high, 3, 0); return;
    case Pair: *low = entry->reg; *high = entry->reg2; return;
    case Known: emitConstant(t, *low, (uint32_t)entry->value); emitConstant(t, *high, entry->reg); return;
    case InRegister: *low = entry->reg; emitConstant(t, *high, entry->type == Boolean ? JS_TAG_BOOL : JS_TAG_INT); return;
    default: emit(t, 0x9E660000u | R3(*low, entry->reg, 0)); *high = TagDouble; return;
    }
}
static int isOwned(const Entry *entry) { return (entry->kind == OnStack || entry->kind == Pair) && !isPlain(entry->type); }

// Off the stack, into registers: it can go to another place then.
static void liftEntry(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    size_t offset = sizeof(JSValue) * (size_t)index;
    if (entry->kind != OnStack) return;
    if (entry->type == Integer || entry->type == Boolean) { entry->kind = InRegister; entry->reg = (uint8_t)takeRegister(t); emitLoadWord(t, entry->reg, Stack, offset); }
    else if (entry->type == Double) { entry->kind = InDouble; entry->reg = (uint8_t)takeDouble(t); emitLoadDouble(t, entry->reg, Stack, offset); }
    else { entry->kind = Pair; entry->reg = (uint8_t)takeRegister(t); entry->reg2 = (uint8_t)takeRegister(t); emitLoadTwo(t, entry->reg, entry->reg2, Stack, offset); }
}
// The same once more, not from the stack itself.
static Entry anotherOf(Translator *t, int index)
{
    liftEntry(t, index);
    Entry entry = t->entries[index];
    useOf(t, &entry, 1);
    if (entry.kind == Pair) emitHold(t, entry.reg, entry.reg2, entry.type);
    return entry;
}

static void becomes(Translator *t, int index, int kind, int type, int reg)
{
    useOf(t, &t->entries[index], -1);
    t->entries[index] = (Entry){ .kind = (uint8_t)kind, .type = (uint8_t)type, .reg = (uint8_t)reg };
}

// The entry as an integer in a register. If it is none, that is a reason to stop.
static int integerOf(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    int variable = entry->kind == InVariable ? entry->value : -1, base = Stack, reg;
    size_t offset = sizeof(JSValue) * (size_t)index;
    if (entry->kind == InRegister && entry->type == Integer) return entry->reg;
    if (entry->type != Integer && entry->type != Anything) {
        stopIf(t, BRANCH);
        becomes(t, index, InRegister, Integer, reg = takeRegister(t));
        return reg;
    }
    if (variable >= 0) {
        VariableState *state = &t->variables[variable];
        if (state->reg != None && !state->isDouble && state->type == Integer) { t->uses[state->reg]++; becomes(t, index, InRegister, Integer, state->reg); return state->reg; }
        placeOfVariable(t, variable, &base, &offset);
    }
    reg = takeRegister(t);
    if (entry->kind == Known) emitConstant(t, reg, (uint32_t)entry->value);
    else if (entry->kind == Pair) { stopIf(t, BRANCH_NOT_ZERO(entry->reg2)); emitMoveWord(t, reg, entry->reg); }
    else if (entry->kind == Pooled) { stopIf(t, BRANCH); }
    else {
        if (entry->type != Integer) { emitLoad(t, 0, base, offset + 8); stopIf(t, BRANCH_NOT_ZERO(0)); }
        emitLoadWord(t, reg, base, offset);
        if (variable >= 0) {
            VariableState *state = &t->variables[variable];
            forgetRegister(t, state);
            state->type = Integer; state->isInitialized = 1; state->isDouble = 0;
            state->reg = (uint8_t)reg;
            t->uses[reg]++;
        }
    }
    becomes(t, index, InRegister, Integer, reg);
    return reg;
}

// The entry as a number with a fraction; an integer becomes one.
static int doubleOf(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    int variable = entry->kind == InVariable ? entry->value : -1, base = Stack, reg;
    size_t offset = sizeof(JSValue) * (size_t)index;
    if (entry->kind == InDouble) return entry->reg;
    if (entry->type == Integer) {
        if (entry->kind == Known) {
            double value = entry->value;
            uint64_t bits;
            memcpy(&bits, &value, 8);
            reg = takeDouble(t);
            emitConstant(t, 0, bits);
            emit(t, 0x9E670000u | R3(reg, 0, 0));
        } else {
            int from = integerOf(t, index);
            reg = takeDouble(t);
            emit(t, 0x1E620000u | R3(reg, from, 0));
        }
        becomes(t, index, InDouble, Double, reg);
        return reg;
    }
    if (entry->type != Double && entry->type != Anything) {
        stopIf(t, BRANCH);
        becomes(t, index, InDouble, Double, reg = takeDouble(t));
        return reg;
    }
    if (variable >= 0) {
        VariableState *state = &t->variables[variable];
        if (state->type == Double && state->reg != None) { t->doubleUses[state->reg]++; becomes(t, index, InDouble, Double, state->reg); return state->reg; }
        placeOfVariable(t, variable, &base, &offset);
    }
    reg = takeDouble(t);
    if (entry->kind == Pooled) {
        uint64_t bits;
        memcpy(&bits, &t->b->cpool[entry->value].u, 8);
        emitConstant(t, 0, bits);
        emit(t, 0x9E670000u | R3(reg, 0, 0));
    } else {
        int low = 1, high = 0;
        if (entry->kind == Pair) { low = entry->reg; high = entry->reg2; emit(t, 0x9E670000u | R3(reg, low, 0)); }
        else {
            emitLoadDouble(t, reg, base, offset);
            if (entry->type != Double) emitLoad(t, 0, base, offset + 8);
        }
        if (entry->type != Double) {
            emitCompareWord(t, high, JS_TAG_FLOAT64);
            uint32_t isDouble = emitHole(t);
            stopIf(t, BRANCH_NOT_ZERO(high));
            if (entry->kind != Pair) emit(t, 0x9E660000u | R3(low, reg, 0));
            emit(t, 0x1E620000u | R3(reg, low, 0));
            fillHere(t, isDouble, BRANCH_IF(Equal));
        } else if (variable >= 0) {
            VariableState *state = &t->variables[variable];
            state->isDouble = 1; state->isInitialized = 1;
            state->reg = (uint8_t)reg;
            t->doubleUses[reg]++;
        }
    }
    becomes(t, index, InDouble, Double, reg);
    return reg;
}

// What JavaScript's operators on bits see of a number.
static int bitsOf(Translator *t, int index)
{
    if (t->entries[index].type == Integer) return integerOf(t, index);
    int number = doubleOf(t, index), reg = takeRegister(t);
    emit(t, 0x9E780000u | R3(0, number, 0));    // towards zero, 64 bits; what does not fit becomes the largest there is
    emit(t, 0xAB00001Fu | R3(0, 0, 0));
    stopIf(t, BRANCH_IF(Overflow));
    emitMoveWord(t, reg, 0);
    becomes(t, index, InRegister, Integer, reg);
    return reg;
}

// Puts the last entry where `base` and `offset` say; what was there is given back. `was`: what is known of that. The entry
// stays, with a reference of its own, or is gone. base is no register for a moment but x16.
static void storeLast(Translator *t, int base, size_t offset, int was, int isKept)
{
    Entry *entry = &t->entries[t->depth - 1];
    int low = 2, high = 3;
    if (!isPlain(was)) emitLoadTwo(t, 0, 1, base, offset);
    if (entry->kind == InDouble) {
        emitStoreDouble(t, entry->reg, base, offset);
        if (was != Double) emitStore(t, TagDouble, base, offset + 8);
    } else if (entry->kind == InRegister) {
        emitStore(t, entry->reg, base, offset);
        if (was != entry->type) {
            if (entry->type == Boolean) emitConstant(t, 3, JS_TAG_BOOL);
            emitStore(t, entry->type == Boolean ? 3 : Zero, base, offset + 8);
        }
    } else {
        readEntry(t, t->depth - 1, &low, &high);
        if (isKept ? !isPlain(entry->type) : !isOwned(entry) && !isPlain(entry->type)) emitHold(t, low, high, entry->type);
        emitStoreTwo(t, low, high, base, offset);
    }
    if (!isKept) pop(t);
    if (!isPlain(was)) emitRelease(t, 0, 1, was);
}

static void setVariable(Translator *t, int variable, int isKept)
{
    VariableState *state = &t->variables[variable];
    Entry last = t->entries[t->depth - 1];
    int base;
    size_t offset;
    if (last.kind == InVariable && last.value == variable) { if (!isKept) pop(t); return; }
    for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InVariable && t->entries[index].value == variable) writeEntry(t, index);
    placeOfVariable(t, variable, &base, &offset);
    if (last.kind == InRegister || last.kind == InDouble) useOf(t, &last, 1);      // the variable has it, too
    storeLast(t, base, offset, state->type, isKept);
    forgetRegister(t, state);
    state->type = last.type;
    state->isInitialized = 1;
    if (last.kind == InRegister || last.kind == InDouble) { state->reg = last.reg; state->isDouble = last.kind == InDouble; }
}

// MARK: - Fast ways. Each says whether it could; if not, nothing has been written yet.

static int mayBeNumber(int type) { return type == Anything || type == Integer || type == Double; }

// Of the last two entries.
static int translateArithmetic(Translator *t, int opcode, int way)
{
    int left = t->depth - 2, right = t->depth - 1, a, b, to;
    int leftType = t->entries[left].type, rightType = t->entries[right].type;
    if (way == WayQuickJS || !mayBeNumber(leftType) || !mayBeNumber(rightType)) return 0;
    if (opcode == OP_mod || (opcode != OP_div && way == WayIntegers && leftType != Double && rightType != Double)) {
        const Entry *entry = &t->entries[right];
        int isKnown = entry->kind == Known, known = entry->value;
        if (opcode == OP_mod && (way != WayIntegers || leftType == Double || rightType == Double)) return 0;
        a = integerOf(t, left);
        if (isKnown && (opcode == OP_add || opcode == OP_sub) && known >= 0 && known < 4096) {
            to = takeRegister(t);
            emit(t, (opcode == OP_add ? 0x31000000u : 0x71000000u) | R3(to, a, 0) | (uint32_t)known << 10);
            stopIf(t, BRANCH_IF(Overflow));
        } else {
            b = integerOf(t, right);
            to = takeRegister(t);
            switch (opcode) {
            case OP_add: emit(t, 0x2B000000u | R3(to, a, b)); stopIf(t, BRANCH_IF(Overflow)); break;
            case OP_sub: emit(t, 0x6B000000u | R3(to, a, b)); stopIf(t, BRANCH_IF(Overflow)); break;
            case OP_mul:
                emit(t, 0x9B207C00u | R3(to, a, b));
                emit(t, 0xEB20C01Fu | R3(0, to, to));
                stopIf(t, BRANCH_IF(NotEqual));
                emitMoveWord(t, to, to);
                if (!(isKnown && known > 0)) {      // 0 times something negative is -0
                    uint32_t isSomething = emitHole(t);
                    emit(t, 0x2A000000u | R3(0, a, b));
                    emitCompareWord(t, 0, 0);
                    stopIf(t, BRANCH_IF(Less));
                    fillHere(t, isSomething, BRANCH_NOT_ZERO(to));
                }
                break;
            default:
                emitCompareWord(t, a, 0);
                stopIf(t, BRANCH_IF(Less));
                if (!(isKnown && known > 0)) { emitCompareWord(t, b, 0); stopIf(t, BRANCH_IF(LessOrEqual)); }
                emit(t, 0x1AC00800u | R3(0, a, b));
                emit(t, 0x1B008000u | R3(to, 0, b) | (uint32_t)a << 10);
                break;
            }
        }
        pop(t); pop(t);
        pushRegister(t, Integer, to);
        return 1;
    }
    a = doubleOf(t, left);
    b = doubleOf(t, right);
    to = takeDouble(t);
    emit(t, (opcode == OP_add ? 0x1E602800u : opcode == OP_sub ? 0x1E603800u : opcode == OP_mul ? 0x1E600800u : 0x1E601800u) | R3(to, a, b));
    pop(t); pop(t);
    pushDouble(t, to);
    return 1;
}

static int translateBits(Translator *t, int opcode, int way)
{
    int left = t->depth - 2, right = t->depth - 1, a, b, to;
    if (way == WayQuickJS || !mayBeNumber(t->entries[left].type) || !mayBeNumber(t->entries[right].type)) return 0;
    a = way == WayIntegers && t->entries[left].type != Double ? integerOf(t, left) : bitsOf(t, left);
    b = way == WayIntegers && t->entries[right].type != Double ? integerOf(t, right) : bitsOf(t, right);
    to = takeRegister(t);
    emit(t, (opcode == OP_and ? 0x0A000000u : opcode == OP_or ? 0x2A000000u : opcode == OP_xor ? 0x4A000000u : opcode == OP_shl ? 0x1AC02000u : opcode == OP_shr ? 0x1AC02400u : 0x1AC02800u) | R3(to, a, b));
    if (opcode == OP_shr) {
        if (way == WayIntegers) { emitCompareWord(t, to, 0); stopIf(t, BRANCH_IF(Less)); }
        else {
            int number = takeDouble(t);
            emit(t, 0x1E630000u | R3(number, to, 0));
            t->uses[to]--;
            pop(t); pop(t);
            pushDouble(t, number);
            return 1;
        }
    }
    pop(t); pop(t);
    pushRegister(t, Integer, to);
    return 1;
}

// Compares the last two entries; the condition that says yes, or -1.
static int translateComparison(Translator *t, int opcode, int way)
{
    int left = t->depth - 2, right = t->depth - 1, a, b, isWhole, order;
    int leftType = t->entries[left].type, rightType = t->entries[right].type;
    static const uint8_t whole[] = { Less, LessOrEqual, Greater, GreaterOrEqual, Equal, NotEqual }, fraction[] = { Minus, LowerOrSame, Greater, GreaterOrEqual, Equal, NotEqual };
    switch (opcode) {
    case OP_lt: order = 0; break;
    case OP_lte: order = 1; break;
    case OP_gt: order = 2; break;
    case OP_gte: order = 3; break;
    case OP_eq: case OP_strict_eq: order = 4; break;
    default: order = 5; break;
    }
    if (way == WayQuickJS || !mayBeNumber(leftType) || !mayBeNumber(rightType)) return -1;
    isWhole = way == WayIntegers && leftType != Double && rightType != Double;
    if (isWhole) {
        const Entry *entry = &t->entries[right];
        int isSmall = entry->kind == Known && entry->value >= 0 && entry->value < 4096, value = entry->value;
        a = integerOf(t, left);
        if (isSmall) emitCompareWord(t, a, (uint32_t)value);
        else { b = integerOf(t, right); emitCompareWords(t, a, b); }
    } else {
        a = doubleOf(t, left);
        b = doubleOf(t, right);
        emit(t, 0x1E602000u | R3(0, a, b));
    }
    pop(t); pop(t);
    return isWhole ? whole[order] : fraction[order];
}

// The object in an entry, in registers; whether it is one has been checked. Branches to `elsewhere` or stops.
static void objectOf(Translator *t, int index, int *low, int *high, int elsewhere)
{
    readEntry(t, index, low, high);
    if (t->entries[index].type == Object) return;
    emit(t, 0x3100041Fu | (uint32_t)*high << 5);       // is the tag -1?
    if (elsewhere >= 0) branchTo(t, BRANCH_IF(NotEqual), elsewhere); else stopIf(t, BRANCH_IF(NotEqual));
}

// A property where it was the last time.
static int translateProperty(Translator *t, int opcode, int way)
{
    int index = t->depth - (opcode == OP_put_field ? 2 : 1), low = takeRegister(t), high = takeRegister(t), lowTaken = low, highTaken = high, stop, isKept = opcode == OP_get_field2;
    uint32_t atom = get_u32(t->code + t->place + 1);
    int isObjectOwned;
    if (way == WayQuickJS || (t->entries[index].type != Anything && t->entries[index].type != Object)) { t->uses[low]--; t->uses[high]--; return 0; }
    // The long way comes back with nothing in registers.
    writeEntries(t, index);
    forgetVariables(t, 0);
    memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
    stop = newStop(t, StoppedHere);
    objectOf(t, index, &low, &high, stop);
    isObjectOwned = isOwned(&t->entries[index]);
    emitLoad(t, 0, low, offsetof(JSObject, shape));
    emitLoadWord(t, 1, Guesses, t->place * 4);
    emitLoadWord(t, 2, 0, offsetof(JSShape, prop_count));
    emitCompareWords(t, 1, 2);
    branchTo(t, BRANCH_IF(CarrySet), stop);
    emitLoadWord(t, 2, 0, offsetof(JSShape, prop_hash_mask));
    emit(t, 0x8B000800u | R3(0, 0, 2));                                 // + 4 times it
    emitAddConstant(t, 0, 0, offsetof(JSShape, hash_table) + 4);
    emit(t, 0xF8607800u | R3(2, 0, 1));                                 // the property's entry in the shape: 26 bits, its flags, its name
    if (opcode == OP_put_field) { emit(t, 0xD340FC00u | 26 << 16 | R3(2, 2, 0)); emitConstant(t, 3, (uint64_t)atom << 6 | JS_PROP_C_W_E); }
    else { emit(t, 0xD340FC00u | 30 << 16 | R3(2, 2, 0)); emitConstant(t, 3, (uint64_t)atom << 2); }
    emit(t, 0xEB00001Fu | R3(0, 2, 3));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoad(t, 16, low, offsetof(JSObject, prop));
    emit(t, 0x8B001000u | R3(16, 16, 1));                               // + 16 times it
    if (opcode == OP_put_field) {
        useOf(t, &t->entries[index], 1);
        storeLast(t, 16, 0, Anything, 0);
        if (isObjectOwned) emitRelease(t, low, high, Object);
        useOf(t, &t->entries[index], -1);
        pop(t);
        t->uses[lowTaken]--; t->uses[highTaken]--;
        stopAt(t, stop)->depthAfter = t->depth;
        stopAt(t, stop)->resultLow = None;
    } else {
        int resultLow = takeRegister(t), resultHigh = takeRegister(t);
        emitLoadTwo(t, resultLow, resultHigh, 16, 0);
        emitHold(t, resultLow, resultHigh, Anything);
        if (isKept) {
            // Under the result the object stays, on the stack in both ways.
            emitWriteEntry(t, &t->entries[index], index);
            useOf(t, &t->entries[index], -1);
            t->entries[index].kind = OnStack;
            t->entries[index].type = Anything;
        } else {
            if (isObjectOwned) emitRelease(t, low, high, Object);
            pop(t);
        }
        t->uses[lowTaken]--; t->uses[highTaken]--;
        pushPair(t, resultLow, resultHigh);
        stopAt(t, stop)->depthAfter = t->depth;
        stopAt(t, stop)->resultLow = (uint8_t)resultLow;
        stopAt(t, stop)->resultHigh = (uint8_t)resultHigh;
    }
    stopAt(t, stop)->isCall = 1;
    emitReached(t, opcode, way);        // the long way comes back behind this
    stopAt(t, stop)->back = t->count;
    return 1;
}

// The place in an array an entry says.
static int indexOf(Translator *t, int index)
{
    if (t->entries[index].type != Double) return integerOf(t, index);
    int number = doubleOf(t, index), reg = takeRegister(t);
    emit(t, 0x1E780000u | R3(reg, number, 0));
    emit(t, 0x1E620000u | R3(0, reg, 0));
    emit(t, 0x1E602000u | R3(0, 0, number));
    stopIf(t, BRANCH_IF(NotEqual));
    becomes(t, index, InRegister, Integer, reg);
    return reg;
}

static int translateElement(Translator *t, int opcode, int way)
{
    int isPut = opcode == OP_put_array_el, index = t->depth - (isPut ? 3 : 2), class = way ? way : JS_CLASS_ARRAY, at, low, high, lowTaken, highTaken, isObjectOwned, value = 0;
    if (way == WayQuickJS || (t->entries[index].type != Anything && t->entries[index].type != Object) || !mayBeNumber(t->entries[index + 1].type)) return 0;
    if (way && (class == JS_CLASS_BIG_INT64_ARRAY || class == JS_CLASS_BIG_UINT64_ARRAY || class == JS_CLASS_FLOAT16_ARRAY || (class == JS_CLASS_UINT32_ARRAY && !isPut) || (class == JS_CLASS_UINT8C_ARRAY && isPut))) return 0;
    if (way && isPut && !mayBeNumber(t->entries[index + 2].type)) return 0;
    low = lowTaken = takeRegister(t);
    high = highTaken = takeRegister(t);
    at = indexOf(t, index + 1);
    if (way && isPut) value = class == JS_CLASS_FLOAT32_ARRAY || class == JS_CLASS_FLOAT64_ARRAY ? doubleOf(t, index + 2) : bitsOf(t, index + 2);
    objectOf(t, index, &low, &high, -1);
    isObjectOwned = isOwned(&t->entries[index]);
    emitLoadHalf(t, 0, low, offsetof(JSObject, class_id));
    emitCompareWord(t, 0, (uint32_t)class);
    stopIf(t, BRANCH_IF(NotEqual));
    emitLoadWord(t, 0, low, offsetof(JSObject, u.array.count));
    emitCompareWords(t, at, 0);
    stopIf(t, BRANCH_IF(CarrySet));
    if (way && isPut) {
        emitLoad(t, 0, low, offsetof(JSObject, u.array.u1.typed_array));
        emitLoad(t, 0, 0, offsetof(JSTypedArray, buffer));
        emitLoad(t, 0, 0, offsetof(JSObject, u.array_buffer));
        emitLoadByte(t, 0, 0, offsetof(JSArrayBuffer, immutable));
        stopIf(t, BRANCH_NOT_ZERO(0));
    }
    emitLoad(t, 16, low, offsetof(JSObject, u.array.u.values));
    if (!way) {
        emit(t, 0x8B001000u | R3(16, 16, at));
        if (isPut) {
            useOf(t, &t->entries[index], 1);
            storeLast(t, 16, 0, Anything, 0);
            if (isObjectOwned) emitRelease(t, low, high, Object);
            useOf(t, &t->entries[index], -1);
            pop(t); pop(t);
        } else {
            int resultLow = takeRegister(t), resultHigh = takeRegister(t);
            emitLoadTwo(t, resultLow, resultHigh, 16, 0);
            emitHold(t, resultLow, resultHigh, Anything);
            pop(t);
            if (opcode == OP_get_array_el) { if (isObjectOwned) emitRelease(t, low, high, Object); pop(t); }
            pushPair(t, resultLow, resultHigh);
        }
        t->uses[lowTaken]--; t->uses[highTaken]--;
        return 1;
    }
    if (isPut) {
        switch (class) {
        case JS_CLASS_INT8_ARRAY: case JS_CLASS_UINT8_ARRAY: emit(t, 0x38206800u | R3(value, 16, at)); break;
        case JS_CLASS_INT16_ARRAY: case JS_CLASS_UINT16_ARRAY: emit(t, 0x78207800u | R3(value, 16, at)); break;
        case JS_CLASS_INT32_ARRAY: case JS_CLASS_UINT32_ARRAY: emit(t, 0xB8207800u | R3(value, 16, at)); break;
        case JS_CLASS_FLOAT32_ARRAY: emit(t, 0x1E624000u | R3(0, value, 0)); emit(t, 0xBC207800u | R3(0, 16, at)); break;
        default: emit(t, 0xFC207800u | R3(value, 16, at)); break;
        }
        pop(t); pop(t);
        if (isObjectOwned) emitRelease(t, low, high, Object);
        pop(t);
        t->uses[lowTaken]--; t->uses[highTaken]--;
        return 1;
    }
    int isWhole = class != JS_CLASS_FLOAT32_ARRAY && class != JS_CLASS_FLOAT64_ARRAY, to = isWhole ? takeRegister(t) : takeDouble(t);
    switch (class) {
    case JS_CLASS_INT8_ARRAY: emit(t, 0x38E06800u | R3(to, 16, at)); break;
    case JS_CLASS_UINT8_ARRAY: case JS_CLASS_UINT8C_ARRAY: emit(t, 0x38606800u | R3(to, 16, at)); break;
    case JS_CLASS_INT16_ARRAY: emit(t, 0x78E07800u | R3(to, 16, at)); break;
    case JS_CLASS_UINT16_ARRAY: emit(t, 0x78607800u | R3(to, 16, at)); break;
    case JS_CLASS_INT32_ARRAY: emit(t, 0xB8607800u | R3(to, 16, at)); break;
    case JS_CLASS_FLOAT32_ARRAY: emit(t, 0xBC607800u | R3(to, 16, at)); emit(t, 0x1E22C000u | R3(to, to, 0)); break;
    default: emit(t, 0xFC607800u | R3(to, 16, at)); break;
    }
    pop(t);
    if (opcode == OP_get_array_el) { if (isObjectOwned) emitRelease(t, low, high, Object); pop(t); }
    t->uses[lowTaken]--; t->uses[highTaken]--;
    if (isWhole) pushRegister(t, Integer, to); else pushDouble(t, to);
    return 1;
}

static int translateLength(Translator *t, int way)
{
    int index = t->depth - 1, low, high, lowTaken, highTaken, to;
    if (way != 0 || (t->entries[index].type != Anything && t->entries[index].type != Object)) return 0;
    low = lowTaken = takeRegister(t);
    high = highTaken = takeRegister(t);
    objectOf(t, index, &low, &high, -1);
    emitLoadHalf(t, 0, low, offsetof(JSObject, class_id));
    emitCompareWord(t, 0, JS_CLASS_ARRAY);
    stopIf(t, BRANCH_IF(NotEqual));
    emitLoad(t, 0, low, offsetof(JSObject, prop));      // an array's first property is its length
    emitLoad(t, 1, 0, 8);
    stopIf(t, BRANCH_NOT_ZERO(1));
    to = takeRegister(t);
    emitLoadWord(t, to, 0, 0);
    if (isOwned(&t->entries[index])) emitRelease(t, low, high, Object);
    pop(t);
    t->uses[lowTaken]--; t->uses[highTaken]--;
    pushRegister(t, Integer, to);
    return 1;
}

// A variable of the function around this one.
static void translateClosure(Translator *t, int number, int isChecked, int isPut, int isKept)
{
    int base = 16;
    emitLoad(t, 16, Closures, sizeof(JSVarRef *) * (size_t)number);
    emitLoad(t, 16, 16, offsetof(JSVarRef, pvalue));
    if (isPut) {
        if (isChecked) { emitLoad(t, 0, 16, 8); emitCompareWord(t, 0, JS_TAG_UNINITIALIZED); stopIf(t, BRANCH_IF(Equal)); }
        storeLast(t, base, 0, Anything, isKept);
        return;
    }
    int low = takeRegister(t), high = takeRegister(t);
    emitLoadTwo(t, low, high, 16, 0);
    if (isChecked) { emitCompareWord(t, high, JS_TAG_UNINITIALIZED); stopIf(t, BRANCH_IF(Equal)); }
    emitHold(t, low, high, Anything);
    pushPair(t, low, high);
}

// Is the last entry null, undefined?
static void translateIsNothing(Translator *t, int opcode)
{
    int index = t->depth - 1, low = 0, high = 1, to = takeRegister(t);
    readEntry(t, index, &low, &high);
    if (opcode == OP_is_undefined_or_null) {
        emit(t, 0x51000800u | R3(2, high, 0));          // null and undefined are 2 and 3
        emitCompareWord(t, 2, 1);
        emitSetIf(t, to, LowerOrSame);
    } else {
        emitCompareWord(t, high, opcode == OP_is_null ? JS_TAG_NULL : JS_TAG_UNDEFINED);
        emitSetIf(t, to, Equal);
    }
    if (isOwned(&t->entries[index])) emitRelease(t, low, high, t->entries[index].type);
    pop(t);
    pushRegister(t, Boolean, to);
}

// MARK: - Jumps

// Interpreters are asked now and then whether they are to stop; so is this, wherever it goes back.
static void emitAsk(Translator *t)
{
    if (t->leaveHere < 0) t->leaveHere = newStop(t, StoppedHere);
    emitLoadWord(t, 0, Context, offsetof(JSContext, interrupt_counter));
    emit(t, 0x71000400u | R3(0, 0, 0));
    emitStoreWord(t, 0, Context, offsetof(JSContext, interrupt_counter));
    branchTo(t, BRANCH_IF(LessOrEqual), t->leaveHere);
}

static uint32_t jumpTarget(const uint8_t *code, uint32_t place)
{
    switch (code[place]) {
    case OP_goto8: case OP_if_true8: case OP_if_false8: return place + 1 + (uint32_t)(int8_t)code[place + 1];
    case OP_goto16: return place + 1 + (uint32_t)(int16_t)get_u16(code + place + 1);
    default: return place + 1 + get_u32(code + place + 1);
    }
}
static int isCondition(int opcode) { return opcode == OP_if_true || opcode == OP_if_false || opcode == OP_if_true8 || opcode == OP_if_false8; }
static int jumpsIfTrue(int opcode) { return opcode == OP_if_true || opcode == OP_if_true8; }

static void translateCondition(Translator *t, int opcode, uint32_t target, int way)
{
    Entry *entry = &t->entries[t->depth - 1];
    int ifTrue = jumpsIfTrue(opcode), reg;
    if (entry->type == Integer || entry->type == Boolean || entry->type == Nothing) {
        if (entry->kind == Known) {
            int isTrue = entry->type != Nothing && entry->value != 0;
            pop(t);
            writeEntries(t, t->depth);
            if (isTrue == ifTrue) jumpTo(t, BRANCH, target);
            return;
        }
        liftEntry(t, t->depth - 1);
        if (entry->type == Integer) reg = integerOf(t, t->depth - 1);
        else if (entry->kind == InRegister) reg = entry->reg;
        else { int low = 0, high = 1; readEntry(t, t->depth - 1, &low, &high); reg = takeRegister(t); emitMoveWord(t, reg, low); becomes(t, t->depth - 1, InRegister, Integer, reg); }
        writeEntries(t, t->depth - 1);
        jumpTo(t, ifTrue ? BRANCH_NOT_ZERO(reg) : BRANCH_ZERO(reg), target);
        pop(t);
        return;
    }
    if (entry->type == Double) {
        reg = doubleOf(t, t->depth - 1);
        writeEntries(t, t->depth - 1);
        emit(t, 0x1E602008u | (uint32_t)reg << 5);
        jumpTo(t, BRANCH_IF(ifTrue ? Minus : Equal), target);
        jumpTo(t, BRANCH_IF(ifTrue ? Greater : Overflow), target);
        pop(t);
        return;
    }
    if (way == 0 && entry->type == Anything) {
        int low = 0, high = 1;
        readEntry(t, t->depth - 1, &low, &high);
        emitCompareWord(t, high, JS_TAG_UNDEFINED);
        stopIf(t, BRANCH_IF(Higher));
        reg = takeRegister(t);
        emitMoveWord(t, reg, low);
        writeEntries(t, t->depth - 1);
        jumpTo(t, ifTrue ? BRANCH_NOT_ZERO(reg) : BRANCH_ZERO(reg), target);
        t->uses[reg]--;
        pop(t);
        return;
    }
    writeEntries(t, t->depth);
    forgetVariables(t, 0);
    emitMove(t, 0, Context);
    emitLoadTwo(t, 1, 2, Stack, sizeof(JSValue) * (size_t)(t->depth - 1));
    emitCall(t, (const void *)JS_ToBoolFree);
    t->depth--;
    jumpTo(t, ifTrue ? BRANCH_NOT_ZERO(0) : BRANCH_ZERO(0), target);
}

// MARK: - One instruction

static void translateCase(Translator *t, uint32_t place, int size)
{
    int opcode = t->code[place], format = short_opcode_info(opcode).fmt, takes = short_opcode_info(opcode).n_pop, gives = short_opcode_info(opcode).n_push, touchesVariables;
    if (format == OP_FMT_npop || format == OP_FMT_npop_u16) takes += get_u16(t->code + place + 1);
    if (format == OP_FMT_npopx) takes += opcode - OP_call0;
    touchesVariables = format == OP_FMT_loc || format == OP_FMT_loc8 || format == OP_FMT_arg || format == OP_FMT_none_loc || format == OP_FMT_none_arg || format == OP_FMT_atom_u16;
    writeEntries(t, t->depth);
    forgetVariables(t, touchesVariables);
    emitCase(t, place, t->depth);
    emitReached(t, opcode, WayQuickJS);
    t->depth -= takes;
    for (int index = 0; index < gives; index++) push(t, OnStack, Anything);
}

static int translateFast(Translator *t, uint32_t place, int opcode, int way)
{
    const uint8_t *operand = t->code + place + 1;
    int arguments = t->b->arg_count, last = t->depth - 1;
    Entry a, b, c;
    switch (opcode) {
    case OP_push_i32: pushKnown(t, JS_TAG_INT, (int32_t)get_u32(operand)); return 1;
    case OP_push_i16: pushKnown(t, JS_TAG_INT, get_i16(operand)); return 1;
    case OP_push_i8: pushKnown(t, JS_TAG_INT, get_i8(operand)); return 1;
    case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2: case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7:
        pushKnown(t, JS_TAG_INT, opcode - OP_push_0); return 1;
    case OP_undefined: pushKnown(t, JS_TAG_UNDEFINED, 0); return 1;
    case OP_null: pushKnown(t, JS_TAG_NULL, 0); return 1;
    case OP_push_false: pushKnown(t, JS_TAG_BOOL, 0); return 1;
    case OP_push_true: pushKnown(t, JS_TAG_BOOL, 1); return 1;
    case OP_push_const: case OP_push_const8: {
        int number = opcode == OP_push_const ? (int)get_u32(operand) : operand[0];
        push(t, Pooled, typeOfTag(t->b->cpool[number].tag))->value = number;
        return 1;
    }

    case OP_get_loc: pushVariable(t, arguments + get_u16(operand)); return 1;
    case OP_get_loc8: pushVariable(t, arguments + operand[0]); return 1;
    case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: pushVariable(t, arguments + opcode - OP_get_loc0); return 1;
    case OP_get_loc0_loc1: pushVariable(t, arguments); pushVariable(t, arguments + 1); return 1;
    case OP_put_loc: setVariable(t, arguments + get_u16(operand), 0); return 1;
    case OP_put_loc8: setVariable(t, arguments + operand[0], 0); return 1;
    case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: setVariable(t, arguments + opcode - OP_put_loc0, 0); return 1;
    case OP_set_loc: setVariable(t, arguments + get_u16(operand), 1); return 1;
    case OP_set_loc8: setVariable(t, arguments + operand[0], 1); return 1;
    case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3: setVariable(t, arguments + opcode - OP_set_loc0, 1); return 1;
    case OP_get_arg: if (get_u16(operand) >= arguments) return 0; pushVariable(t, get_u16(operand)); return 1;
    case OP_put_arg: if (get_u16(operand) >= arguments) return 0; setVariable(t, get_u16(operand), 0); return 1;
    case OP_set_arg: if (get_u16(operand) >= arguments) return 0; setVariable(t, get_u16(operand), 1); return 1;
    case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3: if (opcode - OP_get_arg0 >= arguments) return 0; pushVariable(t, opcode - OP_get_arg0); return 1;
    case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: if (opcode - OP_put_arg0 >= arguments) return 0; setVariable(t, opcode - OP_put_arg0, 0); return 1;
    case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3: if (opcode - OP_set_arg0 >= arguments) return 0; setVariable(t, opcode - OP_set_arg0, 1); return 1;
    case OP_get_loc_check: case OP_put_loc_check: {
        int variable = arguments + get_u16(operand), base;
        size_t offset;
        if (!t->variables[variable].isInitialized) {
            placeOfVariable(t, variable, &base, &offset);
            emitLoad(t, 0, base, offset + 8);
            emitCompareWord(t, 0, JS_TAG_UNINITIALIZED);
            stopIf(t, BRANCH_IF(Equal));
            t->variables[variable].isInitialized = 1;
        }
        if (opcode == OP_get_loc_check) pushVariable(t, variable); else setVariable(t, variable, 0);
        return 1;
    }
    case OP_get_var_ref: translateClosure(t, get_u16(operand), 0, 0, 0); return 1;
    case OP_get_var_ref0: case OP_get_var_ref1: case OP_get_var_ref2: case OP_get_var_ref3: translateClosure(t, opcode - OP_get_var_ref0, 0, 0, 0); return 1;
    case OP_get_var_ref_check: translateClosure(t, get_u16(operand), 1, 0, 0); return 1;
    case OP_put_var_ref: translateClosure(t, get_u16(operand), 0, 1, 0); return 1;
    case OP_put_var_ref0: case OP_put_var_ref1: case OP_put_var_ref2: case OP_put_var_ref3: translateClosure(t, opcode - OP_put_var_ref0, 0, 1, 0); return 1;
    case OP_put_var_ref_check: translateClosure(t, get_u16(operand), 1, 1, 0); return 1;
    case OP_set_var_ref: translateClosure(t, get_u16(operand), 0, 1, 1); return 1;
    case OP_set_var_ref0: case OP_set_var_ref1: case OP_set_var_ref2: case OP_set_var_ref3: translateClosure(t, opcode - OP_set_var_ref0, 0, 1, 1); return 1;

    case OP_drop:
        if (isOwned(&t->entries[last])) { int low = 0, high = 1; readEntry(t, last, &low, &high); emitRelease(t, low, high, t->entries[last].type); }
        pop(t);
        return 1;
    case OP_dup: a = anotherOf(t, last); t->entries[t->depth++] = a; return 1;
    case OP_swap: liftEntry(t, last); liftEntry(t, last - 1); a = t->entries[last]; t->entries[last] = t->entries[last - 1]; t->entries[last - 1] = a; return 1;
    case OP_nip:
        liftEntry(t, last);
        if (isOwned(&t->entries[last - 1])) { int low = 0, high = 1; readEntry(t, last - 1, &low, &high); emitRelease(t, low, high, t->entries[last - 1].type); }
        useOf(t, &t->entries[last - 1], -1);
        t->entries[last - 1] = t->entries[last];
        t->depth--;
        return 1;
    case OP_insert2:        // obj a -> a obj a
        liftEntry(t, last - 1); a = anotherOf(t, last); b = t->entries[last - 1];
        t->entries[last + 1] = t->entries[last]; t->entries[last] = b; t->entries[last - 1] = a; t->depth++;
        return 1;
    case OP_insert3:        // obj prop a -> a obj prop a
        liftEntry(t, last - 2); liftEntry(t, last - 1); a = anotherOf(t, last); b = t->entries[last - 1]; c = t->entries[last - 2];
        t->entries[last + 1] = t->entries[last]; t->entries[last] = b; t->entries[last - 1] = c; t->entries[last - 2] = a; t->depth++;
        return 1;
    case OP_perm3:          // obj a b -> a obj b
        liftEntry(t, last - 1); liftEntry(t, last - 2); a = t->entries[last - 1]; t->entries[last - 1] = t->entries[last - 2]; t->entries[last - 2] = a;
        return 1;
    case OP_rot3l:          // x a b -> a b x
        liftEntry(t, last - 2); liftEntry(t, last - 1); liftEntry(t, last); a = t->entries[last - 2];
        t->entries[last - 2] = t->entries[last - 1]; t->entries[last - 1] = t->entries[last]; t->entries[last] = a;
        return 1;

    case OP_add: case OP_sub: case OP_mul: case OP_div: case OP_mod: return translateArithmetic(t, opcode, way);
    case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar: case OP_shr: return translateBits(t, opcode, way);
    case OP_inc: case OP_dec: case OP_post_inc: case OP_post_dec:
        if (way == WayQuickJS || !mayBeNumber(t->entries[last].type)) return 0;
        if (opcode == OP_post_inc || opcode == OP_post_dec) {
            if (way == WayIntegers && t->entries[last].type != Double) integerOf(t, last); else doubleOf(t, last);
            a = anotherOf(t, last);
            t->entries[t->depth++] = a;
        }
        pushKnown(t, JS_TAG_INT, 1);
        return translateArithmetic(t, opcode == OP_inc || opcode == OP_post_inc ? OP_add : OP_sub, way);
    case OP_inc_loc: case OP_dec_loc:
        if (way == WayQuickJS || !mayBeNumber(t->variables[arguments + operand[0]].type)) return 0;
        pushVariable(t, arguments + operand[0]);
        pushKnown(t, JS_TAG_INT, 1);
        translateArithmetic(t, opcode == OP_inc_loc ? OP_add : OP_sub, way);
        setVariable(t, arguments + operand[0], 0);
        return 1;
    case OP_add_loc:
        if (way == WayQuickJS || !mayBeNumber(t->variables[arguments + operand[0]].type) || !mayBeNumber(t->entries[last].type)) return 0;
        liftEntry(t, last);
        a = t->entries[last];
        t->depth--;
        pushVariable(t, arguments + operand[0]);
        t->entries[t->depth++] = a;
        translateArithmetic(t, OP_add, way);
        setVariable(t, arguments + operand[0], 0);
        return 1;
    case OP_neg:
        if (way == WayQuickJS || !mayBeNumber(t->entries[last].type)) return 0;
        if (way == WayIntegers && t->entries[last].type != Double) {
            int from = integerOf(t, last), to = takeRegister(t);
            emit(t, 0x7200781Fu | (uint32_t)from << 5);         // 0 and the least one have no other
            stopIf(t, BRANCH_IF(Equal));
            emit(t, 0x4B0003E0u | (uint32_t)from << 16 | (uint32_t)to);
            pop(t);
            pushRegister(t, Integer, to);
        } else {
            int from = doubleOf(t, last), to = takeDouble(t);
            emit(t, 0x1E614000u | R3(to, from, 0));
            pop(t);
            pushDouble(t, to);
        }
        return 1;
    case OP_not:
        if (way == WayQuickJS || !mayBeNumber(t->entries[last].type)) return 0;
        {
            int from = way == WayIntegers && t->entries[last].type != Double ? integerOf(t, last) : bitsOf(t, last), to = takeRegister(t);
            emit(t, 0x2A2003E0u | (uint32_t)from << 16 | (uint32_t)to);
            pop(t);
            pushRegister(t, Integer, to);
        }
        return 1;
    case OP_plus: return t->entries[last].type == Integer || t->entries[last].type == Double;
    case OP_lnot: {
        int low = 0, high = 1, to;
        if (way != 0 || (t->entries[last].type != Anything && t->entries[last].type != Integer && t->entries[last].type != Boolean && t->entries[last].type != Nothing)) return 0;
        readEntry(t, last, &low, &high);
        if (t->entries[last].type == Anything) { emitCompareWord(t, high, JS_TAG_UNDEFINED); stopIf(t, BRANCH_IF(Higher)); }
        emitCompareWord(t, low, 0);
        to = takeRegister(t);
        emitSetIf(t, to, Equal);
        pop(t);
        pushRegister(t, Boolean, to);
        return 1;
    }
    case OP_is_undefined_or_null: case OP_is_undefined: case OP_is_null: translateIsNothing(t, opcode); return 1;

    case OP_get_field: case OP_get_field2: case OP_put_field: return translateProperty(t, opcode, way);
    case OP_get_array_el: case OP_get_array_el2: case OP_put_array_el: return translateElement(t, opcode, way);
    case OP_get_length: return translateLength(t, way);
    default: return 0;
    }
}

static void translateCall(Translator *t, int opcode, uint32_t next)
{
    int isMethod = opcode == OP_call_method || opcode == OP_tail_call_method, count = opcode >= OP_call0 && opcode <= OP_call3 ? opcode - OP_call0 : get_u16(t->code + t->place + 1);
    writeEntries(t, t->depth);
    forgetVariables(t, 0);
    emitMove(t, 0, Frame);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)t->depth));
    emitAddConstant(t, 2, Bytecode, next);
    emitConstant(t, 3, (uint64_t)count);
    emitConstant(t, 4, (uint64_t)isMethod);
    emitCall(t, (const void *)jitCall);
    emitBranchBack(t, BRANCH_NOT_ZERO(0), t->failing);
    t->depth -= count + 1 + isMethod;
    push(t, OnStack, Anything);
}

// MARK: - A function

// How much is on the stack at each instruction, as compute_stack_size does it, and where jumps lead to. -1: this cannot be translated.
enum { NotReached = 0xFFFF };
static int jitFindDepths(Translator *t, uint16_t *depths, uint8_t *isTarget, uint32_t *waiting)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, waitingCount = 0;
    for (uint32_t place = 0; place < length; place++) depths[place] = NotReached;
    depths[0] = 0;
    isTarget[0] = 1;
    waiting[waitingCount++] = 0;
    while (waitingCount) {
        uint32_t place = waiting[--waitingCount], next, target = 0;
        int opcode = t->code[place], format, depth = depths[place], hasTarget = 0, targetDepth, goesOn = 1;
        if (opcode == 0 || opcode >= OP_COUNT) return -1;
        next = place + short_opcode_info(opcode).size;
        if (next > length) return -1;
        t->instructionCount += (opcode >= OP_call0 && opcode <= OP_call3) || opcode == OP_call || opcode == OP_call_method ? JIT_SHORT / 2 : 1;       // calls are faster from here
        format = short_opcode_info(opcode).fmt;
        depth += short_opcode_info(opcode).n_push - short_opcode_info(opcode).n_pop;
        if (format == OP_FMT_npop || format == OP_FMT_npop_u16) depth -= get_u16(t->code + place + 1);
        if (format == OP_FMT_npopx) depth -= opcode - OP_call0;
        if (depth < 0 || depth > MOST_ON_STACK) return -1;
        targetDepth = depth;
        switch (opcode) {
        case OP_with_get_var: case OP_with_put_var: case OP_with_delete_var: case OP_with_make_ref: case OP_with_get_ref: case OP_with_get_ref_undef: return -1;
        case OP_eval: case OP_apply_eval: return -1;
        case OP_special_object: case OP_rest: t->jit->usesArguments = 1; break;
        case OP_goto: case OP_goto8: case OP_goto16: hasTarget = 1; goesOn = 0; break;
        case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8: case OP_catch: hasTarget = 1; break;
        case OP_gosub: hasTarget = 1; targetDepth++; if (next < length) isTarget[next] = 1; break;
        case OP_tail_call: case OP_tail_call_method: case OP_return: case OP_return_undef: case OP_return_async: case OP_throw: case OP_throw_error: case OP_ret: goesOn = 0; break;
        // Only the interpreter knows these, or how much they leave; it comes back at the next jump.
        case OP_nip_catch: goesOn = 0; break;
        default: if (!jitCases[opcode] && !(opcode >= OP_call0 && opcode <= OP_call3) && opcode != OP_call && opcode != OP_call_method) goesOn = 0; break;
        }
        for (int way = 0; way < 2; way++) {
            uint32_t to = way ? target : next;
            int depthThere = way ? targetDepth : depth;
            if (way ? !hasTarget : !goesOn) continue;
            if (way) to = jumpTarget(t->code, place);
            if (to >= length) return -1;
            if (way) isTarget[to] = 1;
            if (way && to <= place) t->hasLoop = 1;
            if (depths[to] == NotReached) { depths[to] = (uint16_t)depthThere; waiting[waitingCount++] = to; }
            else if (depths[to] != depthThere) return -1;
        }
    }
    return 0;
}

static void emitShared(Translator *t)
{
    // In: x0 the frame, x1 where to begin, x2-x5 the stack, the variables, the arguments and the closures' variables.
    emit(t, 0xA9BA7BFDu);                                                   // stp x29, x30, [sp, #-96]!
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9000000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0x910003FDu);                                                   // mov x29, sp
    emitMove(t, Frame, 0); emitMove(t, Stack, 2); emitMove(t, Variables, 3); emitMove(t, Arguments, 4); emitMove(t, Closures, 5);
    emitLoad(t, Context, Frame, offsetof(JitFrame, ctx));
    emitLoad(t, Runtime, Frame, offsetof(JitFrame, rt));
    emitConstant(t, Guesses, (uintptr_t)t->jit->guesses);
    emitConstant(t, Bytecode, (uintptr_t)t->code);
    emitConstant(t, TagDouble, JS_TAG_FLOAT64);
    emit(t, 0xD61F0000u | 1 << 5);
    // Out: x0 why, x1 the stack's end, x2 the place in the bytecode.
    t->leaving = t->count;
    emitStore(t, 1, Frame, offsetof(JitFrame, sp));
    emitStore(t, 2, Frame, offsetof(JitFrame, pc));
    uint32_t out = t->count;
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9400000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0xA8C67BFDu);                                                   // ldp x29, x30, [sp], #96
    emit(t, 0xD65F03C0u);
    t->failing = t->count;                                                  // whoever was called has said where that was
    emitConstant(t, 0, StoppedByException);
    emitBranchBack(t, BRANCH, out);
    // The last reference to x1, with the tag x2, is gone. Every register that holds a value stays.
    t->freeing = t->count;
    emit(t, 0xD10303FFu);                                                   // sub sp, sp, #192
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 22; number += 2) emit(t, 0x6D000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emitMove(t, 0, Runtime);
    emitCall(t, (const void *)js_free_value_rt);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 22; number += 2) emit(t, 0x6D400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emit(t, 0x910303FFu);
    emit(t, 0xD65F03C0u);
}

static void jitTranslateCode(Translator *t, const uint16_t *depths, const uint8_t *isTarget)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, next;
    int goesOn = 0;
    emitShared(t);
    for (uint32_t place = 0; place < length && !t->hasFailed; place = next) {
        int opcode = t->code[place], way = t->jit->ways[place];
        next = place + short_opcode_info(opcode).size;
        if (depths[place] == NotReached) { goesOn = 0; continue; }
        t->place = place;
        if (isTarget[place] || !goesOn) {
            if (goesOn) writeEntries(t, t->depth);
            forgetVariables(t, 1);
            for (int index = 0; index < depths[place]; index++) t->entries[index] = (Entry){ .kind = OnStack, .type = Anything };
            t->depth = depths[place];
            t->jit->entries[place] = isTarget[place] ? t->count * 4 : 0;
            t->jit->depths[place] = depths[place];
        }
        if (t->depth != depths[place]) { t->hasFailed = 1; return; }
        goesOn = 1;
        freeRegisters(t);
        memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
        t->depthBefore = t->depth;
        t->stopHere = t->leaveHere = -1;
        holdRegisters(t);
        switch (opcode) {
        case OP_goto: case OP_goto8: case OP_goto16: {
            uint32_t target = jumpTarget(t->code, place);
            if (target <= place) emitAsk(t);
            writeEntries(t, t->depth);
            jumpTo(t, BRANCH, target);
            goesOn = 0;
            break;
        }
        case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8: {
            uint32_t target = jumpTarget(t->code, place);
            if (target <= place) emitAsk(t);
            translateCondition(t, opcode, target, way);
            break;
        }
        case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq: {
            int isJump = JIT_KNOWS(opcode) && next < length && isCondition(t->code[next]) && !isTarget[next], condition;
            uint32_t target = isJump ? jumpTarget(t->code, next) : 0;
            if (!JIT_KNOWS(opcode) || way == WayQuickJS || !mayBeNumber(t->entries[t->depth - 1].type) || !mayBeNumber(t->entries[t->depth - 2].type)) { translateCase(t, place, 0); t->entries[t->depth - 1].type = Boolean; break; }
            if (isJump && target <= next) emitAsk(t);
            condition = translateComparison(t, opcode, way);
            emitReached(t, opcode, way);
            if (isJump) {
                writeEntries(t, t->depth);
                jumpTo(t, BRANCH_IF(jumpsIfTrue(t->code[next]) ? condition : condition ^ 1), target);
                next += short_opcode_info(t->code[next]).size;
            } else {
                int to = takeRegister(t);
                emitSetIf(t, to, condition);
                pushRegister(t, Boolean, to);
            }
            break;
        }
        case OP_call0: case OP_call1: case OP_call2: case OP_call3: case OP_call: case OP_call_method: translateCall(t, opcode, next); break;
        case OP_tail_call: case OP_tail_call_method:
            translateCall(t, opcode, next);
            emitConstant(t, 0, StoppedHere);
            emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)t->depth));
            emitConstant(t, 2, (uintptr_t)jitReturn);
            emitBranchBack(t, BRANCH, t->leaving);
            goesOn = 0;
            break;
        case OP_catch: pushKnown(t, JS_TAG_CATCH_OFFSET, (int32_t)jumpTarget(t->code, place)); break;
        default:
            if (JIT_KNOWS(opcode) && translateFast(t, place, opcode, way)) {
                if (opcode != OP_get_field && opcode != OP_get_field2 && opcode != OP_put_field) emitReached(t, opcode, way);
                break;
            }
            if (jitCases[opcode] && opcode != OP_nip_catch) { translateCase(t, place, 0); break; }
            writeEntries(t, t->depth);
            emitLeave(t, StoppedHere, t->depth, place);
            goesOn = 0;
            break;
        }
        letGoOfRegisters(t);
    }
    // Aside: what is seldom needed.
    for (uint32_t number = 0; number < t->asideCount && !t->hasFailed; number++) {
        const Stop *stop = &t->aside[number];
        for (uint32_t index = 0; index < t->stopCount; index++) if (t->stops[index].target == number) fillBranch(t, t->stops[index].at, t->out[t->stops[index].at], t->count);
        for (int index = 0; index < stop->depth; index++) emitWriteEntry(t, &stop->entries[index], index);
        if (!stop->isCall) { emitLeave(t, stop->reason, stop->depth, stop->place); continue; }
        emitCase(t, stop->place, stop->depth);
        if (stop->resultLow != None) emitLoadTwo(t, stop->resultLow, stop->resultHigh, Stack, sizeof(JSValue) * (size_t)(stop->depthAfter - 1));
        emitBranchBack(t, BRANCH, stop->back);
    }
    for (uint32_t index = 0; index < t->jumpCount && !t->hasFailed; index++) {
        uint32_t entry = t->jit->entries[t->jumps[index].target];
        if (!entry) { t->hasFailed = 1; return; }
        fillBranch(t, t->jumps[index].at, t->out[t->jumps[index].at], entry / 4);
    }
}

// Translates a function, or, if `old` turned out wrong, once more. NULL: it stays with the interpreter.
static JitCode *jitTranslate(JSRuntime *rt, JSFunctionBytecode *b, JitCode *old)
{
    size_t length = (size_t)b->byte_code_len;
    Translator *t = js_mallocz_rt(rt, sizeof *t);
    JitCode *jit = js_mallocz_rt(rt, sizeof *jit);
    uint8_t *isTarget = js_mallocz_rt(rt, length);
    uint16_t *depths = js_malloc_rt(rt, length * sizeof *depths);
    uint32_t *waiting = js_malloc_rt(rt, (length + 1) * sizeof *waiting);
    int isMade = 0;
    if (!t || !jit || !isTarget || !depths || !waiting || length > 60000 || b->arg_count + b->var_count > MOST_VARIABLES || b->stack_size > MOST_ON_STACK || b->closure_var_count > 4000) goto done;
    t->rt = rt; t->b = b; t->jit = jit; t->code = b->byte_code_buf;
    t->variableCount = b->arg_count + b->var_count;
    t->variables = js_mallocz_rt(rt, sizeof *t->variables * (size_t)(t->variableCount + 1));
    jit->entries = js_mallocz_rt(rt, length * sizeof *jit->entries);
    jit->depths = js_mallocz_rt(rt, length * sizeof *jit->depths);
    jit->guesses = js_malloc_rt(rt, length * sizeof *jit->guesses);
    jit->ways = js_mallocz_rt(rt, length);
    jit->misses = js_mallocz_rt(rt, length);
    if (!t->variables || !jit->entries || !jit->depths || !jit->guesses || !jit->ways || !jit->misses) goto done;
    memset(jit->guesses, 0xFF, length * sizeof *jit->guesses);
    if (old) { memcpy(jit->ways, old->ways, length); memcpy(jit->misses, old->misses, length); memcpy(jit->guesses, old->guesses, length * sizeof *jit->guesses); jit->translations = old->translations + 1; }
    for (int index = 0; index < t->variableCount; index++) { t->variables[index].reg = None; t->variables[index].isCaptured = b->vardefs[index].is_captured; }
    if (jitFindDepths(t, depths, isTarget, waiting) < 0) goto done;
    if (jit->usesArguments) for (int index = 0; index < t->variableCount; index++) t->variables[index].isCaptured = 1;     // `arguments` may be another way to them
    jitTranslateCode(t, depths, isTarget);
    if (t->hasFailed) goto done;
    jit->codeBytes = t->count * sizeof *t->out;
    jit->code = jitTakeCode(rt, t->out, jit->codeBytes);
    isMade = jit->code != NULL;
    b->jit_is_short = !t->hasLoop && t->instructionCount < JIT_SHORT;
done:
    if (t) {
        for (uint32_t index = 0; index < t->asideCount; index++) js_free_rt(rt, t->aside[index].entries);
        js_free_rt(rt, t->aside); js_free_rt(rt, t->jumps); js_free_rt(rt, t->stops); js_free_rt(rt, t->out); js_free_rt(rt, t->variables);
        js_free_rt(rt, t);
    }
    js_free_rt(rt, isTarget); js_free_rt(rt, depths); js_free_rt(rt, waiting);
    if (!isMade) { if (jit) jitGiveBack(rt, jit); return NULL; }
    // Whoever is in the middle of the old one goes on with it.
    JitCode **link = &jit->older;
    for (JitCode *older; old; old = older) {
        older = old->older;
        if (old->activeCount) { *link = old; old->older = NULL; link = &old->older; } else jitGiveBack(rt, old);
    }
    b->jit = jit;
    return jit;
}
