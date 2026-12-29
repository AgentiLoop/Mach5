// The JIT's translator: QuickJS's bytecode to instructions for 64-bit Arm, once through from the first to the last.
//
// What the bytecode has on its stack is known here as Entries: a value may still be in its variable, or in a register, or
// be known. Only what somebody else is to see is written to the stack. Every place a jump leads to begins with everything
// written; what all who jump there know of the types is still known. The interpreter comes in only where nothing is: at the
// beginning, where all variables are fresh, and where loops begin. References are counted as in QuickJS: an entry on the stack or in a Pair of registers has one, the others have not.

// MARK: - Registers

// x19-x28 stay as they are for the whole function; x0-x4, x16, x17 and d0-d7 are for a moment; x5-x15 and d16-d31 hold values.
enum { Frame = 19, Context = 20, Stack = 21, Variables = 22, Arguments = 23, Closures = 24, Turns = 25, Bytecode = 26, Runtime = 27, TagDouble = 28, Zero = 31 };
enum { FirstRegister = 5, LastRegister = 15, FirstDouble = 16, LastDouble = 31, None = 255 };
enum { Equal = 0, NotEqual = 1, CarrySet = 2, CarryClear = 3, Minus = 4, Overflow = 6, Higher = 8, LowerOrSame = 9, GreaterOrEqual = 10, Less = 11, Greater = 12, LessOrEqual = 13, Always = 14 };

// Kinds of an entry. Known: `value` with the tag in `reg`. Pooled: a constant of the function's.
// InMemory: at `value` from the register `reg`; it is somebody else's there. InSlot: a method that lies on the stack where it belongs, but without a reference.
enum { OnStack, Known, InVariable, Pooled, InRegister, InDouble, Pair, InMemory, InSlot };
// What is known of a value.
enum { Anything, Integer, Double, Boolean, Nothing, Object, OtherReference };

typedef struct { uint8_t kind, type, reg, reg2, isBorrowed; int32_t value; uint32_t from; } Entry;      // from: of a method, 1 + the place of the instruction that got it
// isBorrowed: a Pair without a reference: what it was taken from stays, and has one. Before anything can change that, it gets its own (settleBorrowed).
typedef struct { uint8_t type, reg, isDouble, isCaptured, isInitialized, base, shape, class, isLate; uint32_t offset; } VariableState;       // base, offset: where it is, if the function is inside another
// class: of the object in it, if that is known; it never becomes another
// shape: 1 + the number of the code's JitShape its object has here for certain; 0: not known
typedef struct { uint8_t reg, isDouble, base, shape; uint32_t offset; } Cached;                // a register that has what is there
typedef struct { uint8_t reg, isDouble; uint16_t variable; } Late;         // a number that is in a register, and not in its variable yet
typedef struct { uint32_t at, target; uint64_t unset[2]; Late *late; uint32_t lateCount; } Branch;     // an instruction, and the bytecode or the stop it leads to; and what is unset there
enum { TargetForward = 1, TargetOpen = 2 };                 // where a jump leads: only from before; or from anywhere, and from the interpreter
#define IS_INITIALIZED 0x80                                 // with the type of a variable, at such a place
enum { CaseInstruction = 1, CaseCall, CaseThrown, CaseInline };         // of a stop that comes back: how
typedef struct {                                            // away from the straight way
    uint8_t reason, opcode, resultLow, resultHigh, isCall;  // stops; or does the instruction by QuickJS's source or by jitCall and comes back
    uint32_t place, back;
    int depth, depthAfter, argumentCount, isMethod, isInlined, isTail, drops;      // drops: nobody wants the result
    uint64_t unset[2];                                      // as in the Translator
    uint32_t next, at;                                      // at: where its machine code is, once it is made
    Entry result, *entries;                                 // result: of what was called inline, as the straight way has it
    Cached *cached;                                         // what else is in registers where it comes back
    Late *late;                                             // and what has to be written first
    uint32_t lateCount;
    int cachedCount;
} Stop;

#define MOST_ON_STACK 200
#define MOST_VARIABLES 1000
#define MOST_INSTRUCTIONS 200000

// A short function that is called may be translated right where that is, as a level of its own. Its arguments, variables and
// stack are further places on the stack; what does not fit on the function's own is at the processor's, INLINE_ROOM of them.
#define INLINE_ROOM 32
#define INLINE_BYTES (INLINE_ROOM * sizeof(JSValue))
#define LEVEL_FIELDS \
    JSFunctionBytecode *b; \
    const uint8_t *code, *ways;                     /* of its instructions */ \
    const uint32_t *slotNumbers; \
    uint32_t slotBase;                              /* where its slots begin in the code's */ \
    VariableState *variables; \
    int variableCount, base;                        /* base: where its stack begins on the function's */ \
    int firstVariable, sameAsThis;                  /* of one inside another: a place on the stack; and the variable that is only `this` */ \
    struct Level *outer;                            /* what that is inside of */ \
    const uint8_t *isTarget; \
    const uint16_t *depths; \
    uint32_t *landings;                             /* for each place a jump leads to: where its machine code is */ \
    uint8_t **merged;                               /* and what is known there of the variables, then of what is on the stack */ \
    uint8_t *mayHold;                               /* of each variable: whether there may ever be something in it that is counted */ \
    uint32_t place;                                 /* the instruction being translated */
typedef struct Level { LEVEL_FIELDS } Level;
typedef struct Field { uint32_t object; uint16_t index, count; } Field;      // object: 1 + where that is made; count: of the last one: how many

typedef struct {
    JSRuntime *rt;
    JitCode *jit;
    union { Level level; struct { LEVEL_FIELDS }; };
    int stackSize, inlineDepth, inlineFloor, elsewhere, hasEffect;     // Floor: what is below on the stack is the caller's; elsewhere: the whole call as a call; hasEffect: that is too late
    int64_t inlineSite, inlineFailed;               // where the outermost of them is called; and where that did not work, or -1
    uint32_t slotsUsed, guardsUsed, shapeRoom;
    uint32_t *out, count, capacity;
    Entry entries[MOST_ON_STACK + INLINE_ROOM + 8], before[MOST_ON_STACK + INLINE_ROOM + 8];    // now; and when the instruction began
    int depth, depthBefore, stopHere, leaveHere;
    uint8_t uses[32], doubleUses[32], held[32], doubleHeld[32];     // held: by an instruction, for the case that it has to stop
    Branch *jumps, *stops;
    uint32_t jumpCount, jumpCapacity, stopCount, stopCapacity;
    Stop *aside;
    uint32_t asideCount, asideCapacity;
    uint32_t leaving, failing, freeing, comparing, making, listing, growing, finding;  // pieces of machine code all use
    int hasFailed, hasLoop, instructionCount;
    uint32_t filling, outHole;                      // the piece that fills in the frame, or 0; and in it what is not known yet
    // Variables that nothing was put into yet on this path, a bit for each: `undefined`, and those before their `let`. Then they are
    // not in memory either. Only in functions without loops and closures (isLazy).
    uint64_t unset[2];
    int isLazy;
    const JSStackFrame *live;                       // the function as it runs now: what it calls is there already
    JSFunctionBytecode *called[32];                 // functions that were found so
    int calledCount, plainAt;                       // plainAt: where on the stack the one is that is inside, if it is no method
    int isFramed, isAlwaysFramed;                   // whether that was done, here for certain; and in the whole function
    Branch *returns;
    uint32_t returnCount, returnCapacity, calledOut, slotCount;
    uint32_t whole, wholeFailed;                    // the way for whole numbers, or 0; and in it the jump to the usual one
    int hasStartLoop;                               // a jump leads to the beginning
    // Loops: where they begin, a number from 1 on; where they end; what is expected of the variables (JitCode.loopFacts), and what was
    // found where they begin again, this time; what is in registers there, and where the machine code is that expects it so.
    uint32_t *loopAt, *loopEnds, *loopLandings, loopCount, asking;
    uint8_t *loopFound, *loopPins, *loopHasFound, *loopLate;     // Late: which are not in memory where the loop begins again
    uint32_t *reads;                                // of each variable, in the loop that began last
    struct Field *fields;                           // of each instruction that defines a field of a literal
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
    if (~value < 0x10000) { emit(t, 0x92800000u | (uint32_t)~value << 5 | (uint32_t)d); return; }       // movn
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
    int32_t reach = (instruction & 0x7C000000u) == 0x14000000u ? 1 << 25 : (instruction & 0x7E000000u) == 0x36000000u ? 1 << 13 : 1 << 18;
    if (distance < -reach || distance >= reach) { t->hasFailed = 1; return; }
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
static void placeOnStack(const Translator *t, int index, int *base, size_t *offset)
{
    int isOwn = index < t->stackSize;
    *base = isOwn ? Stack : 31;
    *offset = sizeof(JSValue) * (size_t)(isOwn ? index : index - t->stackSize);
}
static void rawPlace(const Translator *t, int variable, int *base, size_t *offset)
{
    if (t->inlineDepth) { *base = t->variables[variable].base; *offset = t->variables[variable].offset; return; }
    int isLocal = variable >= t->b->arg_count;
    *base = isLocal ? Variables : Arguments;
    *offset = sizeof(JSValue) * (size_t)(isLocal ? variable - t->b->arg_count : variable);
}
// In functions with loops a number that is put into a variable stays in its register, and is written when somebody may look: before
// calls, on the ways out, and where others come to who have it elsewhere.
static void storeLate(Translator *t, int reg, int isDouble, int variable)
{
    int base;
    size_t offset;
    rawPlace(t, variable, &base, &offset);
    if (isDouble) { emitStoreDouble(t, reg, base, offset); emitStore(t, TagDouble, base, offset + 8); } else emitStoreTwo(t, reg, Zero, base, offset);
}
static void flushVariable(Translator *t, int variable)
{
    VariableState *state = &t->variables[variable];
    if (state->isLate) storeLate(t, state->reg, state->isDouble, variable);
    state->isLate = 0;
}
static void flushLate(Translator *t) { if (!t->inlineDepth) for (int index = 0; index < t->variableCount; index++) flushVariable(t, index); }
static Late *listLate(Translator *t, uint32_t *count)
{
    Late *list = NULL;
    *count = 0;
    if (t->inlineDepth) return NULL;
    for (int index = 0; index < t->variableCount; index++) {
        const VariableState *state = &t->variables[index];
        if (!state->isLate) continue;
        if (!list && !(list = js_malloc_rt(t->rt, sizeof *list * (size_t)t->variableCount))) { t->hasFailed = 1; return NULL; }
        list[(*count)++] = (Late){ state->reg, state->isDouble, (uint16_t)index };
    }
    return list;
}
static void placeOfVariable(Translator *t, int variable, int *base, size_t *offset)     // to read it there
{
    if (!t->inlineDepth) flushVariable(t, variable);
    rawPlace(t, variable, base, offset);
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
    if (variable->isLate) flushVariable(t, (int)(variable - t->variables));
    if (variable->isDouble) t->doubleUses[variable->reg]--; else t->uses[variable->reg]--;
    variable->reg = None;
}
static void forgetRegisters(Translator *t)
{
    for (int index = 0; index < t->variableCount; index++) forgetRegister(t, &t->variables[index]);
    for (Level *level = t->outer; level; level = level->outer) for (int index = 0; index < level->variableCount; index++) forgetRegister(t, &level->variables[index]);
}
// Somebody else has had a chance to change what variables hold.
static void forgetVariables(Translator *t, int all)
{
    for (int index = 0; index < t->variableCount; index++) {
        VariableState *variable = &t->variables[index];
        forgetRegister(t, variable);
        variable->shape = 0;
        if (all || variable->isCaptured) variable->type = Anything, variable->isInitialized = variable->class = 0;
    }
}

// `from` of an entry that is a function found in the running frame: with the number of it.
#define FROM_LIVE 0x80000000u
static uint32_t noteCalled(Translator *t, JSValueConst value)
{
    if (JS_VALUE_GET_TAG(value) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(value)->class_id != JS_CLASS_BYTECODE_FUNCTION || t->calledCount == 32) return 0;
    t->called[t->calledCount] = JS_VALUE_GET_OBJ(value)->u.func.function_bytecode;
    return FROM_LIVE | (uint32_t)t->calledCount++;
}

// Puts into memory what these variables have had since the beginning.
static void settleVariables(Translator *t, const uint64_t which[2])
{
    for (int kind = 0; kind < 2; kind++) {
        if (!which[kind]) continue;
        emitConstant(t, 3, kind ? JS_TAG_UNINITIALIZED : JS_TAG_UNDEFINED);
        for (uint64_t rest = which[kind]; rest; rest &= rest - 1) emitStoreTwo(t, Zero, 3, Variables, sizeof(JSValue) * (size_t)__builtin_ctzll(rest));
    }
}
static uint64_t bitOf(const Translator *t, int variable) { int local = variable - t->b->arg_count; return t->isLazy && !t->inlineDepth && local >= 0 && local < 64 ? (uint64_t)1 << local : 0; }
static void needVariable(Translator *t, int variable)
{
    uint64_t bit = bitOf(t, variable), which[2] = { t->unset[0] & bit, t->unset[1] & bit };
    settleVariables(t, which);
    t->unset[0] &= ~bit; t->unset[1] &= ~bit;
}
static void needAllVariables(Translator *t)
{
    if (t->inlineDepth) return;
    settleVariables(t, t->unset);
    t->unset[0] = t->unset[1] = 0;
}
// Before somebody is called who may fail: what is unset then. Uses x3 and x17.
static void emitUnset(Translator *t, const uint64_t unset[2])
{
    if (!t->isLazy) return;
    if (unset[0]) emitConstant(t, 3, unset[0]);
    if (unset[1]) emitConstant(t, 17, unset[1]);
    emitStoreTwo(t, unset[0] ? 3 : Zero, unset[1] ? 17 : Zero, Frame, offsetof(JitFrame, unset));
}

// Writes an entry to its place on the stack, with a reference.
static void emitWriteEntry(Translator *t, const Entry *entry, int index)
{
    size_t offset, from;
    int base, to;
    placeOnStack(t, index, &to, &offset);
    switch (entry->kind) {
    case OnStack: return;
    case Known:
        if (entry->value) emitConstant(t, 0, (uint32_t)entry->value);
        if (entry->reg) emitConstant(t, 1, entry->reg);
        emitStoreTwo(t, entry->value ? 0 : Zero, entry->reg ? 1 : Zero, to, offset);
        return;
    case InRegister:
        if (entry->type == Boolean) emitConstant(t, 1, JS_TAG_BOOL);
        emitStoreTwo(t, entry->reg, entry->type == Boolean ? 1 : Zero, to, offset);
        return;
    case InDouble:
        emitStoreDouble(t, entry->reg, to, offset);
        emitStore(t, TagDouble, to, offset + 8);
        return;
    case Pair:
        if (entry->isBorrowed) emitHold(t, entry->reg, entry->reg2, entry->type);
        emitStoreTwo(t, entry->reg, entry->reg2, to, offset);
        return;
    case InMemory: emitLoadTwo(t, 0, 1, entry->reg, (size_t)entry->value); break;
    case InSlot: emitLoadTwo(t, 0, 1, to, offset); break;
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
    emitStoreTwo(t, 0, 1, to, offset);
}
static void writeEntry(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    emitWriteEntry(t, entry, index);
    useOf(t, entry, -1);
    entry->kind = OnStack;
    entry->isBorrowed = 0;
}
static void settleBorrowed(Translator *t)
{
    for (int index = 0; index < t->depth; index++) if (t->entries[index].isBorrowed) {
        emitHold(t, t->entries[index].reg, t->entries[index].reg2, t->entries[index].type);
        t->entries[index].isBorrowed = 0;
    }
}
static void writeEntries(Translator *t, int count) { for (int index = t->inlineDepth ? t->base : 0; index < count; index++) writeEntry(t, index); }       // what is below is the caller's, and stays as it is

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
#define PIN_DOUBLE 0x20
#define PIN 0x40        // with the number of the register
static uint8_t pinOf(const VariableState *variable) { return variable->reg == None ? 0 : (uint8_t)(PIN | (variable->isDouble ? PIN_DOUBLE : 0) | variable->reg); }
static int countFree(const uint8_t *uses, int first, int last) { int count = 0; for (int number = first; number <= last; number++) count += !uses[number]; return count; }
// Before an instruction, so that nothing has to leave its register in the middle of it.
static void freeRegisters(Translator *t, int opcode)
{
    // Those that move several entries want most of them.
    int isSimple = 0;
    switch (opcode) {
    case OP_push_i32: case OP_push_i16: case OP_push_i8: case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2: case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7: case OP_push_const: case OP_push_const8:
    case OP_get_loc: case OP_get_loc8: case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: case OP_get_loc0_loc1: case OP_get_loc_check: case OP_get_arg: case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3:
    case OP_put_loc: case OP_put_loc8: case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: case OP_put_loc_check: case OP_put_arg: case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3:
    case OP_add: case OP_sub: case OP_mul: case OP_div: case OP_mod: case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar: case OP_shr: case OP_inc: case OP_dec: case OP_inc_loc: case OP_dec_loc: case OP_add_loc: case OP_neg: case OP_not:
    case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq: case OP_goto: case OP_goto8: case OP_goto16: case OP_drop: isSimple = !t->inlineDepth; break;
    default: break;
    }
    int wanted = isSimple ? 4 : opcode == OP_insert3 || opcode == OP_insert2 || opcode == OP_perm3 || opcode == OP_rot3l || opcode == OP_swap || opcode == OP_nip || opcode == OP_dup ? 7 : 6;
    if (countFree(t->uses, FirstRegister, LastRegister) >= wanted && countFree(t->doubleUses, FirstDouble, LastDouble) >= 4) return;
    // First what its loop needs least.
    if (t->inlineDepth || !t->reads) forgetRegisters(t);
    else while (countFree(t->uses, FirstRegister, LastRegister) < wanted || countFree(t->doubleUses, FirstDouble, LastDouble) < 4) {
        int least = -1, isWhole = countFree(t->uses, FirstRegister, LastRegister) < wanted;
        for (int index = 0; index < t->variableCount; index++) if (t->variables[index].reg != None && t->variables[index].isDouble == !isWhole && (least < 0 || t->reads[index] < t->reads[least])) least = index;
        if (least < 0) break;
        forgetRegister(t, &t->variables[least]);
    }
    for (int index = t->inlineDepth ? t->base : 0; index < t->depth && (countFree(t->uses, FirstRegister, LastRegister) < wanted || countFree(t->doubleUses, FirstDouble, LastDouble) < 4); index++) writeEntry(t, index);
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
    if (!t->inlineDepth) for (int index = 0; index < t->variableCount; index++) if (t->variables[index].isLate) { if (t->variables[index].isDouble) t->doubleHeld[t->variables[index].reg] = 1; else t->held[t->variables[index].reg] = 1; }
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
static void pushVariable(Translator *t, int variable) { needVariable(t, variable); push(t, InVariable, t->variables[variable].type)->value = variable; }
// Its value has gone elsewhere, or needs no counting.
static void pop(Translator *t) { useOf(t, &t->entries[--t->depth], -1); }

// MARK: - Aside

static int newStop(Translator *t, int reason)
{
    if (!jitGrow(t, &t->aside, t->asideCount, &t->asideCapacity, sizeof *t->aside)) return 0;
    Stop *stop = &t->aside[t->asideCount];
    *stop = (Stop){ .reason = (uint8_t)reason, .place = t->place, .depth = t->depthBefore, .unset = { t->unset[0], t->unset[1] } };
    stop->entries = js_malloc_rt(t->rt, sizeof(Entry) * (size_t)(t->depthBefore + 1));
    if (!stop->entries) { t->hasFailed = 1; return 0; }
    memcpy(stop->entries, t->before, sizeof(Entry) * (size_t)t->depthBefore);
    stop->late = listLate(t, &stop->lateCount);
    return (int)t->asideCount++;
}
// There is none if memory has run out; what is made then is thrown away.
static Stop *stopAt(Translator *t, int stop) { static Stop spare; return t->hasFailed || (uint32_t)stop >= t->asideCount ? &spare : &t->aside[stop]; }

// What the variables have in registers now, for a stop that comes back here.
static void keepCached(Translator *t, int number)
{
    Stop *stop = stopAt(t, number);
    int count = 0;
    if (t->hasFailed) return;
    for (int index = 0; index < t->variableCount; index++) count += t->variables[index].reg != None || t->variables[index].shape;
    if (!count) return;
    stop->cached = js_malloc_rt(t->rt, (size_t)count * sizeof *stop->cached);
    if (!stop->cached) { t->hasFailed = 1; return; }
    for (int index = 0; index < t->variableCount; index++) {
        const VariableState *variable = &t->variables[index];
        int base;
        size_t offset;
        if (variable->reg == None && !variable->shape) continue;
        rawPlace(t, index, &base, &offset);
        stop->cached[stop->cachedCount++] = (Cached){ .reg = variable->reg, .isDouble = variable->isDouble, .base = (uint8_t)base, .shape = variable->shape, .offset = (uint32_t)offset };
    }
}

static void branchTo(Translator *t, uint32_t instruction, int stop)
{
    if (!jitGrow(t, &t->stops, t->stopCount, &t->stopCapacity, sizeof *t->stops)) return;
    t->stops[t->stopCount++] = (Branch){ t->count, (uint32_t)stop };
    emit(t, instruction);
}
// In a function that is translated where it is called: what it holds is given back, and all of the call is done as a call.
static void failInline(Translator *t) { if (t->inlineFailed < 0) t->inlineFailed = t->inlineSite; t->hasFailed = 1; }
static void stopInline(Translator *t, uint32_t instruction)
{
    if (t->hasEffect) { failInline(t); return; }
    if (t->stopHere < 0) { t->stopHere = newStop(t, StoppedHere); stopAt(t, t->stopHere)->isCall = CaseInline; stopAt(t, t->stopHere)->next = (uint32_t)t->elsewhere; }
    branchTo(t, instruction, t->stopHere);
}
// If so, this is not what was expected: the interpreter does the instruction, from its beginning.
static void stopIf(Translator *t, uint32_t instruction)
{
    if (t->inlineDepth) { stopInline(t, instruction); return; }
    if (t->stopHere < 0) t->stopHere = newStop(t, StoppedByGuess);
    branchTo(t, instruction, t->stopHere);
}
// What is known here, and what is known already of those who come to that place: what both say stays.
static void mergeInto(Translator *t, uint32_t place)
{
    int count = t->variableCount + t->depths[place], isFirst = !t->merged[place];
    if (t->isTarget[place] != TargetForward) return;
    if (isFirst && !(t->merged[place] = js_malloc_rt(t->rt, (size_t)(count + 4 * t->variableCount) + 1 + sizeof t->unset))) { t->hasFailed = 1; return; }
    uint8_t *merged = t->merged[place];
    for (int index = 0; index < count; index++) {
        const VariableState *variable = &t->variables[index];
        uint8_t type = index < t->variableCount ? (uint8_t)(variable->type | (variable->isInitialized ? IS_INITIALIZED : 0)) : t->entries[t->base + index - t->variableCount].type;
        if (isFirst) merged[index] = type;
        else if (merged[index] != type) merged[index] = (uint8_t)(((merged[index] ^ type) & 0x7F ? Anything : type & 0x7F) | (merged[index] & type & IS_INITIALIZED));
    }
    for (int index = 0; index < t->variableCount; index++) if (isFirst || merged[count + index] != t->variables[index].shape) merged[count + index] = isFirst ? t->variables[index].shape : 0;
    if (isFirst || !t->isFramed) merged[count + t->variableCount] = (uint8_t)t->isFramed;
    uint64_t unset[2] = { t->unset[0], t->unset[1] }, others[2];
    uint8_t *masks = merged + count + 2 * t->variableCount + 1;
    if (!isFirst) { memcpy(others, masks, sizeof others); unset[0] &= others[0]; unset[1] &= others[1]; }
    memcpy(masks, unset, sizeof unset);
    for (int index = 0; index < t->variableCount; index++) { uint8_t *class = &merged[count + t->variableCount + 1 + index]; if (isFirst) *class = t->variables[index].class; else if (*class != t->variables[index].class) *class = 0; }
    uint8_t *pins = masks + sizeof t->unset;            // a register that has it whichever way one comes
    for (int index = 0; index < t->variableCount; index++) { uint8_t pin = pinOf(&t->variables[index]); if (isFirst) pins[index] = pin; else if (pins[index] != pin) pins[index] = 0; }
    for (int index = 0; index < t->variableCount; index++) { uint8_t *late = &pins[t->variableCount + index]; if (isFirst) *late = t->variables[index].isLate; else *late |= t->variables[index].isLate; }
}

// MARK: - Loops

// A loop that begins again finds its numbers in the registers it left them in, and need not ask what they are. What they were
// is known from the last translation; it is looked at once, where the loop is entered. The variables are in memory all the
// same, so that it can stop anywhere.
enum { MostWholePins = 5, MostDoublePins = 10 };

// Which variables an instruction reads or writes; how many.
static int variablesAt(const Translator *t, uint32_t place, int which[2])
{
    int opcode = t->code[place], arguments = t->b->arg_count;
    const uint8_t *operand = t->code + place + 1;
    switch (opcode) {
    case OP_get_loc: case OP_put_loc: case OP_set_loc: case OP_get_loc_check: case OP_put_loc_check: which[0] = arguments + get_u16(operand); return 1;
    case OP_get_loc8: case OP_put_loc8: case OP_set_loc8: case OP_inc_loc: case OP_dec_loc: case OP_add_loc: which[0] = arguments + operand[0]; return 1;
    case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: which[0] = arguments + opcode - OP_get_loc0; return 1;
    case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: which[0] = arguments + opcode - OP_put_loc0; return 1;
    case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3: which[0] = arguments + opcode - OP_set_loc0; return 1;
    case OP_get_loc0_loc1: which[0] = arguments; which[1] = arguments + 1; return 2;
    case OP_get_arg: case OP_put_arg: case OP_set_arg: which[0] = get_u16(operand); return which[0] < arguments;
    case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3: which[0] = opcode - OP_get_arg0; return which[0] < arguments;
    case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: which[0] = opcode - OP_put_arg0; return which[0] < arguments;
    case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3: which[0] = opcode - OP_set_arg0; return which[0] < arguments;
    default: return 0;
    }
}

static int isPut(int opcode)
{
    switch (opcode) {
    case OP_put_loc: case OP_put_loc8: case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: case OP_put_loc_check: case OP_set_loc: case OP_set_loc8: case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3:
    case OP_put_arg: case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: case OP_set_arg: case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3: case OP_inc_loc: case OP_dec_loc: case OP_add_loc: return 1;
    default: return 0;
    }
}

// It begins again from here: what is known here is what it may expect, if all others say so, too.
static void noteLoop(Translator *t, uint32_t place)
{
    uint32_t number = t->loopAt[place] - 1;
    uint8_t *found = t->loopFound + 2 * (size_t)t->variableCount * number;
    const uint8_t *banned = t->jit->banned + (size_t)t->variableCount * number;
    for (int index = 0; index < t->variableCount; index++) {
        const VariableState *variable = &t->variables[index];
        int type = variable->type, class = 0;
        if (type == Object) class = variable->class;
        if (variable->isCaptured || (type != Integer && type != Double && !(type == Object && class)) || banned[index] >> type & 1) type = class = 0;
        if (!t->loopHasFound[number]) { found[2 * index] = (uint8_t)type; found[2 * index + 1] = (uint8_t)class; continue; }
        int before = found[2 * index];
        if ((before == Integer && type == Double) || (before == Double && type == Integer)) found[2 * index] = banned[index] >> Double & 1 ? 0 : Double;
        else if (before != type || found[2 * index + 1] != class) found[2 * index] = found[2 * index + 1] = 0;
    }
    t->loopHasFound[number] = 1;
}

static int newStop(Translator *t, int reason);
static Stop *stopAt(Translator *t, int stop);
static void branchTo(Translator *t, uint32_t instruction, int stop);

// Where a loop begins, for whoever comes from outside: everything is in memory. Behind it: for its own jumps.
static void enterLoop(Translator *t, uint32_t place)
{
    uint32_t number = t->loopAt[place] - 1;
    const uint8_t *facts = t->jit->loopFacts + 2 * (size_t)t->variableCount * number;
    uint8_t *pins = t->loopPins + (size_t)t->variableCount * number;
    int which[2], wholeCount = 0, doubleCount = 0;
    memset(t->reads, 0, sizeof *t->reads * (size_t)t->variableCount);
    for (uint32_t at = place; at <= t->loopEnds[number]; at += (uint32_t)short_opcode_info(t->code[at]).size) for (int count = variablesAt(t, at, which); count--;) t->reads[which[count]]++;
    memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
    t->depthBefore = t->depth;
    t->place = place;
    for (;;) { // those it uses most first
        int most = -1;
        for (int index = 0; index < t->variableCount; index++) if (t->reads[index] && facts[2 * index] && t->variables[index].type == Anything && (most < 0 || t->reads[index] > t->reads[most])) most = index;
        if (most < 0) break;
        VariableState *variable = &t->variables[most];
        int type = facts[2 * most], stop = newStop(t, StoppedByLoop), base, reg = None;
        size_t offset;
        stopAt(t, stop)->next = number << 16 | (uint32_t)most << 4 | (uint32_t)type;
        placeOfVariable(t, most, &base, &offset);
        emitLoadTwo(t, 0, 1, base, offset);
        if (type == Integer) {
            branchTo(t, 0xB5000000u | 1, stop);
            if (wholeCount < MostWholePins) { reg = LastRegister - wholeCount++; emitMoveWord(t, reg, 0); t->uses[reg]++; }
        } else if (type == Double) {
            int to = doubleCount < MostDoublePins ? LastDouble - doubleCount++ : 0;
            if (to) { reg = to; t->doubleUses[reg]++; }
            emit(t, 0x9E670000u | R3(to, 0, 0));
            emitCompareWord(t, 1, JS_TAG_FLOAT64);
            uint32_t isDouble = emitHole(t);
            branchTo(t, 0xB5000000u | 1, stop);
            emit(t, 0x1E620000u | R3(to, 0, 0));                // a whole number becomes one
            emitStoreDouble(t, to, base, offset);
            emitStore(t, TagDouble, base, offset + 8);
            fillHere(t, isDouble, BRANCH_IF(Equal));
        } else {
            emit(t, 0x3100041Fu | 1 << 5);
            branchTo(t, BRANCH_IF(NotEqual), stop);
            emitLoadHalf(t, 0, 0, offsetof(JSObject, class_id));
            emitCompareWord(t, 0, facts[2 * most + 1]);
            branchTo(t, BRANCH_IF(NotEqual), stop);
            variable->class = facts[2 * most + 1];
        }
        variable->type = (uint8_t)type;
        variable->isInitialized = 1;
        variable->reg = (uint8_t)reg;
        variable->isDouble = type == Double;
        if (type == Object) t->mayHold[most] = 1;
        pins[most] = (uint8_t)(0x80 | pinOf(variable));
    }
    // Those that it changes may be late from the second time on.
    uint8_t *late = t->loopLate + (size_t)t->variableCount * number;
    for (uint32_t at = place; at <= t->loopEnds[number]; at += (uint32_t)short_opcode_info(t->code[at]).size) if (isPut(t->code[at])) for (int count = variablesAt(t, at, which); count--;) {
        VariableState *variable = &t->variables[which[count]];
        if (variable->reg != None && (variable->type == Integer || variable->type == Double)) late[which[count]] = variable->isLate = 1;
    }
    t->loopLandings[number] = t->count;
}

// Whether the variables are as the loop expects them.
static int fitsLoop(const Translator *t, uint32_t place)
{
    uint32_t number = t->loopAt[place];
    if (!number || !t->loopLandings[number - 1]) return 0;
    const uint8_t *facts = t->jit->loopFacts + 2 * (size_t)t->variableCount * (number - 1), *pins = t->loopPins + (size_t)t->variableCount * (number - 1);
    for (int index = 0; index < t->variableCount; index++) if (pins[index] && (t->variables[index].type != facts[2 * index] || (facts[2 * index] == Object && t->variables[index].class != facts[2 * index + 1]))) return 0;
    return 1;
}
// And into the registers where it expects them. Changes no flags.
static void emitPins(Translator *t, uint32_t place)
{
    const uint8_t *pins = t->loopPins + (size_t)t->variableCount * (t->loopAt[place] - 1);
    for (int isDouble = 0; isDouble < 2; isDouble++) {
        int from[32], left = 0;             // for each register: where what it is to have is now
        for (int number = 0; number < 32; number++) from[number] = -1;
        for (int index = 0; index < t->variableCount; index++) {
            const VariableState *variable = &t->variables[index];
            if (!(pins[index] & PIN) || !(pins[index] & PIN_DOUBLE) != !isDouble || variable->reg == None || variable->reg == (pins[index] & 31)) continue;
            from[pins[index] & 31] = variable->reg;
            left++;
        }
        while (left) {
            int next = -1, any = -1;
            for (int number = 0; number < 32 && next < 0; number++) {
                if (from[number] < 0) continue;
                any = number;
                int isNeeded = 0;
                for (int other = 0; other < 32; other++) isNeeded |= other != number && from[other] == number;
                // One that somebody else already has there, and keeps, is no target of anybody.
                if (!isNeeded) next = number;
            }
            if (next < 0) { // in a circle
                int moved = from[any];
                if (isDouble) emitMoveDouble(t, 0, moved); else emitMove(t, 0, moved);
                for (int number = 0; number < 32; number++) if (from[number] == moved) from[number] = 0;
                continue;
            }
            if (isDouble) emitMoveDouble(t, next, from[next]); else emitMove(t, next, from[next]);
            from[next] = -1;
            left--;
        }
    }
    for (int index = 0; index < t->variableCount; index++) if (pins[index] & PIN && t->variables[index].reg == None) {
        int base;
        size_t offset;
        placeOfVariable(t, index, &base, &offset);
        if (pins[index] & PIN_DOUBLE) emitLoadDouble(t, pins[index] & 31, base, offset); else emitLoadWord(t, pins[index] & 31, base, offset);
    }
}

static void jumpTo(Translator *t, uint32_t instruction, uint32_t place)
{
    if (!t->inlineDepth && t->loopAt && t->loopAt[place] && place <= t->place) {
        noteLoop(t, place);
        if (fitsLoop(t, place)) {
            const uint8_t *late = t->loopLate + (size_t)t->variableCount * (t->loopAt[place] - 1);
            uint8_t wasLate[MOST_VARIABLES];
            uint32_t over = instruction == BRANCH ? 0 : emitHole(t);
            for (int index = 0; index < t->variableCount; index++) { wasLate[index] = t->variables[index].isLate; if (!late[index]) flushVariable(t, index); }
            emitPins(t, place);
            emitBranchBack(t, BRANCH, t->loopLandings[t->loopAt[place] - 1]);
            if (over) fillHere(t, over, (instruction & 0x7E000000u) == 0x34000000u ? instruction ^ 1u << 24 : instruction ^ 1);
            for (int index = 0; index < t->variableCount; index++) t->variables[index].isLate = wasLate[index];
            return;
        }
    }
    mergeInto(t, place);
    if (!jitGrow(t, &t->jumps, t->jumpCount, &t->jumpCapacity, sizeof *t->jumps)) return;
    t->jumps[t->jumpCount] = (Branch){ t->count, place, { t->unset[0], t->unset[1] }, NULL, 0 };
    t->jumps[t->jumpCount].late = listLate(t, &t->jumps[t->jumpCount].lateCount);
    t->jumpCount++;
    emit(t, instruction);
}
static void emitLeave(Translator *t, int64_t reason, int depth, uint32_t place)
{
    flushLate(t);
    emitUnset(t, t->unset);
    emitConstant(t, 0, (uint64_t)reason);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
    emitAddConstant(t, 2, Bytecode, place);
    emitBranchBack(t, BRANCH, t->leaving);
}
static void emitReached(Translator *t, int opcode, int way);
// Whether the function made there is given a name by the instruction after it, which is not needed then.
static int namesFunction(const Translator *t, uint32_t place)
{
    uint32_t next = place + (t->code[place] == OP_fclosure8 ? 2 : 5);
    return next < (uint32_t)t->b->byte_code_len && t->code[next] == OP_set_name && !t->isTarget[next];
}
#define HEAD_OF_OBJECT (offsetof(JSObject, class_id) - 2)
// Before somebody else may look at the function's frame.
static void emitFrame(Translator *t)
{
    if (t->filling && !t->isFramed) emitBranchBack(t, BRANCH_LINK, t->filling);        // x0 to x4 stay
    t->isFramed = 1;
}
static int fieldsOf(const Translator *t, uint32_t place)       // how many a literal has, as far as they are known
{
    int count = 0;
    for (uint32_t at = place + 1; at < (uint32_t)t->b->byte_code_len; at += (uint32_t)short_opcode_info(t->code[at]).size) if (t->fields[at].object == place + 1) count++;
    return count;
}
// Machine code for the instruction by QuickJS's own source. Everything is on the stack.
static void emitCase(Translator *t, uint32_t place, int depth)
{
    emitFrame(t);
    emitUnset(t, t->unset);
    int opcode = t->code[place];
    emitMove(t, 0, Frame);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
    emitAddConstant(t, 2, Bytecode, place);
    emitConstant(t, 3, (uint64_t)opcode);
    if (opcode == OP_get_field || opcode == OP_get_field2 || opcode == OP_put_field) {
        if (t->jit->ways[place] != WayQuickJS && t->jit->ways[place] != WayAccessor && JIT_KNOWS(opcode)) {
            if (t->jit->ways[place] != WayGuess) emitConstant(t, 4, (uintptr_t)&t->jit->slots[t->slotNumbers[place + 1] + t->slotBase]);
            else { emitConstant(t, 3, (uint64_t)opcode | BY_GUESS); emitConstant(t, 4, (uintptr_t)&t->jit->guesses[place]); }
            emitConstant(t, 5, (uintptr_t)t->jit);
            emitCall(t, (const void *)jitProperty);
            emitCompareWord(t, 0, 0);
            emitBranchBack(t, BRANCH_IF(Less), t->failing);
            return;
        }
    }
    if ((opcode == OP_get_var || opcode == OP_get_var_undef) && JIT_KNOWS(opcode)) {
        emitConstant(t, 4, (uintptr_t)&t->jit->slots[t->slotNumbers[place + 1] + t->slotBase]);
        emitConstant(t, 5, (uintptr_t)t->jit);
        emitCall(t, (const void *)jitGlobal);
        emitCompareWord(t, 0, 0);
        emitBranchBack(t, BRANCH_IF(Less), t->failing);
        return;
    }
    if ((opcode == OP_fclosure8 || opcode == OP_fclosure) && JIT_KNOWS(opcode)) {
        if (namesFunction(t, place)) emitConstant(t, 3, (uint64_t)opcode | HAS_NAME);
        emitConstant(t, 4, (uintptr_t)&t->jit->slots[t->jit->guesses[place + 1]]);
        emitConstant(t, 5, (uintptr_t)t->jit);
        emitCall(t, (const void *)jitClosure);
        emitReached(t, opcode, 0);
        goto called;
    }
    if ((opcode == OP_define_field || opcode == OP_call_constructor) && JIT_KNOWS(opcode)) {
        emitConstant(t, 4, (uintptr_t)&t->jit->slots[t->jit->guesses[place + 1]]);
        emitConstant(t, 5, (uintptr_t)t->jit);
        const Field *field = opcode == OP_define_field ? &t->fields[place] : NULL;
        if (field) emitConstant(t, 6, field->count ? (uintptr_t)&t->jit->slots[t->jit->guesses[field->object]] : 0);
        if (field && field->count) emitConstant(t, 7, field->count);
        emitCall(t, opcode == OP_define_field ? (const void *)jitDefineField : (const void *)jitConstruct);
        emitReached(t, opcode, 0);
        goto called;
    }
    if (opcode == OP_object && JIT_KNOWS(opcode) && JIT_KNOWS(OP_define_field)) {
        emitConstant(t, 4, (uintptr_t)&t->jit->slots[t->jit->guesses[place + 1]]);
        emitConstant(t, 5, (uintptr_t)t->jit);
        emitConstant(t, 6, (uint64_t)fieldsOf(t, place));
        emitCall(t, (const void *)jitObject);
        emitReached(t, opcode, 0);
        goto called;
    }
    if (opcode == OP_for_of_next && JIT_KNOWS(opcode)) { // the next element of an Array, where nobody has changed how that is gone through
        int list = depth - 3 - t->code[place + 1], count = 0;
        uint32_t other[12], instructions[12];
#define OTHER(instruction) (instructions[count] = (instruction), other[count++] = emitHole(t))
        emitLoadTwo(t, 5, 6, Stack, sizeof(JSValue) * (size_t)list);
        emit(t, 0x3100041Fu | 6 << 5);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadHalf(t, 7, 5, offsetof(JSObject, class_id));
        emitCompareWord(t, 7, JS_CLASS_ARRAY_ITERATOR);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadTwo(t, 8, 9, Stack, sizeof(JSValue) * (size_t)(list + 1));
        emit(t, 0x3100041Fu | 9 << 5);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadHalf(t, 7, 8, offsetof(JSObject, class_id));
        emitCompareWord(t, 7, JS_CLASS_C_FUNCTION);
        OTHER(BRANCH_IF(NotEqual));
        emitLoad(t, 8, 8, offsetof(JSObject, u.cfunc.c_function));
        emitConstant(t, 9, (uintptr_t)js_array_iterator_next);
        emit(t, 0xEB00001Fu | R3(0, 8, 9));
        OTHER(BRANCH_IF(NotEqual));
        emitLoad(t, 5, 5, offsetof(JSObject, u.opaque));                    // how far it is
        emitLoadWord(t, 7, 5, offsetof(JSArrayIteratorData, kind));
        emitCompareWord(t, 7, JS_ITERATOR_KIND_VALUE);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadTwo(t, 8, 9, 5, offsetof(JSArrayIteratorData, obj));
        emit(t, 0x3100041Fu | 9 << 5);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadHalf(t, 7, 8, offsetof(JSObject, class_id));
        emitCompareWord(t, 7, JS_CLASS_ARRAY);
        OTHER(BRANCH_IF(NotEqual));
        emitLoadWord(t, 6, 5, offsetof(JSArrayIteratorData, idx));
        emitLoadWord(t, 7, 8, offsetof(JSObject, u.array.count));           // 0 if it is none of the fast ones
        emitCompareWords(t, 6, 7);
        OTHER(BRANCH_IF(CarrySet));
        emitLoad(t, 7, 8, offsetof(JSObject, prop));
        emitLoadWord(t, 7, 7, 0);
        emitCompareWords(t, 6, 7);
        OTHER(BRANCH_IF(CarrySet));
        emitLoad(t, 8, 8, offsetof(JSObject, u.array.u.values));
        emit(t, 0x11000400u | R3(7, 6, 0));
        emitStoreWord(t, 7, 5, offsetof(JSArrayIteratorData, idx));
        emit(t, 0x8B001000u | R3(8, 8, 6));
        emitLoadTwo(t, 5, 6, 8, 0);
        emitHold(t, 5, 6, Anything);
        emitConstant(t, 7, JS_TAG_BOOL);
        emitStoreTwo(t, 5, 6, Stack, sizeof(JSValue) * (size_t)depth);
        emitStoreTwo(t, Zero, 7, Stack, sizeof(JSValue) * (size_t)(depth + 1));
        uint32_t over = emitHole(t);
        for (int index = 0; index < count; index++) fillHere(t, other[index], instructions[index]);
#undef OTHER
        emitFrame(t);
        emitUnset(t, t->unset);
        emitMove(t, 0, Frame);
        emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
        emitAddConstant(t, 2, Bytecode, place);
        emitConstant(t, 3, (uint64_t)opcode);
        emitCall(t, (const void *)jitForOfNext);
        emitBranchBack(t, BRANCH_NOT_ZERO(0), t->failing);
        fillHere(t, over, BRANCH);
        emitReached(t, opcode, 0);
        return;
    }
    if ((opcode == OP_for_of_start || opcode == OP_iterator_close) && JIT_KNOWS(opcode)) {
        emitCall(t, opcode == OP_for_of_start ? (const void *)jitForOfStart : opcode == OP_for_of_next ? (const void *)jitForOfNext : (const void *)jitIteratorClose);
        emitReached(t, opcode, 0);
        goto called;
    }
    const void *way = opcode == OP_get_length ? (const void *)jitLength : (const void *)jitCases[opcode];
    if (JIT_KNOWS(opcode)) switch (opcode) {
        case OP_get_array_el: way = (const void *)jitElement; break;
        case OP_put_array_el: way = (const void *)jitPutElement; break;
#if JIT_KNOWS_CALLS
        case OP_get_field: case OP_get_field2: way = (const void *)jitGetField; break;
        case OP_put_field: way = (const void *)jitPutField; break;
#endif
        case OP_rest: way = (const void *)jitRest; emitReached(t, opcode, 0); break;
        case OP_array_from: way = (const void *)jitArrayFrom; emitReached(t, opcode, 0); break;
        case OP_add: way = (const void *)jitAdd; break;
        case OP_add_loc: way = (const void *)jitAddToVariable; break;
        case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq: way = (const void *)jitSameText; break;
        default: break;
    }
    emitCall(t, way);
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
    case OnStack: placeOnStack(t, index, &base, &offset); emitLoadTwo(t, *low, *high, base, offset); return;
    case InVariable: placeOfVariable(t, entry->value, &base, &offset); emitLoadTwo(t, *low, *high, base, offset); return;
    case Pooled: emitConstant(t, 3, (uintptr_t)&t->b->cpool[entry->value]); emitLoadTwo(t, *low, *high, 3, 0); return;
    case Pair: *low = entry->reg; *high = entry->reg2; return;
    case InMemory: emitLoadTwo(t, *low, *high, entry->reg, (size_t)entry->value); return;
    case Known: emitConstant(t, *low, (uint32_t)entry->value); emitConstant(t, *high, entry->reg); return;
    case InRegister: *low = entry->reg; emitConstant(t, *high, entry->type == Boolean ? JS_TAG_BOOL : JS_TAG_INT); return;
    default: emit(t, 0x9E660000u | R3(*low, entry->reg, 0)); *high = TagDouble; return;
    }
}
static int isOwned(const Entry *entry) { return (entry->kind == OnStack || (entry->kind == Pair && !entry->isBorrowed)) && !isPlain(entry->type); }

// Off the stack, into registers: it can go to another place then.
static void liftEntry(Translator *t, int index)
{
    Entry *entry = &t->entries[index];
    size_t offset;
    int from;
    placeOnStack(t, index, &from, &offset);
    if (entry->kind != OnStack) return;
    if (entry->type == Integer || entry->type == Boolean) { entry->kind = InRegister; entry->reg = (uint8_t)takeRegister(t); emitLoadWord(t, entry->reg, from, offset); }
    else if (entry->type == Double) { entry->kind = InDouble; entry->reg = (uint8_t)takeDouble(t); emitLoadDouble(t, entry->reg, from, offset); }
    else { entry->kind = Pair; entry->reg = (uint8_t)takeRegister(t); entry->reg2 = (uint8_t)takeRegister(t); emitLoadTwo(t, entry->reg, entry->reg2, from, offset); }
}
// The same once more, not from the stack itself.
static Entry anotherOf(Translator *t, int index)
{
    liftEntry(t, index);
    Entry entry = t->entries[index];
    useOf(t, &entry, 1);
    if (entry.kind == Pair && !entry.isBorrowed) emitHold(t, entry.reg, entry.reg2, entry.type);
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
    int variable = entry->kind == InVariable ? entry->value : -1, base, reg;
    size_t offset;
    placeOnStack(t, index, &base, &offset);
    if (entry->kind == InMemory) { base = entry->reg; offset = (size_t)entry->value; }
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
    int variable = entry->kind == InVariable ? entry->value : -1, base, reg;
    size_t offset;
    placeOnStack(t, index, &base, &offset);
    if (entry->kind == InMemory) { base = entry->reg; offset = (size_t)entry->value; }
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
    // Both halves at once where somebody may soon read them so: the processor waits long for two halves.
    if (entry->kind == InDouble) {
        if (base == 16) { emit(t, 0x9E660000u | R3(2, entry->reg, 0)); emitStoreTwo(t, 2, TagDouble, base, offset); }
        else { emitStoreDouble(t, entry->reg, base, offset); if (was != Double) emitStore(t, TagDouble, base, offset + 8); }
    } else if (entry->kind == InRegister) {
        if (entry->type == Boolean) emitConstant(t, 3, JS_TAG_BOOL);
        emitStoreTwo(t, entry->reg, entry->type == Boolean ? 3 : Zero, base, offset);
    } else if (entry->kind == Known) {
        if (entry->value) emitConstant(t, 2, (uint32_t)entry->value);
        if (entry->reg) emitConstant(t, 3, entry->reg);
        emitStoreTwo(t, entry->value ? 2 : Zero, entry->reg ? 3 : Zero, base, offset);
    } else {
        readEntry(t, t->depth - 1, &low, &high);
        if (isKept ? !isPlain(entry->type) : !isOwned(entry) && !isPlain(entry->type)) emitHold(t, low, high, entry->type);
        emitStoreTwo(t, low, high, base, offset);
    }
    if (!isKept) pop(t);
    if (!isPlain(was)) emitRelease(t, 0, 1, was);
}

static int isOnStack(const Translator *t, int variable) { for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InVariable && t->entries[index].value == variable) return 1; return 0; }
static void setVariable(Translator *t, int variable, int isKept)
{
    VariableState *state = &t->variables[variable];
    const Entry *top = &t->entries[t->depth - 1];
    if (t->loopAt && !t->inlineDepth && top->kind == InVariable && top->value != variable && t->variables[top->value].reg != None) { // from one register to another
        if (t->variables[top->value].type == Integer) integerOf(t, t->depth - 1); else if (t->variables[top->value].type == Double) doubleOf(t, t->depth - 1);
    }
    Entry last = t->entries[t->depth - 1];
    int base;
    size_t offset;
    if (last.kind == InVariable && last.value == variable) { if (!isKept) pop(t); return; }
    uint64_t bit = bitOf(t, variable);
    if (bit && isPlain(state->type) && last.kind == Known && (last.reg == JS_TAG_UNINITIALIZED || last.reg == JS_TAG_UNDEFINED) && !isKept && !isOnStack(t, variable)) {
        t->unset[last.reg == JS_TAG_UNDEFINED] &= ~bit;
        t->unset[last.reg == JS_TAG_UNINITIALIZED] |= bit;
        pop(t);
        forgetRegister(t, state);
        state->shape = state->class = 0; state->type = Nothing; state->isInitialized = last.reg == JS_TAG_UNDEFINED;
        return;
    }
    if (bit & (t->unset[0] | t->unset[1])) t->unset[0] &= ~bit, t->unset[1] &= ~bit;
    for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InVariable && t->entries[index].value == variable) writeEntry(t, index);
    int isLate = t->loopAt && !t->inlineDepth && !state->isCaptured && isPlain(state->type) && ((last.kind == InRegister && last.type == Integer) || last.kind == InDouble);
    state->isLate = 0;          // what it had nobody needs
    rawPlace(t, variable, &base, &offset);
    if (last.kind == InRegister || last.kind == InDouble) useOf(t, &last, 1);      // the variable has it, too
    if (!isLate) storeLast(t, base, offset, state->type, isKept); else if (!isKept) pop(t);
    forgetRegister(t, state);
    state->shape = state->class = 0;
    state->type = last.type;
    state->isInitialized = !(last.kind == Known && last.reg == JS_TAG_UNINITIALIZED);
    if (!isPlain(last.type)) t->mayHold[variable] = 1;
    if (t->inlineDepth && variable >= t->b->arg_count) t->entries[t->firstVariable + variable - t->b->arg_count].type = last.type;       // for whoever gives it back
    if (last.kind == InRegister || last.kind == InDouble) { state->reg = last.reg; state->isDouble = last.kind == InDouble; state->isLate = (uint8_t)isLate; }
}

