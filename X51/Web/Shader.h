// The small programs of WebGL (GLSL ES 1.00 and 3.00), those that only calculate (3.10), and of desktop OpenGL (1.10 to 3.30): read by Shader.c, run by ShaderRun.c for
// many corners or pixels at once.
#ifndef SHADER_H
#define SHADER_H

#include "Web.h"

#define LANES 64                    // that are calculated together: 16 squares of four pixels, or as many corners
typedef union { float f; int32_t i; uint32_t u; } Word;     // of a truth: all bits or none

// What happens to every lane. The first three are what a value can be without being calculated.
typedef enum {
    DoConstant, DoUniform, DoInput, DoHeld,     // DoHeld: what a loop keeps from one turn to the next
    DoUniformAt, DoTexture, DoAcross, DoDown,
    DoAdd, DoSubtract, DoMultiply, DoDivide, DoMultiplyAdd, DoNegate, DoAbsolute, DoSign, DoFloor, DoCeiling, DoTruncate, DoRound, DoFraction,
    DoLeast, DoMost, DoModulo, DoRoot, DoInverseRoot, DoSine, DoCosine, DoTangent, DoArcSine, DoArcCosine, DoArcTangent, DoArcTangent2,
    DoSineH, DoCosineH, DoTangentH, DoArcSineH, DoArcCosineH, DoArcTangentH, DoPower, DoExponential, DoLogarithm, DoExponential2, DoLogarithm2,
    DoLess, DoLessEqual, DoEqual, DoDifferent, DoIsNan, DoIsInfinite,
    DoAddWhole, DoSubtractWhole, DoMultiplyWhole, DoDivideWhole, DoDivideUnsigned, DoRestWhole, DoRestUnsigned, DoNegateWhole, DoAbsoluteWhole, DoSignWhole,
    DoLeastWhole, DoMostWhole, DoLeastUnsigned, DoMostUnsigned, DoLessWhole, DoLessEqualWhole, DoLessUnsigned, DoLessEqualUnsigned, DoEqualWhole, DoDifferentWhole,
    DoAnd, DoOr, DoXor, DoNot, DoLeft, DoRightWhole, DoRightUnsigned,
    DoToWhole, DoToUnsigned, DoFromWhole, DoFromUnsigned, DoPackHalf, DoUnpackLow, DoUnpackHigh,
    DoChoose,                       // a ? b : c
    // Where to go on:
    DoIf, DoEnd, DoLoop, DoWhile, DoAgain, DoKeep, DoCopy, DoFinish,
    // Memory that others see too; extra: which one, b: what goes there, c: whether the lane is there at all:
    DoLoad, DoStore, DoAtomic, DoWordCount,     // DoAtomic: extra has which << 8 besides, d: what is compared
    DoBarrier                       // extra 0: all of a group wait for each other; 1: only what they wrote has to be seen
} Doing;
enum AtomicKind { AtomicAdd, AtomicLeastWhole, AtomicMostWhole, AtomicLeastUnsigned, AtomicMostUnsigned, AtomicAnd, AtomicOr, AtomicXor, AtomicExchange, AtomicSwapIf };

typedef struct { uint16_t doing, to, a, b, c, d; int32_t extra; } Step;     // registers; extra: a slot, or which step comes next

enum SamplerShape { SamplerFlat, SamplerCube, SamplerDeep, SamplerLayers };     // 2D, cube, 3D, 2D array
enum LookKind { LookUsual, LookAt, LookSlopes, LookTexel, LookSize, LookImage, LookPut, LookImageSize };       // with a bias, at a level, by how fast the place moves, one texel, or only how large it is; the last three are of images: LookPut writes the four numbers in `slopes` where `level` says that the lane is there
typedef struct {
    int slot, number;               // of the uniform that says which texture unit; which one of the program's it is
    enum SamplerShape shape;
    enum LookKind kind;
    int isShadow, hasBias, isWhole;  // isWhole: it wants whole numbers
    int format;                     // of an image, in OpenGL's numbers
    int place[4], level, slopes[6], offset[3], to[4];   // registers; -1: there is none
} TextureUse;

static inline int isImageLook(enum LookKind kind) { return kind >= LookImage; }

enum BasicKind { KindVoid, KindFloat, KindWhole, KindUnsigned, KindTruth, KindSampler, KindStruct };
enum HolderKind { HolderFloat, HolderWhole, HolderUnsigned };   // what a texture gives

