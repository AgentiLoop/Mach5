// cc, a C compiler for X51 on Arm64 processors: it reads C, writes machine code and links it with
// the library. The same source is a program of X51 and one of the Mac.
//
//   Tokens.c     text to tokens, and the lines that begin with #
//   Parser.c     tokens to trees, with types and names
//   Generate.c   a function's tree to machine code
//   Objects.c    object files, and joining them to a program
//   Main.c       the command
#ifndef X51_COMPILER_H
#define X51_COMPILER_H

#include <stddef.h>
#include <stdint.h>

typedef struct Name Name;
typedef struct Token Token;
typedef struct Type Type;
typedef struct Binding Binding;
typedef struct Symbol Symbol;
typedef struct Section Section;
typedef struct Node Node;

// MARK: Main.c

void *make(size_t byteCount);           // cleared, and never given back
char *makeText(const char *text, size_t length);
// Room for one more item than `count` in a list that is made larger when it is full.
void *withRoom(void *items, uint32_t count, uint32_t *capacity, size_t itemSize);
uint8_t *readWholeFile(const char *path, size_t *byteCount);    // with a zero after it; NULL if it cannot be read
// Says what is wrong and where, and ends the program.
void fail(const Token *token, const char *format, ...) __attribute__((noreturn, format(printf, 2, 3)));
void warn(const Token *token, const char *format, ...) __attribute__((format(printf, 2, 3)));

// MARK: Tokens.c

struct Name {
    const char *text;
    uint32_t length, hash;
    int keyword;                        // Parser.c's
    struct Macro *macro;
    Binding *thing, *tag;               // what it means at this place
    Symbol *definition;                 // when joining
    Name *next;
};

typedef struct { const char *name, *folder; char *text; } SourceFile;

typedef enum { TokenEnd, TokenName, TokenNumber, TokenText, TokenCharacter, TokenMark } TokenKind;
struct Token {
    TokenKind kind;
    uint32_t mark;                      // its characters, the first one lowest
    const char *text;
    uint32_t length, line;
    uint8_t beginsLine, hasSpace;
    const SourceFile *file;
    Name *name;
    struct HideList *hidden;            // macros it came out of, which it is not expanded by again
    Token *next;
};
#define MARK2(a, b) ((uint32_t)(a) | (uint32_t)(b) << 8)
#define MARK3(a, b, c) (MARK2(a, b) | (uint32_t)(c) << 16)

Name *nameFor(const char *text, uint32_t length);
void addHeaderFolder(const char *path);
void defineMacro(const char *definition);   // NAME or NAME=VALUE
void forgetMacros(void);                // before another file: only those of defineMacro stay
Token *tokensOfFile(const char *path);      // of the whole translation unit

// MARK: Types

typedef enum {
    TypeVoid, TypeBool, TypeChar, TypeSignedChar, TypeUnsignedChar, TypeShort, TypeUnsignedShort, TypeInt, TypeUnsigned,
    TypeLong, TypeUnsignedLong, TypeLongLong, TypeUnsignedLongLong, TypeFloat, TypeDouble, TypePointer, TypeArray, TypeFunction, TypeStructure
} TypeKind;

typedef struct Member {
    Name *name;                         // NULL: a structure whose members count as this one's
    Type *type;
    uint32_t offset, bitOffset, bitCount;   // bitCount 0: not a bit field
    struct Member *next;
} Member;

typedef struct { Name *tag; Member *members; uint32_t size, alignment; int isComplete, isUnion; } Structure;
typedef struct Parameter { Type *type; Name *name; const Token *token; struct Parameter *next; } Parameter;

struct Type {
    TypeKind kind;
    uint8_t isConstant, isVolatile, isVariadic, hasNoList;  // hasNoList: declared with (), so anything goes
    Type *base;                         // pointed to, of the elements, or returned
    int64_t length;                     // of an array; -1: not known yet
    Structure *structure;
    Parameter *parameters;
};

uint32_t sizeOf(const Type *type);
uint32_t alignmentOf(const Type *type);
int isInteger(const Type *type);
int isFloating(const Type *type);
int isUnsigned(const Type *type);       // pointers too
int isScalar(const Type *type);
// How many float or double members it is made of, if of nothing else and at most four; or 0.
uint32_t floatingMembers(const Type *type, TypeKind *kind);

// MARK: Trees

typedef struct Local {
    Type *type;
    Name *name;
    int64_t place;                      // from the frame's register
    int inRegister;                     // or -1
    uint32_t useCount, alignment;
    int needsMemory;
    struct Local *next;
} Local;