// MARK: - Fast ways. Each says whether it could; if not, nothing has been written yet.

static int mayBeNumber(int type) { return type == Anything || type == Integer || type == Double; }

// Of the last two entries.
static int translateArithmetic(Translator *t, int opcode, int way)
{
    int left = t->depth - 2, right = t->depth - 1, a, b, to;
    int leftType = t->entries[left].type, rightType = t->entries[right].type;
    if (way == WayQuickJS || !mayBeNumber(leftType) || !mayBeNumber(rightType)) return 0;
    if (opcode == OP_mod && (way != WayIntegers || leftType == Double || rightType == Double)) {
        // Whole numbers below 2^53, though they may be in doubles. The rest has the sign of what is divided.
        a = doubleOf(t, left);
        b = doubleOf(t, right);
        to = takeDouble(t);
        emit(t, 0x1E60C000u | R3(0, a, 0));             // fabs
        emit(t, 0x1E60C000u | R3(1, b, 0));
        emit(t, 0x9E780000u | R3(0, 0, 0));             // fcvtzs x0, d0
        emit(t, 0x9E780000u | R3(1, 1, 0));
        emit(t, 0x9E620000u | R3(2, 0, 0));             // scvtf d2, x0
        emit(t, 0x9E620000u | R3(3, 1, 0));
        emit(t, 0x1E602000u | R3(0, 0, 2));
        stopIf(t, BRANCH_IF(NotEqual));
        emit(t, 0x1E602000u | R3(0, 1, 3));
        stopIf(t, BRANCH_IF(NotEqual));
        emit(t, 0xAA000000u | R3(2, 0, 1));
        emit(t, 0xD340FC00u | 53 << 16 | R3(2, 2, 0));  // lsr x2, x2, #53
        stopIf(t, 0xB5000000u | 2);
        stopIf(t, 0xB4000000u | 1);
        emit(t, 0x9AC00800u | R3(2, 0, 1));             // udiv
        emit(t, 0x9B008000u | R3(0, 2, 1) | 0u << 10);  // msub x0, x2, x1, x0
        emit(t, 0x9E620000u | R3(to, 0, 0));
        emit(t, 0x9E660000u | R3(1, a, 0));
        emit(t, 0x9E660000u | R3(0, to, 0));
        emit(t, 0x92410000u | R3(1, 1, 0));             // and x1, x1, #1 << 63
        emit(t, 0xAA000000u | R3(0, 0, 1));
        emit(t, 0x9E670000u | R3(to, 0, 0));
        pop(t); pop(t);
        pushDouble(t, to);
        return 1;
    }
    if (opcode == OP_mod || (opcode != OP_div && way == WayIntegers && leftType != Double && rightType != Double)) {
        const Entry *entry = &t->entries[right];
        int isKnown = entry->kind == Known, known = entry->value;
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
    const Entry *by = &t->entries[right];
    if (by->kind == Known && by->type == Integer && opcode != OP_shr) {
        uint32_t value = (uint32_t)by->value, instruction = 0;
        int bits = 32 - __builtin_clz(value | 1);
        if ((opcode == OP_and || opcode == OP_or || opcode == OP_xor) && value && value != UINT32_MAX && (value & (value + 1)) == 0) instruction = (opcode == OP_and ? 0x12000000u : opcode == OP_or ? 0x32000000u : 0x52000000u) | (uint32_t)(bits - 1) << 10;
        if (opcode == OP_or && !value) instruction = 0x11000000u;                                   // add w, w, #0: only that it is whole
        if (opcode == OP_shl) instruction = 0x53000000u | (-value & 31) << 16 | (31 - (value & 31)) << 10;
        if (opcode == OP_sar) instruction = 0x13000000u | (value & 31) << 16 | 31u << 10;
        if (instruction) {
            to = takeRegister(t);
            emit(t, instruction | R3(to, a, 0));
            pop(t); pop(t);
            pushRegister(t, Integer, to);
            return 1;
        }
    }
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

static void giveBack(Translator *t, int index) { int low = 0, high = 1; if (!isOwned(&t->entries[index])) return; readEntry(t, index, &low, &high); emitRelease(t, low, high, t->entries[index].type); }
static int mayBeText(int type) { return type == Anything || type == OtherReference; }
static void expectText(Translator *t, int high) { emit(t, 0x3100001Fu | (uint32_t)high << 5 | (uint32_t)-JS_TAG_STRING << 10); stopIf(t, BRANCH_IF(NotEqual)); }

// Whether the last two are the same text: a condition, as below.
static int translateSameText(Translator *t, int opcode)
{
    int left = t->depth - 2, right = t->depth - 1, a = 0, aTag = 1, b, bTag, to;
    if (t->inlineDepth || !mayBeText(t->entries[left].type) || !mayBeText(t->entries[right].type)) return -1;
    liftEntry(t, left);
    liftEntry(t, right);
    if (t->entries[left].kind != Pair) { a = takeRegister(t); aTag = takeRegister(t); t->uses[a]--; t->uses[aTag]--; t->uses[a]++; }
    readEntry(t, left, &a, &aTag);
    int isTaken = t->entries[left].kind != Pair;
    expectText(t, aTag);
    b = 1; bTag = 2;
    readEntry(t, right, &b, &bTag);
    expectText(t, bTag);
    to = takeRegister(t);
    emit(t, 0xEB00001Fu | R3(0, a, b));
    emitSetIf(t, to, Equal);
    uint32_t isSame = emitHole(t), known[3];
    emitLoadWord(t, 2, a, 0);
    emitLoadWord(t, 3, b, 0);
    emit(t, 0x4A000000u | R3(2, 2, 3));
    emit(t, 0x12007800u | R3(2, 2, 0));                         // are they as long, wide or not?
    known[0] = emitHole(t);
    emitLoadWord(t, 2, a, 4);
    emitLoadWord(t, 3, b, 4);
    emit(t, 0x0A000000u | R3(2, 2, 3));
    known[1] = emitHole(t);                                     // two names that are not the same one
    emitMove(t, 0, a);
    if (b != 1) emitMove(t, 1, b);
    emitBranchBack(t, BRANCH_LINK, t->comparing);
    emitMoveWord(t, to, 0);
    fillHere(t, isSame, BRANCH_IF(Equal));
    fillHere(t, known[0], BRANCH_NOT_ZERO(2));
    fillHere(t, known[1], 0x37000000u | 30u << 19 | 2);         // tbnz w2, #30
    giveBack(t, right);
    giveBack(t, left);
    if (isTaken) t->uses[a]--;
    pop(t); pop(t);
    t->uses[to]--;
    emitCompareWord(t, to, 0);
    return opcode == OP_strict_eq || opcode == OP_eq ? NotEqual : Equal;
}

static int isKnownNothing(const Entry *entry) { return entry->kind == Known && entry->type == Nothing && (entry->reg == JS_TAG_UNDEFINED || entry->reg == JS_TAG_NULL); }
static int isWithNothing(const Translator *t, int opcode) { return (opcode == OP_strict_eq || opcode == OP_strict_neq) && (isKnownNothing(&t->entries[t->depth - 1]) || isKnownNothing(&t->entries[t->depth - 2])); }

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
    // With undefined or null: only what kind it is matters.
    if (isWithNothing(t, opcode)) for (int one = left; one <= right; one++) {
        const Entry *nothing = &t->entries[one], *other = &t->entries[left + right - one];
        if (!isKnownNothing(nothing)) continue;
        int low = 0, high = 1, tag = nothing->reg;
        readEntry(t, left + right - one, &low, &high);
        emitCompareWord(t, high, (uint32_t)tag);
        if (isOwned(other)) {
            int is = takeRegister(t);
            emitSetIf(t, is, Equal);
            emitRelease(t, low, high, other->type);
            emitCompareWord(t, is, 1);
            t->uses[is]--;
        }
        pop(t); pop(t);
        return whole[order];
    }
    if (way == WayText) return translateSameText(t, opcode);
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

// Whether what is in the object stays as long as nothing is changed: somebody else has it, who stays, too.
static int staysThere(const Entry *entry) { return entry->kind == InVariable || entry->kind == InMemory || (entry->kind == Pair && entry->isBorrowed); }

// The number, + 1, of the code's JitShape for what was found; 0: it is only remembered in its slot.
static int shapeCell(Translator *t, const JitSlot *found)
{
    JitCode *jit = t->jit;
    uint32_t index = 0;
    if (!found->shape || jit->translations > MOST_FIXED || (found->mask && found->add > 30000)) return 0;
    while (index < jit->shapeCount && jit->shapes[index].shape != found->shape) index++;
    if (index == jit->shapeCount) {
        if (index == t->shapeRoom) return 0;
        jit->shapes[jit->shapeCount++] = (JitShape){ found->shape, 0 };
    }
    jit->shapes[index].isChain |= !found->mask;
    return (int)index + 1;
}

// A property where it was the last time. The straight way writes nothing to the stack; the long way, aside, writes all of it,
// and takes back what was only borrowed.
static int translateProperty(Translator *t, int opcode, int way)
{
    int index = t->depth - (opcode == OP_put_field ? 2 : 1), low = takeRegister(t), high = takeRegister(t), lowTaken = low, highTaken = high, stop, isKept = opcode == OP_get_field2;
    uint32_t atom = get_u32(t->code + t->place + 1);
    int isObjectOwned;
    if (way == WayQuickJS || (t->entries[index].type != Anything && t->entries[index].type != Object)) { t->uses[low]--; t->uses[high]--; return 0; }
    if (t->inlineDepth) { // there is no long way
        if (way != WaySlot && way != WayHeld) { failInline(t); return 1; }
        stopInline(t, BRANCH);
        t->count -= !t->hasFailed;
        t->stopCount -= !t->hasFailed;
        stop = t->stopHere;
        if (t->hasFailed) return 1;
    } else {
        // It may run functions, which may change what they share with this one.
        for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
        stop = newStop(t, StoppedHere);
    }
    objectOf(t, index, &low, &high, stop);
    isObjectOwned = isOwned(&t->entries[index]);
    const JitSlot *slot = way != WayGuess ? &t->jit->slots[t->slotNumbers[t->place + 1] + t->slotBase] : NULL;
    VariableState *variable = t->entries[index].kind == InVariable && !t->variables[t->entries[index].value].isCaptured ? &t->variables[t->entries[index].value] : NULL;
    int known = variable ? variable->shape : 0, cell = 0;
    size_t at = 0;
    if (slot) {
        JitSlot found = *slot;
        if (way == WayLoose) found.shape = NULL; else if (!found.shape && known) jitFindInShape(t->jit->shapes[known - 1].shape, atom, opcode == OP_put_field, &found);
        cell = shapeCell(t, &found);
        at = cell && found.mask ? found.add : 0;
        if (cell) {
            if (cell != known) {
                emitConstant(t, 3, (uintptr_t)&t->jit->shapes[cell - 1]);
                emitLoad(t, 0, low, offsetof(JSObject, shape));
                emitLoad(t, 1, 3, offsetof(JitShape, shape));
                emit(t, 0xEB00001Fu | R3(0, 0, 1));
                branchTo(t, BRANCH_IF(NotEqual), stop);
                if (variable) { variable->shape = (uint8_t)cell; variable->type = Object; }
            }
            if (found.mask) emitLoad(t, 16, low, offsetof(JSObject, prop)); else emitConstant(t, 16, found.add);
        }
    }
    if (cell) {
    } else if (slot) {
        emitConstant(t, 3, (uintptr_t)slot);
        emitLoad(t, 0, low, offsetof(JSObject, shape));
        emitLoadTwo(t, 1, 2, 3, offsetof(JitSlot, shape));
        emit(t, 0xEB00001Fu | R3(0, 0, 1));
        branchTo(t, BRANCH_IF(NotEqual), stop);
        emitLoad(t, 3, 3, offsetof(JitSlot, add));
        emitLoad(t, 16, low, offsetof(JSObject, prop));
        emit(t, 0x8A000000u | R3(16, 16, 2));
        emit(t, 0x8B000000u | R3(16, 16, 3));
    } else {
        emitLoad(t, 0, low, offsetof(JSObject, shape));
        emitConstant(t, 1, (uintptr_t)&t->jit->guesses[t->place]);
        emitLoadWord(t, 1, 1, 0);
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
    }
    int resultLow = None, resultHigh = None;
    if (opcode == OP_put_field) {
        t->hasEffect = 1;
        useOf(t, &t->entries[index], 1);
        storeLast(t, 16, at, Anything, 0);
        if (isObjectOwned) emitRelease(t, low, high, Object);
        useOf(t, &t->entries[index], -1);
        pop(t);
        t->uses[lowTaken]--; t->uses[highTaken]--;
    } else {
        int isBorrowed = way == WaySlot && staysThere(&t->entries[index]);
        resultLow = takeRegister(t); resultHigh = takeRegister(t);
        emitLoadTwo(t, resultLow, resultHigh, 16, at);
        if (!isBorrowed) emitHold(t, resultLow, resultHigh, Anything);
        if (!isKept) {
            if (isObjectOwned) emitRelease(t, low, high, Object);
            pop(t);
        }
        t->uses[lowTaken]--; t->uses[highTaken]--;
        pushPair(t, resultLow, resultHigh);
        t->entries[t->depth - 1].isBorrowed = (uint8_t)isBorrowed;
        if (isKept) t->entries[t->depth - 1].from = t->place + 1;
    }
    if (t->inlineDepth) return 1;
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)resultLow;
    stopAt(t, stop)->resultHigh = (uint8_t)resultHigh;
    if (resultLow != None) stopAt(t, stop)->result = t->entries[t->depth - 1];      // whether it is borrowed
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)(isKept ? index + 1 : index);        // so many are still there
    emitReached(t, opcode, way);        // the long way comes back behind this
    stopAt(t, stop)->back = t->count;
    return 1;
}