// A uniform, an attribute, or what goes from corners to pixels; of structures every member by itself.
typedef struct ShaderField {
    const char *name;
    enum BasicKind kind;
    int rows, columns, count, isArray;      // rows: of a vector how long it is; count: of an array, else 1
    enum SamplerShape shape;
    enum HolderKind holds;
    int isShadow, isFlat, isUsed;
    int image, access;                      // image: the format it says, or 0: it is none; access: as in Shader.c
    int slot;                               // of its first number; the others follow
    int binding;                            // the unit of a sampler, as it was said; -1: it was not
    int location;                           // as it was said; -1: it was not
    int block, offset, stride, isTurned;    // in a uniform block, in bytes; block -1: it is in none; isTurned: a matrix lies there row by row
    int isAgain;                            // it is in another block of a list, whose first has told of it
    struct ShaderField *next;
} ShaderField;
typedef struct ShaderBlock { const char *name; int size, isUsed, first, binding; struct ShaderBlock *next; } ShaderBlock;     // first: the number of the first of a list of them, or its own

#define SHADER_STORAGES 8
#define SHADER_SHARED SHADER_STORAGES   // the memory a group has together comes after those
#define SHARED_WORDS 8192
#define GROUP_LARGEST 1024              // of a group in all, and each way
typedef struct { const char *name; int binding, size, isWritten; } ShaderStorage;       // a buffer block; size: in bytes, with one of an open array

typedef struct ShaderStart { int slot, count; const Word *words; struct ShaderStart *next; } ShaderStart;       // what a uniform is before anybody sets it

enum ShaderKind { CornerShader, PixelShader, ComputeShader };
typedef struct Shader {
    Pool pool;
    int isFragment, isCompute, isModern;       // isModern: 3.00 or 3.10
    const char *problem;            // NULL: it can be run
    ShaderField *uniforms, *inputs, *outputs;
    ShaderStart *starts;
    ShaderBlock *blocks;
    int uniformWords, inputWords, outputWords;
    int *inputRegisters;            // of each input number; -1: it is not used
    int *outputRegisters;           // of each output number; -1: it is never set
    // Those that are not named by the program: registers or -1.
    int place[4], pointSize, depth, discarded;      // what it makes; discarded: a truth
    int fragPlace[4], isFront, pointPlace[2], number, instance;     // what it is given
    int group[3], inGroup[3], groupCounts[3], isThere;      // the same for one that calculates: which group, where in it, how many there are, whether the lane is one
    int groupSize[3], sharedWords, storageCount;
    ShaderStorage storages[SHADER_STORAGES];
    int hasSlopes;                  // it asks how much things change from one pixel to the next
    // What is the same for all lanes is calculated once.
    Step *before, *steps;
    int beforeCount, stepCount, sameCount, registerCount;
    Word *sameStart;                // the constants among them
    struct { uint16_t same, to; } *spread;      // those that the steps need, and in which register
    int spreadCount;
    TextureUse *textures;
    int textureCount;
} Shader;

Shader *readShader(const char *text, enum ShaderKind kind, int isModern);      // isModern: 3.00 is known too; 2: and 3.10; 3: and those of desktop OpenGL
void freeShader(Shader *shader);

// Looks something up for all lanes: `at` has the registers.
typedef void TextureLook(void *context, const TextureUse *use, Word (*registers)[LANES], const Word *uniforms);
void prepareShader(const Shader *shader, const Word *uniforms, Word *same, Word (*registers)[LANES]);   // for all that is drawn with these uniforms
void runShader(const Shader *shader, const Word *uniforms, Word (*registers)[LANES], TextureLook *look, void *context);
// The same with memory, of which there are SHADER_SHARED + 1. If `state` is given it ends at each barrier, and goes on from there the next time: 1 if there is more to do.
typedef struct { uint32_t *words, count; } ShaderMemory;
typedef struct { const Step *step; int turns; } ShaderState;     // step NULL: it begins
int runShaderPart(const Shader *shader, const Word *uniforms, Word (*registers)[LANES], TextureLook *look, void *context, const ShaderMemory *memories, ShaderState *state);
Word calculate(Doing doing, Word a, Word b, Word c);        // one step, for one lane
static inline float leastOf(float one, float other) { return one < other ? one : other; }
static inline float mostOf(float one, float other) { return one > other ? one : other; }
float halfToFloat(uint32_t half);
uint32_t floatToHalf(float value);

#endif