typedef enum {
    // Values. Those of structures are where they are.
    NodeNumber, NodeReal, NodeLocal, NodeSymbol, NodeFollow, NodeAddress, NodeMember, NodeIndex,
    NodeAdd, NodeSubtract, NodeMultiply, NodeDivide, NodeRemainder, NodeAnd, NodeOr, NodeExclusiveOr, NodeShiftLeft, NodeShiftRight,
    NodeEqual, NodeUnequal, NodeLess, NodeLessOrEqual, NodeGreater, NodeGreaterOrEqual,
    NodeBoth, NodeEither, NodeNegate, NodeComplement, NodeConvert, NodeChoose, NodeSequence, NodeAssign, NodeChange, NodeChangeAfter,
    NodeCall, NodeArgumentPlace, NodeStartArguments, NodeSwapBytes, NodeZero, NodeInstruction,
    // Statements.
    NodeBlock, NodeEvaluate, NodeIf, NodeLoop, NodeLoopAfter, NodeSwitch, NodeCase, NodeLabel, NodeGoto, NodeBreak, NodeContinue, NodeReturn
} NodeKind;

struct Node {
    NodeKind kind, operation;           // operation: of NodeChange, what is done with the old value
    Type *type;
    const Token *token;
    Node *left, *right, *third, *fourth;
    Node *next;                         // in a list of statements or arguments
    int64_t number;
    double real;
    Local *local;
    Symbol *symbol;
    Member *member;
    Type *calculation;                  // of NodeChange, the type it is done in
    int isNegative;                     // NodeIndex: goes backwards
    uint32_t label;                     // the generator's
};

typedef struct {
    struct ObjectFile *object;
    Symbol *symbol;
    Type *type;
    Local *parameters, *locals;         // the parameters are the first of the locals
    Node *body;
    uint32_t labelCount;
    int usesArgumentList;               // va_start
} Function;

struct ObjectFile;
void parseFile(Token *tokens, struct ObjectFile *object);
void generateFunction(Function *function);
uint32_t lowestOne(uint64_t number);    // its place; number is not 0
extern int avoidsFloatingPoint;         // for drivers: it is an error, and nothing touches its registers

// MARK: Objects.c

typedef enum { SectionCode, SectionConstant, SectionData, SectionZero } SectionKind;

// The numbers are those of the ELF files of Arm64.
enum { RelocationWord64 = 257, RelocationWord32 = 258, RelocationPage = 275, RelocationPageOffset = 277, RelocationLoad8 = 278, RelocationConditional = 280,
       RelocationJump = 282, RelocationCall = 283, RelocationLoad16 = 284, RelocationLoad32 = 285, RelocationLoad64 = 286, RelocationLoad128 = 299 };

typedef struct { uint32_t offset, kind; Symbol *symbol; int64_t addend; } Relocation;

struct Section {
    const char *name;
    SectionKind kind;
    uint8_t *bytes;                     // NULL for SectionZero
    uint32_t size, capacity, alignment;
    Relocation *relocations;
    uint32_t relocationCount, relocationCapacity;
    int isNeeded;
    uint64_t address;
    uint32_t number;
    Section *next, *nextNeeded;
};

struct Symbol {
    const char *name;
    Section *section;                   // NULL: defined elsewhere
    uint64_t value, size;
    int isLocal, isFunction;
    Symbol *meant;                      // when joining: the definition
    uint32_t number;
    Symbol *next;
};

typedef struct ObjectFile { const char *name; Section *sections, **lastSection; Symbol *symbols, **lastSymbol; struct ObjectFile *next; } ObjectFile;

ObjectFile *makeObject(const char *name);
Section *addSection(ObjectFile *object, const char *name, SectionKind kind, uint32_t alignment);
Symbol *addSymbol(ObjectFile *object, const char *name);
uint8_t *extendSection(Section *section, uint32_t byteCount);   // the new bytes, cleared
void addRelocation(Section *section, uint32_t offset, uint32_t kind, Symbol *symbol, int64_t addend);
void dropUnusedSections(ObjectFile *object);    // static functions and texts nobody uses
void writeObject(const ObjectFile *object, const char *path);
ObjectFile *readObject(const char *path);
void linkProgram(ObjectFile *objects, const char *path);
void linkDriver(ObjectFile *objects, const char *path);     // for the running kernel (Driver.h)

#endif