// [a, b]
static int translateArray(Translator *t)
{
    int count = get_u16(t->code + t->place + 1), first = t->depth - count, stop, low, high;
    if (t->inlineDepth || !MOST_SPARE || count >= SPARE_SIZES) return 0;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    emitConstant(t, 4, (uint64_t)count);
    emitBranchBack(t, BRANCH_LINK, t->listing);
    branchTo(t, 0xB4000000u, stop);
    // x16 stays while the elements go there, one after the other from the last.
    emitLoad(t, 16, 0, offsetof(JSObject, u.array.u.values));
    low = takeRegister(t);
    high = takeRegister(t);
    emitMove(t, low, 0);
    for (int index = count - 1; index >= 0; index--) storeLast(t, 16, sizeof(JSValue) * (size_t)index, Nothing, 0);
    emitConstant(t, high, (uint64_t)(int64_t)-1);
    pushPair(t, low, high);
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)low;
    stopAt(t, stop)->resultHigh = (uint8_t)high;
    stopAt(t, stop)->result = t->entries[t->depth - 1];
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)first;
    emitReached(t, OP_array_from, 0);
    stopAt(t, stop)->back = t->count;
    t->entries[t->depth - 1].type = Object;
    return 1;
}

// {}, or { a: 1 } with the shape it will have.
static int translateObject(Translator *t)
{
    int stop, low, high, count = fieldsOf(t, t->place);
    if (t->inlineDepth || !MOST_SPARE) return 0;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    low = takeRegister(t);
    high = takeRegister(t);
    emitConstant(t, 3, (uintptr_t)&t->jit->slots[t->jit->guesses[t->place + 1]]);
    emitLoad(t, 3, 3, offsetof(JitSlot, shape));
    branchTo(t, 0xB4000000u | 3, stop);
    emitBranchBack(t, BRANCH_LINK, t->making);
    branchTo(t, 0xB4000000u, stop);
    if (count) {
        emitLoad(t, 16, 0, offsetof(JSObject, prop));
        emitConstant(t, 3, JS_TAG_UNDEFINED);
        for (int index = 0; index < count; index++) emitStoreTwo(t, Zero, 3, 16, sizeof(JSProperty) * (size_t)index);
    }
    emitMove(t, low, 0);
    emitConstant(t, high, (uint64_t)(int64_t)-1);
    pushPair(t, low, high);
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)low;
    stopAt(t, stop)->resultHigh = (uint8_t)high;
    stopAt(t, stop)->result = t->entries[t->depth - 1];
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)(t->depth - 1);
    stopAt(t, stop)->back = t->count;
    t->entries[t->depth - 1].type = Object;
    return 1;
}

// A field of a literal, which has the shape already that it is to have in the end (jitObject).
static int translateField(Translator *t)
{
    const Field *field = &t->fields[t->place];
    int index = t->depth - 2, low, high, lowTaken, highTaken, stop;
    if (!field->object || t->inlineDepth || (t->entries[index].type != Anything && t->entries[index].type != Object)) return 0;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    low = lowTaken = takeRegister(t);
    high = highTaken = takeRegister(t);
    objectOf(t, index, &low, &high, stop);
    emitConstant(t, 3, (uintptr_t)&t->jit->slots[t->jit->guesses[field->object]]);
    emitLoad(t, 0, low, offsetof(JSObject, shape));
    emitLoad(t, 1, 3, offsetof(JitSlot, shape));
    emit(t, 0xEB00001Fu | R3(0, 0, 1));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoad(t, 16, low, offsetof(JSObject, prop));
    useOf(t, &t->entries[index], 1);
    storeLast(t, 16, sizeof(JSProperty) * field->index, Nothing, 0);
    useOf(t, &t->entries[index], -1);
    t->uses[lowTaken]--; t->uses[highTaken]--;
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = stopAt(t, stop)->resultHigh = None;
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)(index + 1);
    stopAt(t, stop)->back = t->count;
    return 1;
}

// this.name = value, where there has not been one: as jitAddKnown does it.
static int translateAdding(Translator *t, const JitSlot *slot)
{
    int index = t->depth - 2, low, high, lowTaken, highTaken, stop, isObjectOwned;
    JSObject like;
    uint32_t mask, wanted;
    size_t flags = offsetof(JSObject, class_id) - 2;
    memset(&like, 0, sizeof like); like.extensible = 1; memcpy(&wanted, (char *)&like + flags, 2);
    like.is_exotic = 1; like.jit_in_chain = 3; memcpy(&mask, (char *)&like + flags, 2);
    wanted &= 0xFFFF; mask &= 0xFFFF;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    low = lowTaken = takeRegister(t);
    high = highTaken = takeRegister(t);
    objectOf(t, index, &low, &high, stop);
    isObjectOwned = isOwned(&t->entries[index]);
    emitConstant(t, 3, (uintptr_t)slot);
    emitLoad(t, 0, low, offsetof(JSObject, shape));
    emitLoad(t, 1, 3, offsetof(JitSlot, shape));
    emitLoad(t, 2, 3, offsetof(JitSlot, add));                  // the shape it gets
    emit(t, 0xEB00001Fu | R3(0, 0, 1));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoadHalf(t, 3, low, flags);
    emitConstant(t, 1, mask);
    emit(t, 0x0A000000u | R3(3, 3, 1));
    emitCompareWord(t, 3, wanted);
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoadWord(t, 1, 0, offsetof(JSShape, prop_size));
    emitLoadWord(t, 3, 2, offsetof(JSShape, prop_size));
    emitCompareWords(t, 1, 3);
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitCountWord(t, 0xB8400000u, 0);                           // into w4: somebody else has to have the old one
    emitCompareWord(t, 4, 1);
    branchTo(t, BRANCH_IF(LessOrEqual), stop);
    emit(t, 0x51000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 0);
    emitCountWord(t, 0xB8400000u, 2);
    emit(t, 0x11000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 2);
    emitStore(t, 2, low, offsetof(JSObject, shape));
    emitLoadWord(t, 1, 2, offsetof(JSShape, prop_count));
    emitLoad(t, 16, low, offsetof(JSObject, prop));
    emit(t, 0x51000400u | R3(1, 1, 0));
    emit(t, 0x8B001000u | R3(16, 16, 1));
    t->hasEffect = 1;
    useOf(t, &t->entries[index], 1);
    storeLast(t, 16, 0, Nothing, 0);
    if (isObjectOwned) emitRelease(t, low, high, Object);
    useOf(t, &t->entries[index], -1);
    pop(t);
    t->uses[lowTaken]--; t->uses[highTaken]--;
    for (int variable = 0; variable < t->variableCount; variable++) t->variables[variable].shape = 0;        // it may be in one of them
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = stopAt(t, stop)->resultHigh = None;
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)index;
    emitReached(t, OP_put_field, WaySlot);
    stopAt(t, stop)->back = t->count;
    return 1;
}

// text.method, where the method was the last time. As long as nobody changes what texts inherit, it is there.
static int translateTextMethod(Translator *t)
{
    int index = t->depth - 1, stop, low, high, textLow = 0, textHigh = 1;
    if (t->inlineDepth || !mayBeText(t->entries[index].type)) return 0;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    if (t->entries[index].type != OtherReference || t->entries[index].kind != Pair) {
        readEntry(t, index, &textLow, &textHigh);
        emit(t, 0x3100001Fu | (uint32_t)textHigh << 5 | (uint32_t)-JS_TAG_STRING << 10);
        branchTo(t, BRANCH_IF(NotEqual), stop);
    } else { emit(t, 0x3100001Fu | (uint32_t)t->entries[index].reg2 << 5 | (uint32_t)-JS_TAG_STRING << 10); branchTo(t, BRANCH_IF(NotEqual), stop); }
    low = takeRegister(t);
    high = takeRegister(t);
    emitConstant(t, 3, (uintptr_t)&t->jit->slots[t->slotNumbers[t->place + 1] + t->slotBase]);
    emitLoad(t, 0, 3, offsetof(JitSlot, shape));
    emitLoad(t, 16, 3, offsetof(JitSlot, add));
    branchTo(t, 0xB4000000u, stop);
    emitLoad(t, 0, 3, offsetof(JitSlot, mask));                 // an object may have been here in between
    emitCompareWord(t, 0, GLOBAL_SLOT);
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoadTwo(t, low, high, 16, 0);
    pushPair(t, low, high);
    t->entries[t->depth - 1].isBorrowed = 1;
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)low;
    stopAt(t, stop)->resultHigh = (uint8_t)high;
    stopAt(t, stop)->result = t->entries[t->depth - 1];
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)index + 1;
    stopAt(t, stop)->back = t->count;
    return 1;
}

// A global variable where it was the last time.
static void translateGlobal(Translator *t)
{
    if (t->inlineDepth) { failInline(t); return; }
    int index = t->depth, stop, low, high;
    for (int variable = 0; variable < t->variableCount; variable++) if (t->variables[variable].isCaptured) { forgetRegister(t, &t->variables[variable]); t->variables[variable].type = Anything; t->variables[variable].isInitialized = t->variables[variable].shape = t->variables[variable].class = 0; }
    stop = newStop(t, StoppedHere);
    low = takeRegister(t);
    high = takeRegister(t);
    emitConstant(t, 3, (uintptr_t)&t->jit->slots[t->slotNumbers[t->place + 1] + t->slotBase]);
    emitLoad(t, 0, 3, offsetof(JitSlot, shape));
    emitLoad(t, 16, 3, offsetof(JitSlot, add));
    branchTo(t, 0xB4000000u, stop);
    emitLoadTwo(t, low, high, 16, 0);
    pushPair(t, low, high);
    t->entries[t->depth - 1].isBorrowed = 1;
    keepCached(t, stop);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)low;
    stopAt(t, stop)->resultHigh = (uint8_t)high;
    stopAt(t, stop)->result = t->entries[t->depth - 1];
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = (uint32_t)index;
    emitReached(t, t->code[t->place], 0);
    stopAt(t, stop)->back = t->count;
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

// The array in x`low`, which has w0 elements, gets one more, that is not written yet: if it has room for it and is as arrays usually are.
// Its new length is in w1.
static void emitMakeRoom(Translator *t, int low)
{
    JSObject like;
    uint32_t wanted;
    size_t flags = offsetof(JSObject, class_id) - 2;
    static const JSContext usual = { .std_array_prototype = 1 };
    size_t isUsual = 0;
    memset(&like, 0, sizeof like); like.extensible = 1; like.fast_array = 1; memcpy(&wanted, (char *)&like + flags, 2);
    wanted &= 0xFFFF;
    while (!((const uint8_t *)&usual)[isUsual]) isUsual++;
    emitLoad(t, 1, Context, offsetof(JSContext, array_shape));
    emitLoad(t, 2, low, offsetof(JSObject, shape));
    emit(t, 0xEB00001Fu | R3(0, 1, 2));
    stopIf(t, BRANCH_IF(NotEqual));
    emitAddConstant(t, 1, Context, (uint32_t)isUsual);
    emitLoadByte(t, 1, 1, 0);
    emitConstant(t, 2, ((const uint8_t *)&usual)[isUsual]);
    emit(t, 0x6A00001Fu | R3(0, 1, 2));                         // tst w1, w2
    stopIf(t, BRANCH_IF(Equal));
    emitLoadHalf(t, 1, low, flags);
    emitConstant(t, 2, wanted);
    emit(t, 0x0A000000u | R3(1, 1, 2));
    emitCompareWords(t, 1, 2);
    stopIf(t, BRANCH_IF(NotEqual));
    emitLoadWord(t, 1, low, offsetof(JSObject, u.array.u1.size));
    emitCompareWords(t, 0, 1);
    uint32_t hasRoom = emitHole(t);
    emitMove(t, 1, low);
    emitBranchBack(t, BRANCH_LINK, t->growing);
    stopIf(t, BRANCH_ZERO(0));
    emitLoadWord(t, 0, low, offsetof(JSObject, u.array.count));
    fillHere(t, hasRoom, BRANCH_IF(CarryClear));
    emitLoad(t, 2, low, offsetof(JSObject, prop));
    emitLoadTwo(t, 1, 3, 2, 0);
    stopIf(t, BRANCH_NOT_ZERO(3));
    emitCompareWords(t, 0, 1);
    stopIf(t, BRANCH_IF(NotEqual));
    emit(t, 0x11000400u | R3(1, 0, 0));
    emitStoreWord(t, 1, low, offsetof(JSObject, u.array.count));
    emitStoreWord(t, 1, 2, 0);
}

static int translateElement(Translator *t, int opcode, int way)
{
    // What nobody has come to yet is thought to be as elsewhere, if it is the same variable.
    const Entry *array = &t->entries[t->depth - (opcode == OP_put_array_el ? 3 : 2)];
    if (array->kind == InVariable && !t->inlineDepth) {
        uint8_t *usual = &t->jit->arrayClasses[array->value];
        if (way && way < WayText) *usual = (uint8_t)way;
        else if (!way && *usual && !t->jit->misses[t->place]) t->jit->ways[t->place] = (uint8_t)(way = *usual);
    }
    if (way == WayText) { // text[place]: one of the characters that are there already
        int at, low, high, lowTaken, highTaken, to, tag, first = t->depth - 2;
        if (opcode != OP_get_array_el || t->inlineDepth || !mayBeText(t->entries[first].type) || !mayBeNumber(t->entries[first + 1].type)) return 0;
        jitCharacters(t->b->realm);
        at = integerOf(t, first + 1);
        low = lowTaken = takeRegister(t);
        high = highTaken = takeRegister(t);
        readEntry(t, first, &low, &high);
        expectText(t, high);
        emitLoadWord(t, 0, low, 0);
        emitLoadWord(t, 1, low, 4);
        emitCompareWords(t, at, 0);                             // a wide one is far too long, taken like this: its first bit is set
        stopIf(t, BRANCH_IF(CarrySet));
        emitCompareWord(t, 0, 0);                               // tbnz would not reach the end of a long function
        stopIf(t, BRANCH_IF(Less));
        emit(t, 0x531C7400u | R3(1, 1, 0));
        stopIf(t, BRANCH_NOT_ZERO(1));
        emitLoad(t, 3, Runtime, offsetof(JSRuntime, jit_characters));
        stopIf(t, 0xB4000000u | 3);
        emitAddConstant(t, 16, low, sizeof(JSString));
        emit(t, 0x38606800u | R3(0, 16, at));
        to = takeRegister(t);
        tag = takeRegister(t);
        emit(t, 0xF8607800u | R3(to, 3, 0));
        emitConstant(t, tag, (uint64_t)(int64_t)JS_TAG_STRING);
        emitHold(t, to, tag, OtherReference);
        giveBack(t, first);
        pop(t); pop(t);
        t->uses[lowTaken]--; t->uses[highTaken]--;
        pushPair(t, to, tag);
        t->entries[t->depth - 1].type = OtherReference;
        return 1;
    }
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
    VariableState *variable = t->entries[index].kind == InVariable && !t->variables[t->entries[index].value].isCaptured ? &t->variables[t->entries[index].value] : NULL;
    if (!variable || variable->class != class) {
        emitLoadHalf(t, 0, low, offsetof(JSObject, class_id));
        emitCompareWord(t, 0, (uint32_t)class);
        stopIf(t, BRANCH_IF(NotEqual));
        if (variable) { variable->type = Object; variable->class = (uint8_t)class; }
    }
    emitLoadWord(t, 0, low, offsetof(JSObject, u.array.count));
    emitCompareWords(t, at, 0);
    if (!way && isPut) { // the next one, if there is room
        uint32_t isThere = emitHole(t);
        stopIf(t, BRANCH_IF(NotEqual));
        emitMakeRoom(t, low);
        emitLoad(t, 16, low, offsetof(JSObject, u.array.u.values));
        emit(t, 0x8B001000u | R3(16, 16, at));
        emitStoreTwo(t, Zero, Zero, 16, 0);
        fillHere(t, isThere, BRANCH_IF(CarryClear));
    } else stopIf(t, BRANCH_IF(CarrySet));
    if (way && isPut) {
        emitLoad(t, 0, low, offsetof(JSObject, u.array.u1.typed_array));
        emitLoad(t, 0, 0, offsetof(JSTypedArray, buffer));
        emitLoad(t, 0, 0, offsetof(JSObject, u.array_buffer));
        emitLoadByte(t, 0, 0, offsetof(JSArrayBuffer, immutable));
        stopIf(t, BRANCH_NOT_ZERO(0));
    }
    emitLoad(t, 16, low, offsetof(JSObject, u.array.u.values));
    t->hasEffect |= isPut;
    if (!way) {
        emit(t, 0x8B001000u | R3(16, 16, at));
        if (isPut) {
            useOf(t, &t->entries[index], 1);
            storeLast(t, 16, 0, Anything, 0);
            if (isObjectOwned) emitRelease(t, low, high, Object);
            useOf(t, &t->entries[index], -1);
            pop(t); pop(t);
        } else {
            int resultLow = takeRegister(t), resultHigh = takeRegister(t), isBorrowed = opcode == OP_get_array_el && staysThere(&t->entries[index]);
            emitLoadTwo(t, resultLow, resultHigh, 16, 0);
            if (!isBorrowed) emitHold(t, resultLow, resultHigh, Anything);
            pop(t);
            if (opcode == OP_get_array_el) { if (isObjectOwned) emitRelease(t, low, high, Object); pop(t); }
            pushPair(t, resultLow, resultHigh);
            t->entries[t->depth - 1].isBorrowed = (uint8_t)isBorrowed;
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
    if (way == WayText && !t->inlineDepth && mayBeText(t->entries[index].type)) {
        low = lowTaken = takeRegister(t);
        high = highTaken = takeRegister(t);
        readEntry(t, index, &low, &high);
        expectText(t, high);
        to = takeRegister(t);
        emitLoadWord(t, to, low, 0);
        emit(t, 0x12007800u | R3(to, to, 0));                   // without its first bit
        giveBack(t, index);
        pop(t);
        t->uses[lowTaken]--; t->uses[highTaken]--;
        pushRegister(t, Integer, to);
        return 1;
    }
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
    if (t->inlineDepth) { // of the function that is inside: it may be a variable of whoever that is in
        int from;
        size_t offset;
        const Entry *function = &t->entries[t->plainAt];
        if (function->kind == InMemory) { from = function->reg; offset = (size_t)function->value; } else placeOnStack(t, t->plainAt, &from, &offset);
        emitLoad(t, 16, from, offset);
        emitLoad(t, 16, 16, offsetof(JSObject, u.func.var_refs));
        emitLoad(t, 16, 16, sizeof(JSVarRef *) * (size_t)number);
        if (isPut) for (Level *level = t->outer; level; level = level->outer) for (int index = 0; index < level->variableCount; index++) {
            VariableState *variable = &level->variables[index];
            if (!variable->isCaptured) continue;
            forgetRegister(t, variable);
            variable->type = Anything;
            variable->isInitialized = variable->shape = variable->class = 0;
        }
    } else emitLoad(t, 16, Closures, sizeof(JSVarRef *) * (size_t)number);
    emitLoad(t, 16, 16, offsetof(JSVarRef, pvalue));
    if (isPut) {
        if (isChecked) { emitLoad(t, 0, 16, 8); emitCompareWord(t, 0, JS_TAG_UNINITIALIZED); stopIf(t, BRANCH_IF(Equal)); }
        t->hasEffect = 1;
        storeLast(t, base, 0, Anything, isKept);
        return;
    }
    int low = takeRegister(t), high = takeRegister(t);
    emitLoadTwo(t, low, high, 16, 0);
    if (isChecked) { emitCompareWord(t, high, JS_TAG_UNINITIALIZED); stopIf(t, BRANCH_IF(Equal)); }
    pushPair(t, low, high);
    t->entries[t->depth - 1].isBorrowed = 1;        // the variable has it
    if (t->live && !t->inlineDepth) t->entries[t->depth - 1].from = noteCalled(t, *JS_VALUE_GET_OBJ(t->live->cur_func)->u.func.var_refs[number]->pvalue);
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
    emit(t, 0x71000400u | R3(Turns, Turns, 0));
    uint32_t goesOn = emitHole(t);
    emitBranchBack(t, BRANCH_LINK, t->asking);
    branchTo(t, BRANCH_IF(LessOrEqual), t->leaveHere);
    fillHere(t, goesOn, BRANCH_IF(Greater));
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
    if (way == WayObject && (entry->type == Anything || entry->type == Object)) {
        static const JSObject strange = { .is_HTMLDDA = 1 };
        size_t flag = 0;
        int low = 0, high = 1;
        while (!((const uint8_t *)&strange)[flag]) flag++;
        readEntry(t, t->depth - 1, &low, &high);
        reg = takeRegister(t);
        emitMoveWord(t, reg, low);
        emitCompareWord(t, high, JS_TAG_UNDEFINED);
        uint32_t isPlainOne = emitHole(t);
        emit(t, 0x3100041Fu | (uint32_t)high << 5);
        stopIf(t, BRANCH_IF(NotEqual));
        emitLoadByte(t, 2, low, flag);
        emitConstant(t, 3, ((const uint8_t *)&strange)[flag]);
        emit(t, 0x6A00001Fu | R3(0, 2, 3));
        stopIf(t, BRANCH_IF(NotEqual));
        emitConstant(t, reg, 1);
        if (isOwned(entry)) emitRelease(t, low, high, Object);
        fillHere(t, isPlainOne, BRANCH_IF(LowerOrSame));
        writeEntries(t, t->depth - 1);
        jumpTo(t, ifTrue ? BRANCH_NOT_ZERO(reg) : BRANCH_ZERO(reg), target);
        t->uses[reg]--;
        pop(t);
        return;
    }
    writeEntries(t, t->depth);
    forgetVariables(t, 0);
    emitMove(t, 0, Context);
    int base;
    size_t offset;
    placeOnStack(t, t->depth - 1, &base, &offset);
    emitLoadTwo(t, 1, 2, base, offset);
    emitCall(t, (const void *)JS_ToBoolFree);
    t->depth--;
    jumpTo(t, ifTrue ? BRANCH_NOT_ZERO(0) : BRANCH_ZERO(0), target);
}

// `switch` compares its value with one case after the other: a copy of it, the number, ===, and a jump to the next if not.
typedef struct { int32_t value; uint32_t from, body; } Case;
#define CASES_MOST 80
static uint32_t caseAt(const uint8_t *code, uint32_t length, uint32_t place, Case *one)       // where the next is, or 0: this is none
{
    uint32_t at = place + 1;
    if (place + 5 > length || code[place] != OP_dup) return 0;
    if (code[at] >= OP_push_minus1 && code[at] <= OP_push_7) one->value = code[at] - OP_push_0;
    else if (code[at] == OP_push_i8) one->value = get_i8(code + at + 1);
    else if (code[at] == OP_push_i16) one->value = get_i16(code + at + 1);
    else if (code[at] == OP_push_i32 && place + 9 < length) one->value = (int32_t)get_u32(code + at + 1);
    else return 0;
    at += short_opcode_info(code[at]).size;
    if (at + 3 > length || code[at] != OP_strict_eq || (code[at + 1] != OP_if_false8 && code[at + 1] != OP_if_false)) return 0;
    one->from = place;
    one->body = at + 1 + short_opcode_info(code[at + 1]).size;
    uint32_t next = jumpTarget(code, at + 1);
    return next > at + 1 && one->body < length && next < length ? next : 0;
}
// The cases from here on, if they are worth a table; *end: where it goes if it is none of them.
static int switchAt(const uint8_t *code, uint32_t length, uint32_t place, Case *cases, uint32_t *end)
{
    int count = 0;
    int64_t least = INT32_MAX, most = INT32_MIN;
    for (uint32_t next; count < CASES_MOST && (next = caseAt(code, length, place, &cases[count])); place = next, count++) {
        if (cases[count].value < least) least = cases[count].value;
        if (cases[count].value > most) most = cases[count].value;
    }
    *end = place;
    return count >= 4 && most - least < 300 ? count : 0;
}

// Its value is on top. A table of jumps to the cases, for a whole number; what else it may be is compared from here on.
// Whether nothing else can be.
static int translateSwitch(Translator *t, const Case *cases, int count, uint32_t end)
{
    Entry *entry = &t->entries[t->depth - 1];
    int isWhole = entry->type == Integer, reg = 0, base;
    int32_t least = INT32_MAX, most = INT32_MIN;
    size_t offset;
    uint32_t isOther = 0;
    if (!isWhole && entry->type != Anything) return 0;
    if (isWhole) reg = integerOf(t, t->depth - 1);
    flushLate(t);
    writeEntries(t, t->depth);
    for (int index = 0; index < count; index++) { if (cases[index].value < least) least = cases[index].value; if (cases[index].value > most) most = cases[index].value; }
    if (!isWhole) {
        placeOnStack(t, t->depth - 1, &base, &offset);
        emitLoadTwo(t, 0, 1, base, offset);
        isOther = emitHole(t);
        entry->type = Integer;
    }
    emitConstant(t, 1, (uint32_t)least);
    emit(t, 0x4B000000u | R3(0, reg, 1));                                   // sub w0, value, least
    emitCompareWord(t, 0, (uint32_t)(most - least));
    jumpTo(t, BRANCH_IF(Higher), end);
    emit(t, 0x10000000u | 3 << 5 | 16);                                     // adr x16, to behind the next two
    emit(t, 0x8B204A10u);                                                   // add x16, x16, w0, uxtw #2
    emit(t, 0xD61F0000u | 16 << 5);
    for (int32_t value = least; ; value++) {
        int index = 0;
        while (index < count && cases[index].value != value) index++;
        jumpTo(t, BRANCH, index < count ? cases[index].body : end);
        if (value == most) break;
    }
    if (!isWhole) { fillHere(t, isOther, BRANCH_NOT_ZERO(1)); entry->type = Anything; }
    return isWhole;
}

// MARK: - One instruction

static void translateCase(Translator *t, uint32_t place, int size)
{
    int opcode = t->code[place], format = short_opcode_info(opcode).fmt, takes = short_opcode_info(opcode).n_pop, gives = short_opcode_info(opcode).n_push, touchesVariables;
    if (format == OP_FMT_npop || format == OP_FMT_npop_u16) takes += get_u16(t->code + place + 1);
    if (format == OP_FMT_npopx) takes += opcode - OP_call0;
    touchesVariables = format == OP_FMT_loc || format == OP_FMT_loc8 || format == OP_FMT_arg || format == OP_FMT_none_loc || format == OP_FMT_none_arg || format == OP_FMT_atom_u16;
    writeEntries(t, t->depth);
    if (opcode == OP_add_loc && JIT_KNOWS(opcode)) { // changes only that one
        int variable = t->b->arg_count + t->code[place + 1];
        needAllVariables(t);
        forgetVariables(t, 0);
        forgetRegister(t, &t->variables[variable]);
        t->variables[variable].type = Anything;
        t->variables[variable].class = t->variables[variable].shape = 0;
        t->mayHold[variable] = 1;
        touchesVariables = 0;
    } else forgetVariables(t, touchesVariables);
    if (touchesVariables) { memset(t->mayHold, 1, (size_t)t->variableCount); needAllVariables(t); }
    emitCase(t, place, t->depth);
    emitReached(t, opcode, WayQuickJS);
    t->depth -= takes;
    for (int index = 0; index < gives; index++) push(t, OnStack, Anything);
}

enum { NotReached = 0xFFFF };           // instead of a depth
static int translateAccessor(Translator *t, int opcode);
// `const x = ...` in a loop: whether the variable gets its value on the straight way from here before anybody asks for it.
static int isPutBeforeRead(const Translator *t, uint32_t place)
{
    int variable = t->b->arg_count + get_u16(t->code + place + 1), which[2];
    if (!t->loopAt || t->inlineDepth || t->variables[variable].isCaptured) return 0;
    for (uint32_t at = place + 3; at < (uint32_t)t->b->byte_code_len; at += (uint32_t)short_opcode_info(t->code[at]).size) {
        int opcode = t->code[at], format = short_opcode_info(opcode).fmt;
        if (t->isTarget[at] || isCondition(opcode) || format == OP_FMT_label || format == OP_FMT_label8 || format == OP_FMT_label16 || format == OP_FMT_atom_label_u8 || format == OP_FMT_atom_label_u16 || format == OP_FMT_label_u16) return 0;
        if (format == OP_FMT_atom_u16 || opcode == OP_return || opcode == OP_return_undef || t->depths[at] == NotReached) return 0;
        if (opcode == OP_set_loc_uninitialized) { if (t->b->arg_count + get_u16(t->code + at + 1) == variable) return 0; continue; }
        for (int count = variablesAt(t, at, which); count--;) if (which[count] == variable) return opcode == OP_put_loc || opcode == OP_put_loc8 || (opcode >= OP_put_loc0 && opcode <= OP_put_loc3);
    }
    return 0;
}
// What it had is given back. A plain value may stay in memory, as nobody will look.
static void dropVariable(Translator *t, int variable)
{
    VariableState *state = &t->variables[variable];
    int base;
    size_t offset;
    for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InVariable && t->entries[index].value == variable) writeEntry(t, index);
    state->isLate = 0;
    if (!isPlain(state->type)) {
        rawPlace(t, variable, &base, &offset);
        emitLoadTwo(t, 0, 1, base, offset);
        uint32_t over = emitHole(t);
        emitConstant(t, 3, JS_TAG_UNDEFINED);
        emitStoreTwo(t, Zero, 3, base, offset);
        emitRelease(t, 0, 1, Object);
        fillHere(t, over, BRANCH_NOT_NEGATIVE(1));
    }
    forgetRegister(t, state);
    state->type = Nothing;
    state->isInitialized = 1;
    state->shape = state->class = 0;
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
    case OP_push_atom_value: case OP_push_empty_string: { // the function has it as long as it is there
        JSAtom atom = opcode == OP_push_empty_string ? JS_ATOM_empty_string : get_u32(operand);
        if (t->inlineDepth || __JS_AtomIsTaggedInt(atom) || t->rt->atom_array[atom]->atom_type != JS_ATOM_TYPE_STRING) return 0;
        int low = takeRegister(t), high = takeRegister(t);
        emitConstant(t, low, (uintptr_t)t->rt->atom_array[atom]);
        emitConstant(t, high, (uint64_t)(int64_t)JS_TAG_STRING);
        pushPair(t, low, high);
        t->entries[t->depth - 1].type = OtherReference;
        t->entries[t->depth - 1].isBorrowed = 1;
        return 1;
    }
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
        needVariable(t, variable);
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
    case OP_set_loc_uninitialized: if (isPutBeforeRead(t, place)) { dropVariable(t, arguments + get_u16(operand)); return 1; }
        pushKnown(t, JS_TAG_UNINITIALIZED, 0); t->entries[last + 1].type = Nothing; setVariable(t, arguments + get_u16(operand), 0); return 1;
    case OP_push_this: {
        if (way == WayQuickJS) return 0;
        int low = takeRegister(t), high = takeRegister(t);
        emitLoadTwo(t, low, high, Frame, offsetof(JitFrame, this_obj));
        emit(t, 0x3100041Fu | (uint32_t)high << 5);
        stopIf(t, BRANCH_IF(NotEqual));
        emitHold(t, low, high, Object);
        pushPair(t, low, high);
        t->entries[last + 1].type = Object;
        return 1;
    }
    case OP_get_var: case OP_get_var_undef:
        if (get_u32(operand) == JS_ATOM_undefined) { pushKnown(t, JS_TAG_UNDEFINED, 0); return 1; }     // nobody can change that one
        translateGlobal(t); return 1;
    case OP_check_ctor:
        if (way != 0) return 0;
        emitLoad(t, 0, Frame, offsetof(JitFrame, isConstructed));
        stopIf(t, 0xB4000000u);
        return 1;
    case OP_plus:
        if (t->entries[last].type == Boolean) {
            int low = 0, high = 1, to;
            readEntry(t, last, &low, &high);
            to = takeRegister(t);
            emitMoveWord(t, to, low);
            becomes(t, last, InRegister, Integer, to);
        }
        return t->entries[last].type == Integer || t->entries[last].type == Double;
    case OP_lnot: {
        int low = 0, high = 1, to;
        if (t->entries[last].kind == Known && t->entries[last].type != Anything) { int isTrue = t->entries[last].type != Nothing && t->entries[last].value; pop(t); pushKnown(t, JS_TAG_BOOL, !isTrue); return 1; }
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

    case OP_define_field: return JIT_KNOWS(OP_object) && translateField(t);
    case OP_object: return JIT_KNOWS(OP_define_field) && translateObject(t);
    case OP_array_from: return translateArray(t);
    case OP_put_field: {
        const JitSlot *slots = &t->jit->slots[t->slotNumbers[place + 1] + t->slotBase];
        int type = t->entries[last - 1].type;
        if (way == WayAccessor) return translateAccessor(t, opcode);
        if (!t->inlineDepth && (way == WaySlot || way == WayHeld || way == WayLoose) && !slots[0].shape && slots[1].shape && slots[1].mask == ADD_SLOT && (type == Anything || type == Object)) return translateAdding(t, &slots[1]);
        return translateProperty(t, opcode, way);
    }
    case OP_get_field2: if (way == WayText) return translateTextMethod(t);
    // fall through
    case OP_get_field: if (way == WayAccessor) return translateAccessor(t, opcode);
        return translateProperty(t, opcode, way);
    case OP_get_array_el: case OP_get_array_el2: case OP_put_array_el: return translateElement(t, opcode, way);
    case OP_get_length: return translateLength(t, way);
    default: return 0;
    }
}

#if JIT_KNOWS_CALLS
// The class of an object in x`low`, which is not to be something else.
static void expectClass(Translator *t, int low, int class) { emitLoadHalf(t, 0, low, offsetof(JSObject, class_id)); emitCompareWord(t, 0, (uint32_t)class); stopIf(t, BRANCH_IF(NotEqual)); }

// One of Math's, from what is in registers. QuickJS gives a whole number wherever there is one; so does this if it is for them.
static void translateMath(Translator *t, int way, int first)
{
    int isTwo = way == WayMin || way == WayMax || way == (WayMin | WAY_REAL) || way == (WayMax | WAY_REAL), kind = way & ~WAY_REAL, type = t->entries[first].type, other = isTwo ? t->entries[first + 1].type : Integer, isWhole = !(way & WAY_REAL), to;
    if (way != WaySqrt && type == Integer && other == Integer) isWhole = 1;
    else if (kind >= WayAbs && (type == Double || other == Double)) isWhole = 0;
    if (isWhole && (kind >= WayAbs || type == Integer)) {
        int a = integerOf(t, first), b = isTwo ? integerOf(t, first + 1) : 0;
        to = takeRegister(t);
        if (isTwo) { emitCompareWords(t, a, b); emit(t, 0x1A800000u | R3(to, a, b) | (uint32_t)(kind == WayMin ? Less : Greater) << 12); }
        else if (kind == WayAbs) {
            emit(t, 0x7100001Fu | (uint32_t)a << 5);
            emit(t, 0x5A800400u | R3(to, a, a) | (uint32_t)GreaterOrEqual << 12);          // the other way round if it is less
            emitCompareWord(t, to, 0);
            stopIf(t, BRANCH_IF(Less));         // the least there is
        } else emitMoveWord(t, to, a);
        pushRegister(t, Integer, to);
        return;
    }
    int a = doubleOf(t, first);
    if (!isWhole) {
        static const uint32_t ops[] = { 0x1E654000u, 0x1E64C000u, 0x1E65C000u, 0x1E60C000u, 0x1E605800u, 0x1E604800u, 0x1E61C000u };
        int b = isTwo ? doubleOf(t, first + 1) : 0;
        to = takeDouble(t);
        emit(t, ops[kind - WayFloor] | R3(to, a, b));
        pushDouble(t, to);
        return;
    }
    emit(t, (kind == WayFloor ? 0x9E700000u : kind == WayCeil ? 0x9E680000u : 0x9E780000u) | R3(0, a, 0));
    emit(t, 0xEB20C01Fu | R3(0, 0, 0));             // is it more than 32 bits?
    stopIf(t, BRANCH_IF(NotEqual));
    uint32_t over = emitHole(t);                    // 0 may be -0, or what comes of no number: not from 0 to just below 1
    emit(t, 0x9E660000u | R3(1, a, 0));
    emit(t, 0xD2E7FE02u);
    emit(t, 0xEB00001Fu | R3(0, 1, 2));
    stopIf(t, BRANCH_IF(CarrySet));
    fillBranch(t, over, BRANCH_NOT_ZERO(0), t->count);
    to = takeRegister(t);
    emitMoveWord(t, to, 0);
    pushRegister(t, Integer, to);
}

// list.push(value) of an array with room for it, and text.charCodeAt(place).
static int translateListCall(Translator *t, int way)
{
    int first = t->depth - 1, low = takeRegister(t), high = takeRegister(t), lowTaken = low, highTaken = high, to;
    objectOf(t, first - 1, &low, &high, -1);
    expectClass(t, low, JS_CLASS_C_FUNCTION);
    emitLoad(t, 0, low, offsetof(JSObject, u.cfunc.c_function));
    emitConstant(t, 1, way == WayPush ? (uintptr_t)js_array_push : (uintptr_t)js_string_charCodeAt);
    emit(t, 0xEB00001Fu | R3(0, 0, 1));
    stopIf(t, BRANCH_IF(NotEqual));
    if (way == WayPush) { emitLoadHalf(t, 0, low, offsetof(JSObject, u.cfunc.magic)); stopIf(t, BRANCH_NOT_ZERO(0)); }
    low = lowTaken; high = highTaken;
    if (way == WayCharCode) {
        if (!mayBeNumber(t->entries[first].type)) { stopIf(t, BRANCH); }
        int at = integerOf(t, first);
        readEntry(t, first - 2, &low, &high);
        emit(t, 0x3100001Fu | (uint32_t)high << 5 | (uint32_t)-JS_TAG_STRING << 10);
        stopIf(t, BRANCH_IF(NotEqual));
        emitLoadWord(t, 0, low, 0);                             // its length, and whether it is wide
        emitLoadWord(t, 1, low, 4);                             // how it has its characters
        emit(t, 0x12007800u | R3(2, 0, 0));                     // and w2, w0, #0x7fffffff
        emitCompareWords(t, at, 2);
        stopIf(t, BRANCH_IF(CarrySet));
        emit(t, 0x531C7400u | R3(1, 1, 0));                     // ubfx w1, w1, #28, #2
        stopIf(t, BRANCH_NOT_ZERO(1));
        to = takeRegister(t);
        emitAddConstant(t, 16, low, sizeof(JSString));
        emit(t, 0x36F80000u | 3 << 5 | 0);                      // tbz w0, #31, to behind the next two
        emit(t, 0x78607800u | R3(to, 16, at));
        emit(t, BRANCH | 2);
        emit(t, 0x38606800u | R3(to, 16, at));
        t->uses[lowTaken]--; t->uses[highTaken]--;
        pop(t);
    } else {
        objectOf(t, first - 2, &low, &high, -1);
        emitLoadWord(t, 0, low, offsetof(JSObject, u.array.count));
        emitMakeRoom(t, low);
        t->hasEffect = 1;
        to = takeRegister(t);
        emitMoveWord(t, to, 1);
        emitLoad(t, 16, low, offsetof(JSObject, u.array.u.values));
        emit(t, 0x8B001000u | R3(16, 16, 0));
        storeLast(t, 16, 0, Nothing, 0);
        t->uses[lowTaken]--; t->uses[highTaken]--;
    }
    giveBack(t, first - 1);
    giveBack(t, first - 2);
    pop(t); pop(t);
    pushRegister(t, Integer, to);
    return 1;
}

// map.get(key)
static int translateMapGet(Translator *t)
{
    int first = t->depth - 1, low = takeRegister(t), high = takeRegister(t), lowTaken = low, highTaken = high, key = 2, keyTag = 3;
    if (t->inlineDepth) { t->uses[low]--; t->uses[high]--; return 0; }
    objectOf(t, first - 1, &low, &high, -1);
    expectClass(t, low, JS_CLASS_C_FUNCTION);
    emitLoad(t, 0, low, offsetof(JSObject, u.cfunc.c_function));
    emitConstant(t, 1, (uintptr_t)js_map_get);
    emit(t, 0xEB00001Fu | R3(0, 0, 1));
    stopIf(t, BRANCH_IF(NotEqual));
    emitLoadHalf(t, 0, low, offsetof(JSObject, u.cfunc.magic));
    stopIf(t, BRANCH_NOT_ZERO(0));
    low = lowTaken; high = highTaken;
    objectOf(t, first - 2, &low, &high, -1);
    expectClass(t, low, JS_CLASS_MAP);
    emitLoad(t, 1, low, offsetof(JSObject, u.map_state));
    stopIf(t, 0xB4000000u | 1);
    if (t->entries[first].kind == Pooled) { emitConstant(t, 3, (uintptr_t)&t->b->cpool[t->entries[first].value]); emitLoadTwo(t, 2, 3, 3, 0); }
    else {
        readEntry(t, first, &key, &keyTag);
        if (key != 2) emitMove(t, 2, key);
        if (keyTag != 3) emitMove(t, 3, keyTag);
    }
    emitBranchBack(t, BRANCH_LINK, t->finding);
    t->uses[lowTaken]--; t->uses[highTaken]--;
    int resultLow = takeRegister(t), resultHigh = takeRegister(t);
    emitMove(t, resultLow, 0);
    emitMove(t, resultHigh, 1);
    emitHold(t, resultLow, resultHigh, Anything);
    for (int index = first; index >= first - 2; index--) giveBack(t, index);
    pop(t); pop(t); pop(t);
    pushPair(t, resultLow, resultHigh);
    return 1;
}

// Math.imul and others of Math, and numbers of a DataView with the lower byte first. Below the arguments: the function, and what it is called on.
static int translateKnownCall(Translator *t, int way, int count)
{
    if (way == WayMapGet) return translateMapGet(t);
    if (way == WayPush || way == WayCharCode) return translateListCall(t, way);
    int isMath = way >= WayFloor && way <= WaySqrt;
    int first = t->depth - count, isImul = way == WayImul, isSet = way >= WaySetView, class = way == WayGetFar ? JS_CLASS_UINT32_ARRAY : (way & 0x3F) + JS_CLASS_UINT8C_ARRAY;
    int size = isImul || isMath ? 0 : 1 << typed_array_size_log2(class), valueCount = isSet ? 2 : 1, isDouble = class == JS_CLASS_FLOAT32_ARRAY || class == JS_CLASS_FLOAT64_ARRAY, value = 0, to = 0, low, high, isWhole;
    if (isImul || isMath) { for (int index = first; index < t->depth; index++) if (!mayBeNumber(t->entries[index].type)) return 0; }
    else {
        const Entry *order = count > valueCount ? &t->entries[first + valueCount] : NULL;
        if (size > 1 && !(order && order->kind == Known && order->type == Boolean && order->value)) return 0;
        if (order && order->kind != Known) return 0;
        if (!mayBeNumber(t->entries[first].type) || (isSet && !mayBeNumber(t->entries[first + 1].type))) return 0;
        if (t->entries[first - 2].type != Anything && t->entries[first - 2].type != Object) return 0;
    }
    // Is it that function?
    low = takeRegister(t); high = takeRegister(t);
    int lowTaken = low, highTaken = high;
    objectOf(t, first - 1, &low, &high, -1);
    expectClass(t, low, JS_CLASS_C_FUNCTION);
    emitLoad(t, 0, low, offsetof(JSObject, u.cfunc.c_function));
    static double (*const ofMath[])(double) = { js_math_floor, js_math_ceil, js_math_trunc, js_math_fabs, NULL, NULL, js_math_sqrt };
    int kind = way & ~WAY_REAL, isTwo = isMath && (kind == WayMin || kind == WayMax);
    emitConstant(t, 1, isTwo ? (uintptr_t)js_math_min_max : isMath ? (uintptr_t)ofMath[kind - WayFloor] : isImul ? (uintptr_t)js_math_imul : isSet ? (uintptr_t)js_dataview_setValue : (uintptr_t)js_dataview_getValue);
    emit(t, 0xEB00001Fu | R3(0, 0, 1));
    stopIf(t, BRANCH_IF(NotEqual));
    if (!isImul && (!isMath || isTwo)) { emitLoadHalf(t, 0, low, offsetof(JSObject, u.cfunc.magic)); emitCompareWord(t, 0, isTwo ? kind == WayMax : (uint32_t)class); stopIf(t, BRANCH_IF(NotEqual)); }
    t->uses[lowTaken]--; t->uses[highTaken]--;
    if (isMath) {
        translateMath(t, way, first);
        Entry made = t->entries[--t->depth];        // its register stays taken
        giveBack(t, first - 1);
        giveBack(t, first - 2);
        while (t->depth > first - 2) pop(t);
        t->entries[t->depth++] = made;
        return 1;
    }
    if (isImul) {
        int a = bitsOf(t, first), b = bitsOf(t, first + 1);
        to = takeRegister(t);
        emit(t, 0x1B007C00u | R3(to, a, b));
        isWhole = 1;
    } else {
        int at = integerOf(t, first);
        if (isSet) value = isDouble ? doubleOf(t, first + 1) : bitsOf(t, first + 1);
        low = lowTaken = takeRegister(t); high = highTaken = takeRegister(t);
        objectOf(t, first - 2, &low, &high, -1);
        expectClass(t, low, JS_CLASS_DATAVIEW);
        emitLoad(t, 1, low, offsetof(JSObject, u.typed_array));
        emitLoadWord(t, 0, 1, offsetof(JSTypedArray, length));
        emit(t, 0x91000000u | R3(3, at, 0) | (uint32_t)size << 10);             // its upper half is zero: a place below 0 is far too large
        emit(t, 0xEB00001Fu | R3(0, 3, 0));
        stopIf(t, BRANCH_IF(Higher));
        emitLoad(t, 2, 1, offsetof(JSTypedArray, buffer));
        emitLoad(t, 2, 2, offsetof(JSObject, u.array_buffer));
        emitLoadWord(t, 1, 1, offsetof(JSTypedArray, offset));
        emitLoadWord(t, 3, 2, offsetof(JSArrayBuffer, byte_length));            // 0 if there is nothing left of it
        emit(t, 0x8B000000u | R3(0, 0, 1));
        emit(t, 0xEB00001Fu | R3(0, 0, 3));
        stopIf(t, BRANCH_IF(Higher));
        if (isSet) { emitLoadByte(t, 0, 2, offsetof(JSArrayBuffer, immutable)); stopIf(t, BRANCH_NOT_ZERO(0)); t->hasEffect = 1; }
        emitLoad(t, 2, 2, offsetof(JSArrayBuffer, data));
        emit(t, 0x8B000000u | R3(16, 2, 1));
        t->uses[lowTaken]--; t->uses[highTaken]--;
        isWhole = !isDouble && way != WayGetFar;
        if (isSet) switch (class) {
            case JS_CLASS_FLOAT32_ARRAY: emit(t, 0x1E624000u | R3(0, value, 0)); emit(t, 0xBC206800u | R3(0, 16, at)); break;
            case JS_CLASS_FLOAT64_ARRAY: emit(t, 0xFC206800u | R3(value, 16, at)); break;
            default: emit(t, (size == 1 ? 0x38206800u : size == 2 ? 0x78206800u : 0xB8206800u) | R3(value, 16, at)); break;
        } else {
            to = isWhole ? takeRegister(t) : takeDouble(t);
            switch (class) {
            case JS_CLASS_INT8_ARRAY: emit(t, 0x38E06800u | R3(to, 16, at)); break;
            case JS_CLASS_UINT8_ARRAY: emit(t, 0x38606800u | R3(to, 16, at)); break;
            case JS_CLASS_INT16_ARRAY: emit(t, 0x78E06800u | R3(to, 16, at)); break;
            case JS_CLASS_UINT16_ARRAY: emit(t, 0x78606800u | R3(to, 16, at)); break;
            case JS_CLASS_INT32_ARRAY: emit(t, 0xB8606800u | R3(to, 16, at)); break;
            case JS_CLASS_UINT32_ARRAY:
                if (isWhole) { emit(t, 0xB8606800u | R3(to, 16, at)); emitCompareWord(t, to, 0); stopIf(t, BRANCH_IF(Less)); }
                else { emit(t, 0xB8606800u | R3(0, 16, at)); emit(t, 0x1E630000u | R3(to, 0, 0)); }
                break;
            case JS_CLASS_FLOAT32_ARRAY: emit(t, 0xBC606800u | R3(to, 16, at)); emit(t, 0x1E22C000u | R3(to, to, 0)); break;
            default: emit(t, 0xFC606800u | R3(to, 16, at)); break;
            }
        }
    }
    giveBack(t, first - 1);
    giveBack(t, first - 2);
    while (t->depth > first - 2) pop(t);
    if (isSet) pushKnown(t, JS_TAG_UNDEFINED, 0); else if (isWhole) pushRegister(t, Integer, to); else pushDouble(t, to);
    return 1;
}
#endif

static void emitCallByC(Translator *t, uint32_t next, int depth, int count, int isMethod, uint32_t place)     // place: with WAS_INLINE
{
    emitFrame(t);
    emitUnset(t, t->unset);
    emitMove(t, 0, Frame);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)depth));
    emitAddConstant(t, 2, Bytecode, next);
    emitConstant(t, 3, (uint64_t)count);
    emitConstant(t, 4, (uint64_t)isMethod);
    emitConstant(t, 5, place);
    emitCall(t, (const void *)jitCall);
    emitBranchBack(t, BRANCH_NOT_ZERO(0), t->failing);
}

static int knowsCalls(void)
{
#if JIT_KNOWS_CALLS && defined(JIT_LEARN)
    return !jitLeftOut[0];
#else
    return JIT_KNOWS_CALLS;
#endif
}

#if JIT_KNOWS_CALLS
static int jitFindDepths(Translator *t, uint16_t *depths, uint8_t *isTarget, uint32_t *waiting);
static int changesSomething(const Translator *t, int opcode, uint32_t place);

static void placeOfThis(const Translator *t, int index, int *base, size_t *offset)
{
    const Entry *entry = &t->entries[index];
    if (entry->kind == InMemory) { *base = entry->reg; *offset = (size_t)entry->value; } else placeOnStack(t, index, base, offset);
}

// The machine code of the function called, instead of the call. It may only stop before it has changed anything: then the call
// is done as one. 0: it cannot be, and nothing was written yet.
static int translateInline(Translator *t, int opcode, uint32_t next, int count)
{
    int first = t->depth - count, isOutermost = !t->inlineDepth, isPlain = opcode != OP_call_method && opcode != OP_tail_call_method, below = isPlain ? 1 : 2, wasEffect = t->hasEffect, outerPlain = t->plainAt;
    uint32_t from = t->entries[first - 1].from;
    JSFunctionBytecode *b = NULL;
    if (!isPlain) {
        b = from & FROM_LIVE ? t->called[from & 0xFF] : from ? jitCalleeAt(t->jit->slots + t->slotBase, t->slotNumbers, from - 1) : NULL;
        if (from & FROM_LIVE && (!isOutermost || b == t->b)) return 0;
        if (from & FROM_LIVE && b->byte_code_len <= INLINE_LENGTH && (!b->jit || b->jit->isStale || !t->jit->guardCount)) { t->jit->waits = 1; return 0; }
    }
    else if (isOutermost && t->live) {
        const Entry *function = &t->entries[first - 1];
        if (function->kind == InVariable) {
            JSValue now = function->value < t->b->arg_count ? t->live->arg_buf[function->value] : t->live->var_buf[function->value - t->b->arg_count];
            from = noteCalled(t, now);
            if (JS_VALUE_GET_TAG(now) == JS_TAG_UNDEFINED || JS_VALUE_GET_TAG(now) == JS_TAG_UNINITIALIZED) t->jit->waits = 1;
        }
        if (from & FROM_LIVE) b = t->called[from & 0xFF];
        if (b && b->byte_code_len <= INLINE_LENGTH && (!b->jit || b->jit->isStale || !t->jit->guardCount)) { t->jit->waits = 1; return 0; }
        if (b && b == t->b) return 0;
    }
    uint32_t firstJump = t->jumpCount, place, following, length;
    if (!b || t->count > MOST_INSTRUCTIONS / 2 || count > 255 || !jitCanInline(b, count | (isPlain ? IS_PLAIN : 0), t->inlineDepth, t->b->realm) || t->guardsUsed == t->jit->guardCount || t->slotsUsed + b->jit->ownSlots > t->jit->slotCount || t->depth + b->var_count + b->stack_size > t->stackSize + INLINE_ROOM) return 0;
    length = (uint32_t)b->byte_code_len;
    if (isOutermost) flushLate(t);
    // What is in registers goes to the stack, but numbers stay in them, too; what is in variables stays there. The method is
    // left where it was found: only a call done as one needs it again.
    VariableState given[256];
    int low = 0, high = 1, base;
    size_t offset;
    if (b->arg_count > 200) return 0;
    if (isPlain) for (int index = 0; index < t->depth; index++) { // what it may change; and the function stays where it can be found
        const Entry *entry = &t->entries[index];
        if (entry->kind == InVariable ? t->variables[entry->value].isCaptured : index == first - 1) writeEntry(t, index);
    }
    for (int index = 0; index < t->depth; index++) {
        Entry *entry = &t->entries[index];
        if (index == first - 1 || entry->kind == InVariable || entry->kind == InMemory || entry->kind == InSlot) continue;
        if (index >= first && index < first + b->arg_count && (entry->kind == InDouble || (entry->kind == InRegister && entry->type == Integer))) {
            given[index - first] = (VariableState){ .reg = entry->reg, .isDouble = entry->kind == InDouble };
            useOf(t, entry, 1);
        } else if (index >= first && index < first + b->arg_count) given[index - first] = (VariableState){ .reg = None };
        writeEntry(t, index);
    }
    for (int index = 0; index < b->arg_count; index++) {
        Entry *entry = &t->entries[first + index];
        VariableState *state = &given[index];
        if (entry->kind == InVariable) {
            *state = t->variables[entry->value];
            if (state->reg != None) { if (state->isDouble) t->doubleUses[state->reg]++; else t->uses[state->reg]++; }
            placeOfVariable(t, entry->value, &base, &offset);
        } else if (entry->kind == InMemory) { *state = (VariableState){ .reg = None }; base = entry->reg; offset = (size_t)entry->value; }
        else placeOnStack(t, first + index, &base, &offset);
        state->type = entry->type;
        state->isInitialized = 1; state->isCaptured = 0;
        state->base = (uint8_t)base; state->offset = (uint32_t)offset;
    }
    if (t->hasFailed) return 1;
    // Is it that function? The guard is NULL when that is no more.
    t->jit->guards[t->guardsUsed] = (JitInside){ b, (uint32_t)(isOutermost ? t->place : t->inlineSite), t->slotsUsed };
    if (isOutermost) {
        Entry *method = &t->entries[first - 1], was = *method;
        if (!isPlain) *method = (Entry){ .kind = InSlot, .type = Anything };
        memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
        *method = was;
        t->depthBefore = t->inlineFloor = t->depth;
        t->inlineSite = t->place;
        t->elsewhere = newStop(t, StoppedHere);
        stopAt(t, t->elsewhere)->isCall = CaseCall;
        stopAt(t, t->elsewhere)->next = next;
        stopAt(t, t->elsewhere)->argumentCount = count;
        stopAt(t, t->elsewhere)->isMethod = !isPlain;
        stopAt(t, t->elsewhere)->isInlined = 1;
        stopAt(t, t->elsewhere)->isTail = opcode == OP_tail_call_method || opcode == OP_tail_call;
        t->hasEffect = 0;
        t->stopHere = -1;
        if (!isPlain && isOwned(&was)) { writeEntry(t, first - 1); stopAt(t, t->elsewhere)->entries[first - 1] = t->entries[first - 1]; }
    } else if (isOwned(&t->entries[first - 1])) { failInline(t); return 1; }
    else { // what was written just now has a reference, which has to be given back if this stops
        memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
        t->stopHere = -1;
    }
    readEntry(t, first - 1, &low, &high);
    if (!isPlain) { placeOnStack(t, first - 1, &base, &offset); emitStoreTwo(t, low, high, base, offset); }      // should it be called after all
    t->inlineDepth++;
    if (t->entries[first - 1].type != Object) { emit(t, 0x3100041Fu | (uint32_t)high << 5); stopInline(t, BRANCH_IF(NotEqual)); }
    emitConstant(t, 2, (uintptr_t)&t->jit->guards[t->guardsUsed++]);
    emitLoad(t, 0, low, offsetof(JSObject, u.func.function_bytecode));
    emitLoad(t, 2, 2, 0);
    emit(t, 0xEB00001Fu | R3(0, 0, 2));
    stopInline(t, BRANCH_IF(NotEqual));
    t->inlineDepth--;
    letGoOfRegisters(t);
    memset(t->held, 0, sizeof t->held);
    memset(t->doubleHeld, 0, sizeof t->doubleHeld);
    if (!isPlain && t->entries[first - 1].kind != OnStack) { useOf(t, &t->entries[first - 1], -1); t->entries[first - 1] = (Entry){ .kind = InSlot, .type = Anything }; }
    // The entries' variables are not those of the function inside.
    Entry *kept = js_malloc_rt(t->rt, sizeof(Entry) * (size_t)(t->depth + 1));
    if (!kept) { t->hasFailed = 1; return 1; }
    memcpy(kept, t->entries, sizeof(Entry) * (size_t)t->depth);
    for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InVariable) {
        placeOfVariable(t, t->entries[index].value, &base, &offset);
        t->entries[index] = (Entry){ .kind = InMemory, .type = t->entries[index].type, .reg = (uint8_t)base, .value = (int32_t)offset };
    }

    Level outer = t->level;
    int hadLoop = t->hasLoop, instructions = t->instructionCount, hadStartLoop = t->hasStartLoop, after = t->depth, variables = b->arg_count + b->var_count;
    uint8_t *isTarget = js_mallocz_rt(t->rt, length + 1);
    uint16_t *depths = js_malloc_rt(t->rt, (length + 1) * sizeof *depths);
    uint32_t *waiting = js_malloc_rt(t->rt, (length + 1) * sizeof *waiting);
    t->inlineDepth++;
    t->b = b; t->code = b->byte_code_buf; t->ways = b->jit->ways; t->slotNumbers = b->jit->guesses; t->slotBase = t->slotsUsed;
    memcpy(t->jit->slots + t->slotsUsed, b->jit->slots, b->jit->ownSlots * sizeof *t->jit->slots);
    t->slotsUsed += b->jit->ownSlots;
    t->variableCount = 0; t->outer = &outer; t->firstVariable = after; t->base = after + b->var_count; t->sameAsThis = -1;
    t->variables = js_mallocz_rt(t->rt, sizeof *t->variables * (size_t)(variables + 1));
    t->mayHold = js_mallocz_rt(t->rt, (size_t)variables + 1);
    t->landings = js_mallocz_rt(t->rt, (length + 1) * sizeof *t->landings);
    t->merged = js_mallocz_rt(t->rt, (length + 1) * sizeof *t->merged);
    t->isTarget = isTarget; t->depths = depths;
    if (!isTarget || !depths || !waiting || !t->variables || !t->mayHold || !t->landings || !t->merged) { t->hasFailed = 1; goto done; }
    if (jitFindDepths(t, depths, isTarget, waiting) < 0) { failInline(t); goto done; }
    isTarget[length] = TargetForward;           // its end, with the result on the stack
    depths[length] = 1;
    for (int index = 0; index < variables; index++) {
        if (index < b->arg_count) { t->variables[index] = given[index]; continue; }
        placeOnStack(t, after + index - b->arg_count, &base, &offset);
        t->variables[index] = (VariableState){ .reg = None, .type = Nothing, .isInitialized = 1, .base = (uint8_t)base, .offset = (uint32_t)offset };
    }
    t->variableCount = variables;
    if (b->var_count) emitConstant(t, 0, JS_TAG_UNDEFINED);
    for (int index = 0; index < b->var_count; index++) {
        placeOnStack(t, t->depth, &base, &offset);
        emitStoreTwo(t, Zero, 0, base, offset);
        push(t, OnStack, Nothing);
    }
    place = 0;
    int thisVariable = jitThisVariable(b, &place);
    // `this` has to be an object, which it is not checked for again.
    if (isPlain) { thisVariable = -1; t->plainAt = first - 1; }
    else if (t->entries[first - 2].type != Object) {
        memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
        t->depthBefore = t->depth;
        t->stopHere = -1;
        placeOfThis(t, first - 2, &base, &offset);
        emitLoad(t, 0, base, offset + 8);
        emit(t, 0x3100041Fu);
        stopInline(t, BRANCH_IF(NotEqual));
        t->entries[first - 2].type = Object;
    }
    if (thisVariable >= 0) {
        t->sameAsThis = b->arg_count + thisVariable;
        placeOfThis(t, first - 2, &base, &offset);
        t->variables[t->sameAsThis].type = Object; t->variables[t->sameAsThis].base = (uint8_t)base; t->variables[t->sameAsThis].offset = (uint32_t)offset;
        if (kept[first - 2].kind == InVariable) t->variables[t->sameAsThis].shape = outer.variables[kept[first - 2].value].shape;
    }
    int goesOn = 1;
    for (; place < length && !t->hasFailed; place = following) {
        int instruction = t->code[place], itsWay = t->ways[place];
        following = place + short_opcode_info(instruction).size;
        if (depths[place] == 0xFFFF) { goesOn = 0; continue; }
        t->place = place;
        if (isTarget[place] || !goesOn) {
            if (goesOn) { writeEntries(t, t->depth); mergeInto(t, place); }
            const uint8_t *merged = t->merged[place];
            forgetRegisters(t);
            if (place && !merged) { failInline(t); break; }
            t->depth = t->base + depths[place];
            for (int index = 0; merged && index < variables; index++) {
                t->variables[index].type = merged[index] & 0x7F; t->variables[index].isInitialized = merged[index] >> 7; t->variables[index].shape = merged[variables + depths[place] + index]; t->variables[index].class = merged[2 * variables + depths[place] + 1 + index];
                if (index >= b->arg_count) t->entries[after + index - b->arg_count].type = index == t->sameAsThis ? Nothing : merged[index] & 0x7F;
            }
            for (int index = 0; merged && index < depths[place]; index++) t->entries[t->base + index] = (Entry){ .kind = OnStack, .type = merged[variables + index] };
            t->isFramed = t->isAlwaysFramed || (merged && merged[2 * variables + depths[place]]);
            t->landings[place] = t->count * 4;
        }
        if (t->depth != t->base + depths[place]) { failInline(t); break; }
        goesOn = 1;
        freeRegisters(t, instruction);
        if (changesSomething(t, instruction, place)) settleBorrowed(t);
        memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
        t->depthBefore = t->depth;
        t->stopHere = -1;
        holdRegisters(t);
        switch (instruction) {
        case OP_goto: case OP_goto8: case OP_goto16: writeEntries(t, t->depth); jumpTo(t, BRANCH, jumpTarget(t->code, place)); goesOn = 0; break;
        case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8:
            if (itsWay == WayQuickJS && t->entries[t->depth - 1].type != Integer && t->entries[t->depth - 1].type != Boolean) { failInline(t); break; }
            translateCondition(t, instruction, jumpTarget(t->code, place), itsWay);
            break;
        case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq: {
            int isJump = following < length && isCondition(t->code[following]) && !isTarget[following], condition = JIT_KNOWS(instruction) ? translateComparison(t, instruction, itsWay) : -1;
            if (condition < 0) { failInline(t); break; }
            if (isJump) {
                writeEntries(t, t->depth);
                jumpTo(t, BRANCH_IF(jumpsIfTrue(t->code[following]) ? condition : condition ^ 1), jumpTarget(t->code, following));
                following += short_opcode_info(t->code[following]).size;
            } else { int to = takeRegister(t); emitSetIf(t, to, condition); pushRegister(t, Boolean, to); }
            break;
        }
        case OP_push_this: {
            placeOfThis(t, first - 2, &base, &offset);
            push(t, InMemory, Object)->reg = (uint8_t)base;
            t->entries[t->depth - 1].value = (int32_t)offset;
            break;
        }
        case OP_call_method: case OP_tail_call_method: {
            int given = get_u16(t->code + place + 1);
            if (!(itsWay != WayCall && itsWay != WayQuickJS && translateKnownCall(t, itsWay, given)) && !(itsWay == WayCall && translateInline(t, instruction, following, given))) { failInline(t); break; }
            if (instruction == OP_tail_call_method) goto returned;
            break;
        }
        case OP_return_undef: pushKnown(t, JS_TAG_UNDEFINED, 0);
        // fall through
        case OP_return:
        returned:
            if (t->depth > t->base + 1) { // something nobody wanted is below the result
                liftEntry(t, t->depth - 1);
                for (int index = t->base; index < t->depth - 1; index++) { giveBack(t, index); useOf(t, &t->entries[index], -1); }
                t->entries[t->base] = t->entries[t->depth - 1];
                t->depth = t->base + 1;
            }
            if (t->depth != t->base + 1) { failInline(t); break; }
            goesOn = 0;
            if (following >= length && !t->merged[length]) { goesOn = 1; break; }       // the only end there is
            writeEntries(t, t->depth);
            if (following < length) jumpTo(t, BRANCH, length); else mergeInto(t, length);
            break;
        default:
            if (!JIT_KNOWS(instruction) || !translateFast(t, place, instruction, itsWay)) failInline(t);
            break;
        }
        letGoOfRegisters(t);
    }
    if (t->hasFailed) goto done;
    if (t->merged[length]) {
        const uint8_t *merged = t->merged[length];
        forgetRegisters(t);
        t->isFramed = t->isAlwaysFramed || merged[2 * variables + 1];
        t->landings[length] = t->count * 4;
        t->depth = t->base + 1;
        t->entries[t->base] = (Entry){ .kind = OnStack, .type = merged[variables] };
        for (int index = b->arg_count; index < variables; index++) t->entries[after + index - b->arg_count].type = index == t->sameAsThis ? Nothing : merged[index] & 0x7F;
    }
    // The result goes into registers, with a reference of its own.
    {
        Entry *result = &t->entries[t->base];
        if (result->kind == OnStack) liftEntry(t, t->base);
        else if (result->kind == Pair && result->isBorrowed) { emitHold(t, result->reg, result->reg2, result->type); result->isBorrowed = 0; }
        else if (result->kind == InVariable || result->kind == InMemory || result->kind == Pooled) {
            if (result->type == Integer) integerOf(t, t->base);
            else if (result->type == Double) doubleOf(t, t->base);
            else {
                int type = result->type, own = takeRegister(t), tag = takeRegister(t);
                low = own; high = tag;
                readEntry(t, t->base, &low, &high);
                emitHold(t, low, high, type);
                becomes(t, t->base, Pair, type, low);
                result->reg2 = (uint8_t)high;
            }
        }
    }
    for (int index = 0; index < variables; index++) forgetRegister(t, &t->variables[index]);
    for (int index = first - below; index < t->base; index++) giveBack(t, index);
    for (uint32_t index = firstJump; index < t->jumpCount; index++) {
        uint32_t landing = t->landings[t->jumps[index].target];
        if (!landing) { failInline(t); goto done; }
        fillBranch(t, t->jumps[index].at, t->out[t->jumps[index].at], landing / 4);
    }
    t->jumpCount = firstJump;
done:
    if (t->merged) for (uint32_t index = 0; index <= length; index++) js_free_rt(t->rt, t->merged[index]);
    js_free_rt(t->rt, t->merged); js_free_rt(t->rt, t->landings); js_free_rt(t->rt, t->mayHold); js_free_rt(t->rt, t->variables);
    js_free_rt(t->rt, isTarget); js_free_rt(t->rt, depths); js_free_rt(t->rt, waiting);
    Entry result = t->entries[t->base];
    result.from = 0;
    if (result.type == OtherReference) result.type = Anything;
    t->level = outer;
    t->inlineDepth--;
    t->hasLoop = hadLoop; t->instructionCount = instructions; t->hasStartLoop = hadStartLoop;
    t->depth = first - below;
    t->plainAt = outerPlain;
    for (int index = 0; index < t->depth; index++) if (t->entries[index].kind == InMemory) t->entries[index] = kept[index];
    js_free_rt(t->rt, kept);
    t->entries[t->depth++] = result;
    if (isOutermost) {
        keepCached(t, t->elsewhere);
        stopAt(t, t->elsewhere)->depthAfter = t->depth;
        stopAt(t, t->elsewhere)->result = result;
        stopAt(t, t->elsewhere)->back = t->count;
        t->hasEffect = wasEffect;
        t->stopHere = -1;
    }
    memset(t->held, 0, sizeof t->held);
    memset(t->doubleHeld, 0, sizeof t->doubleHeld);
    return 1;
}
#endif

static void translateCallOf(Translator *t, int opcode, uint32_t next, int count, int way);
static void translateCall(Translator *t, int opcode, uint32_t next)
{
    translateCallOf(t, opcode, next, opcode >= OP_call0 && opcode <= OP_call3 ? opcode - OP_call0 : get_u16(t->code + t->place + 1), t->ways[t->place]);
}
// object.name or object.name = value, where a function gets or sets it: that is a call, which may be inside.
static int translateAccessor(Translator *t, int opcode)
{
#if JIT_KNOWS_CALLS
    int isPut = opcode == OP_put_field, index = t->depth - 1 - isPut, low, high, lowTaken, highTaken, function, tag;
    uint32_t next = t->place + 5;
    const JitAccessor *accessor = jitAccessorAt(t->jit, t->place);
    if (t->inlineDepth || !knowsCalls() || !accessor || !accessor->slot.shape || !accessor->function || t->depth + 1 > t->stackSize || t->calledCount == 32 || (t->entries[index].type != Anything && t->entries[index].type != Object)) return 0;
    const JitSlot slot = accessor->slot;
    int cell = shapeCell(t, &slot);
    if (!cell) return 0;
    if (isPut) liftEntry(t, t->depth - 1);
    low = lowTaken = takeRegister(t);
    high = highTaken = takeRegister(t);
    objectOf(t, index, &low, &high, -1);
    VariableState *variable = t->entries[index].kind == InVariable && !t->variables[t->entries[index].value].isCaptured ? &t->variables[t->entries[index].value] : NULL;
    if (!variable || variable->shape != cell) {
        emitConstant(t, 3, (uintptr_t)&t->jit->shapes[cell - 1]);
        emitLoad(t, 0, low, offsetof(JSObject, shape));
        emitLoad(t, 1, 3, offsetof(JitShape, shape));
        emit(t, 0xEB00001Fu | R3(0, 0, 1));
        stopIf(t, BRANCH_IF(NotEqual));
        if (variable) { variable->shape = (uint8_t)cell; variable->type = Object; t->entries[index].type = Object; }
    }
    if (slot.mask) emitLoad(t, 16, low, offsetof(JSObject, prop)); else emitConstant(t, 16, slot.add);
    t->uses[lowTaken]--; t->uses[highTaken]--;
    function = takeRegister(t);
    tag = takeRegister(t);
    emitLoad(t, function, 16, (slot.mask ? slot.add : 0) + (isPut ? offsetof(JSProperty, u.getset.setter) : offsetof(JSProperty, u.getset.getter)));
    stopIf(t, 0xB4000000u | (uint32_t)function);
    emitConstant(t, tag, (uint64_t)(int64_t)-1);
    // As a call has it on the stack: the object, the function, and the value.
    Entry value = t->entries[t->depth - 1];
    if (isPut) t->depth--;
    pushPair(t, function, tag);
    t->entries[t->depth - 1].type = Object;
    t->entries[t->depth - 1].isBorrowed = 1;
    t->entries[t->depth - 1].from = FROM_LIVE | (uint32_t)t->calledCount;
    t->called[t->calledCount++] = accessor->function;
    if (isPut) t->entries[t->depth++] = value;
    uint32_t stops = t->asideCount;
    translateCallOf(t, OP_call_method, next, isPut, WayCall);
    if (!isPut || t->hasFailed) return 1;
    giveBack(t, t->depth - 1);
    pop(t);
    for (uint32_t number = stops; number < t->asideCount; number++) if (t->aside[number].isInlined) {
        t->aside[number].drops = 1;
        t->aside[number].depthAfter = t->depth;
        t->aside[number].back = t->count;
    }
    return 1;
#else
    return 0;
#endif
}
static void translateCallOf(Translator *t, int opcode, uint32_t next, int count, int way)
{
    int isMethod = opcode == OP_call_method || opcode == OP_tail_call_method, first = t->depth - count;
#if JIT_KNOWS_CALLS
    if (isMethod && way != WayCall && way != WayQuickJS && knowsCalls() && translateKnownCall(t, way, count)) return;
    if (way == WayCall && knowsCalls() && translateInline(t, opcode, next, count)) return;
#endif
    writeEntries(t, t->depth);
    forgetVariables(t, 0);
    if (!knowsCalls()) {
        emitCallByC(t, next, t->depth, count, isMethod, t->place);
        t->depth -= count + 1 + isMethod;
        push(t, OnStack, Anything);
        return;
    }
    // A function with machine code gets, in x0 to x4, itself, this, where the arguments are, and how many; its result comes in x0 and x1.
    memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
    t->depthBefore = t->depth;
    int elsewhere = newStop(t, StoppedHere), thrown = newStop(t, StoppedByException), functionType = t->entries[first - 1].type;
    stopAt(t, elsewhere)->isCall = CaseCall;
    stopAt(t, thrown)->isCall = CaseThrown;
    stopAt(t, elsewhere)->next = stopAt(t, thrown)->next = next;
    stopAt(t, elsewhere)->argumentCount = count;
    stopAt(t, elsewhere)->isMethod = isMethod;
    emitLoadTwo(t, 0, 1, Stack, sizeof(JSValue) * (size_t)(first - 1));
    if (functionType != Object) { emit(t, 0x3100041Fu | 1 << 5); branchTo(t, BRANCH_IF(NotEqual), elsewhere); }
    emitLoadHalf(t, 1, 0, offsetof(JSObject, class_id));
    emitCompareWord(t, 1, JS_CLASS_BYTECODE_FUNCTION);
    branchTo(t, BRANCH_IF(NotEqual), elsewhere);
    emitLoad(t, 16, 0, offsetof(JSObject, u.func.function_bytecode));
    emitLoad(t, 16, 16, offsetof(JSFunctionBytecode, jit_call));
    branchTo(t, 0xB4000000u | 16, elsewhere);
    emitLoad(t, 6, Frame, offsetof(JitFrame, sf));
    emitAddConstant(t, 7, Bytecode, next);
    emitStore(t, 7, 6, offsetof(JSStackFrame, cur_pc));
    if (isMethod) emitLoadTwo(t, 1, 2, Stack, sizeof(JSValue) * (size_t)(first - 2));
    else { emitConstant(t, 1, 0); emitConstant(t, 2, JS_TAG_UNDEFINED); }
    emitAddConstant(t, 3, Stack, (uint32_t)(sizeof(JSValue) * (size_t)first));
    emitConstant(t, 4, (uint64_t)count);
    emit(t, 0xD63F0000u | 16 << 5);
    emitCompareWord(t, 1, JS_TAG_EXCEPTION);
    branchTo(t, BRANCH_IF(Equal), thrown);
    int resultLow = takeRegister(t), resultHigh = takeRegister(t);
    emitMove(t, resultLow, 0);
    emitMove(t, resultHigh, 1);
    // The arguments were variables of the function's: there may be something else in them now.
    for (int index = first - 1 - isMethod; index < t->depth; index++) {
        int type = index < first ? t->entries[index].type : Anything;
        if (isPlain(type)) continue;
        emitLoadTwo(t, 0, 1, Stack, sizeof(JSValue) * (size_t)index);
        emitRelease(t, 0, 1, index == first - 1 ? Object : type);
    }
    t->depth = first - 1 - isMethod;
    pushPair(t, resultLow, resultHigh);
    stopAt(t, elsewhere)->depthAfter = t->depth;
    stopAt(t, elsewhere)->resultLow = (uint8_t)resultLow;
    stopAt(t, elsewhere)->resultHigh = (uint8_t)resultHigh;
    stopAt(t, elsewhere)->back = t->count;
#ifdef JIT_LEARN
    emitConstant(t, 16, (uintptr_t)&jitReached[0][0]); emitLoad(t, 17, 16, 0); emitAddConstant(t, 17, 17, 1); emitStore(t, 17, 16, 0);
#endif
}

// new F(...), where F is machine code and its objects begin with a shape that is known: an object that was used before, and a call.
static int translateConstruct(Translator *t, uint32_t next)
{
    int count = get_u16(t->code + t->place + 1), first = t->depth - count, stop, thrown;
    static const JSFunctionBytecode derived = { .is_derived_class_constructor = 1 };
    size_t isDerived = 0;
    JSObject like;
    uint32_t constructor = 0;
    if (!knowsCalls() || !MOST_SPARE || t->inlineDepth) return 0;
    while (!((const uint8_t *)&derived)[isDerived]) isDerived++;
    memset(&like, 0, sizeof like); like.is_constructor = 1; memcpy(&constructor, (char *)&like + HEAD_OF_OBJECT, 2);
    const JitSlot *slot = &t->jit->slots[t->jit->guesses[t->place + 1]];
    writeEntries(t, t->depth);
    forgetVariables(t, 0);
    memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
    t->depthBefore = t->depth;
    stop = newStop(t, StoppedHere);
    thrown = newStop(t, StoppedByException);
    stopAt(t, thrown)->isCall = CaseThrown;
    stopAt(t, thrown)->next = next;
    emitLoadTwo(t, 5, 6, Stack, sizeof(JSValue) * (size_t)(first - 2));
    emitLoad(t, 7, Stack, sizeof(JSValue) * (size_t)(first - 1));
    emit(t, 0x3100041Fu | 6 << 5);
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emit(t, 0xEB00001Fu | R3(0, 5, 7));                                     // is new.target the same?
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitConstant(t, 8, (uintptr_t)slot);
    emitLoadHalf(t, 0, 5, offsetof(JSObject, class_id));
    emitCompareWord(t, 0, JS_CLASS_BYTECODE_FUNCTION);
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoadTwo(t, 0, 1, 5, offsetof(JSObject, shape));                     // and its properties
    emitLoadTwo(t, 2, 4, 8, sizeof(JitSlot) + offsetof(JitSlot, shape));
    emit(t, 0xEB00001Fu | R3(0, 0, 2));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoad(t, 2, 8, sizeof(JitSlot) + offsetof(JitSlot, add));
    emit(t, 0x8A000000u | R3(1, 1, 4));
    emit(t, 0x8B000000u | R3(1, 1, 2));
    emitLoad(t, 1, 1, 0);                                                   // its prototype
    emitLoad(t, 3, 8, offsetof(JitSlot, shape));
    branchTo(t, 0xB4000000u | 3, stop);
    emitLoad(t, 2, 3, offsetof(JSShape, proto));
    emit(t, 0xEB00001Fu | R3(0, 1, 2));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoadHalf(t, 0, 5, HEAD_OF_OBJECT);
    emitConstant(t, 1, constructor);
    emit(t, 0x6A00001Fu | R3(0, 0, 1));
    branchTo(t, BRANCH_IF(Equal), stop);
    emitLoad(t, 7, 5, offsetof(JSObject, u.func.function_bytecode));
    emitLoadByte(t, 0, 7, isDerived);
    emitConstant(t, 1, ((const uint8_t *)&derived)[isDerived]);
    emit(t, 0x6A00001Fu | R3(0, 0, 1));
    branchTo(t, BRANCH_IF(NotEqual), stop);
    emitLoad(t, 8, 7, offsetof(JSFunctionBytecode, jit_call));
    branchTo(t, 0xB4000000u | 8, stop);
    emitBranchBack(t, BRANCH_LINK, t->making);
    branchTo(t, 0xB4000000u, stop);
    // From here on it cannot be done in another way. What was made takes the place of new.target, whose reference the function has once more.
    emitCountWord(t, 0xB8400000u, 5);
    emit(t, 0x51000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 5);
    emitStore(t, 0, Stack, sizeof(JSValue) * (size_t)(first - 1));
    emitMove(t, 1, 0);
    emitConstant(t, 2, (uint64_t)(int64_t)-1);
    emitLoad(t, 6, Frame, offsetof(JitFrame, sf));
    emitAddConstant(t, 7, Bytecode, next);
    emitStore(t, 7, 6, offsetof(JSStackFrame, cur_pc));
    emitMove(t, 0, 5);
    emitMove(t, 9, 5);
    emitAddConstant(t, 3, Stack, (uint32_t)(sizeof(JSValue) * (size_t)first));
    emitConstant(t, 4, (uint64_t)count);
    emitAddConstant(t, 16, 8, 4);                                           // behind the instruction that says that there is no new.target
    emit(t, 0xD63F0000u | 16 << 5);
    emitCompareWord(t, 1, JS_TAG_EXCEPTION);
    branchTo(t, BRANCH_IF(Equal), thrown);
    int low = takeRegister(t), high = takeRegister(t);
    emitLoadTwo(t, low, high, Stack, sizeof(JSValue) * (size_t)(first - 1));
    emitCompareWord(t, 1, JS_TAG_UNDEFINED);                                // mostly nothing is returned
    uint32_t isUsual = emitHole(t);
    emit(t, 0x3100041Fu | 1 << 5);
    uint32_t isObject = emitHole(t);
    emitRelease(t, 0, 1, Anything);
    uint32_t over = emitHole(t);
    fillHere(t, isObject, BRANCH_IF(Equal));                                // another object instead
    emitMove(t, 2, low); emitMove(t, 3, high);
    emitMove(t, low, 0); emitMove(t, high, 1);
    emitMove(t, 0, 2); emitMove(t, 1, 3);
    emitRelease(t, 0, 1, Object);
    fillHere(t, over, BRANCH);
    fillHere(t, isUsual, BRANCH_IF(Equal));
    for (int index = first - 2; index < t->depth; index++) {
        if (index == first - 1) continue;
        emitLoadTwo(t, 0, 1, Stack, sizeof(JSValue) * (size_t)index);
        emitRelease(t, 0, 1, index == first - 2 ? Object : Anything);
    }
    t->depth = first - 2;
    pushPair(t, low, high);
    stopAt(t, stop)->depthAfter = t->depth;
    stopAt(t, stop)->resultLow = (uint8_t)low;
    stopAt(t, stop)->resultHigh = (uint8_t)high;
    stopAt(t, stop)->result = t->entries[t->depth - 1];
    stopAt(t, stop)->isCall = CaseInstruction;
    stopAt(t, stop)->next = 0;
    emitReached(t, OP_call_constructor, 0);
    stopAt(t, stop)->back = t->count;
    t->entries[t->depth - 1].type = Object;
    return 1;
}

// The end of a function, with its result on the stack or without. The interpreter gives everything back itself, where `place` says.
static void translateReturn(Translator *t, int hasResult, uint64_t place)
{
    flushLate(t);
    writeEntries(t, t->depth - hasResult);
    if (knowsCalls() && !t->jit->usesArguments) {
        emitLoad(t, 0, Frame, offsetof(JitFrame, isCalled));
        uint32_t isNot = emitHole(t);
        if (hasResult) {
            int low = 5, high = 6;
            const Entry *entry = &t->entries[t->depth - 1];
            if (entry->kind == Pair) { emitMove(t, 0, entry->reg); emitMove(t, 1, entry->reg2); emitMove(t, 5, 0); emitMove(t, 6, 1); if (entry->isBorrowed) emitHold(t, 5, 6, entry->type); }
            else if (entry->kind == InRegister && entry->reg == 6) { emitMove(t, 5, 6); emitConstant(t, 6, entry->type == Boolean ? JS_TAG_BOOL : JS_TAG_INT); }
            else {
                readEntry(t, t->depth - 1, &low, &high);
                emitMove(t, 5, low);
                emitMove(t, 6, high);
                if (!isOwned(entry)) emitHold(t, 5, 6, entry->type);
            }
        } else { emitConstant(t, 5, 0); emitConstant(t, 6, JS_TAG_UNDEFINED); }
        // What else is still there. It may be in the registers the result has gone to: then it was written before.
        for (int index = 0; index < t->depth - hasResult; index++) { int low = 0, high = 1; if (!isOwned(&t->entries[index])) continue; readEntry(t, index, &low, &high); emitRelease(t, low, high, t->entries[index].type); }
        if (!jitGrow(t, &t->returns, t->returnCount, &t->returnCapacity, sizeof *t->returns)) return;
        // What variables may hold here; if that is much, or closures share them, all are given back in one place.
        int holding = 0;
        for (int index = t->b->arg_count; index < t->variableCount; index++) holding += !isPlain(t->variables[index].type) || t->variables[index].isCaptured;
        int isHere = holding <= 8 && !t->b->var_ref_count;
        if (!isHere) needAllVariables(t);
        if (isHere) for (int index = t->b->arg_count; index < t->variableCount; index++) {
            int base;
            size_t offset;
            if (isPlain(t->variables[index].type)) continue;
            placeOfVariable(t, index, &base, &offset);
            emitLoadTwo(t, 0, 1, base, offset);
            emitRelease(t, 0, 1, t->variables[index].type);
        }
        t->returns[t->returnCount++] = (Branch){ t->count, (uint32_t)isHere };
        emit(t, BRANCH);
        fillHere(t, isNot, BRANCH_ZERO(0));
    }
    writeEntries(t, t->depth);
    emitUnset(t, t->unset);
    emitConstant(t, 0, StoppedHere);
    emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)t->depth));
    emitConstant(t, 2, place);
    emitBranchBack(t, BRANCH, t->leaving);
}

// MARK: - A function

// How much is on the stack at each instruction, as compute_stack_size does it, and where jumps lead to. -1: this cannot be translated.
static int jitFindDepths(Translator *t, uint16_t *depths, uint8_t *isTarget, uint32_t *waiting)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, waitingCount = 0;
    for (uint32_t place = 0; place < length; place++) depths[place] = NotReached;
    depths[0] = 0;
    isTarget[0] = TargetOpen;
    waiting[waitingCount++] = 0;
    while (waitingCount) {
        uint32_t place = waiting[--waitingCount], next, target = 0;
        int opcode = t->code[place], format, depth = depths[place], hasTarget = 0, targetDepth, goesOn = 1;
        if (opcode == 0 || opcode >= OP_COUNT) return -1;
        next = place + short_opcode_info(opcode).size;
        if (next > length) return -1;
        t->instructionCount += (opcode >= OP_call0 && opcode <= OP_call3) || opcode == OP_call || opcode == OP_call_method ? JIT_SHORT / 2 : 1;       // calls are faster from here
        if (opcode == OP_dup && !t->inlineDepth) {
            Case cases[CASES_MOST];
            uint32_t end;
            for (int count = switchAt(t->code, length, place, cases, &end); count--;) if (isTarget[cases[count].body] != TargetOpen) isTarget[cases[count].body] = TargetForward;
        }
        if (opcode == OP_get_field || opcode == OP_get_field2 || opcode == OP_put_field || opcode == OP_get_var || opcode == OP_get_var_undef || opcode == OP_fclosure8 || opcode == OP_fclosure || opcode == OP_define_field || opcode == OP_call_constructor || opcode == OP_object) { if (!t->inlineDepth) { t->jit->guesses[place + 1] = t->slotCount; t->slotCount += opcode == OP_put_field || opcode == OP_call_constructor ? 2 : 1; } }
        format = short_opcode_info(opcode).fmt;
        depth += short_opcode_info(opcode).n_push - short_opcode_info(opcode).n_pop;
        if (format == OP_FMT_npop || format == OP_FMT_npop_u16) depth -= get_u16(t->code + place + 1);
        if (format == OP_FMT_npopx) depth -= opcode - OP_call0;
        if (depth < 0 || depth > MOST_ON_STACK) return -1;
        targetDepth = depth;
        switch (opcode) {
        case OP_with_get_var: case OP_with_put_var: case OP_with_delete_var: case OP_with_make_ref: case OP_with_get_ref: case OP_with_get_ref_undef: return -1;
        case OP_eval: case OP_apply_eval: return -1;
        case OP_rest: if (t->inlineDepth) return -1; break;
        case OP_special_object: if (t->inlineDepth) return -1; t->jit->usesArguments = 1; break;
        case OP_goto: case OP_goto8: case OP_goto16: hasTarget = 1; goesOn = 0; break;
        case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8: case OP_catch: hasTarget = 1; break;
        case OP_gosub: hasTarget = 1; targetDepth++; if (next < length) isTarget[next] = TargetOpen; break;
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
            if (way && isTarget[to] != TargetOpen) isTarget[to] = to <= place || opcode == OP_gosub || opcode == OP_catch ? TargetOpen : TargetForward;
            if (way && to <= place) t->hasLoop = 1;
            if (way && to == 0) t->hasStartLoop = 1;
            if (depths[to] == NotReached) { depths[to] = (uint16_t)depthThere; waiting[waitingCount++] = to; }
            else if (depths[to] != depthThere) return -1;
        }
    }
    return 0;
}

#if JIT_KNOWS_CALLS
// Where the parts of a called function's frame are, from x19 on.
typedef struct { size_t frame, variables, stack, closures; uint32_t bytes; } CalledFrame;
static CalledFrame calledFrame(const JSFunctionBytecode *b)
{
    CalledFrame at = { .frame = offsetof(JitCalled, state.frame) };
    at.variables = ((sizeof(JitCalled) + 15) & ~(size_t)15) + sizeof(JSValue) * b->arg_count;
    at.stack = at.variables + sizeof(JSValue) * b->var_count;
    at.closures = at.stack + sizeof(JSValue) * ((size_t)b->stack_size + 1);
    at.bytes = (uint32_t)((INLINE_BYTES + at.closures + sizeof(JSVarRef *) * b->var_ref_count + 15) & ~(size_t)15);
    return at;
}

// The same for those who called it, from outside: they wait in a call, and have said where (translateCall). The outermost first.
static void jitFillFrame(JitFrame *frame, JSRuntime *rt)
{
    if (frame->isFilled) return;
    if (frame->caller) jitFillFrame(frame->caller, rt);
    JSFunctionBytecode *b = frame->function->u.func.function_bytecode;
    const CalledFrame at = calledFrame(b);
    JSStackFrame *sf = frame->sf;
    int isNew = frame->isConstructed != 0;
    frame->isFilled = 1;
    frame->ctx = b->realm;
    frame->rt = rt;
    frame->b = b;
    frame->new_target = isNew ? JS_MKPTR(JS_TAG_OBJECT, (JSObject *)(uintptr_t)frame->isConstructed) : JS_UNDEFINED;
    frame->flags = isNew ? JS_CALL_FLAG_CONSTRUCTOR : 0;
    frame->stack = (JSValue *)((char *)frame + at.stack);
    sf->prev_frame = rt->current_stack_frame;
    rt->current_stack_frame = sf;
    sf->cur_func = JS_MKPTR(JS_TAG_OBJECT, frame->function);
    sf->arg_buf = (JSValue *)frame->argv;
    sf->var_buf = (JSValue *)((char *)frame + at.variables);
    sf->var_refs = (JSVarRef **)((char *)frame + at.closures);
    sf->cur_sp = NULL;
    sf->cur_gc_obj = NULL;
    sf->var_ref_count = b->var_ref_count;
    sf->arg_count = b->arg_count;
    sf->is_strict_mode = b->is_strict_mode;
    sf->is_constructor = isNew;
    for (int index = 0; index < b->var_ref_count; index++) sf->var_refs[index] = NULL;
}

// Fills in what emitCalled leaves out of the frame, once, and makes it the runtime's. Uses x5 to x15 and x17.
static void emitFilling(Translator *t)
{
    JSFunctionBytecode *b = t->b;
    const CalledFrame at = calledFrame(b);
    uint64_t facts = 0;
    JSStackFrame like = { .var_ref_count = b->var_ref_count, .arg_count = b->arg_count, .is_strict_mode = b->is_strict_mode, .is_constructor = false };
    _Static_assert(offsetof(JSStackFrame, var_ref_count) % 8 == 0 && offsetof(JSStackFrame, is_constructor) < offsetof(JSStackFrame, var_ref_count) + 8, "they fit in one register");
    memcpy(&facts, &like.var_ref_count, 8);
    t->filling = t->count;
    emitLoad(t, 17, Frame, offsetof(JitFrame, isFilled));
    uint32_t isNot = emitHole(t);
    emit(t, 0xD65F03C0u);
    fillHere(t, isNot, BRANCH_ZERO(17));
    emitLoad(t, 5, Frame, offsetof(JitFrame, caller));
    uint32_t byC = emitHole(t);
    emitLoad(t, 6, 5, offsetof(JitFrame, isFilled));
    uint32_t areFilled = emitHole(t);
    emit(t, 0xA9BC03E0u | 1u << 10 | 0u);                                   // stp x0, x1, [sp, #-64]!
    emitStoreTwo(t, 2, 3, 31, 16);
    emitStoreTwo(t, 4, 30, 31, 32);
    emitMove(t, 0, 5);
    emitMove(t, 1, Runtime);
    emitCall(t, (const void *)jitFillFrame);
    emitLoadTwo(t, 2, 3, 31, 16);
    emitLoadTwo(t, 4, 30, 31, 32);
    emit(t, 0xA8C403E0u | 1u << 10 | 0u);                                   // ldp x0, x1, [sp], #64
    fillHere(t, byC, 0xB4000000u | 5);
    fillHere(t, areFilled, 0xB5000000u | 6);
    emitStore(t, Frame, Frame, offsetof(JitFrame, isFilled));
    emitAddConstant(t, 9, Frame, (uint32_t)at.frame);                       // its JSStackFrame
    emitConstant(t, 10, (uintptr_t)b);
    emitConstant(t, 11, JS_TAG_UNDEFINED);
    emitStore(t, Context, Frame, offsetof(JitFrame, ctx));
    emitStore(t, Runtime, Frame, offsetof(JitFrame, rt));
    emitStore(t, 10, Frame, offsetof(JitFrame, b));
    emitStoreTwo(t, Zero, 11, Frame, offsetof(JitFrame, new_target));
    emitStoreWord(t, Zero, Frame, offsetof(JitFrame, flags));
    emitStore(t, Stack, Frame, offsetof(JitFrame, stack));
    emitLoad(t, 6, Runtime, offsetof(JSRuntime, current_stack_frame));
    emitStore(t, 6, 9, offsetof(JSStackFrame, prev_frame));
    emitStore(t, 9, Runtime, offsetof(JSRuntime, current_stack_frame));
    emitLoad(t, 5, Frame, offsetof(JitFrame, function));
    emitConstant(t, 6, (uint64_t)JS_TAG_OBJECT);
    emitStoreTwo(t, 5, 6, 9, offsetof(JSStackFrame, cur_func));
    emitStore(t, Arguments, 9, offsetof(JSStackFrame, arg_buf));
    emitStore(t, Variables, 9, offsetof(JSStackFrame, var_buf));
    emitAddConstant(t, 10, Frame, (uint32_t)at.closures);
    emitStore(t, 10, 9, offsetof(JSStackFrame, var_refs));
    emitStore(t, Zero, 9, offsetof(JSStackFrame, cur_pc));
    emitConstant(t, 6, facts);
    emitStore(t, 6, 9, offsetof(JSStackFrame, var_ref_count));
    emitStore(t, Zero, 9, offsetof(JSStackFrame, cur_sp));
    emitStore(t, Zero, 9, offsetof(JSStackFrame, cur_gc_obj));
    emitLoad(t, 5, Frame, offsetof(JitFrame, isConstructed));
    uint32_t isOnlyCalled = emitHole(t);
    emitConstant(t, 6, (uint64_t)JS_TAG_OBJECT);
    emitStoreTwo(t, 5, 6, Frame, offsetof(JitFrame, new_target));
    emitConstant(t, 6, JS_CALL_FLAG_CONSTRUCTOR);
    emitStoreWord(t, 6, Frame, offsetof(JitFrame, flags));
    emitConstant(t, 6, 1);
    emit(t, 0x39000000u | R3(6, 9, 0) | (uint32_t)offsetof(JSStackFrame, is_constructor) << 10);
    fillHere(t, isOnlyCalled, 0xB4000000u | 5);
    for (int index = 0; index < b->var_ref_count; index++) emit(t, 0xF8008400u | R3(Zero, 10, 0));      // str xzr, [x10], #8
    emit(t, 0xD65F03C0u);
}
#endif

// The first bytes behind the list of an object, as one word: its flags and class.
static uint32_t headOf(int class, int isFree) { JSObject like; uint32_t head; memset(&like, 0, sizeof like); like.extensible = 1; like.is_exotic = like.fast_array = class == JS_CLASS_ARRAY; like.free_mark = isFree; like.class_id = (uint16_t)class; memcpy(&head, (char *)&like + HEAD_OF_OBJECT, 4); return head; }

// A plain object with the shape x3, in x0: one that was used before (jitNewPlain). 0: there is none. Uses x2, x4, x16 and x17.
static void emitSpares(Translator *t)
{
    uint32_t none[3];
    t->making = t->count;
    emitLoad(t, 17, Runtime, offsetof(JSRuntime, jit_spare));
    none[0] = emitHole(t);
    emitLoadWord(t, 4, 3, offsetof(JSShape, prop_size));
    emitCompareWord(t, 4, SPARE_SIZES);
    none[1] = emitHole(t);
    emit(t, 0x8B000C00u | R3(2, 17, 4));                                    // add x2, x17, x4, lsl #3
    emitLoad(t, 0, 2, offsetof(JitSpare, objects));
    none[2] = emitHole(t);
    emitLoad(t, 16, 0, offsetof(JSObject, u.opaque));
    emitStore(t, 16, 2, offsetof(JitSpare, objects));
    emit(t, 0x8B000800u | R3(2, 17, 4));                                    // add x2, x17, x4, lsl #2
    emitLoadWord(t, 16, 2, offsetof(JitSpare, counts));
    emit(t, 0x51000400u | R3(16, 16, 0));
    emitStoreWord(t, 16, 2, offsetof(JitSpare, counts));
    emitCountWord(t, 0xB8400000u, 3);
    emit(t, 0x11000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 3);
    emitConstant(t, 16, headOf(JS_CLASS_OBJECT, 0));
    emitStoreWord(t, 16, 0, HEAD_OF_OBJECT);
    emitStore(t, Zero, 0, offsetof(JSObject, u.opaque));
    emitStore(t, 3, 0, offsetof(JSObject, shape));
    emitConstant(t, 4, 1);
    emitCountWord(t, 0xB8000000u, 0);
    emitAddConstant(t, 2, Runtime, (uint32_t)offsetof(JSRuntime, gc_obj_list));
    emitLoad(t, 16, 2, offsetof(struct list_head, prev));
    emitStoreTwo(t, 16, 2, 0, 0);
    emitStore(t, 0, 16, offsetof(struct list_head, next));
    emitStore(t, 0, 2, offsetof(struct list_head, prev));
    emit(t, 0xD65F03C0u);
    fillHere(t, none[0], 0xB4000000u | 17);
    fillHere(t, none[1], BRANCH_IF(CarrySet));
    fillHere(t, none[2], 0xB4000000u | 0);
    emitConstant(t, 0, 0);
    emit(t, 0xD65F03C0u);
}
// An Array with room for w4 elements, and as many in it, which are not written yet, in x0: one that was used before (jitTakeArray).
// 0: there is none. Uses x2, x3, x4, x16 and x17.
static void emitSpareArrays(Translator *t)
{
    uint32_t none[2];
    t->listing = t->count;
    emitLoad(t, 17, Runtime, offsetof(JSRuntime, jit_spare));
    none[0] = emitHole(t);
    emit(t, 0x8B000C00u | R3(2, 17, 4));                                    // add x2, x17, x4, lsl #3
    emitLoad(t, 0, 2, offsetof(JitSpare, arrays));
    none[1] = emitHole(t);
    emitLoad(t, 16, 0, offsetof(JSObject, first_weak_ref));
    emitStore(t, 16, 2, offsetof(JitSpare, arrays));
    emit(t, 0x8B000800u | R3(2, 17, 4));                                    // add x2, x17, x4, lsl #2
    emitLoadWord(t, 16, 2, offsetof(JitSpare, arrayCounts));
    emit(t, 0x51000400u | R3(16, 16, 0));
    emitStoreWord(t, 16, 2, offsetof(JitSpare, arrayCounts));
    emitStoreWord(t, 4, 0, offsetof(JSObject, u.array.count));
    emitLoad(t, 2, 0, offsetof(JSObject, prop));
    emitStoreTwo(t, 4, Zero, 2, 0);                                         // its length
    emitLoad(t, 3, Context, offsetof(JSContext, array_shape));
    emitCountWord(t, 0xB8400000u, 3);
    emit(t, 0x11000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 3);
    emitConstant(t, 16, headOf(JS_CLASS_ARRAY, 0));
    emitStoreWord(t, 16, 0, HEAD_OF_OBJECT);
    emitStore(t, Zero, 0, offsetof(JSObject, first_weak_ref));
    emitStore(t, 3, 0, offsetof(JSObject, shape));
    emitConstant(t, 4, 1);
    emitCountWord(t, 0xB8000000u, 0);
    emitAddConstant(t, 2, Runtime, (uint32_t)offsetof(JSRuntime, gc_obj_list));
    emitLoad(t, 16, 2, offsetof(struct list_head, prev));
    emitStoreTwo(t, 16, 2, 0, 0);
    emitStore(t, 0, 16, offsetof(struct list_head, next));
    emitStore(t, 0, 2, offsetof(struct list_head, prev));
    emit(t, 0xD65F03C0u);
    fillHere(t, none[0], 0xB4000000u | 17);
    fillHere(t, none[1], 0xB4000000u | 0);
    emitConstant(t, 0, 0);
    emit(t, 0xD65F03C0u);
}
// The object in x1, with the tag x2, is no more. If it is a plain one that holds nothing counted, or one thing that others hold, too, it is put aside for the next (jitFree) and
// this returns; otherwise it goes on behind this, with x1 and x2 as they were.
static void emitFreePlain(Translator *t)
{
    uint32_t other[24], instructions[24], isArray;
    int count = 0;
    static const JSRuntime busy = { .gc_phase = JS_GC_PHASE_DECREF };       // a byte that no other field has a part of
    size_t phase = 0;
    if (!MOST_SPARE) return;
    while (!((const uint8_t *)&busy)[phase]) phase++;
#define OTHER(instruction) (instructions[count] = (instruction), other[count++] = emitHole(t))
    emit(t, 0x3100041Fu | 2 << 5);
    OTHER(BRANCH_IF(NotEqual));
    emitLoadWord(t, 0, 1, HEAD_OF_OBJECT);
    emitConstant(t, 3, headOf(JS_CLASS_ARRAY, 0));
    emitCompareWords(t, 0, 3);
    isArray = emitHole(t);
    emitConstant(t, 3, headOf(JS_CLASS_OBJECT, 0));
    emitCompareWords(t, 0, 3);
    OTHER(BRANCH_IF(NotEqual));
    emitAddConstant(t, 3, Runtime, (uint32_t)phase);
    emitLoadByte(t, 0, 3, 0);
    OTHER(BRANCH_NOT_ZERO(0));
    emitLoad(t, 0, 1, offsetof(JSObject, first_weak_ref));
    OTHER(0xB5000000u);
    emitLoadTwo(t, 3, 16, 1, offsetof(JSObject, shape));                    // and its properties
    emitLoadWord(t, 4, 3, offsetof(JSShape, prop_count));
    emitLoadWord(t, 0, 3, offsetof(JSShape, prop_hash_mask));
    emit(t, 0x9E670000u | R3(0, Zero, 0));                                  // fmov d0, xzr: what it holds that is counted
    uint32_t hasNone = emitHole(t);
    emit(t, 0x8B204800u | R3(2, 3, 0));                                     // add x2, x3, w0, uxtw #2
    emitAddConstant(t, 2, 2, (uint32_t)offsetof(JSShape, hash_table) + 4);
    uint32_t again = t->count;
    emitLoad(t, 0, 16, 8);
    emitLoadWord(t, 17, 2, 0);
    emit(t, 0x530E7C00u | R3(17, 17, 0) | 16u << 16);                       // lsr w17, w17, #30
    OTHER(BRANCH_NOT_ZERO(17));
    uint32_t isPlainOne = emitHole(t);                                      // tbz x0, #63
    emit(t, 0x9E660000u | R3(0, 0, 0));                                     // fmov x0, d0
    OTHER(0xB5000000u);                                                     // the second one
    emitLoad(t, 0, 16, 0);
    emit(t, 0xB8400000u | R3(17, 0, 0) | ((uint32_t)COUNT_OFFSET & 511) << 12);
    emitCompareWord(t, 17, 1);
    OTHER(BRANCH_IF(LessOrEqual));                                          // it would go, too
    emit(t, 0x9E670000u | R3(0, 0, 0));                                     // fmov d0, x0
    fillHere(t, isPlainOne, 0xB6F80000u);
    emitAddConstant(t, 16, 16, sizeof(JSProperty));
    emitAddConstant(t, 2, 2, sizeof(JSShapeProperty));
    emit(t, 0x71000400u | R3(4, 4, 0));
    emitBranchBack(t, BRANCH_IF(NotEqual), again);
    fillHere(t, hasNone, BRANCH_ZERO(4));
    emitLoad(t, 17, Runtime, offsetof(JSRuntime, jit_spare));
    OTHER(0xB4000000u | 17);
    emitLoadWord(t, 0, 3, offsetof(JSShape, prop_size));
    emitCompareWord(t, 0, SPARE_SIZES);
    OTHER(BRANCH_IF(CarrySet));
    emit(t, 0x8B000800u | R3(2, 17, 0));
    emitLoadWord(t, 16, 2, offsetof(JitSpare, counts));
    emit(t, 0x7140001Fu | 16 << 5 | (uint32_t)(MOST_SPARE >> 12) << 10);     // cmp w16, #..., lsl #12
    OTHER(BRANCH_IF(CarrySet));
    emitCountWord(t, 0xB8400000u, 3);
    emitCompareWord(t, 4, 1);
    OTHER(BRANCH_IF(LessOrEqual));                                          // the shape would go, too
    emit(t, 0x51000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 3);
    emit(t, 0x11000400u | R3(16, 16, 0));
    emitStoreWord(t, 16, 2, offsetof(JitSpare, counts));
    emit(t, 0x8B000C00u | R3(2, 17, 0));
    emitLoadTwo(t, 3, 4, 1, 0);                                             // out of the list of all objects
    emitStore(t, 4, 3, offsetof(struct list_head, next));
    emitStore(t, 3, 4, offsetof(struct list_head, prev));
    emitConstant(t, 0, headOf(0, 1));
    emitStoreWord(t, 0, 1, HEAD_OF_OBJECT);
    emitStore(t, Zero, 1, offsetof(JSObject, shape));
    emitLoad(t, 0, 2, offsetof(JitSpare, objects));
    emitStore(t, 0, 1, offsetof(JSObject, u.opaque));
    emitStore(t, 1, 2, offsetof(JitSpare, objects));
    emit(t, 0x9E660000u | R3(0, 0, 0));
    uint32_t heldNone = emitHole(t);
    emitCountWord(t, 0xB8400000u, 0);
    emit(t, 0x51000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 0);
    fillHere(t, heldNone, 0xB4000000u);
    emit(t, 0xD65F03C0u);
    // A small array.
    fillHere(t, isArray, BRANCH_IF(Equal));
    emitAddConstant(t, 3, Runtime, (uint32_t)phase);
    emitLoadByte(t, 0, 3, 0);
    OTHER(BRANCH_NOT_ZERO(0));
    emitLoad(t, 0, 1, offsetof(JSObject, first_weak_ref));
    OTHER(0xB5000000u);
    emitLoad(t, 3, 1, offsetof(JSObject, shape));
    emitLoad(t, 0, Context, offsetof(JSContext, array_shape));
    emit(t, 0xEB00001Fu | R3(0, 0, 3));
    OTHER(BRANCH_IF(NotEqual));
    emitLoadWord(t, 0, 1, offsetof(JSObject, u.array.u1.size));
    emitCompareWord(t, 0, SPARE_SIZES);
    OTHER(BRANCH_IF(CarrySet));
    emitLoad(t, 17, Runtime, offsetof(JSRuntime, jit_spare));
    OTHER(0xB4000000u | 17);
    emit(t, 0x8B000800u | R3(2, 17, 0));
    emitLoadWord(t, 16, 2, offsetof(JitSpare, arrayCounts));
    emit(t, 0x7140001Fu | 16 << 5 | (uint32_t)(MOST_SPARE >> 12) << 10);     // cmp w16, #..., lsl #12
    OTHER(BRANCH_IF(CarrySet));
    emitLoadWord(t, 4, 1, offsetof(JSObject, u.array.count));
    emitLoad(t, 16, 1, offsetof(JSObject, u.array.u.values));
    uint32_t isEmpty = emitHole(t), next = t->count;
    emitLoad(t, 0, 16, 8);
    OTHER(0xB7F80000u);                                                     // it holds something
    emitAddConstant(t, 16, 16, sizeof(JSValue));
    emit(t, 0x71000400u | R3(4, 4, 0));
    emitBranchBack(t, BRANCH_IF(NotEqual), next);
    fillHere(t, isEmpty, BRANCH_ZERO(4));
    emitCountWord(t, 0xB8400000u, 3);                                       // the context has it, too
    emit(t, 0x51000400u | R3(4, 4, 0));
    emitCountWord(t, 0xB8000000u, 3);
    emitLoadWord(t, 16, 2, offsetof(JitSpare, arrayCounts));
    emit(t, 0x11000400u | R3(16, 16, 0));
    emitStoreWord(t, 16, 2, offsetof(JitSpare, arrayCounts));
    emitLoadWord(t, 0, 1, offsetof(JSObject, u.array.u1.size));
    emit(t, 0x8B000C00u | R3(2, 17, 0));
    emitLoadTwo(t, 3, 4, 1, 0);
    emitStore(t, 4, 3, offsetof(struct list_head, next));
    emitStore(t, 3, 4, offsetof(struct list_head, prev));
    emitConstant(t, 0, headOf(JS_CLASS_ARRAY, 1) & 0xFFFF);
    emitStoreWord(t, 0, 1, HEAD_OF_OBJECT);                               // no class, but its elements are kept as an array's are
    emitStore(t, Zero, 1, offsetof(JSObject, shape));
    emitStoreWord(t, Zero, 1, offsetof(JSObject, u.array.count));
    emitLoad(t, 0, 2, offsetof(JitSpare, arrays));
    emitStore(t, 0, 1, offsetof(JSObject, first_weak_ref));
    emitStore(t, 1, 2, offsetof(JitSpare, arrays));
    emit(t, 0xD65F03C0u);
    for (int index = 1; index < count; index++) fillHere(t, other[index], instructions[index]);
    emitConstant(t, 2, (uint64_t)(int64_t)-1);
    fillHere(t, other[0], instructions[0]);
#undef OTHER
}

// Every register that holds a value, and where to return to: on the processor's stack, or back from there.
static void emitKeepAll(Translator *t, int isBegin)
{
    if (isBegin) emit(t, 0xD10383FFu);
    for (int number = 5; number <= 15; number += 2) emit(t, (isBegin ? 0xA9000000u : 0xA9400000u) | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, (isBegin ? 0x6D000000u : 0x6D400000u) | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    if (!isBegin) emit(t, 0x910383FFu);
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
    emitConstant(t, Turns, ASK_AFTER);
    emitConstant(t, Bytecode, (uintptr_t)t->code);
    emitConstant(t, TagDouble, JS_TAG_FLOAT64);
    emit(t, 0xD1000000u | R3(31, 31, 0) | (uint32_t)INLINE_BYTES << 10);     // sub sp, sp, ...
    uint32_t toOut = emitHole(t);                                           // adr x6, to where this is left
    emitStore(t, 6, Frame, offsetof(JitFrame, out));
    emit(t, 0xD61F0000u | 1 << 5);
#if JIT_KNOWS_CALLS
    if (knowsCalls() && !t->jit->usesArguments && t->b->func_kind == JS_FUNC_NORMAL) emitFilling(t);
#endif
    // Out: x0 why, x1 the stack's end, x2 the place in the bytecode.
    t->leaving = t->count;
    if (t->filling && !t->isAlwaysFramed) emitBranchBack(t, BRANCH_LINK, t->filling);
    emitStore(t, 1, Frame, offsetof(JitFrame, sp));
    emitStore(t, 2, Frame, offsetof(JitFrame, pc));
    uint32_t out = t->count;
    emitLoad(t, 16, Frame, offsetof(JitFrame, out));
    emit(t, 0xD61F0000u | 16 << 5);
    fillHere(t, toOut, 0x10000000u | 6);
    emit(t, 0x910003BFu);                                                   // mov sp, x29
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9400000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0xA8C67BFDu);                                                   // ldp x29, x30, [sp], #96
    emit(t, 0xD65F03C0u);
    t->failing = t->count;                                                  // whoever was called has said where that was
    emitConstant(t, 0, StoppedByException);
    emitBranchBack(t, BRANCH, out);
    // The last reference to x1, with the tag x2, is gone. Every register that holds a value stays.
    emitSpares(t);
    emitSpareArrays(t);
    t->freeing = t->count;
    emitFreePlain(t);
    emit(t, 0xD10383FFu);                                                   // sub sp, sp, #224
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emitMove(t, 0, Runtime);
    emitCall(t, (const void *)jitFree);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emit(t, 0x910383FFu);
    emit(t, 0xD65F03C0u);
    // The array x1 gets more room. w0: whether it has.
    t->growing = t->count;
    emitKeepAll(t, 1);
    emitMove(t, 0, Context);
    emitCall(t, (const void *)jitGrowArray);
    emitKeepAll(t, 0);
    emit(t, 0xD65F03C0u);
    // What the Map x1 has for the key in x2 and x3: in x0 and x1.
    t->finding = t->count;
    emit(t, 0xD10383FFu);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emitMove(t, 0, Context);
    emitCall(t, (const void *)jitMapGet);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emit(t, 0x910383FFu);
    emit(t, 0xD65F03C0u);
    // Are the texts x0 and x1 the same? The answer is in w0.
    t->comparing = t->count;
    emit(t, 0xD10383FFu);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D000000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emitCall(t, (const void *)jitTextsAreSame);
    for (int number = 5; number <= 15; number += 2) emit(t, 0xA9400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number == 15 ? 30 : number + 1) << 10 | (uint32_t)(number - 5) << 15);
    for (int number = 16; number <= 30; number += 2) emit(t, 0x6D400000u | (uint32_t)number | 31u << 5 | (uint32_t)(number + 1) << 10 | (uint32_t)(number - 4) << 15);
    emit(t, 0x910383FFu);
    emit(t, 0xD65F03C0u);
    // A loop has gone on for long. The flags say `less or equal` if it is to stop.
    t->asking = t->count;
    emitLoadWord(t, 0, Context, offsetof(JSContext, interrupt_counter));
    emit(t, 0x71000000u | R3(0, 0, 0) | ASK_AFTER << 10);
    emitStoreWord(t, 0, Context, offsetof(JSContext, interrupt_counter));
    emitConstant(t, Turns, ASK_AFTER);
    emitConstant(t, 1, (uintptr_t)&t->jit->isStale);                        // or if there is better to come
    emitLoadHalf(t, 1, 1, 0);
    uint32_t isGood = emitHole(t);
    emitConstant(t, 0, 0);
    fillHere(t, isGood, BRANCH_ZERO(1));
    emitCompareWord(t, 0, 0);
    emit(t, 0xD65F03C0u);
}

#if JIT_KNOWS_CALLS
// MARK: - Whole numbers

// f = n => n < 2 ? n : f(n - 1) + f(n - 2): a function that only calculates with whole numbers and calls nobody but itself. For that there is
// a second machine code, where a call is a call of the processor's, numbers are in registers only, and there are no frames. Nobody can see
// that it ran: so if anything is not as expected, however deep, all of it is thrown away, and the first call is done the usual way.
// x19-x25 have the variables and what is on the stack across calls, x26 how far the processor's stack may go, x27 the calls until
// it is asked whether to stop, and x28 where the stack was at the beginning.
enum { WholeFirst = 19, WholeRegisters = 7, WholeLimit = 26, WholeTurns = 27, WholeBase = 28, WHOLE_TURNS = 10000, WHOLE_SAVED = 160 };
enum { WholeKnown, WholeIn, WholeSelf };
typedef struct { uint8_t kind, reg; int32_t value; } WholeEntry;
typedef struct { uint32_t at, target; } WholeJump;
typedef struct {
    Translator *t;
    WholeEntry entries[12];
    int depth, registerCount;
    uint8_t ofVariable[32], ofPlace[12];            // registers, + 1
    uint32_t defined;                               // variables that have a number here
    int isWrong;
    uint32_t self[8];                               // where it gets itself from: variables of closures, or with 1 << 31 a place in the bytecode
    int selfCount;
    WholeJump jumps[40], fails[80];
    int jumpCount, failCount;
} Whole;

static int wholeRegister(Whole *w, uint8_t *of)
{
    if (!*of) { if (w->registerCount == WholeRegisters) { w->isWrong = 1; return WholeFirst; } *of = (uint8_t)(WholeFirst + w->registerCount++ + 1); }
    return *of - 1;
}
static void wholeFailIf(Whole *w, uint32_t instruction)
{
    if (w->failCount == (int)countof(w->fails)) { w->isWrong = 1; return; }
    w->fails[w->failCount++] = (WholeJump){ w->t->count, instruction };
    emit(w->t, instruction);
}
static void wholePush(Whole *w, int kind, int reg, int32_t value) { if (w->depth == 12) { w->isWrong = 1; return; } w->entries[w->depth++] = (WholeEntry){ (uint8_t)kind, (uint8_t)reg, value }; }
static void wholeInto(Whole *w, int reg, const WholeEntry *entry)
{
    if (entry->kind == WholeKnown) emitConstant(w->t, reg, (uint32_t)entry->value);
    else if (entry->kind == WholeIn) { if (entry->reg != reg) emitMoveWord(w->t, reg, entry->reg); }
    else w->isWrong = 1;
}
// Off the stack, in some register; `spare` if it needs one for a moment.
static int wholePop(Whole *w, int spare)
{
    if (!w->depth) { w->isWrong = 1; return spare; }
    const WholeEntry *entry = &w->entries[--w->depth];
    if (entry->kind == WholeIn) return entry->reg;
    wholeInto(w, spare, entry);
    return spare;
}
static int wholePlace(Whole *w) { if (w->depth >= 12) { w->isWrong = 1; return WholeFirst; } return wholeRegister(w, &w->ofPlace[w->depth]); }      // where the next one goes
// At places where jumps meet, each has its own register.
static void wholeSettle(Whole *w)
{
    for (int index = 0; index < w->depth; index++) {
        WholeEntry *entry = &w->entries[index];
        int reg = wholeRegister(w, &w->ofPlace[index]);
        wholeInto(w, reg, entry);
        *entry = (WholeEntry){ WholeIn, (uint8_t)reg, 0 };
    }
}
static void wholePut(Whole *w, int variable, int isKept)
{
    if (variable > 31 || !w->depth) { w->isWrong = 1; return; }
    int reg = wholeRegister(w, &w->ofVariable[variable]);
    for (int index = 0; index < w->depth - 1; index++) if (w->entries[index].kind == WholeIn && w->entries[index].reg == reg) {
        int own = wholeRegister(w, &w->ofPlace[index]);
        emitMoveWord(w->t, own, reg);
        w->entries[index].reg = (uint8_t)own;
    }
    wholeInto(w, reg, &w->entries[w->depth - 1]);
    w->defined |= 1u << variable;
    if (!isKept) w->depth--;
}
static void wholeGet(Whole *w, int variable)
{
    if (variable > 31 || !(w->defined >> variable & 1)) { w->isWrong = 1; return; }
    wholePush(w, WholeIn, wholeRegister(w, &w->ofVariable[variable]), 0);
}
static void wholeJump(Whole *w, uint32_t instruction, uint32_t place, uint32_t *defined)
{
    if (w->jumpCount == (int)countof(w->jumps)) { w->isWrong = 1; return; }
    if (place <= w->t->place ? defined[place] & ~w->defined : 0) w->isWrong = 1;
    if (place > w->t->place) defined[place] &= w->defined;
    w->jumps[w->jumpCount++] = (WholeJump){ w->t->count, place };
    emit(w->t, instruction);
}
static void wholeAsk(Whole *w, uint32_t asking)
{
    Translator *t = w->t;
    emit(t, 0x71000400u | R3(WholeTurns, WholeTurns, 0));
    uint32_t over = emitHole(t);
    emitBranchBack(t, BRANCH_LINK, asking);
    fillHere(t, over, BRANCH_IF(Greater));
}
static int wholeIsSelf(Whole *w, uint32_t place, int number)
{
    Translator *t = w->t;
    const JSObject *self = JS_VALUE_GET_OBJ(t->live->cur_func);
    JSValue value;
    uint32_t what;
    if (number >= 0) { value = *self->u.func.var_refs[number]->pvalue; what = (uint32_t)number; }
    else {
        const JitSlot *slot = &t->jit->slots[t->slotNumbers[place + 1]];
        if (!slot->shape || slot->mask != GLOBAL_SLOT) return 0;
        value = *(const JSValue *)slot->add;
        what = 1u << 31 | place;
    }
    if (JS_VALUE_GET_TAG(value) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(value) != self) return 0;
    for (int index = 0; index < w->selfCount; index++) if (w->self[index] == what) return 1;
    if (w->selfCount == 8) return 0;
    w->self[w->selfCount++] = what;
    return 1;
}
static void wholeReturn(Whole *w, int registerCount)
{
    Translator *t = w->t;
    int reg = wholePop(w, 0);
    if (reg) emitMoveWord(t, 0, reg);
    for (int number = 0; number < registerCount; number += 2) emit(t, 0xA9400000u | (uint32_t)(WholeFirst + number) | 31u << 5 | (uint32_t)(number + 1 == WholeRegisters ? 31 : WholeFirst + number + 1) << 10 | (uint32_t)(2 + number) << 15);
    emit(t, 0xA8C003FDu | 30u << 10 | (uint32_t)(2 + (registerCount + 1) / 2 * 2) << 15);         // ldp x29, x30, [sp], #...
    emit(t, 0xD65F03C0u);
}

// The function itself, once. registerCount: how many it needs, if that is known already. Whether it can be.
static int wholeOnce(Whole *w, int registerCount, uint32_t asking, uint32_t *defined, uint32_t *landings)
{
    Translator *t = w->t;
    JSFunctionBytecode *b = t->b;
    uint32_t length = (uint32_t)b->byte_code_len, start = t->count, next;
    int arguments = b->arg_count, goesOn = 1, calls = 0;
    emit(t, 0xA98003FDu | 30u << 10 | (uint32_t)(-(2 + (registerCount + 1) / 2 * 2) & 127) << 15);         // stp x29, x30, [sp, #-...]!
    for (int number = 0; number < registerCount; number += 2) emit(t, 0xA9000000u | (uint32_t)(WholeFirst + number) | 31u << 5 | (uint32_t)(number + 1 == WholeRegisters ? 31 : WholeFirst + number + 1) << 10 | (uint32_t)(2 + number) << 15);
    emit(t, 0xEB2063FFu | (uint32_t)WholeLimit << 16);                      // cmp sp, x26
    wholeFailIf(w, BRANCH_IF(CarryClear));
    for (int index = 0; index < arguments; index++) emitMoveWord(t, wholeRegister(w, &w->ofVariable[index]), index);
    w->defined = (1u << arguments) - 1;
    for (uint32_t place = 0; place < length; place++) defined[place] = UINT32_MAX;
    for (uint32_t place = 0; place < length && !w->isWrong && !t->hasFailed; place = next) {
        int opcode = t->code[place], way = -1;
        const uint8_t *operand = t->code + place + 1;
        next = place + (uint32_t)short_opcode_info(opcode).size;
        if (t->depths[place] == NotReached) { goesOn = 0; continue; }
        t->place = place;
        if (t->isTarget[place] && place) {
            if (goesOn) { wholeSettle(w); defined[place] &= w->defined; }
            w->depth = t->depths[place];
            if (w->depth > 12) return 0;
            for (int index = 0; index < w->depth; index++) w->entries[index] = (WholeEntry){ WholeIn, (uint8_t)wholeRegister(w, &w->ofPlace[index]), 0 };
            w->defined = defined[place];
            if (w->defined == UINT32_MAX) return 0;         // only from behind
        } else if (!goesOn) return 0;
        landings[place] = t->count;
        goesOn = 1;
        if (w->depth != t->depths[place]) return 0;
        switch (opcode) {
        case OP_push_i32: wholePush(w, WholeKnown, 0, (int32_t)get_u32(operand)); break;
        case OP_push_i16: wholePush(w, WholeKnown, 0, get_i16(operand)); break;
        case OP_push_i8: wholePush(w, WholeKnown, 0, get_i8(operand)); break;
        case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2: case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7: wholePush(w, WholeKnown, 0, opcode - OP_push_0); break;
        case OP_get_arg: if (get_u16(operand) >= arguments) return 0; wholeGet(w, get_u16(operand)); break;
        case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3: if (opcode - OP_get_arg0 >= arguments) return 0; wholeGet(w, opcode - OP_get_arg0); break;
        case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: if (opcode - OP_put_arg0 >= arguments) return 0; wholePut(w, opcode - OP_put_arg0, 0); break;
        case OP_get_loc: case OP_get_loc_check: wholeGet(w, arguments + get_u16(operand)); break;
        case OP_get_loc8: wholeGet(w, arguments + operand[0]); break;
        case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: wholeGet(w, arguments + opcode - OP_get_loc0); break;
        case OP_get_loc0_loc1: wholeGet(w, arguments); wholeGet(w, arguments + 1); break;
        case OP_put_loc_check: if (!(w->defined >> (arguments + get_u16(operand) & 31) & 1)) return 0; wholePut(w, arguments + get_u16(operand), 0); break;
        case OP_put_loc: wholePut(w, arguments + get_u16(operand), 0); break;
        case OP_put_loc8: wholePut(w, arguments + operand[0], 0); break;
        case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: wholePut(w, arguments + opcode - OP_put_loc0, 0); break;
        case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3: wholePut(w, arguments + opcode - OP_set_loc0, 1); break;
        case OP_set_loc_uninitialized: if (arguments + get_u16(operand) > 31) return 0; w->defined &= ~(1u << (arguments + get_u16(operand))); break;
        case OP_drop: w->depth--; break;
        case OP_dup: { WholeEntry last = w->entries[w->depth - 1]; int own = 0; if (last.kind == WholeIn) { own = wholePlace(w); emitMoveWord(t, own, last.reg); } wholePush(w, last.kind, own, last.value); break; }
        case OP_get_var_ref0: case OP_get_var_ref1: case OP_get_var_ref2: case OP_get_var_ref3: if (!wholeIsSelf(w, place, opcode - OP_get_var_ref0)) return 0; wholePush(w, WholeSelf, 0, 0); break;
        case OP_get_var_ref: case OP_get_var_ref_check: if (!wholeIsSelf(w, place, get_u16(operand))) return 0; wholePush(w, WholeSelf, 0, 0); break;
        case OP_get_var: if (!JIT_KNOWS(opcode) || !wholeIsSelf(w, place, -1)) return 0; wholePush(w, WholeSelf, 0, 0); break;
        case OP_inc: case OP_dec: case OP_add: case OP_sub: case OP_mul: case OP_mod: case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar: {
            if (!JIT_KNOWS(opcode)) return 0;
            if (opcode == OP_inc || opcode == OP_dec) { wholePush(w, WholeKnown, 0, 1); opcode = opcode == OP_inc ? OP_add : OP_sub; if (w->isWrong) return 0; }
            const WholeEntry right = w->entries[w->depth - 1];
            int isSmall = right.kind == WholeKnown && right.value >= 0 && right.value < 4096 && (opcode == OP_add || opcode == OP_sub), y = 9, x, to;
            if (isSmall) w->depth--; else y = wholePop(w, 9);
            x = wholePop(w, 10);
            to = wholePlace(w);
            switch (opcode) {
            case OP_add: case OP_sub:
                if (isSmall) emit(t, (opcode == OP_add ? 0x31000000u : 0x71000000u) | R3(to, x, 0) | (uint32_t)right.value << 10); else emit(t, (opcode == OP_add ? 0x2B000000u : 0x6B000000u) | R3(to, x, y));
                wholeFailIf(w, BRANCH_IF(Overflow));
                break;
            case OP_mul: {
                emit(t, 0x9B207C00u | R3(11, x, y));
                emit(t, 0xEB20C01Fu | R3(0, 11, 11));
                wholeFailIf(w, BRANCH_IF(NotEqual));
                uint32_t isSomething = emitHole(t);
                emit(t, 0x2A000000u | R3(12, x, y));
                wholeFailIf(w, 0x37000000u | 31u << 19 | 12);               // tbnz w12, #31: -0
                fillHere(t, isSomething, BRANCH_NOT_ZERO(11));
                emitMoveWord(t, to, 11);
                break;
            }
            case OP_mod:
                emitCompareWord(t, x, 0);
                wholeFailIf(w, BRANCH_IF(Less));
                emitCompareWord(t, y, 0);
                wholeFailIf(w, BRANCH_IF(LessOrEqual));
                emit(t, 0x1AC00800u | R3(11, x, y));
                emit(t, 0x1B008000u | R3(to, 11, y) | (uint32_t)x << 10);
                break;
            default: emit(t, (opcode == OP_and ? 0x0A000000u : opcode == OP_or ? 0x2A000000u : opcode == OP_xor ? 0x4A000000u : opcode == OP_shl ? 0x1AC02000u : 0x1AC02800u) | R3(to, x, y)); break;
            }
            wholePush(w, WholeIn, to, 0);
            break;
        }
        case OP_lt: way = Less; break;
        case OP_lte: way = LessOrEqual; break;
        case OP_gt: way = Greater; break;
        case OP_gte: way = GreaterOrEqual; break;
        case OP_eq: case OP_strict_eq: way = Equal; break;
        case OP_neq: case OP_strict_neq: way = NotEqual; break;
        case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8: {
            int reg = wholePop(w, 9), ifTrue = jumpsIfTrue(opcode);
            uint32_t target = jumpTarget(t->code, place);
            if (reg != 9) { emitMoveWord(t, 9, reg); }          // the others may move
            wholeSettle(w);
            if (target <= place) wholeAsk(w, asking);
            wholeJump(w, ifTrue ? BRANCH_NOT_ZERO(9) : BRANCH_ZERO(9), target, defined);
            break;
        }
        case OP_goto: case OP_goto8: case OP_goto16: {
            uint32_t target = jumpTarget(t->code, place);
            wholeSettle(w);
            if (target <= place) wholeAsk(w, asking);
            wholeJump(w, BRANCH, target, defined);
            goesOn = 0;
            break;
        }
        case OP_call0: case OP_call1: case OP_call2: case OP_call3: case OP_call: case OP_tail_call: {
            int count = opcode >= OP_call0 && opcode <= OP_call3 ? opcode - OP_call0 : get_u16(operand), first = w->depth - count;
            if (count < arguments || first < 1 || w->entries[first - 1].kind != WholeSelf) return 0;
            for (int index = 0; index < arguments; index++) wholeInto(w, index, &w->entries[first + index]);
            w->depth = first - 1;
            wholeAsk(w, asking);
            emitBranchBack(t, BRANCH_LINK, start);
            calls++;
            if (opcode == OP_tail_call) { wholePush(w, WholeIn, 0, 0); wholeReturn(w, registerCount); goesOn = 0; break; }
            int to = wholePlace(w);
            emitMoveWord(t, to, 0);
            wholePush(w, WholeIn, to, 0);
            break;
        }
        case OP_return: wholeReturn(w, registerCount); goesOn = 0; break;
        default: return 0;
        }
        if (way >= 0) { // a comparison is only for the jump behind it
            if (!JIT_KNOWS(opcode) || next >= length || !isCondition(t->code[next]) || t->isTarget[next]) return 0;
            const WholeEntry right = w->entries[w->depth - 1];
            uint32_t target = jumpTarget(t->code, next);
            int isSmall = right.kind == WholeKnown && right.value >= 0 && right.value < 4096, y = 9, x;
            if (isSmall) w->depth--; else y = wholePop(w, 9);
            x = wholePop(w, 10);
            if (target <= next || w->depth) { // moves in between: they change no flags, but asking does
                if (target <= next) return 0;
            }
            if (isSmall) emitCompareWord(t, x, (uint32_t)right.value); else emitCompareWords(t, x, y);
            wholeSettle(w);
            wholeJump(w, BRANCH_IF(jumpsIfTrue(t->code[next]) ? way : way ^ 1), target, defined);
            next += (uint32_t)short_opcode_info(t->code[next]).size;
        }
    }
    if (w->isWrong || t->hasFailed || !calls || goesOn) return 0;
    for (int index = 0; index < w->jumpCount; index++) { uint32_t landing = landings[w->jumps[index].target]; if (!landing) return 0; fillBranch(t, w->jumps[index].at, t->out[w->jumps[index].at], landing); }
    return 1;
}

static void translateWhole(Translator *t)
{
    JSFunctionBytecode *b = t->b;
    uint32_t start = t->count, length = (uint32_t)b->byte_code_len, failing, asking, body, entry;
    uint32_t *defined, *landings;
    int registerCount = 0;
    if (!t->live || b->jit_not_whole >= 3 || length > 300 || !b->arg_count || b->arg_count > 6 || b->arg_count + b->var_count > 32 || b->var_ref_count || b->func_kind != JS_FUNC_NORMAL || t->jit->usesArguments || t->hasFailed) return;
    for (int index = 0; index < b->arg_count; index++) if (t->variables[index].isCaptured) return;
    defined = js_malloc_rt(t->rt, length * sizeof *defined);
    landings = js_mallocz_rt(t->rt, length * sizeof *landings);
    if (!defined || !landings) goto none;
    // Something is not as expected: away with all of it. x28 is where the registers were kept.
    failing = t->count;
    emit(t, 0x9100039Fu);                                                   // mov sp, x28
    emitConstant(t, 0, (uintptr_t)b);
    emitCall(t, (const void *)jitNotWhole);
    emitLoadTwo(t, 0, 1, 31, 96);
    emitLoadTwo(t, 2, 3, 31, 112);
    emitLoadTwo(t, 4, 9, 31, 128);
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9400000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0xA8C003FDu | 30u << 10 | (uint32_t)(WHOLE_SAVED / 8) << 15);   // ldp x29, x30, [sp], #160
    t->wholeFailed = emitHole(t);
    // Many calls have been made: is it to stop? The arguments of the next one are in w0 to w5.
    asking = t->count;
    emit(t, 0xA9BC03E0u | 1u << 10);                                        // stp x0, x1, [sp, #-64]!
    emitStoreTwo(t, 2, 3, 31, 16);
    emitStoreTwo(t, 4, 5, 31, 32);
    emitStoreTwo(t, 9, 30, 31, 48);
    emitLoad(t, 0, WholeBase, 24);                                          // the caller's x20: the context
    emitCall(t, (const void *)jitAskWhole);
    emitMoveWord(t, 10, 0);
    emitLoadTwo(t, 2, 3, 31, 16);
    emitLoadTwo(t, 4, 5, 31, 32);
    emitLoadTwo(t, 9, 30, 31, 48);
    emit(t, 0xA8C403E0u | 1u << 10);
    emitConstant(t, WholeTurns, WHOLE_TURNS);
    emitBranchBack(t, BRANCH_NOT_ZERO(10), failing);
    emit(t, 0xD65F03C0u);
    body = t->count;
    Whole w;
    for (int turn = 0; turn < 2; turn++) { // the first time to see how many registers there are
        t->count = body;
        memset(&w, 0, sizeof w);
        w.t = t;
        memset(landings, 0, length * sizeof *landings);
        if (!wholeOnce(&w, registerCount, asking, defined, landings)) goto none;
        registerCount = w.registerCount;
    }
    if (registerCount != w.registerCount) goto none;
    for (int index = 0; index < w.failCount; index++) fillBranch(t, w.fails[index].at, w.fails[index].target, failing);
    // In: as emitCalled has it, with enough arguments.
    entry = t->count;
    emit(t, 0xA98003FDu | 30u << 10 | (uint32_t)(-(WHOLE_SAVED / 8) & 127) << 15);
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9000000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emitStoreTwo(t, 0, 1, 31, 96);
    emitStoreTwo(t, 2, 3, 31, 112);
    emitStoreTwo(t, 4, 9, 31, 128);
    emit(t, 0x910003E0u | WholeBase);                                       // mov x28, sp
    emitLoad(t, WholeLimit, Runtime, offsetof(JSRuntime, stack_limit));
    emitAddConstant(t, WholeLimit, WholeLimit, 4096);
    emitConstant(t, WholeTurns, WHOLE_TURNS);
    emitLoad(t, 8, 0, offsetof(JSObject, u.func.var_refs));
    for (int index = 0; index < w.selfCount; index++) { // is it still itself that it calls?
        if (w.self[index] >> 31) {
            emitConstant(t, 10, (uintptr_t)&t->jit->slots[t->slotNumbers[(w.self[index] & 0x7FFFFFFF) + 1]]);
            emitLoadTwo(t, 11, 12, 10, 0);
            emitBranchBack(t, 0xB4000000u | 11, failing);
            emitCompareWord(t, 12, GLOBAL_SLOT);
            emitBranchBack(t, BRANCH_IF(NotEqual), failing);
            emitLoad(t, 10, 10, offsetof(JitSlot, add));
        } else {
            emitLoad(t, 10, 8, sizeof(JSVarRef *) * (size_t)w.self[index]);
            emitLoad(t, 10, 10, offsetof(JSVarRef, pvalue));
        }
        emitLoadTwo(t, 11, 12, 10, 0);
        emit(t, 0xEB00001Fu | R3(0, 11, 0));
        emitBranchBack(t, BRANCH_IF(NotEqual), failing);
        emit(t, 0x3100041Fu | 12 << 5);
        emitBranchBack(t, BRANCH_IF(NotEqual), failing);
    }
    emitMove(t, 13, 3);
    for (int index = 0; index < b->arg_count; index++) {
        emitLoadTwo(t, index, 12, 13, sizeof(JSValue) * (size_t)index);
        emitBranchBack(t, BRANCH_NOT_ZERO(12), failing);
    }
    emitBranchBack(t, BRANCH_LINK, body);
    emitMoveWord(t, 0, 0);                                                  // only the lower half
    emitConstant(t, 1, JS_TAG_INT);
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9400000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0xA8C003FDu | 30u << 10 | (uint32_t)(WHOLE_SAVED / 8) << 15);
    emit(t, 0xD65F03C0u);
    if (!t->hasFailed) t->whole = entry;
    js_free_rt(t->rt, defined); js_free_rt(t->rt, landings);
    return;
none:
    js_free_rt(t->rt, defined); js_free_rt(t->rt, landings);
    t->count = start;
    t->whole = 0;
}

// How other machine code comes in (translateCall), and back: with a frame on the processor's stack.
static void emitCalled(Translator *t)
{
    JSFunctionBytecode *b = t->b;
    const CalledFrame at = calledFrame(b);
    const uint32_t bytes = at.bytes;
    if (!t->landings[0]) return;
    translateWhole(t);

    // Stopped: x0 why. The interpreter goes on, and has the result.
    t->calledOut = t->count;
    emitMove(t, 1, 0);
    emitMove(t, 0, Frame);
    emitCall(t, (const void *)jitFinish);
    uint32_t leave = t->count;
    emit(t, 0x910003BFu);                                                   // mov sp, x29
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9400000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0xA8C67BFDu);
    emit(t, 0xD65F03C0u);

    // At its end, with the result in x5 and x6: gives the variables back.
    for (uint32_t index = 0; index < t->returnCount; index++) if (!t->returns[index].target) fillHere(t, t->returns[index].at, BRANCH);
    if (b->var_ref_count) {
        emitStoreTwo(t, 5, 6, Stack, 0);
        emitMove(t, 0, Runtime);
        emitLoad(t, 1, Frame, offsetof(JitFrame, sf));
        emitCall(t, (const void *)close_var_refs);
        emitLoadTwo(t, 5, 6, Stack, 0);
    }
    for (int index = b->arg_count; index < t->variableCount; index++) {
        if (!t->mayHold[index] && !t->variables[index].isCaptured) continue;
        emitLoadTwo(t, 0, 1, Variables, sizeof(JSValue) * (size_t)(index - b->arg_count));
        emitRelease(t, 0, 1, Anything);
    }
    for (uint32_t index = 0; index < t->returnCount; index++) if (t->returns[index].target) fillHere(t, t->returns[index].at, BRANCH);
    uint32_t isNone = 0;
    if (!t->isAlwaysFramed) { emitLoad(t, 0, Frame, offsetof(JitFrame, isFilled)); isNone = emitHole(t); }
    emitLoad(t, 0, Frame, at.frame + offsetof(JSStackFrame, prev_frame));
    emitStore(t, 0, Runtime, offsetof(JSRuntime, current_stack_frame));
    if (isNone) fillHere(t, isNone, BRANCH_ZERO(0));
    emitMove(t, 0, 5);
    emitMove(t, 1, 6);
    emitBranchBack(t, BRANCH, leave);

    // In a hurry, without a stack or with too few arguments: somebody else calls it. x5 is the caller's context then.
    uint32_t plain = t->count;
    emitMove(t, 5, Context);
    emitMove(t, 6, Frame);
    emitMove(t, 7, 9);
    emitConstant(t, 16, (uintptr_t)jitCallPlain);
    emit(t, 0xD61F0000u | 16 << 5);

    // In: x0 the function, x1 and x2 `this`, x3 the arguments, x4 how many. The registers are still the caller's.
    b->jit_call = (void *)(uintptr_t)(t->count * 4 + 1);                    // jitTranslate knows where that will be
    emit(t, 0xD2800009u);                                                   // mov x9, #0: no new.target. jitInvoke steps over this
    if (b->arg_count) {
        if (b->arg_count < 4096) emitCompareWord(t, 4, b->arg_count); else { emitConstant(t, 6, b->arg_count); emitCompareWords(t, 4, 6); }
        emitBranchBack(t, BRANCH_IF(CarryClear), plain);
    }
    if (t->whole) { // not for `new`
        emitBranchBack(t, 0xB4000000u | 9, t->whole);
        fillHere(t, t->wholeFailed, BRANCH);
    }
    emitLoadWord(t, 6, Context, offsetof(JSContext, interrupt_counter));
    emit(t, 0x71000400u | R3(6, 6, 0));
    emitStoreWord(t, 6, Context, offsetof(JSContext, interrupt_counter));
    emitBranchBack(t, BRANCH_IF(LessOrEqual), plain);
    emitLoad(t, 7, Runtime, offsetof(JSRuntime, stack_limit));
    emitConstant(t, 6, bytes + 512);
    emit(t, 0xCB2063E0u | R3(6, 31, 6));                                    // sub x6, sp, x6
    emit(t, 0xEB00001Fu | R3(0, 6, 7));
    emitBranchBack(t, BRANCH_IF(CarryClear), plain);
    emit(t, 0xA9BA7BFDu);
    for (int pair = 0; pair < 5; pair++) emit(t, 0xA9000000u | (uint32_t)(19 + 2 * pair) | 31u << 5 | (uint32_t)(20 + 2 * pair) << 10 | (uint32_t)(2 + 2 * pair) << 15);
    emit(t, 0x910003FDu);
    if (bytes >> 12) emit(t, 0xD1400000u | R3(31, 31, 0) | (bytes >> 12) << 10);
    if (bytes & 4095) emit(t, 0xD1000000u | R3(31, 31, 0) | (bytes & 4095) << 10);
    emitMove(t, 10, Frame);
    emit(t, 0x910003E0u | Frame | (uint32_t)INLINE_BYTES << 10);            // add x19, sp, ...
    emitBranchBack(t, 0x10000000u | 7, t->calledOut);                       // adr x7, to where it is left when it stops
    emitAddConstant(t, 8, Frame, (uint32_t)at.frame);                       // its JSStackFrame
    emitStore(t, 10, Frame, offsetof(JitFrame, caller));
    emitStore(t, 7, Frame, offsetof(JitFrame, out));
    emitStore(t, 8, Frame, offsetof(JitFrame, sf));
    emitStore(t, 3, Frame, offsetof(JitFrame, argv));
    emitStore(t, Context, Frame, offsetof(JitFrame, caller_ctx));
    emitConstant(t, Context, (uintptr_t)b->realm);
    emitConstant(t, Bytecode, (uintptr_t)t->code);
    emitConstant(t, Turns, ASK_AFTER);
    emitAddConstant(t, Variables, Frame, (uint32_t)at.variables);
    emitAddConstant(t, Stack, Frame, (uint32_t)at.stack);
    emitMove(t, Arguments, 3);
    emitLoad(t, Closures, 0, offsetof(JSObject, u.func.var_refs));
    emitStore(t, 0, Frame, offsetof(JitFrame, function));
    emitStoreTwo(t, 1, 2, Frame, offsetof(JitFrame, this_obj));
    emitStoreWord(t, 4, Frame, offsetof(JitFrame, argc));
    emitStore(t, 9, Frame, offsetof(JitFrame, isConstructed));
    emitStoreTwo(t, Frame, Zero, Frame, offsetof(JitFrame, isCalled));      // and isFilled
    if (!t->isLazy) emitStoreTwo(t, Zero, Zero, Frame, offsetof(JitFrame, unset));
    if (t->isAlwaysFramed) emitBranchBack(t, BRANCH_LINK, t->filling);
    if (b->var_count) emitConstant(t, 11, JS_TAG_UNDEFINED);
    // Every variable is undefined; if lazy, the first 64 only once somebody asks.
    int from = t->isLazy ? 64 : 0, count = b->var_count - from;
    if (count > 0) {
        emit(t, 0x6F00E400u);                                               // movi v0.2d, #0
        emit(t, 0x4E181C00u | R3(0, 11, 0));                                // ins v0.d[1], x11
        emitAddConstant(t, 10, Variables, (uint32_t)(sizeof(JSValue) * (size_t)from));
        int pairs = count / 2;
        if (pairs > 32) { // in a loop
            emitConstant(t, 6, (uint64_t)pairs);
            uint32_t again = t->count;
            emit(t, 0xAC810000u | R3(0, 10, 0));
            emit(t, 0x71000400u | R3(6, 6, 0));
            emitBranchBack(t, BRANCH_IF(NotEqual), again);
        } else for (int index = 0; index < pairs; index++) emit(t, 0xAC810000u | R3(0, 10, 0));             // stp q0, q0, [x10], #32
        if (count & 1) emit(t, 0x3C810400u | R3(0, 10, 0));          // str q0, [x10], #16
    }
    emitBranchBack(t, BRANCH, t->landings[0] / 4);
}
#endif

// The long way may have changed objects whose shapes are known where it comes back: if so, the interpreter goes on. All is
// still on the stack here. `wrong`: two for each that is cached, the branches to fill; 0: none.
static int emitCheckShapes(Translator *t, const Stop *stop, uint32_t *wrong)
{
    int hasShapes = 0;
    for (int index = 0; index < stop->cachedCount; index++) {
        const Cached *cached = &stop->cached[index];
        wrong[2 * index] = wrong[2 * index + 1] = 0;
        if (!cached->shape) continue;
        hasShapes = 1;
        emitLoadTwo(t, 0, 1, cached->base, cached->offset);
        emit(t, 0x3100041Fu | 1 << 5);
        wrong[2 * index] = emitHole(t);
        emitConstant(t, 3, (uintptr_t)&t->jit->shapes[cached->shape - 1]);
        emitLoad(t, 0, 0, offsetof(JSObject, shape));
        emitLoad(t, 1, 3, offsetof(JitShape, shape));
        emit(t, 0xEB00001Fu | R3(0, 0, 1));
        wrong[2 * index + 1] = emitHole(t);
    }
    return hasShapes;
}

// After the long way: the first `count` entries were written for it, with references of their own. What the straight way has
// only borrowed is given back, and what it has in registers comes back there.
static void emitComeBack(Translator *t, const Stop *stop, int count)
{
    for (int index = 0; index < count; index++) {
        const Entry *entry = &stop->entries[index];
        size_t offset = sizeof(JSValue) * (size_t)index;
        int isUnowned = entry->kind != OnStack && !isOwned(entry) && !isPlain(entry->type);
        if (entry->kind == InRegister) emitLoadWord(t, entry->reg, Stack, offset);
        if (entry->kind == InDouble) emitLoadDouble(t, entry->reg, Stack, offset);
        if (entry->kind == Pair) emitLoadTwo(t, entry->reg, entry->reg2, Stack, offset);
        if (isUnowned) { emitLoadTwo(t, 0, 1, Stack, offset); emitRelease(t, 0, 1, entry->type); }
    }
    for (int index = 0; index < stop->cachedCount; index++) {
        const Cached *cached = &stop->cached[index];
        if (cached->reg == None) continue;
        if (cached->isDouble) emitLoadDouble(t, cached->reg, cached->base, cached->offset); else emitLoadWord(t, cached->reg, cached->base, cached->offset);
    }
}

// What an instruction changes, and so what was borrowed might not stay for.
static int changesSomething(const Translator *t, int opcode, uint32_t place)
{
    const uint8_t *operand = t->code + place + 1;
    int arguments = t->b->arg_count, variable;
    switch (opcode) {
    case OP_put_field: case OP_define_field: case OP_put_array_el:
    case OP_put_var_ref: case OP_put_var_ref0: case OP_put_var_ref1: case OP_put_var_ref2: case OP_put_var_ref3: case OP_put_var_ref_check: case OP_set_var_ref: case OP_set_var_ref0: case OP_set_var_ref1: case OP_set_var_ref2: case OP_set_var_ref3: return 1;
    case OP_put_loc: case OP_set_loc: case OP_put_loc_check: case OP_set_loc_uninitialized: variable = arguments + get_u16(operand); break;
    case OP_put_loc8: case OP_set_loc8: case OP_inc_loc: case OP_dec_loc: case OP_add_loc: variable = arguments + operand[0]; break;
    case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: variable = arguments + opcode - OP_put_loc0; break;
    case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3: variable = arguments + opcode - OP_set_loc0; break;
    case OP_put_arg: case OP_set_arg: variable = get_u16(operand); break;
    case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: variable = opcode - OP_put_arg0; break;
    case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3: variable = opcode - OP_set_arg0; break;
    default: return 0;
    }
    return variable >= t->variableCount || !isPlain(t->variables[variable].type);       // gives back what was in it
}

// name = value, as a statement, is: a copy of it, into the variable, and away with the other. Whether that is here.
static int isOnlyPut(const Translator *t, uint32_t place)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, put = place + 1, drop;
    if (put >= length || t->isTarget[put] || !JIT_KNOWS(OP_dup) || !JIT_KNOWS(OP_drop) || !JIT_KNOWS(t->code[put])) return 0;
    switch (t->code[put]) {
    case OP_put_loc: case OP_put_loc8: case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: case OP_put_loc_check:
    case OP_put_var_ref: case OP_put_var_ref0: case OP_put_var_ref1: case OP_put_var_ref2: case OP_put_var_ref3: case OP_put_var_ref_check: break;
    default: return 0;
    }
    drop = put + (uint32_t)short_opcode_info(t->code[put]).size;
    return drop < length && t->code[drop] == OP_drop && !t->isTarget[drop];
}

static void jitTranslateCode(Translator *t, const uint16_t *depths, const uint8_t *isTarget)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, next;
    int goesOn = 0;
    t->isFramed = t->isAlwaysFramed = t->hasLoop || t->b->var_ref_count;
    t->isLazy = knowsCalls() && !t->hasLoop && !t->hasStartLoop && !t->b->var_ref_count && !t->jit->usesArguments && t->b->func_kind == JS_FUNC_NORMAL;
    enum { InTable = 1, Skipped = 2 };
    uint8_t *isSkipped = js_mallocz_rt(t->rt, length + 1);         // InTable: a case that is in a table already; Skipped: and nobody comes there
    if (!isSkipped) { t->hasFailed = 1; return; }
    emitShared(t);
    for (uint32_t place = 0; place < length && !t->hasFailed; place = next) {
        int opcode = t->code[place], way = t->ways[place];
        next = place + short_opcode_info(opcode).size;
        if (depths[place] == NotReached || isSkipped[place] == Skipped) { goesOn = 0; continue; }
        t->place = place;
        if (isTarget[place] || !goesOn) {
            if (goesOn) {
                writeEntries(t, t->depth);
                mergeInto(t, place);
                const uint8_t *others = isTarget[place] == TargetForward && t->merged[place] ? t->merged[place] + 3 * t->variableCount + depths[place] + 1 + sizeof t->unset : NULL;
                for (int index = 0; index < t->variableCount; index++) if (!others || !others[index]) flushVariable(t, index);
            }
            for (int index = 0; index < t->variableCount; index++) t->variables[index].isLate = 0;
            uint64_t unset[2] = { 0, 0 };
            if (isTarget[place] == TargetForward && t->merged[place]) memcpy(unset, t->merged[place] + 3 * t->variableCount + depths[place] + 1, sizeof unset);
            if (goesOn) { uint64_t more[2] = { t->unset[0] & ~unset[0], t->unset[1] & ~unset[1] }; settleVariables(t, more); }
            t->unset[0] = unset[0]; t->unset[1] = unset[1];
            forgetVariables(t, 1);
            for (int index = 0; index < depths[place]; index++) t->entries[index] = (Entry){ .kind = OnStack, .type = Anything };
            const uint8_t *merged = isTarget[place] == TargetForward ? t->merged[place] : NULL;
            if (merged) {
                for (int index = 0; index < t->variableCount; index++) { t->variables[index].type = merged[index] & 0x7F; t->variables[index].isInitialized = merged[index] >> 7; t->variables[index].shape = merged[t->variableCount + depths[place] + index]; t->variables[index].class = merged[2 * t->variableCount + depths[place] + 1 + index]; }
                for (int index = 0; index < depths[place]; index++) t->entries[index].type = merged[t->variableCount + index];
                const uint8_t *pins = merged + 3 * t->variableCount + depths[place] + 1 + sizeof t->unset;
                for (int index = 0; index < t->variableCount; index++) {
                    VariableState *variable = &t->variables[index];
                    int isDouble = (pins[index] & PIN_DOUBLE) != 0;
                    if (!pins[index] || variable->type != (isDouble ? Double : Integer)) continue;
                    variable->reg = pins[index] & 31;
                    variable->isDouble = (uint8_t)isDouble;
                    if (isDouble) t->doubleUses[variable->reg]++; else t->uses[variable->reg]++;
                    variable->isLate = pins[t->variableCount + index];
                }
            }
            if (place == 0 && t->isLazy) { int count = t->b->var_count; t->unset[0] = count >= 64 ? ~(uint64_t)0 : ((uint64_t)1 << count) - 1; }
            if (place == 0 && !t->hasStartLoop) for (int index = t->b->arg_count; index < t->variableCount; index++) t->variables[index].type = Nothing;
            t->isFramed = t->isAlwaysFramed || (merged && merged[2 * t->variableCount + depths[place]]);
            t->depth = depths[place];
            t->landings[place] = isTarget[place] ? t->count * 4 : 0;
            t->jit->entries[place] = isTarget[place] == TargetOpen ? t->count * 4 : 0;
            t->jit->depths[place] = depths[place];
            if (t->loopAt && t->loopAt[place] && t->jit->loopFacts) enterLoop(t, place);
        }
        if (t->depth != depths[place]) { t->hasFailed = 1; break; }
        goesOn = 1;
        if (opcode == OP_dup && !isSkipped[place]) {
            Case cases[CASES_MOST];
            uint32_t end;
            int count = switchAt(t->code, length, place, cases, &end);
            if (count) {
                for (int index = 0; index < count; index++) isSkipped[cases[index].from] = InTable;
                freeRegisters(t, opcode);
                if (translateSwitch(t, cases, count, end)) {
                    for (int index = 0; index < count; index++) memset(isSkipped + cases[index].from, Skipped, cases[index].body - cases[index].from);
                    goesOn = 0;
                    continue;
                }
            }
        }
        if (opcode == OP_dup && isOnlyPut(t, place)) { // should it stop, it is before all three
            uint32_t put = place + 1;
            opcode = t->code[put];
            next = put + (uint32_t)short_opcode_info(opcode).size + 1;
            freeRegisters(t, opcode);
            if (changesSomething(t, opcode, put)) settleBorrowed(t);
            memcpy(t->before, t->entries, sizeof(Entry) * (size_t)t->depth);
            t->depthBefore = t->depth;
            t->stopHere = t->leaveHere = -1;
            holdRegisters(t);
            translateFast(t, put, opcode, 0);
            emitReached(t, opcode, 0);
            letGoOfRegisters(t);
            continue;
        }
        freeRegisters(t, opcode);
        if (changesSomething(t, opcode, place)) settleBorrowed(t);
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
            if (way == WayIntegers && JIT_KNOWS(opcode) && (opcode == OP_eq || opcode == OP_neq || opcode == OP_strict_eq || opcode == OP_strict_neq) && (t->entries[t->depth - 1].type == OtherReference || t->entries[t->depth - 2].type == OtherReference)) t->jit->ways[place] = (uint8_t)(way = WayText);      // one is, so the other may be
            int isText = way == WayText && mayBeText(t->entries[t->depth - 1].type) && mayBeText(t->entries[t->depth - 2].type);
            if (!JIT_KNOWS(opcode) || (!isWithNothing(t, opcode) && (way == WayQuickJS || (!isText && (way == WayText || !mayBeNumber(t->entries[t->depth - 1].type) || !mayBeNumber(t->entries[t->depth - 2].type)))))) { translateCase(t, place, 0); t->entries[t->depth - 1].type = Boolean; break; }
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
        case OP_call_constructor:
            if (!JIT_KNOWS(opcode) || !translateConstruct(t, next)) translateCase(t, place, 0);
            break;
        case OP_tail_call: case OP_tail_call_method:
            translateCall(t, opcode, next);
            translateReturn(t, 1, (uintptr_t)jitReturn);
            goesOn = 0;
            break;
        case OP_return: case OP_return_undef: translateReturn(t, opcode == OP_return, (uintptr_t)(t->code + place)); goesOn = 0; break;
        case OP_catch: pushKnown(t, JS_TAG_CATCH_OFFSET, (int32_t)jumpTarget(t->code, place)); break;
        default:
            if (JIT_KNOWS(opcode) && translateFast(t, place, opcode, way)) {
                if (opcode != OP_define_field && opcode != OP_object && opcode != OP_array_from && opcode != OP_get_field && opcode != OP_get_field2 && opcode != OP_put_field && opcode != OP_get_var && opcode != OP_get_var_undef) emitReached(t, opcode, way);
                break;
            }
            if (jitCases[opcode] && opcode != OP_nip_catch) {
                translateCase(t, place, 0);
                if (opcode == OP_object) t->entries[t->depth - 1].type = Object;
                if ((opcode == OP_fclosure8 || opcode == OP_fclosure) && JIT_KNOWS(opcode) && namesFunction(t, place)) next += short_opcode_info(OP_set_name).size;
                break;
            }
            writeEntries(t, t->depth);
            emitLeave(t, StoppedHere, t->depth, place);
            goesOn = 0;
            break;
        }
        letGoOfRegisters(t);
    }
    js_free_rt(t->rt, isSkipped);
    // Aside: what is seldom needed.
    for (int index = 0; index < t->variableCount; index++) t->variables[index].isLate = 0;
    for (uint32_t number = 0; number < t->asideCount && !t->hasFailed; number++) {
        const Stop *stop = &t->aside[number];
        t->isFramed = t->isAlwaysFramed;
        t->unset[0] = stop->unset[0]; t->unset[1] = stop->unset[1];
        for (uint32_t index = 0; index < t->stopCount; index++) if (t->stops[index].target == number) fillBranch(t, t->stops[index].at, t->out[t->stops[index].at], t->count);
        t->aside[number].at = t->count;
        for (uint32_t index = 0; index < stop->lateCount; index++) storeLate(t, stop->late[index].reg, stop->late[index].isDouble, stop->late[index].variable);
        if (stop->isCall == CaseInline) {
            for (int index = t->aside[stop->next].depth; index < stop->depth; index++) {
                int low = 0, high = 1;
                t->entries[index] = stop->entries[index];
                if (!isOwned(&t->entries[index])) continue;
                readEntry(t, index, &low, &high);
                emitRelease(t, low, high, t->entries[index].type);
            }
            emitBranchBack(t, BRANCH, t->aside[stop->next].at);
            continue;
        }
        for (int index = 0; index < stop->depth; index++) emitWriteEntry(t, &stop->entries[index], index);
        if (stop->reason == StoppedByLoop) { emitLeave(t, (int64_t)(StoppedByLoop | (uint64_t)stop->next << 8), stop->depth, stop->place); continue; }
        if (!stop->isCall || stop->isCall == CaseThrown) { emitLeave(t, stop->reason, stop->depth, stop->isCall ? stop->next : stop->place); continue; }
        if (stop->isCall == CaseCall) emitCallByC(t, stop->next, stop->depth, stop->argumentCount, stop->isMethod, stop->place | (stop->isInlined ? WAS_INLINE : 0));
        else emitCase(t, stop->place, stop->depth);
        if (stop->drops) {
            uint32_t wrong[2 * MOST_VARIABLES];
            emitLoadTwo(t, 0, 1, Stack, sizeof(JSValue) * (size_t)stop->depthAfter);
            emitRelease(t, 0, 1, Anything);
            int hasShapes = emitCheckShapes(t, stop, wrong);
            emitComeBack(t, stop, stop->depthAfter);
            emitBranchBack(t, BRANCH, stop->back);
            if (!hasShapes) continue;
            for (int index = 0; index < 2 * stop->cachedCount; index++) if (wrong[index]) fillHere(t, wrong[index], BRANCH_IF(NotEqual));
            emitLeave(t, StoppedHere, stop->depthAfter, stop->next);
            continue;
        }
        if (stop->isInlined) { // the result has to be as it is on the straight way
            const Entry *result = &stop->result;
            uint32_t others[2], otherCount = 0, wrong[2 * MOST_VARIABLES];
            int hasShapes = emitCheckShapes(t, stop, wrong);
            emitLoadTwo(t, 0, 1, Stack, sizeof(JSValue) * (size_t)(stop->depthAfter - 1));
            int tag = result->kind == Known ? result->reg : result->type == Integer ? JS_TAG_INT : result->type == Boolean ? JS_TAG_BOOL : JS_TAG_FLOAT64;
            if (result->kind != Pair) { emitCompareWord(t, 1, (uint32_t)tag); others[otherCount++] = emitHole(t); }
            else if (result->type == Object) { emit(t, 0x3100041Fu | 1 << 5); others[otherCount++] = emitHole(t); }
            else if (result->type == Nothing) { emit(t, 0x51000800u | R3(2, 1, 0)); emitCompareWord(t, 2, 2); others[otherCount++] = emitHole(t); }
            if (result->kind == Known && result->type != Nothing) { emitConstant(t, 2, (uint32_t)result->value); emitCompareWords(t, 0, 2); others[otherCount++] = emitHole(t); }
            if (result->kind == InRegister) emitMoveWord(t, result->reg, 0);
            else if (result->kind == InDouble) emit(t, 0x9E670000u | R3(result->reg, 0, 0));
            else if (result->kind == Pair) { emitMove(t, result->reg, 0); emitMove(t, result->reg2, 1); }
            emitComeBack(t, stop, stop->depthAfter - 1);
            emitBranchBack(t, BRANCH, stop->back);
            for (int index = 0; index < 2 * stop->cachedCount; index++) if (wrong[index]) fillHere(t, wrong[index], BRANCH_IF(NotEqual));
            for (uint32_t index = 0; index < otherCount; index++) fillHere(t, others[index], BRANCH_IF(result->kind == Pair && result->type == Nothing ? CarrySet : NotEqual));
            if (!otherCount && !hasShapes) continue;
            emitUnset(t, t->unset);
            emitConstant(t, 0, StoppedHere);
            emitAddConstant(t, 1, Stack, (uint32_t)(sizeof(JSValue) * (size_t)stop->depthAfter));
            if (stop->isTail) emitConstant(t, 2, (uintptr_t)jitReturn); else emitAddConstant(t, 2, Bytecode, stop->next);
            emitBranchBack(t, BRANCH, t->leaving);
            continue;
        }
        if (stop->resultLow != None) emitLoadTwo(t, stop->resultLow, stop->resultHigh, Stack, sizeof(JSValue) * (size_t)(stop->depthAfter - 1));
        if (stop->isCall == CaseInstruction) {
            uint32_t isNew = 0, wrong[2 * MOST_VARIABLES];
            if (stop->resultLow != None && stop->result.isBorrowed) isNew = emitHole(t);
            int hasShapes = emitCheckShapes(t, stop, wrong);
            emitComeBack(t, stop, (int)stop->next);
            if (isNew || hasShapes) {
                if (isNew) emitRelease(t, stop->resultLow, stop->resultHigh, Anything);
                emitBranchBack(t, BRANCH, stop->back);
                if (isNew) fillHere(t, isNew, BRANCH_NOT_ZERO(0));
                for (int index = 0; index < 2 * stop->cachedCount; index++) if (wrong[index]) fillHere(t, wrong[index], BRANCH_IF(NotEqual));
                emitLeave(t, StoppedHere, stop->depthAfter, stop->place + (uint32_t)short_opcode_info(t->code[stop->place]).size);
                continue;
            }
        }
        emitBranchBack(t, BRANCH, stop->back);
    }
    for (uint32_t index = 0; index < t->jumpCount && !t->hasFailed; index++) {
        uint32_t entry = t->landings[t->jumps[index].target];
        if (!entry) { t->hasFailed = 1; return; }
        // Where less is unset than here, it is put into memory on the way.
        const Branch *jump = &t->jumps[index];
        uint64_t unset[2] = { 0, 0 };
        if (isTarget[jump->target] == TargetForward && t->merged[jump->target]) memcpy(unset, t->merged[jump->target] + 3 * t->variableCount + depths[jump->target] + 1, sizeof unset);
        uint64_t more[2] = { jump->unset[0] & ~unset[0], jump->unset[1] & ~unset[1] };
        const uint8_t *pins = isTarget[jump->target] == TargetForward && t->merged[jump->target] ? t->merged[jump->target] + 3 * t->variableCount + depths[jump->target] + 1 + sizeof unset : NULL;
        uint32_t lateCount = 0;         // those that are not expected where they are now
        for (uint32_t one = 0; one < jump->lateCount; one++) if (!pins || !pins[jump->late[one].variable]) jump->late[lateCount++] = jump->late[one];
        if (more[0] | more[1] || lateCount) {
            fillBranch(t, jump->at, t->out[jump->at], t->count);
            settleVariables(t, more);
            for (uint32_t one = 0; one < lateCount; one++) storeLate(t, jump->late[one].reg, jump->late[one].isDouble, jump->late[one].variable);
            emitBranchBack(t, BRANCH, entry / 4);
            continue;
        }
        fillBranch(t, t->jumps[index].at, t->out[t->jumps[index].at], entry / 4);
    }
#if JIT_KNOWS_CALLS
    if (knowsCalls() && !t->jit->usesArguments && t->b->func_kind == JS_FUNC_NORMAL) emitCalled(t);
#endif
}

// Which instructions define the fields of an object literal, one after the other: { a: 1, b: f(), c: { d: 2 } }.
static int findFields(Translator *t, const uint16_t *depths, const uint8_t *isTarget)
{
    uint32_t length = (uint32_t)t->b->byte_code_len;
    t->fields = js_mallocz_rt(t->rt, length * sizeof *t->fields);
    if (!t->fields) return 0;
    for (uint32_t place = 0; place < length; place += (uint32_t)short_opcode_info(t->code[place]).size) {
        if (t->code[place] != OP_object || depths[place] == NotReached) continue;
        uint32_t found[32];
        int count = 0, depth = 1;
        for (uint32_t at = place + 1; at < length && count < 32; at += (uint32_t)short_opcode_info(t->code[at]).size) {
            int opcode = t->code[at], format = short_opcode_info(opcode).fmt, takes = short_opcode_info(opcode).n_pop, isNew = 1;
            if (isTarget[at] || depths[at] == NotReached || format == OP_FMT_label || format == OP_FMT_label8 || format == OP_FMT_label16 || format == OP_FMT_atom_label_u8 || format == OP_FMT_atom_label_u16 || format == OP_FMT_label_u16) break;
            if (opcode == OP_define_field && depth == 2) {
                for (int index = 0; index < count; index++) isNew &= get_u32(t->code + found[index] + 1) != get_u32(t->code + at + 1);
                if (!isNew) break;
                found[count++] = at;
                depth = 1;
                continue;
            }
            if (format == OP_FMT_npop || format == OP_FMT_npop_u16) takes += get_u16(t->code + at + 1);
            if (format == OP_FMT_npopx) takes += opcode - OP_call0;
            if (depth - takes < 1) break;
            depth += short_opcode_info(opcode).n_push - takes;
        }
        for (int index = 0; index < count; index++) t->fields[found[index]] = (Field){ place + 1, (uint16_t)index, (uint16_t)(index == count - 1 ? count : 0) };
    }
    return 1;
}

static int findLoops(Translator *t, const uint16_t *depths)
{
    uint32_t length = (uint32_t)t->b->byte_code_len, count = 0;
    if (!t->hasLoop || !t->variableCount) return 1;
    t->loopAt = js_mallocz_rt(t->rt, length * sizeof *t->loopAt);
    if (!t->loopAt) return 0;
    for (int isSecond = 0; isSecond < 2; isSecond++) {
        for (uint32_t place = 0; place < length; place += (uint32_t)short_opcode_info(t->code[place]).size) {
            int opcode = t->code[place];
            if (depths[place] == NotReached || !(isCondition(opcode) || opcode == OP_goto || opcode == OP_goto8 || opcode == OP_goto16)) continue;
            uint32_t target = jumpTarget(t->code, place);
            if (target > place) continue;
            if (!t->loopAt[target]) t->loopAt[target] = ++count;
            if (isSecond && place > t->loopEnds[t->loopAt[target] - 1]) t->loopEnds[t->loopAt[target] - 1] = place;
        }
        if (isSecond) break;
        size_t variables = (size_t)t->variableCount;
        t->loopCount = count;
        t->loopEnds = js_mallocz_rt(t->rt, (count + 1) * sizeof *t->loopEnds);
        t->loopLandings = js_mallocz_rt(t->rt, (count + 1) * sizeof *t->loopLandings);
        t->loopHasFound = js_mallocz_rt(t->rt, count + 1);
        t->loopFound = js_mallocz_rt(t->rt, 2 * variables * count + 1);
        t->loopPins = js_mallocz_rt(t->rt, variables * count + 1);
        t->loopLate = js_mallocz_rt(t->rt, variables * count + 1);
        t->reads = js_mallocz_rt(t->rt, variables * sizeof *t->reads);
        if (!t->loopEnds || !t->loopLandings || !t->loopHasFound || !t->loopFound || !t->loopPins || !t->loopLate || !t->reads) return 0;
    }
    return 1;
}

// Everything as before the first instruction.
static void startAgain(Translator *t)
{
    size_t length = (size_t)t->b->byte_code_len, variables = (size_t)t->variableCount;
    for (uint32_t index = 0; index < t->asideCount; index++) { js_free_rt(t->rt, t->aside[index].entries); js_free_rt(t->rt, t->aside[index].cached); js_free_rt(t->rt, t->aside[index].late); }
    for (uint32_t index = 0; index < t->jumpCount; index++) js_free_rt(t->rt, t->jumps[index].late);
    for (size_t place = 0; place < length; place++) { js_free_rt(t->rt, t->merged[place]); t->merged[place] = NULL; }
    t->asideCount = t->jumpCount = t->stopCount = t->returnCount = t->count = 0;
    t->calledCount = 0; t->jit->waits = 0;
    t->guardsUsed = 0; t->slotsUsed = t->jit->ownSlots; t->jit->shapeCount = 0;
    t->filling = t->outHole = 0;
    t->whole = 0;
    t->depth = t->depthBefore = 0;
    memset(t->uses, 0, sizeof t->uses); memset(t->doubleUses, 0, sizeof t->doubleUses);
    memset(t->held, 0, sizeof t->held); memset(t->doubleHeld, 0, sizeof t->doubleHeld);
    memset(t->landings, 0, length * sizeof *t->landings);
    memset(t->mayHold, 0, variables);
    memset(t->reads, 0, variables * sizeof *t->reads);
    memset(t->loopPins, 0, variables * t->loopCount);
    memset(t->loopLate, 0, variables * t->loopCount);
    memset(t->loopHasFound, 0, t->loopCount);
    memset(t->loopLandings, 0, t->loopCount * sizeof *t->loopLandings);
    for (int index = 0; index < t->variableCount; index++) t->variables[index] = (VariableState){ .reg = None, .isCaptured = t->variables[index].isCaptured };
}

// Translates a function, or, if `old` turned out wrong, once more. NULL: it stays with the interpreter.
static JitCode *jitTranslate(JSRuntime *rt, JSFunctionBytecode *b, JitCode *old)
{
again:;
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
    t->mayHold = js_mallocz_rt(rt, (size_t)t->variableCount + 1);
    t->landings = js_mallocz_rt(rt, length * sizeof *t->landings);
    t->merged = js_mallocz_rt(rt, length * sizeof *t->merged);
    t->isTarget = isTarget; t->depths = depths;
    t->live = rt->current_stack_frame;
    if (t->live && (JS_VALUE_GET_TAG(t->live->cur_func) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(t->live->cur_func)->class_id != JS_CLASS_BYTECODE_FUNCTION || JS_VALUE_GET_OBJ(t->live->cur_func)->u.func.function_bytecode != b)) t->live = NULL;
    t->stackSize = b->stack_size; t->inlineFailed = -1; t->sameAsThis = -1;
    jit->entries = js_mallocz_rt(rt, length * sizeof *jit->entries);
    jit->depths = js_mallocz_rt(rt, length * sizeof *jit->depths);
    jit->guesses = js_malloc_rt(rt, (length + 1) * sizeof *jit->guesses);
    jit->ways = js_mallocz_rt(rt, length);
    jit->misses = js_mallocz_rt(rt, length);
    jit->madeWays = js_mallocz_rt(rt, length);
    jit->arrayClasses = js_mallocz_rt(rt, (size_t)t->variableCount + 1);
    if (!t->variables || !t->mayHold || !t->landings || !t->merged || !jit->entries || !jit->depths || !jit->guesses || !jit->ways || !jit->misses || !jit->madeWays || !jit->arrayClasses) goto done;
    memset(jit->guesses, 0xFF, length * sizeof *jit->guesses);
    if (old) { memcpy(jit->ways, old->ways, length); memcpy(jit->misses, old->misses, length); memcpy(jit->guesses, old->guesses, length * sizeof *jit->guesses); memcpy(jit->arrayClasses, old->arrayClasses, (size_t)t->variableCount); jit->translations = old->translations + 1; }
    for (int index = 0; index < t->variableCount; index++) { t->variables[index].reg = None; t->variables[index].isCaptured = b->vardefs[index].is_captured; }
    if (jitFindDepths(t, depths, isTarget, waiting) < 0) goto done;
    jit->ownSlots = jit->slotCount = t->slotsUsed = t->slotCount;
#if JIT_KNOWS_CALLS
    if (old && knowsCalls()) {
        jit->readyCount = jitReady(b, old, &jit->slotCount, &jit->guardCount);
        int plain = 0;
        for (int at = 0; at < b->byte_code_len; at += short_opcode_info(b->byte_code_buf[at]).size) plain += (b->byte_code_buf[at] >= OP_call0 && b->byte_code_buf[at] <= OP_call3) || b->byte_code_buf[at] == OP_call || b->byte_code_buf[at] == OP_tail_call;
        if (plain > 12) plain = 12;
        jit->guardCount += 2 * old->accessorCount;
        jit->slotCount += 12 * old->accessorCount;
        jit->guardCount += 3 * (uint32_t)plain;
        jit->slotCount += 24 * (uint32_t)plain;
        jit->tries = (uint8_t)(old->tries + old->waits);
    }
#endif
    if (b->jit_is_loop) { jit->guardCount += 4; jit->slotCount += 48; }        // it is there for that
    jit->slots = js_mallocz_rt(rt, (jit->slotCount + 1) * sizeof *jit->slots);
    jit->guards = js_mallocz_rt(rt, (jit->guardCount + 1) * sizeof *jit->guards);
    t->shapeRoom = jit->slotCount < 250 ? jit->slotCount : 250;
    jit->shapes = js_mallocz_rt(rt, (t->shapeRoom + 1) * sizeof *jit->shapes);
    if (!jit->slots || !jit->guards || !jit->shapes) goto done;
    if (old) memcpy(jit->slots, old->slots, old->ownSlots * sizeof *jit->slots);
    if (old) { memcpy(jit->accessors, old->accessors, sizeof jit->accessors); jit->accessorCount = old->accessorCount; }
    t->ways = jit->ways; t->slotNumbers = jit->guesses;
    if (jit->usesArguments) for (int index = 0; index < t->variableCount; index++) t->variables[index].isCaptured = 1;     // `arguments` may be another way to them
    if (!findLoops(t, depths) || !findFields(t, depths, isTarget)) goto done;
    if (old && old->loopFacts && old->loopCount == t->loopCount) { jit->loopFacts = js_malloc_rt(rt, 2 * (size_t)t->variableCount * t->loopCount + 1); if (jit->loopFacts) memcpy(jit->loopFacts, old->loopFacts, 2 * (size_t)t->variableCount * t->loopCount); }
    jit->loopCount = t->loopCount;
    jit->banned = js_mallocz_rt(rt, (size_t)t->variableCount * t->loopCount + 1);
    if (!jit->banned) goto done;
    if (old && old->banned && old->loopCount == t->loopCount) memcpy(jit->banned, old->banned, (size_t)t->variableCount * t->loopCount);
    jitTranslateCode(t, depths, isTarget);
    if (t->loopCount && !t->hasFailed) { // once more, if its loops are not what was thought
        size_t bytes = 2 * (size_t)t->variableCount * t->loopCount;
        int isOther = !jit->loopFacts || memcmp(jit->loopFacts, t->loopFound, bytes);
        if (!jit->loopFacts) jit->loopFacts = js_malloc_rt(rt, bytes + 1);
        if (!jit->loopFacts) goto done;
        memcpy(jit->loopFacts, t->loopFound, bytes);
        if (isOther) { startAgain(t); jitTranslateCode(t, depths, isTarget); }
    }
    if (t->hasFailed) goto done;
    jit->codeBytes = t->count * sizeof *t->out;
    jit->code = jitTakeCode(rt, t->out, jit->codeBytes);
    isMade = jit->code != NULL;
    memcpy(jit->madeWays, jit->ways, length);
    if (b->jit_call) b->jit_call = isMade ? jit->code + ((uintptr_t)b->jit_call - 1) : NULL;
    b->jit_is_short = !t->hasLoop && t->instructionCount < JIT_SHORT;
    b->jit_keeps_arguments = !jit->usesArguments;
    b->jit_has_rest = 0;
    for (int index = 0; index < b->arg_count; index++) if (b->vardefs[index].is_captured) b->jit_keeps_arguments = 0;
    for (int at = 0; at < b->byte_code_len; at += short_opcode_info(b->byte_code_buf[at]).size) switch (b->byte_code_buf[at]) {
        case OP_put_arg: case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3: case OP_set_arg: case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3: b->jit_keeps_arguments = 0; break;
        case OP_rest: b->jit_has_rest = 1; break;
        default: break;
    }
done:;
    int64_t failed = t ? t->inlineFailed : -1;
    if (t) {
        if (t->merged) for (size_t place = 0; place < length; place++) js_free_rt(rt, t->merged[place]);
        js_free_rt(rt, t->merged); js_free_rt(rt, t->landings); js_free_rt(rt, t->mayHold); js_free_rt(rt, t->returns);
        for (uint32_t index = 0; index < t->asideCount; index++) { js_free_rt(rt, t->aside[index].entries); js_free_rt(rt, t->aside[index].cached); js_free_rt(rt, t->aside[index].late); }
        for (uint32_t index = 0; index < t->jumpCount; index++) js_free_rt(rt, t->jumps[index].late);
        js_free_rt(rt, t->aside); js_free_rt(rt, t->jumps); js_free_rt(rt, t->stops); js_free_rt(rt, t->out); js_free_rt(rt, t->variables);
        js_free_rt(rt, t->loopAt); js_free_rt(rt, t->loopEnds); js_free_rt(rt, t->loopLandings); js_free_rt(rt, t->loopHasFound); js_free_rt(rt, t->loopFound); js_free_rt(rt, t->loopPins); js_free_rt(rt, t->loopLate); js_free_rt(rt, t->reads); js_free_rt(rt, t->fields);
        js_free_rt(rt, t);
    }
    js_free_rt(rt, isTarget); js_free_rt(rt, depths); js_free_rt(rt, waiting);
    if (!isMade && failed >= 0 && old) { old->ways[failed] = WayQuickJS; if (jit) jitGiveBack(rt, jit); b->jit_call = NULL; goto again; }     // without this one inside
    if (!isMade) { b->jit_call = NULL; if (jit) jitGiveBack(rt, jit); return NULL; }
    if (old) { // somebody may be in the middle of it, and goes on with it
        jitUnlink(rt, old);
        old->next = rt->jit_dead;
        rt->jit_dead = old;
    }
    jitWatchAll(rt, jit);
    jit->next = rt->jit_codes;
    if (jit->next) jit->next->previous = jit;
    rt->jit_codes = b->jit = jit;
    return jit;
}
