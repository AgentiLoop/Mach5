// Tokens to trees: declarations, statements and expressions, each with its type. Whatever has a
// value now is worked out here. A function is handed to the generator as soon as it ends.
#include "Compiler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ObjectFile *object;
static Token *token;                    // where reading has come to
static Function *function;              // being read, or NULL
static uint32_t loopDepth;              // in it
static uint32_t nameCount;              // for things without a name of their own

// MARK: - Tokens

enum {
    KeyNone, KeyVoid, KeyBool, KeyChar, KeyShort, KeyInt, KeyLong, KeyFloat, KeyDouble, KeySigned, KeyUnsigned, KeyStruct, KeyUnion, KeyEnum,
    KeyConst, KeyVolatile, KeyRestrict, KeyTypedef, KeyExtern, KeyStatic, KeyRegister, KeyAuto, KeyInline, KeyNoReturn, KeyAlignAs, KeyAttribute, KeyArgumentList,
    KeyLastOfTypes, // those above begin a declaration
    KeySizeOf, KeyAlignOf, KeyStaticAssert, KeyIf, KeyElse, KeyWhile, KeyDo, KeyFor, KeySwitch, KeyCase, KeyDefault, KeyBreak, KeyContinue, KeyReturn, KeyGoto,
    KeyStartArguments, KeyNextArgument, KeyEndArguments, KeyCopyArguments, KeyOffsetOf, KeySwap16, KeySwap32, KeySwap64, KeyInstruction, KeyUnreachable, KeyExpect,
    KeyAssembly, KeyFunctionName
};

static const struct { const char *text; int key; } keywords[] = {
    { "void", KeyVoid }, { "_Bool", KeyBool }, { "char", KeyChar }, { "short", KeyShort }, { "int", KeyInt }, { "long", KeyLong }, { "float", KeyFloat },
    { "double", KeyDouble }, { "signed", KeySigned }, { "unsigned", KeyUnsigned }, { "struct", KeyStruct }, { "union", KeyUnion }, { "enum", KeyEnum },
    { "const", KeyConst }, { "volatile", KeyVolatile }, { "restrict", KeyRestrict }, { "typedef", KeyTypedef }, { "extern", KeyExtern }, { "static", KeyStatic },
    { "register", KeyRegister }, { "auto", KeyAuto }, { "inline", KeyInline }, { "_Noreturn", KeyNoReturn }, { "_Alignas", KeyAlignAs }, { "__attribute__", KeyAttribute },
    { "__builtin_va_list", KeyArgumentList }, { "sizeof", KeySizeOf }, { "_Alignof", KeyAlignOf }, { "_Static_assert", KeyStaticAssert }, { "if", KeyIf }, { "else", KeyElse },
    { "while", KeyWhile }, { "do", KeyDo }, { "for", KeyFor }, { "switch", KeySwitch }, { "case", KeyCase }, { "default", KeyDefault }, { "break", KeyBreak },
    { "continue", KeyContinue }, { "return", KeyReturn }, { "goto", KeyGoto }, { "__builtin_va_start", KeyStartArguments }, { "__builtin_va_arg", KeyNextArgument },
    { "__builtin_va_end", KeyEndArguments }, { "__builtin_va_copy", KeyCopyArguments }, { "__builtin_offsetof", KeyOffsetOf }, { "__builtin_bswap16", KeySwap16 },
    { "__builtin_bswap32", KeySwap32 }, { "__builtin_bswap64", KeySwap64 }, { "__builtin_x51_instruction", KeyInstruction }, { "__builtin_unreachable", KeyUnreachable },
    { "__builtin_expect", KeyExpect }, { "__asm__", KeyAssembly }, { "asm", KeyAssembly }, { "__func__", KeyFunctionName }
};

static int isAt(uint32_t mark) { return token->kind == TokenMark && token->mark == mark; }
static int isAtKey(int key) { return token->kind == TokenName && token->name->keyword == key; }
static int take(uint32_t mark) { if (!isAt(mark)) return 0; token = token->next; return 1; }
static int takeKey(int key) { if (!isAtKey(key)) return 0; token = token->next; return 1; }
static void expect(uint32_t mark) {
    char text[4] = { (char)mark, (char)(mark >> 8), (char)(mark >> 16), 0 };
    if (!take(mark)) fail(token, "%s should be here", text);
}
static Name *takeName(const char *what) {
    if (token->kind != TokenName || token->name->keyword) fail(token, "%s should be here", what);
    Name *name = token->name;
    token = token->next;
    return name;
}

// MARK: - Types

static Type basicTypes[TypeDouble + 1];
static Type *charPointer, *voidPointer, *argumentListType;

uint32_t sizeOf(const Type *type) {
    static const uint8_t sizes[] = { 1, 1, 1, 1, 1, 2, 2, 4, 4, 8, 8, 8, 8, 4, 8, 8 };
    if (type->kind <= TypePointer) return sizes[type->kind];
    if (type->kind == TypeArray) return type->length < 0 ? 0 : (uint32_t)type->length * sizeOf(type->base);
    return type->kind == TypeStructure ? type->structure->size : 1;
}
uint32_t alignmentOf(const Type *type) {
    if (type->kind == TypeArray) return alignmentOf(type->base);
    return type->kind == TypeStructure ? type->structure->alignment : sizeOf(type);
}
int isInteger(const Type *type) { return type->kind >= TypeBool && type->kind <= TypeUnsignedLongLong; }
int isFloating(const Type *type) { return type->kind == TypeFloat || type->kind == TypeDouble; }
int isUnsigned(const Type *type) {
    switch (type->kind) {
    case TypeBool: case TypeChar: case TypeUnsignedChar: case TypeUnsignedShort: case TypeUnsigned: case TypeUnsignedLong: case TypeUnsignedLongLong: case TypePointer: return 1;
    default: return 0;
    }
}
int isScalar(const Type *type) { return isInteger(type) || isFloating(type) || type->kind == TypePointer; }
static int isNumber(const Type *type) { return isInteger(type) || isFloating(type); }

uint32_t floatingMembers(const Type *type, TypeKind *kind) {
    if (isFloating(type)) {
        if (*kind != TypeVoid && *kind != type->kind) return 0;
        *kind = type->kind;
        return 1;
    }
    uint32_t count = 0;
    if (type->kind == TypeArray) {
        count = floatingMembers(type->base, kind) * (type->length > 4 ? 5 : (uint32_t)type->length);
    } else if (type->kind == TypeStructure) {
        for (const Member *member = type->structure->members; member; member = member->next) {
            uint32_t own = floatingMembers(member->type, kind);
            if (own == 0) return 0;
            if (type->structure->isUnion) count = own > count ? own : count; else count += own;
        }
    }
    return count > 4 ? 0 : count;
}

static Type *makeType(TypeKind kind, Type *base) {
    Type *type = make(sizeof *type);
    type->kind = kind;
    type->base = base;
    return type;
}
static Type *pointerTo(Type *base) { return makeType(TypePointer, base); }
static Type *arrayOf(Type *base, int64_t length) { Type *type = makeType(TypeArray, base); type->length = length; return type; }

static Type *qualified(Type *type, int isConstant, int isVolatile) {
    if ((!isConstant || type->isConstant) && (!isVolatile || type->isVolatile)) return type;
    Type *copy = make(sizeof *copy);
    *copy = *type;
    if (type->kind == TypeArray) { copy->base = qualified(type->base, isConstant, isVolatile); return copy; }
    copy->isConstant |= (uint8_t)isConstant;
    copy->isVolatile |= (uint8_t)isVolatile;
    return copy;
}

static int isConstantType(const Type *type) {
    while (type->kind == TypeArray) type = type->base;
    return type->isConstant;
}

static int isSame(const Type *left, const Type *right) {
    if (left->kind != right->kind) return 0;
    if (left->kind == TypePointer) return isSame(left->base, right->base);
    if (left->kind == TypeArray) return isSame(left->base, right->base) && (left->length == right->length || left->length < 0 || right->length < 0);
    if (left->kind == TypeStructure) return left->structure == right->structure;
    if (left->kind == TypeFunction) {
        if (!isSame(left->base, right->base)) return 0;
        if (left->hasNoList || right->hasNoList) return 1;
        const Parameter *first = left->parameters, *second = right->parameters;
        for (; first && second; first = first->next, second = second->next) if (!isSame(first->type, second->type)) return 0;
        return !first && !second && left->isVariadic == right->isVariadic;
    }
    return 1;
}

// How a type is named in messages.
static const char *spelling(const Type *type) {
    static const char *const names[] = { "void", "_Bool", "char", "signed char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long", "unsigned long",
                                         "long long", "unsigned long long", "float", "double" };
    char text[256];
    const char *qualifier = type->isConstant ? "const " : "";
    if (type->kind <= TypeDouble) snprintf(text, sizeof text, "%s%s", qualifier, names[type->kind]);
    else if (type->kind == TypePointer) snprintf(text, sizeof text, "%s *", spelling(type->base));
    else if (type->kind == TypeArray) snprintf(text, sizeof text, "%s []", spelling(type->base));
    else if (type->kind == TypeFunction) snprintf(text, sizeof text, "a function");
    else snprintf(text, sizeof text, "%s%s %s", qualifier, type->structure->isUnion ? "union" : "struct", type->structure->tag ? type->structure->tag->text : "without a name");
    return makeText(text, strlen(text));
}

static const Member *memberNamed(const Structure *structure, const Name *name, uint32_t *offset) {
    for (const Member *member = structure->members; member; member = member->next) {
        if (member->name == name) { *offset = member->offset; return member; }
        if (member->name || member->type->kind != TypeStructure) continue;
        uint32_t inside;
        const Member *found = memberNamed(member->type->structure, name, &inside);
        if (found) { *offset = member->offset + inside; return found; }
    }
    return NULL;
}

// MARK: - What names mean

typedef enum { BindingLocal, BindingSymbol, BindingType, BindingNumber, BindingTag } BindingKind;
struct Binding {
    BindingKind kind;
    Name *name;
    Type *type;
    Local *local;
    Symbol *symbol;
    int64_t number;
    uint32_t depth;
    int isDefined;
    Binding *outer, *nextInScope;
};
typedef struct Scope { Binding *bindings; struct Scope *outer; } Scope;
static Scope *scope;
static uint32_t scopeDepth;             // 0: outside functions

static void enterScope(void) {
    Scope *inner = make(sizeof *inner);
    inner->outer = scope;
    scope = inner;
    scopeDepth++;
}
static void leaveScope(void) {
    for (Binding *binding = scope->bindings; binding; binding = binding->nextInScope) {
        if (binding->kind == BindingTag) binding->name->tag = binding->outer; else binding->name->thing = binding->outer;
    }
    scope = scope->outer;
    scopeDepth--;
}
static Binding *bind(Name *name, BindingKind kind, Type *type) {
    Binding *binding = make(sizeof *binding), **place = kind == BindingTag ? &name->tag : &name->thing;
    binding->kind = kind;
    binding->name = name;
    binding->type = type;
    binding->depth = scopeDepth;
    binding->outer = *place;
    binding->nextInScope = scope->bindings;
    scope->bindings = binding;
    *place = binding;
    return binding;
}

static int isTypeAt(const Token *at) {
    if (at->kind != TokenName) return 0;
    if (at->name->keyword) return at->name->keyword < KeyLastOfTypes;
    return at->name->thing && at->name->thing->kind == BindingType;
}

// MARK: - Nodes

static Node *makeNode(NodeKind kind, Type *type, const Token *place) {
    Node *node = make(sizeof *node);
    node->kind = kind;
    node->type = type;
    node->token = place;
    return node;
}

// A number as a variable of that type would keep it.
static int64_t wrapped(int64_t number, const Type *type) {
    switch (type->kind) {
    case TypeBool: return number != 0;
    case TypeChar: case TypeUnsignedChar: return (uint8_t)number;
    case TypeSignedChar: return (int8_t)number;
    case TypeShort: return (int16_t)number;
    case TypeUnsignedShort: return (uint16_t)number;
    case TypeInt: return (int32_t)number;
    case TypeUnsigned: return (uint32_t)number;
    default: return number;
    }
}

static Node *numberNode(int64_t number, Type *type, const Token *place) {
    Node *node = makeNode(NodeNumber, type, place);
    node->number = wrapped(number, type);
    return node;
}
static Node *realNode(double real, Type *type, const Token *place) {
    Node *node = makeNode(NodeReal, type, place);
    node->real = type->kind == TypeFloat ? (double)(float)real : real;
    return node;
}
static Node *localNode(Local *local, const Token *place) {
    Node *node = makeNode(NodeLocal, local->type, place);
    node->local = local;
    local->useCount += 1u << 3 * (loopDepth < 6 ? loopDepth : 6);
    return node;
}
static Node *symbolNode(Symbol *symbol, Type *type, const Token *place) {
    Node *node = makeNode(NodeSymbol, type, place);
    node->symbol = symbol;
    return node;
}
static int isZero(const Node *node) { return node->kind == NodeNumber && node->number == 0; }

static int isPlace(const Node *node) {
    if (node->kind == NodeMember) return isPlace(node->left);
    return node->kind == NodeLocal || node->kind == NodeSymbol || node->kind == NodeFollow || (node->kind == NodeSequence && node->number);
}

static Node *addressNode(Node *node, Type *type) {
    if (node->kind == NodeFollow) { Node *pointer = makeNode(NodeConvert, type, node->token); pointer->left = node->left; return pointer; }
    for (Node *root = node;; root = root->left) {
        if (root->kind == NodeSequence) root = root->right;
        if (root->kind == NodeLocal) root->local->needsMemory = 1;
        if (root->kind != NodeMember) break;
    }
    Node *address = makeNode(NodeAddress, type, node->token);
    address->left = node;
    return address;
}

// The value of an array is where it begins, that of a function likewise.
static Node *decayed(Node *node) {
    if (node->type->kind == TypeArray) return addressNode(node, pointerTo(node->type->base));
    if (node->type->kind == TypeFunction) return addressNode(node, pointerTo(node->type));
    return node;
}

// Whether the node is an address known before the program runs: a symbol, or none, and a distance.
static int constantAddress(const Node *node, Symbol **symbol, int64_t *distance);

static int constantPlace(const Node *node, Symbol **symbol, int64_t *distance) {
    if (node->kind == NodeSymbol) { *symbol = node->symbol; *distance = 0; return 1; }
    if (node->kind == NodeFollow) return constantAddress(node->left, symbol, distance);
    if (node->kind == NodeSequence && node->number) return constantPlace(node->right, symbol, distance);
    if (node->kind != NodeMember || !constantPlace(node->left, symbol, distance)) return 0;
    *distance += node->number;
    return 1;
}
static int constantAddress(const Node *node, Symbol **symbol, int64_t *distance) {
    if (node->kind == NodeNumber) { *symbol = NULL; *distance = node->number; return 1; }
    if (node->kind == NodeAddress) return constantPlace(node->left, symbol, distance);
    if (node->kind == NodeConvert && sizeOf(node->type) == 8 && !isFloating(node->type) && !isFloating(node->left->type) && sizeOf(node->left->type) == 8) return constantAddress(node->left, symbol, distance);
    if (node->kind == NodeIndex && node->right->kind == NodeNumber && constantAddress(node->left, symbol, distance)) {
        *distance += (node->isNegative ? -1 : 1) * node->right->number * node->number;
        return 1;
    }
    return 0;
}

static Node *convert(Node *node, Type *type) {
    if (node->kind == NodeNumber) {
        if (isInteger(type)) return numberNode(node->number, type, node->token);
        if (type->kind == TypePointer) { Node *result = makeNode(NodeNumber, type, node->token); result->number = node->number; return result; }
        if (isFloating(type)) return realNode(isUnsigned(node->type) && sizeOf(node->type) == 8 ? (double)(uint64_t)node->number : (double)node->number, type, node->token);
    }
    if (node->kind == NodeReal) {
        if (type->kind == TypeBool) return numberNode(node->real != 0, type, node->token);
        if (isInteger(type)) return numberNode(isUnsigned(type) && node->real >= 9223372036854775808.0 ? (int64_t)(uint64_t)node->real : (int64_t)node->real, type, node->token);
        if (isFloating(type)) return realNode(node->real, type, node->token);
    }
    if (node->type->kind == type->kind && isNumber(type)) return node;
    if (node->kind == NodeAddress && type->kind == TypePointer) { Node *same = make(sizeof *same); *same = *node; same->type = type; same->next = NULL; return same; }
    Node *result = makeNode(NodeConvert, type, node->token);
    result->left = node;
    Symbol *symbol;
    int64_t distance;
    if (isInteger(type) && node->kind == NodeAddress && constantAddress(node, &symbol, &distance) && !symbol) return numberNode(distance, type, node->token);
    return result;
}

static Node *promoted(Node *node) {
    int isNarrowField = node->kind == NodeMember && node->member->bitCount && node->member->bitCount < 32;
    return isInteger(node->type) && (node->type->kind < TypeInt || isNarrowField) ? convert(node, &basicTypes[TypeInt]) : node;
}

static Type *commonType(const Type *left, const Type *right) {
    if (left->kind == TypeDouble || right->kind == TypeDouble) return &basicTypes[TypeDouble];
    if (left->kind == TypeFloat || right->kind == TypeFloat) return &basicTypes[TypeFloat];
    TypeKind first = left->kind < TypeInt ? TypeInt : left->kind, second = right->kind < TypeInt ? TypeInt : right->kind;
    TypeKind larger = first > second ? first : second, smaller = first > second ? second : first;
    // Signed and unsigned kinds take turns. An unsigned one that is as large wins.
    if (!isUnsigned(&basicTypes[larger]) && isUnsigned(&basicTypes[smaller]) && sizeOf(&basicTypes[larger]) == sizeOf(&basicTypes[smaller])) larger++;
    return &basicTypes[larger];
}

static void needNumber(const Node *node, const Token *place) { if (!isNumber(node->type)) fail(place, "this needs a number, not %s", spelling(node->type)); }
static void needInteger(const Node *node, const Token *place) { if (!isInteger(node->type)) fail(place, "this needs a whole number, not %s", spelling(node->type)); }
static void needScalar(const Node *node, const Token *place) { if (!isScalar(node->type)) fail(place, "this needs a number or a pointer, not %s", spelling(node->type)); }
static void needComplete(const Type *type, const Token *place) {
    if (type->kind == TypeVoid || type->kind == TypeFunction || (type->kind == TypeArray && type->length < 0) || (type->kind == TypeStructure && !type->structure->isComplete)) {
        fail(place, "the size of %s is not known here", spelling(type));
    }
    if (type->kind == TypeArray) needComplete(type->base, place);
}

// The node as a value for a variable, parameter or result of that type, which must suit it.
static Node *suited(Node *node, Type *type, const Token *place) {
    const Type *from = node->type;
    if (from->kind == TypeVoid) fail(place, "there is no value here");
    if (type->kind == TypeStructure || from->kind == TypeStructure) {
        if (!isSame(type, from)) fail(place, "%s does not fit into %s", spelling(from), spelling(type));
        return node;
    }
    if (type->kind == TypePointer && from->kind == TypePointer) {
        const Type *to = type->base, *source = from->base;
        int isLoose = to->kind == TypeVoid || source->kind == TypeVoid || isSame(to, source) || (isInteger(to) && isInteger(source) && sizeOf(to) == 1 && sizeOf(source) == 1);
        if (!isLoose) warn(place, "%s and %s point to different things", spelling(type), spelling(from));
        else if (source->isConstant && !to->isConstant) warn(place, "what %s points to must not be changed, and %s allows it", spelling(from), spelling(type));
    } else if (type->kind == TypePointer) {
        if (!isZero(node)) fail(place, "%s does not fit into %s without a cast", spelling(from), spelling(type));
    } else if (from->kind == TypePointer && type->kind != TypeBool) {
        fail(place, "%s does not fit into %s without a cast", spelling(from), spelling(type));
    }
    return convert(node, type);
}

static int64_t calculated(NodeKind kind, int64_t left, int64_t right, const Type *type, const Token *place) {
    int isNatural = isUnsigned(type);
    uint32_t width = sizeOf(type) * 8;
    uint64_t first = (uint64_t)left, second = (uint64_t)right;
    switch (kind) {
    case NodeAdd: return (int64_t)(first + second);
    case NodeSubtract: return (int64_t)(first - second);
    case NodeMultiply: return (int64_t)(first * second);
    case NodeDivide: case NodeRemainder:
        if (right == 0) fail(place, "division by zero");
        if (isNatural) return (int64_t)(kind == NodeDivide ? first / second : first % second);
        if (right == -1) return kind == NodeDivide ? (int64_t)(0 - first) : 0;
        return kind == NodeDivide ? left / right : left % right;
    case NodeAnd: return left & right;
    case NodeOr: return left | right;
    case NodeExclusiveOr: return left ^ right;
    case NodeShiftLeft: return (int64_t)(first << (right & (width - 1)));
    case NodeShiftRight: return isNatural ? (int64_t)(first >> (right & (width - 1))) : left >> (right & (width - 1));
    case NodeEqual: return left == right;
    case NodeUnequal: return left != right;
    case NodeLess: return isNatural ? first < second : left < right;
    case NodeLessOrEqual: return isNatural ? first <= second : left <= right;
    case NodeGreater: return isNatural ? first > second : left > right;
    default: return isNatural ? first >= second : left >= right;
    }
}

static int isComparison(NodeKind kind) { return kind >= NodeEqual && kind <= NodeGreaterOrEqual; }

static Node *operationNode(NodeKind kind, Node *left, Node *right, Type *type, const Token *place) {
    Type *result = isComparison(kind) ? &basicTypes[TypeInt] : type;
    if (left->kind == NodeNumber && right->kind == NodeNumber) return numberNode(calculated(kind, left->number, right->number, left->type, place), result, place);
    if (left->kind == NodeReal && right->kind == NodeReal) {
        double first = left->real, second = right->real;
        switch (kind) {
        case NodeAdd: return realNode(first + second, type, place);
        case NodeSubtract: return realNode(first - second, type, place);
        case NodeMultiply: return realNode(first * second, type, place);
        case NodeDivide: return realNode(first / second, type, place);
        default: break;
        }
    }
    int isTurnable = kind == NodeAdd || kind == NodeMultiply || kind == NodeAnd || kind == NodeOr || kind == NodeExclusiveOr || kind == NodeEqual || kind == NodeUnequal;
    if (left->kind == NodeNumber && isTurnable) { Node *turned = left; left = right; right = turned; }
    Node *node = makeNode(kind, result, place);
    node->left = left;
    node->right = right;
    return node;
}

static Node *movedPointer(Node *pointer, Node *count, int isNegative, const Token *place) {
    Type *base = pointer->type->base;
    if (base->kind != TypeVoid && base->kind != TypeFunction) needComplete(base, place);
    needInteger(count, place);
    if (isZero(count)) return pointer;
    Node *node = makeNode(NodeIndex, pointer->type, place);
    node->left = pointer;
    node->right = promoted(count);
    node->number = sizeOf(base);
    node->isNegative = isNegative;
    return node;
}

static Node *binary(NodeKind kind, Node *left, Node *right, const Token *place) {
    int leftPoints = left->type->kind == TypePointer, rightPoints = right->type->kind == TypePointer;
    if (isComparison(kind)) {
        if (leftPoints || rightPoints) {
            if (!(leftPoints || isZero(left)) || !(rightPoints || isZero(right))) fail(place, "%s cannot be compared with %s", spelling(left->type), spelling(right->type));
            Type *type = &basicTypes[TypeUnsignedLong];
            return operationNode(kind, convert(left, type), convert(right, type), type, place);
        }
        needNumber(left, place);
        needNumber(right, place);
        Type *type = commonType(promoted(left)->type, promoted(right)->type);
        return operationNode(kind, convert(left, type), convert(right, type), type, place);
    }
    if (kind == NodeAdd && rightPoints && !leftPoints) { Node *turned = left; left = right; right = turned; leftPoints = 1; rightPoints = 0; }
    if (leftPoints && (kind == NodeAdd || kind == NodeSubtract)) {
        if (!rightPoints) return movedPointer(left, right, kind == NodeSubtract, place);
        if (kind == NodeAdd || !isSame(left->type->base, right->type->base)) fail(place, "%s and %s do not go together here", spelling(left->type), spelling(right->type));
        needComplete(left->type->base, place);
        Type *type = &basicTypes[TypeLong];
        Node *distance = operationNode(NodeSubtract, convert(left, type), convert(right, type), type, place);
        uint32_t size = sizeOf(left->type->base);
        if (size == 0) fail(place, "what is pointed to has no size");
        if ((size & (size - 1)) == 0) return operationNode(NodeShiftRight, distance, numberNode(lowestOne(size), &basicTypes[TypeInt], place), type, place);
        return operationNode(NodeDivide, distance, numberNode(size, type, place), type, place);
    }
    needNumber(left, place);
    needNumber(right, place);
    if (kind == NodeShiftLeft || kind == NodeShiftRight) {
        needInteger(left, place);
        needInteger(right, place);
        left = promoted(left);
        return operationNode(kind, left, promoted(right), left->type, place);
    }
    if (kind >= NodeRemainder && kind <= NodeExclusiveOr) { needInteger(left, place); needInteger(right, place); }
    Type *type = commonType(promoted(left)->type, promoted(right)->type);
    return operationNode(kind, convert(left, type), convert(right, type), type, place);
}

static Node *truth(Node *node, const Token *place) {
    node = decayed(node);
    needScalar(node, place);
    if (isComparison(node->kind) || node->kind == NodeBoth || node->kind == NodeEither) return node;
    if (node->type->kind == TypePointer) return node->kind == NodeNumber ? numberNode(node->number != 0, &basicTypes[TypeInt], place) : binary(NodeUnequal, node, numberNode(0, &basicTypes[TypeInt], place), place);
    if (node->kind == NodeNumber) return numberNode(node->number != 0, &basicTypes[TypeInt], place);
    if (node->kind == NodeReal) return numberNode(node->real != 0, &basicTypes[TypeInt], place);
    return binary(NodeUnequal, node, numberNode(0, &basicTypes[TypeInt], place), place);
}

static void needChangeable(const Node *node, const Token *place) {
    if (!isPlace(node)) fail(place, "this cannot be assigned to");
    if (node->type->kind == TypeArray) fail(place, "a whole array cannot be assigned to");
    for (const Node *each = node; each; each = each->kind == NodeMember ? each->left : NULL) if (each->type->isConstant) fail(place, "this is const and cannot be changed");
}

static Node *assignNode(Node *place, Node *value, const Token *at) {
    Node *node = makeNode(NodeAssign, place->type, at);
    node->left = place;
    node->right = value;
    return node;
}

// place = place operation value, with the place worked out once.
static Node *changeNode(NodeKind operation, Node *place, Node *value, int isAfter, const Token *at) {
    needChangeable(place, at);
    needScalar(place, at);
    value = decayed(value);
    Node *node = makeNode(isAfter ? NodeChangeAfter : NodeChange, place->type, at);
    node->left = place;
    node->operation = operation;
    if (place->type->kind == TypePointer) {
        if (operation != NodeAdd && operation != NodeSubtract) fail(at, "this cannot be done with a pointer");
        needInteger(value, at);
        needComplete(place->type->base->kind == TypeVoid ? &basicTypes[TypeChar] : place->type->base, at);
        Type *type = &basicTypes[TypeLong];
        node->right = operationNode(NodeMultiply, convert(value, type), numberNode(sizeOf(place->type->base), type, at), type, at);
        node->calculation = type;
        return node;
    }
    needNumber(value, at);
    if (operation == NodeShiftLeft || operation == NodeShiftRight) {
        needInteger(place, at);
        needInteger(value, at);
        node->right = promoted(value);
        node->calculation = promoted(place)->type;
        return node;
    }
    if (operation >= NodeRemainder && operation <= NodeExclusiveOr) { needInteger(place, at); needInteger(value, at); }
    node->calculation = commonType(promoted(place)->type, promoted(value)->type);
    node->right = convert(value, node->calculation);
    return node;
}

// MARK: - Expressions

static Node *expression(void);
static Node *assignment(void);
static Node *unary(void);
static Type *typeName(void);
static Node *literal(Type *type, const Token *place);

static int64_t constantNumber(void) {
    const Token *place = token;
    Node *assigned = assignment();
    if (assigned->kind != NodeNumber || !isInteger(assigned->type)) fail(place, "this must be a number that is known already");
    return assigned->number;
}

static uint32_t escapedCharacter(const char **text) {
    static const char letters[] = "abefnrtv0", values[] = "\a\b\x1B\f\n\r\t\v";
    const char *from = *text;
    uint32_t value = 0;
    if (*from >= '0' && *from <= '7') {
        for (int count = 0; count < 3 && *from >= '0' && *from <= '7'; count++) value = value * 8 + (uint32_t)(*from++ - '0');
    } else if (*from == 'x') {
        for (from++;; from++) {
            if (*from >= '0' && *from <= '9') value = value * 16 + (uint32_t)(*from - '0');
            else if ((*from | 32) >= 'a' && (*from | 32) <= 'f') value = value * 16 + (uint32_t)((*from | 32) - 'a' + 10);
            else break;
        }
    } else {
        const char *found = strchr(letters, *from);
        value = found ? (uint8_t)values[found - letters] : (uint8_t)*from;
        from++;
    }
    *text = from;
    return value;
}

static Symbol *textSymbol(const char *bytes, uint32_t length) {
    char name[24];
    snprintf(name, sizeof name, "text.%u", ++nameCount);
    Symbol *symbol = addSymbol(object, makeText(name, strlen(name)));
    symbol->isLocal = 1;
    symbol->section = addSection(object, ".rodata.text", SectionConstant, 1);
    symbol->size = length;
    memcpy(extendSection(symbol->section, length), bytes, length);
    return symbol;
}

// One text, or several that follow each other. Its type has the zero at the end.
static Node *textNode(void) {
    const Token *place = token;
    size_t length = 1;
    for (const Token *each = token; each->kind == TokenText; each = each->next) length += each->length;
    char *bytes = make(length);
    uint32_t count = 0;
    for (; token->kind == TokenText; token = token->next) {
        for (const char *from = token->text + 1, *end = token->text + token->length - 1; from < end;) {
            if (*from != '\\') { bytes[count++] = *from++; continue; }
            from++;
            bytes[count++] = (char)escapedCharacter(&from);
        }
    }
    return symbolNode(textSymbol(bytes, count + 1), arrayOf(&basicTypes[TypeChar], count + 1), place);
}

static Node *numeral(void) {
    const Token *place = token;
    char *text = makeText(token->text, token->length), *end;
    token = token->next;
    int isHexadecimal = text[0] == '0' && (text[1] | 32) == 'x';
    if (strchr(text, '.') || (!isHexadecimal && (strchr(text, 'e') || strchr(text, 'E')))) {
        double real = strtod(text, &end);
        int isFloat = (*end | 32) == 'f' && !end[1];
        if (*end && !isFloat) fail(place, "%s is not a number", text);
        return realNode(real, &basicTypes[isFloat ? TypeFloat : TypeDouble], place);
    }
    uint64_t number = text[0] == '0' && (text[1] | 32) == 'b' ? strtoul(text + 2, &end, 2) : strtoul(text, &end, 0);
    int isNatural = 0, longCount = 0, isDecimal = text[0] != '0';
    for (; *end; end++) {
        if ((*end | 32) == 'u' && !isNatural) isNatural = 1;
        else if ((*end | 32) == 'l' && longCount < 2) longCount++;
        else fail(place, "%s is not a number", text);
    }
    TypeKind kind = longCount == 2 ? TypeLongLong : longCount ? TypeLong : TypeInt;
    if (kind == TypeInt && (number >> 32 || (number >> 31 && isDecimal && !isNatural))) kind = TypeLong;
    if (isNatural || (!isDecimal && ((kind == TypeInt && number >> 31) || (kind != TypeInt && number >> 63)))) kind++;
    return numberNode((int64_t)number, &basicTypes[kind], place);
}

static Node *argumentListPlace(void) {
    const Token *place = token;
    Node *list = assignment();
    if (list->type->kind != TypeStructure || list->type->structure != argumentListType->structure || !isPlace(list)) fail(place, "a va_list should be here");
    return list;
}

static Node *builtIn(int key, const Token *place) {
    token = token->next;
    expect('(');
    Node *node = NULL;
    switch (key) {
    case KeyStartArguments: {
        node = makeNode(NodeStartArguments, &basicTypes[TypeVoid], place);
        node->left = addressNode(argumentListPlace(), voidPointer);
        if (take(',')) assignment();
        if (!function || !function->type->isVariadic) fail(place, "only a function with ... has such arguments");
        function->usesArgumentList = 1;
        break;
    }
    case KeyNextArgument: {
        Node *list = addressNode(argumentListPlace(), voidPointer);
        expect(',');
        Type *type = typeName();
        needComplete(type, place);
        uint32_t size = sizeOf(type);
        TypeKind kind = TypeVoid;
        if (type->kind == TypeStructure && size <= 16 && floatingMembers(type, &kind)) fail(place, "va_arg cannot take a structure of floating point numbers");
        int isIndirect = type->kind == TypeStructure && size > 16;
        if ((isInteger(type) && size < 4) || type->kind == TypeFloat) fail(place, "%s is passed as a larger type", spelling(type));
        Node *where = makeNode(NodeArgumentPlace, pointerTo(isIndirect ? pointerTo(type) : type), place);
        where->left = list;
        where->number = isFloating(type) ? -16 : isIndirect ? 8 : (int64_t)(size + 7) / 8 * 8;       // how far it goes on; negative: among the floating ones
        node = makeNode(NodeFollow, where->type->base, place);
        node->left = where;
        if (isIndirect) { Node *copy = makeNode(NodeFollow, type, place); copy->left = node; node = copy; }
        break;
    }
    case KeyEndArguments: argumentListPlace(); node = numberNode(0, &basicTypes[TypeInt], place); node->type = &basicTypes[TypeVoid]; break;
    case KeyCopyArguments: {
        Node *to = argumentListPlace();
        expect(',');
        node = assignNode(to, argumentListPlace(), place);
        break;
    }
    case KeyOffsetOf: {
        Type *type = typeName();
        uint32_t offset = 0;
        expect(',');
        do {
            uint32_t inside;
            const Token *at = token;
            const Member *member = type->kind == TypeStructure ? memberNamed(type->structure, takeName("a member's name"), &inside) : NULL;
            if (!member) fail(at, "%s has no such member", spelling(type));
            offset += inside;
            type = member->type;
            while (take('[')) { offset += (uint32_t)constantNumber() * sizeOf(type->base); type = type->base; expect(']'); }
        } while (take('.'));
        node = numberNode(offset, &basicTypes[TypeUnsignedLong], place);
        break;
    }
    case KeySwap16: case KeySwap32: case KeySwap64: {
        Type *type = &basicTypes[key == KeySwap16 ? TypeUnsignedShort : key == KeySwap32 ? TypeUnsigned : TypeUnsignedLong];
        node = makeNode(NodeSwapBytes, type, place);
        node->left = suited(decayed(assignment()), type, place);
        if (node->left->kind == NodeNumber) {
            uint64_t from = (uint64_t)node->left->number, to = 0;
            for (uint32_t count = 0; count < sizeOf(type); count++, from >>= 8) to = to << 8 | (from & 255);
            node = numberNode((int64_t)to, type, place);
        }
        break;
    }
    case KeyInstruction:
        node = makeNode(NodeInstruction, &basicTypes[TypeVoid], place);
        node->number = constantNumber();
        break;
    case KeyUnreachable:
        node = makeNode(NodeInstruction, &basicTypes[TypeVoid], place);
        node->number = 0xD4200020;      // a trap
        break;
    default:
        node = decayed(assignment());
        expect(',');
        constantNumber();
    }
    expect(')');
    return node;
}

static Node *primary(void) {
    const Token *place = token;
    if (take('(')) {
        Node *node = expression();
        expect(')');
        return node;
    }
    if (token->kind == TokenNumber) return numeral();
    if (token->kind == TokenText) return textNode();
    if (token->kind == TokenCharacter) {
        const char *from = token->text + 1, *end = token->text + token->length - 1;
        uint32_t value = 0;
        if (from == end) fail(place, "there is no character between the quotes");
        while (from < end) {
            uint32_t character;
            if (*from == '\\') { from++; character = escapedCharacter(&from); } else character = (uint8_t)*from++;
            value = value << 8 | (character & 255);
        }
        token = token->next;
        return numberNode(value, &basicTypes[TypeInt], place);
    }
    if (token->kind != TokenName) fail(place, "an expression should be here");
    int key = token->name->keyword;
    if (key >= KeyStartArguments && key <= KeyExpect) return builtIn(key, place);
    if (key == KeyFunctionName && function) {
        token = token->next;
        uint32_t length = (uint32_t)strlen(function->symbol->name) + 1;
        return symbolNode(textSymbol(function->symbol->name, length), arrayOf(&basicTypes[TypeChar], length), place);
    }
    if (key == KeyAssembly) fail(place, "cc has no assembly language; __builtin_x51_instruction(word) puts in one instruction");
    if (key) fail(place, "an expression should be here");
    const Binding *binding = token->name->thing;
    if (!binding) fail(place, "%s is not declared", token->name->text);
    token = token->next;
    switch (binding->kind) {
    case BindingLocal: return localNode(binding->local, place);
    case BindingSymbol: return symbolNode(binding->symbol, binding->type, place);
    case BindingNumber: return numberNode(binding->number, binding->type, place);
    default: fail(place, "a type cannot be used as a value");
    }
}

static Node *callNode(Node *called, const Token *place) {
    Type *type = called->type;
    if (type->kind == TypePointer) type = type->base;
    if (type->kind != TypeFunction) fail(place, "%s cannot be called", spelling(called->type));
    Node *node = makeNode(NodeCall, type->base, place), **last = &node->right;
    if (called->kind == NodeAddress && called->left->kind == NodeSymbol) node->symbol = called->left->symbol; else node->left = called;
    const Parameter *parameter = type->parameters;
    for (int isFirst = 1; !take(')'); isFirst = 0) {
        if (!isFirst) expect(',');
        const Token *at = token;
        Node *argument = decayed(assignment());
        if (parameter) {
            argument = suited(argument, parameter->type, at);
            parameter = parameter->next;
        } else {
            if (!type->isVariadic && !type->hasNoList) fail(at, "there are more arguments than the function takes");
            if (argument->type->kind == TypeVoid) fail(at, "there is no value here");
            argument = argument->type->kind == TypeFloat ? convert(argument, &basicTypes[TypeDouble]) : promoted(argument);
        }
        if (argument->next) { Node *same = makeNode(NodeConvert, argument->type, at); same->left = argument; argument = same; }
        *last = argument;
        last = &argument->next;
    }
    if (parameter) fail(place, "there are fewer arguments than the function takes");
    node->calculation = type;
    return node;
}

static Node *memberNode(Node *whole, const Token *place) {
    if (whole->type->kind != TypeStructure) fail(place, "%s has no members", spelling(whole->type));
    Name *name = takeName("a member's name");
    uint32_t offset;
    const Member *member = memberNamed(whole->type->structure, name, &offset);
    if (!member) fail(place, whole->type->structure->isComplete ? "%s has no member %s" : "%s is not known here, nor its member %s", spelling(whole->type), name->text);
    Node *node = makeNode(NodeMember, qualified(member->type, whole->type->isConstant, whole->type->isVolatile), place);
    node->left = whole;
    node->number = offset;
    node->member = (Member *)member;
    return node;
}

static Node *followNode(Node *pointer, const Token *place) {
    if (pointer->type->kind != TypePointer) fail(place, "%s does not point to anything", spelling(pointer->type));
    if (pointer->type->base->kind == TypeVoid) fail(place, "a void * has to be made another pointer before it is followed");
    if (pointer->kind == NodeAddress && isSame(pointer->left->type, pointer->type->base)) return pointer->left;
    Node *node = makeNode(NodeFollow, pointer->type->base, place);
    node->left = pointer;
    return node;
}

static Node *postfix(Node *node) {
    for (;;) {
        const Token *place = token;
        if (take('[')) {
            Node *index = decayed(expression());
            expect(']');
            node = decayed(node);
            if (node->type->kind != TypePointer) { Node *turned = node; node = index; index = turned; }
            if (node->type->kind != TypePointer) fail(place, "%s has no elements", spelling(index->type));
            node = followNode(movedPointer(node, index, 0, place), place);
        } else if (take('(')) {
            node = callNode(decayed(node), place);
        } else if (take('.')) {
            node = memberNode(node, place);
        } else if (take(MARK2('-', '>'))) {
            node = memberNode(followNode(decayed(node), place), place);
        } else if (take(MARK2('+', '+')) || take(MARK2('-', '-'))) {
            node = changeNode(place->mark == MARK2('+', '+') ? NodeAdd : NodeSubtract, node, numberNode(1, &basicTypes[TypeInt], place), 1, place);
        } else {
            return node;
        }
    }
}

static Node *unary(void) {
    const Token *place = token;
    if (isAt('(') && isTypeAt(token->next)) {
        token = token->next;
        Type *type = typeName();
        expect(')');
        if (isAt('{')) return postfix(literal(type, place));
        Node *node = decayed(unary());
        if (type->kind == TypeVoid) { Node *nothing = makeNode(NodeConvert, type, place); nothing->left = node; return nothing; }
        if (type->kind == TypeStructure && isSame(type, node->type)) return node;
        needScalar(node, place);
        if (!isScalar(type)) fail(place, "nothing can be made %s", spelling(type));
        if ((type->kind == TypePointer && isFloating(node->type)) || (node->type->kind == TypePointer && isFloating(type))) fail(place, "%s cannot be made %s", spelling(node->type), spelling(type));
        return convert(node, type);
    }
    if (take('-')) {
        Node *node = decayed(unary());
        needNumber(node, place);
        node = promoted(node);
        if (node->kind == NodeNumber) return numberNode((int64_t)(0 - (uint64_t)node->number), node->type, place);
        if (node->kind == NodeReal) return realNode(-node->real, node->type, place);
        Node *result = makeNode(NodeNegate, node->type, place);
        result->left = node;
        return result;
    }
    if (take('+')) { Node *node = decayed(unary()); needNumber(node, place); return promoted(node); }
    if (take('~')) {
        Node *node = decayed(unary());
        needInteger(node, place);
        node = promoted(node);
        if (node->kind == NodeNumber) return numberNode(~node->number, node->type, place);
        Node *result = makeNode(NodeComplement, node->type, place);
        result->left = node;
        return result;
    }
    if (take('!')) {
        static const NodeKind opposites[] = { NodeUnequal, NodeEqual, NodeGreaterOrEqual, NodeGreater, NodeLessOrEqual, NodeLess };
        Node *node = truth(unary(), place);
        if (node->kind == NodeNumber) return numberNode(!node->number, node->type, place);
        if (isComparison(node->kind) && !isFloating(node->left->type)) { Node *turned = makeNode(NodeEqual, node->type, place); *turned = *node; turned->kind = opposites[node->kind - NodeEqual]; return turned; }
        return binary(NodeEqual, node, numberNode(0, &basicTypes[TypeInt], place), place);
    }
    if (take('*')) return followNode(decayed(unary()), place);
    if (take('&')) {
        Node *node = unary();
        if (!isPlace(node)) fail(place, "this has no address");
        if (node->kind == NodeMember && node->member->bitCount) fail(place, "a bit field has no address");
        return addressNode(node, pointerTo(node->type));
    }
    if (take(MARK2('+', '+')) || take(MARK2('-', '-'))) {
        return changeNode(place->mark == MARK2('+', '+') ? NodeAdd : NodeSubtract, unary(), numberNode(1, &basicTypes[TypeInt], place), 0, place);
    }
    if (isAtKey(KeySizeOf) || isAtKey(KeyAlignOf)) {
        int asksSize = isAtKey(KeySizeOf);
        token = token->next;
        const Type *type;
        if (isAt('(') && isTypeAt(token->next)) {
            token = token->next;
            Type *named = typeName();
            expect(')');
            type = isAt('{') ? postfix(literal(named, place))->type : named;
        } else {
            type = unary()->type;
        }
        needComplete(type, place);
        return numberNode(asksSize ? sizeOf(type) : alignmentOf(type), &basicTypes[TypeUnsignedLong], place);
    }
    return postfix(primary());
}

static int binaryLevel(const Token *at, NodeKind *kind) {
    static const struct { uint32_t mark; NodeKind kind; int level; } operations[] = {
        { '*', NodeMultiply, 10 }, { '/', NodeDivide, 10 }, { '%', NodeRemainder, 10 }, { '+', NodeAdd, 9 }, { '-', NodeSubtract, 9 }, { MARK2('<', '<'), NodeShiftLeft, 8 },
        { MARK2('>', '>'), NodeShiftRight, 8 }, { '<', NodeLess, 7 }, { '>', NodeGreater, 7 }, { MARK2('<', '='), NodeLessOrEqual, 7 }, { MARK2('>', '='), NodeGreaterOrEqual, 7 },
        { MARK2('=', '='), NodeEqual, 6 }, { MARK2('!', '='), NodeUnequal, 6 }, { '&', NodeAnd, 5 }, { '^', NodeExclusiveOr, 4 }, { '|', NodeOr, 3 },
        { MARK2('&', '&'), NodeBoth, 2 }, { MARK2('|', '|'), NodeEither, 1 }
    };
    if (at->kind != TokenMark) return 0;
    for (size_t index = 0; index < sizeof operations / sizeof operations[0]; index++) if (operations[index].mark == at->mark) { *kind = operations[index].kind; return operations[index].level; }
    return 0;
}

static Node *binaryAbove(int level) {
    Node *left = unary();
    for (;;) {
        const Token *place = token;
        NodeKind kind = NodeAdd;
        int own = binaryLevel(token, &kind);
        if (own <= level) return left;
        token = token->next;
        Node *right = binaryAbove(own);
        if (kind != NodeBoth && kind != NodeEither) { left = binary(kind, decayed(left), decayed(right), place); continue; }
        left = truth(left, place);
        right = truth(right, place);
        if (left->kind == NodeNumber) { left = (left->number != 0) == (kind == NodeEither) ? left : right; continue; }
        if (right->kind == NodeNumber && (right->number != 0) == (kind == NodeBoth)) continue;
        Node *node = makeNode(kind, &basicTypes[TypeInt], place);
        node->left = left;
        node->right = right;
        left = node;
    }
}

static Node *conditional(void) {
    Node *condition = binaryAbove(0);
    const Token *place = token;
    if (!take('?')) return condition;
    condition = truth(condition, place);
    Node *first = decayed(expression());
    expect(':');
    Node *second = decayed(conditional());
    Type *type;
    if (isNumber(first->type) && isNumber(second->type)) type = commonType(promoted(first)->type, promoted(second)->type);
    else if (first->type->kind == TypeVoid || second->type->kind == TypeVoid) type = &basicTypes[TypeVoid];
    else if (first->type->kind == TypeStructure && isSame(first->type, second->type)) type = first->type;
    else if (first->type->kind == TypePointer && (isZero(second) || second->type->kind == TypePointer)) type = isZero(second) || second->type->base->kind != TypeVoid ? first->type : second->type;
    else if (second->type->kind == TypePointer && isZero(first)) type = second->type;
    else fail(place, "%s and %s do not go together here", spelling(first->type), spelling(second->type));
    if (first->type->kind == TypePointer && second->type->kind == TypePointer && isZero(first)) type = second->type;
    if (type->kind == TypePointer && second->type->kind == TypePointer && second->type->base->isConstant && !type->base->isConstant) type = pointerTo(qualified(type->base, 1, 0));
    if (isScalar(type)) { first = convert(first, type); second = convert(second, type); }
    if (condition->kind == NodeNumber && type->kind != TypeVoid) return condition->number ? first : second;
    Node *node = makeNode(NodeChoose, type, place);
    node->left = condition;
    node->right = first;
    node->third = second;
    return node;
}

static Node *assignment(void) {
    Node *left = conditional();
    const Token *place = token;
    if (take('=')) {
        needChangeable(left, place);
        return assignNode(left, suited(decayed(assignment()), left->type, place), place);
    }
    static const struct { uint32_t mark; NodeKind kind; } changes[] = {
        { MARK2('+', '='), NodeAdd }, { MARK2('-', '='), NodeSubtract }, { MARK2('*', '='), NodeMultiply }, { MARK2('/', '='), NodeDivide }, { MARK2('%', '='), NodeRemainder },
        { MARK2('&', '='), NodeAnd }, { MARK2('|', '='), NodeOr }, { MARK2('^', '='), NodeExclusiveOr }, { MARK3('<', '<', '='), NodeShiftLeft }, { MARK3('>', '>', '='), NodeShiftRight }
    };
    for (size_t index = 0; index < sizeof changes / sizeof changes[0]; index++) if (take(changes[index].mark)) return changeNode(changes[index].kind, left, assignment(), 0, place);
    return left;
}

static Node *expression(void) {
    Node *node = assignment();
    while (isAt(',')) {
        Node *sequence = makeNode(NodeSequence, NULL, token);
        token = token->next;
        sequence->left = node;
        sequence->right = decayed(assignment());
        sequence->type = sequence->right->type;
        node = sequence;
    }
    return node;
}

// MARK: - Declarations

typedef struct { int isTypedef, isExtern, isStatic, isInline; uint32_t alignment; } Storage;

static Type *declarator(Type *type, Name **name, const Token **place);

// Of a declared thing or type; what does not matter here is passed over.
static void attributes(uint32_t *alignment, int *isPacked) {
    while (takeKey(KeyAttribute)) {
        expect('(');
        expect('(');
        while (!take(')')) {
            if (take(',')) continue;
            const char *text = token->kind == TokenName ? token->name->text : "";
            if (isPacked && (strcmp(text, "packed") == 0 || strcmp(text, "__packed__") == 0)) *isPacked = 1;
            int isAlignment = alignment && (strcmp(text, "aligned") == 0 || strcmp(text, "__aligned__") == 0);
            token = token->next;
            if (!take('(')) continue;
            if (isAlignment) { *alignment = (uint32_t)constantNumber(); expect(')'); continue; }
            for (uint32_t depth = 1; depth; token = token->next) {
                if (token->kind == TokenEnd) fail(token, "the attribute does not end");
                if (isAt('(')) depth++;
                if (isAt(')')) depth--;
            }
        }
        expect(')');
    }
}

static void staticAssertion(void) {
    const Token *place = token;
    token = token->next;
    expect('(');
    int64_t holds = constantNumber();
    const Token *text = take(',') ? token : NULL;
    if (text) token = token->next;
    if (!holds) fail(place, "this is not so: %.*s", text ? (int)text->length : 0, text ? text->text : "");
    expect(')');
    expect(';');
}

static Type *specifiers(Storage *storage);

static void readMembers(Structure *structure) {
    Member **last = &structure->members;
    uint32_t offset = 0, bits = 0, alignment = 1;       // bits: used in the unit that ends the structure so far
    int isPacked = 0;
    while (!take('}')) {
        if (isAtKey(KeyStaticAssert)) { staticAssertion(); continue; }
        Storage storage = { 0 };
        Type *base = specifiers(&storage);
        int isFirst = 1;
        do {
            Member *member = make(sizeof *member);
            const Token *place = token;
            member->type = base;
            if (!isAt(':') && !(isFirst && isAt(';'))) member->type = declarator(base, &member->name, &place);
            isFirst = 0;
            uint32_t size, own = 0;
            if (member->type->kind == TypeArray && member->type->length < 0) { needComplete(member->type->base, place); member->type = arrayOf(member->type->base, 0); }    // as long as there is room
            needComplete(member->type, place);
            size = sizeOf(member->type);
            own = storage.alignment > alignmentOf(member->type) ? storage.alignment : alignmentOf(member->type);
            if (take(':')) {
                int64_t count = constantNumber();
                needInteger(numberNode(0, member->type, place), place);
                if (count < 0 || count > size * 8 || (count == 0 && member->name)) fail(place, "a field cannot have %d bits", (int)count);
                uint32_t start = structure->isUnion ? 0 : offset * 8 + bits;
                if (count == 0 || start / (size * 8) != (start + (uint32_t)count - 1) / (size * 8)) start = (start + size * 8 - 1) / (size * 8) * (size * 8);
                member->offset = start / (size * 8) * size;
                member->bitOffset = start % (size * 8);
                member->bitCount = (uint32_t)count;
                if (structure->isUnion) { if (size > offset) offset = size; }
                else { offset = (start + (uint32_t)count) / 8; bits = (start + (uint32_t)count) % 8; }
                if (own > alignment) alignment = own;
                attributes(NULL, NULL);
                if (member->name) { *last = member; last = &member->next; }
                continue;
            }
            uint32_t wanted = 0;
            int isPackedMember = 0;
            attributes(&wanted, &isPackedMember);
            if (isPackedMember || structure->alignment == 1) own = 1;       // alignment 1: the structure said so before its {
            if (wanted > own) own = wanted;
            if (bits) { offset++; bits = 0; }
            if (structure->isUnion) {
                if (size > offset) offset = size;
            } else {
                offset = (offset + own - 1) / own * own;
                member->offset = offset;
                offset += size;
            }
            if (own > alignment) alignment = own;
            if (!member->name && member->type->kind != TypeStructure) continue;     // it declares nothing
            *last = member;
            last = &member->next;
        } while (take(','));
        expect(';');
    }
    if (bits) offset++;
    uint32_t wanted = 0;
    attributes(&wanted, &isPacked);
    if (isPacked && structure->alignment != 1) {        // said after the members: they move together
        uint32_t place = 0;
        for (Member *member = structure->members; member; member = member->next) {
            if (member->bitCount) fail(token, "write packed before the { of a structure with bit fields");
            member->offset = structure->isUnion ? 0 : place;
            place = structure->isUnion ? (sizeOf(member->type) > place ? sizeOf(member->type) : place) : place + sizeOf(member->type);
        }
        offset = place;
        alignment = 1;
    }
    if (wanted > alignment) alignment = wanted;
    structure->alignment = alignment;
    structure->size = (offset + alignment - 1) / alignment * alignment;
    structure->isComplete = 1;
}

static Type *structureType(int isUnion) {
    int isPacked = 0;
    uint32_t alignment = 0;
    token = token->next;
    attributes(&alignment, &isPacked);
    Name *tag = token->kind == TokenName && !token->name->keyword ? token->name : NULL;
    if (tag) token = token->next;
    Type *type = NULL;
    if (tag && tag->tag && (!isAt('{') || tag->tag->depth == scopeDepth) && !(isAt(';') && tag->tag->depth != scopeDepth)) {
        type = tag->tag->type;
        if (type->kind != TypeStructure || type->structure->isUnion != isUnion) fail(token, "%s is something else already", tag->text);
    }
    if (!type) {
        type = makeType(TypeStructure, NULL);
        type->structure = make(sizeof *type->structure);
        type->structure->tag = tag;
        type->structure->isUnion = isUnion;
        type->structure->alignment = 0;
        if (tag) bind(tag, BindingTag, type);
    }
    if (isAt('{')) {
        if (type->structure->isComplete) fail(token, "%s has its members already", spelling(type));
        token = token->next;
        if (isPacked) type->structure->alignment = 1;
        readMembers(type->structure);
        if (alignment > type->structure->alignment) {
            type->structure->alignment = alignment;
            type->structure->size = (type->structure->size + alignment - 1) / alignment * alignment;
        }
    }
    return type;
}

static Type *enumerationType(void) {
    token = token->next;
    Name *tag = token->kind == TokenName && !token->name->keyword ? token->name : NULL;
    const Token *place = token;
    if (tag) token = token->next;
    if (!take('{')) {
        if (!tag || !tag->tag) fail(place, "this enum is not declared");
        return tag->tag->type;
    }
    int64_t next = 0;
    int hasNegative = 0;
    while (!take('}')) {
        Name *name = takeName("a name");
        if (take('=')) next = constantNumber();
        if (next < 0) hasNegative = 1;
        bind(name, BindingNumber, &basicTypes[next > 0x7FFFFFFF ? TypeUnsigned : TypeInt])->number = next;
        next++;
        if (!take(',')) { expect('}'); break; }
    }
    Type *type = &basicTypes[hasNegative ? TypeInt : TypeUnsigned];
    if (tag) bind(tag, BindingTag, type);
    return type;
}

static Type *specifiers(Storage *storage) {
    enum { CountShort = 1, CountLong = 4, CountSigned = 16, CountUnsigned = 32, CountInt = 64, CountChar = 128 };
    uint32_t words = 0;
    int isConstant = 0, isVolatile = 0;
    const Token *place = token;
    Type *type = NULL;
    for (;; token = token->next) {
        attributes(&storage->alignment, NULL);
        int key = token->kind == TokenName ? token->name->keyword : KeyLastOfTypes;
        if (key >= KeyLastOfTypes) break;
        switch (key) {
        case KeyNone: {
            const Binding *binding = token->name->thing;
            if (type || words || !binding || binding->kind != BindingType) goto finished;
            type = binding->type;
            continue;
        }
        case KeyVoid: type = &basicTypes[TypeVoid]; continue;
        case KeyBool: type = &basicTypes[TypeBool]; continue;
        case KeyFloat: type = &basicTypes[TypeFloat]; continue;
        case KeyDouble: type = &basicTypes[TypeDouble]; continue;
        case KeyArgumentList: type = argumentListType; continue;
        case KeyChar: words += CountChar; continue;
        case KeyInt: words += CountInt; continue;
        case KeyShort: words += CountShort; continue;
        case KeyLong: words += CountLong; continue;
        case KeySigned: words += CountSigned; continue;
        case KeyUnsigned: words += CountUnsigned; continue;
        case KeyConst: isConstant = 1; continue;
        case KeyVolatile: isVolatile = 1; continue;
        case KeyTypedef: storage->isTypedef = 1; continue;
        case KeyExtern: storage->isExtern = 1; continue;
        case KeyStatic: storage->isStatic = 1; continue;
        case KeyInline: storage->isInline = 1; continue;
        case KeyStruct: case KeyUnion: case KeyEnum: {
            if (type || words) fail(token, "there are two types here");
            type = key == KeyEnum ? enumerationType() : structureType(key == KeyUnion);
            // It ended after its last token; the loop goes one on.
            Token *before = make(sizeof *before);
            before->next = token;
            token = before;
            continue;
        }
        case KeyAlignAs: {
            token = token->next;
            expect('(');
            uint32_t alignment = isTypeAt(token) ? alignmentOf(typeName()) : (uint32_t)constantNumber();
            if (alignment > storage->alignment) storage->alignment = alignment;
            if (!isAt(')')) fail(token, ") should be here");
            continue;
        }
        default: continue;
        }
    }
finished:
    if (type == &basicTypes[TypeDouble] && words == CountLong) fail(place, "cc has no long double");
    if (type && words) fail(place, "these words do not make a type");
    if (!type) {
        uint32_t sign = words & (CountSigned | CountUnsigned), rest = words & ~(uint32_t)(CountSigned | CountUnsigned | CountInt);
        int isNatural = sign == CountUnsigned;
        if (!words) fail(place, "a type should be here");
        if (rest == CountChar) type = &basicTypes[isNatural ? TypeUnsignedChar : sign ? TypeSignedChar : TypeChar];
        else if (rest == CountShort) type = &basicTypes[TypeShort + isNatural];
        else if (rest == 0) type = &basicTypes[TypeInt + isNatural];
        else if (rest == CountLong) type = &basicTypes[TypeLong + isNatural];
        else if (rest == 2 * CountLong) type = &basicTypes[TypeLongLong + isNatural];
        else fail(place, "these words do not make a type");
    }
    return qualified(type, isConstant, isVolatile);
}

static Type *parameterList(Type *result) {
    Type *type = makeType(TypeFunction, result);
    Parameter **last = &type->parameters;
    if (take(')')) { type->hasNoList = 1; return type; }
    if (isAtKey(KeyVoid) && token->next->kind == TokenMark && token->next->mark == ')') { token = token->next->next; return type; }
    do {
        if (take(MARK3('.', '.', '.'))) { type->isVariadic = 1; break; }
        Storage storage = { 0 };
        Parameter *parameter = make(sizeof *parameter);
        parameter->token = token;
        parameter->type = declarator(specifiers(&storage), &parameter->name, &parameter->token);
        attributes(NULL, NULL);
        if (parameter->type->kind == TypeArray) parameter->type = pointerTo(parameter->type->base);
        if (parameter->type->kind == TypeFunction) parameter->type = pointerTo(parameter->type);
        if (parameter->type->kind == TypeVoid) fail(parameter->token, "a parameter cannot be void");
        *last = parameter;
        last = &parameter->next;
    } while (take(','));
    expect(')');
    return type;
}

static Type *declaratorEnd(Type *type) {
    if (take('(')) {
        const Token *place = token;
        Type *result = makeType(TypeVoid, NULL);        // filled in when what follows is known
        Type *made = parameterList(result);
        made->base = declaratorEnd(type);
        if (made->base->kind == TypeArray || made->base->kind == TypeFunction) fail(place, "a function cannot return %s", spelling(made->base));
        return made;
    }
    if (take('[')) {
        const Token *place = token;
        int64_t length = -1;
        while (takeKey(KeyStatic) || takeKey(KeyConst) || takeKey(KeyRestrict) || takeKey(KeyVolatile)) {}
        if (!isAt(']')) {
            Node *size = conditional();
            if (size->kind != NodeNumber) fail(place, "the length of an array must be a number that is known already");
            length = size->number;
            if (length < 0) fail(place, "an array cannot have %d elements", (int)length);
        }
        expect(']');
        Type *base = declaratorEnd(type);
        if (base->kind == TypeFunction) fail(place, "there are no arrays of functions, only of pointers to them");
        return arrayOf(base, length);
    }
    return type;
}

// *, the name, and what follows it. `name` is left alone if there is none; NULL: there must be none.
static Type *declarator(Type *type, Name **name, const Token **place) {
    while (take('*')) {
        type = pointerTo(type);
        for (;;) {
            if (takeKey(KeyConst)) type = qualified(type, 1, 0);
            else if (takeKey(KeyVolatile)) type = qualified(type, 0, 1);
            else if (!takeKey(KeyRestrict)) break;
        }
        attributes(NULL, NULL);
    }
    if (isAt('(') && !isTypeAt(token->next) && !(token->next->kind == TokenMark && token->next->mark == ')')) {
        // What is in the parentheses is about what the rest makes: that is read first.
        Token *inside = token->next;
        uint32_t depth = 1;
        for (token = inside; depth; token = token->next) {
            if (token->kind == TokenEnd) fail(inside, "the closing ) is missing");
            if (isAt('(')) depth++;
            if (isAt(')')) depth--;
        }
        type = declaratorEnd(type);
        Token *end = token;
        token = inside;
        type = declarator(type, name, place);
        expect(')');
        token = end;
        return type;
    }
    if (token->kind == TokenName && !token->name->keyword && name) {
        *name = token->name;
        if (place) *place = token;
        token = token->next;
    }
    return declaratorEnd(type);
}

static Type *typeName(void) {
    Storage storage = { 0 };
    return declarator(specifiers(&storage), NULL, NULL);
}

// MARK: - First values

typedef struct Element { Type *type; int64_t offset; const Member *field; Node *value; struct Element *next; } Element;
static Element *elements, **lastElement;

static void addElement(Type *type, int64_t offset, const Member *field, Node *value) {
    Element *element = make(sizeof *element);
    *element = (Element){ type, offset, field, value, NULL };
    *lastElement = element;
    lastElement = &element->next;
}

static int isLetters(const Type *type) { return type->kind == TypeArray && isInteger(type->base) && sizeOf(type->base) == 1; }

static int64_t initialize(Type *type, int64_t offset, const Member *field, Node *given);

static int64_t addLetters(Type *type, int64_t offset) {
    const Token *place = token;
    Node *text = textNode();
    int64_t length = text->type->length, room = type->length < 0 ? length : type->length;
    if (length > room + 1) fail(place, "the text is longer than the array");
    Type *part = arrayOf(type->base, length < room ? length : room);
    addElement(part, offset, NULL, text);
    return length;
}

static const Member *firstMember(const Structure *structure) {
    return structure->members;
}

// Values without braces of their own, for as many parts as there are.
static int64_t initializeParts(Type *type, int64_t offset, Node *given) {
    int64_t index = 0;
    const Member *member = type->kind == TypeStructure ? firstMember(type->structure) : NULL;
    for (;; index++) {
        if (type->kind == TypeStructure ? !member : index == type->length) return index;
        if (index || !given) {
            if (index) {
                if (!isAt(',') || (token->next->kind == TokenMark && (token->next->mark == '}' || token->next->mark == '.' || token->next->mark == '['))) return index;
                token = token->next;
            }
            given = NULL;
        }
        if (type->kind == TypeStructure) {
            initialize(member->type, offset + member->offset, member, given);
            member = type->structure->isUnion ? NULL : member->next;
        } else {
            initialize(type->base, offset + index * sizeOf(type->base), NULL, given);
        }
        given = NULL;
    }
}

// Behind the {. How many elements there are, of an array.
static int64_t initializeBraced(Type *type, int64_t offset) {
    int64_t index = 0, count = 0;
    if (isScalar(type)) {
        if (isAt('}')) addElement(type, offset, NULL, convert(numberNode(0, &basicTypes[TypeInt], token), type)); else initialize(type, offset, NULL, NULL);
        take(',');
        expect('}');
        return 1;
    }
    if (isLetters(type) && token->kind == TokenText) {
        count = addLetters(type, offset);
        take(',');
        expect('}');
        return count;
    }
    const Member *member = type->kind == TypeStructure ? firstMember(type->structure) : NULL;
    while (!take('}')) {
        const Token *place = token;
        Type *partType = NULL;
        int64_t partOffset = 0;
        const Member *field = NULL;
        if (isAt('.') || isAt('[')) {
            Type *inner = type;
            int isFirst = 1;
            while (isAt('.') || isAt('[')) {
                if (take('.')) {
                    Name *name = takeName("a member's name");
                    uint32_t inside;
                    field = inner->kind == TypeStructure ? memberNamed(inner->structure, name, &inside) : NULL;
                    if (!field) fail(place, "%s has no member %s", spelling(inner), name->text);
                    partOffset += inside;
                    if (isFirst) {
                        for (member = inner->structure->members; member; member = member->next) {
                            uint32_t unused;
                            if (member->name == name || (!member->name && memberNamed(member->type->structure, name, &unused))) break;
                        }
                    }
                    inner = field->type;
                } else {
                    token = token->next;
                    int64_t number = constantNumber();
                    expect(']');
                    if (inner->kind != TypeArray || number < 0 || (inner->length >= 0 && number >= inner->length)) fail(place, "there is no such element");
                    if (isFirst) index = number;
                    partOffset += number * sizeOf(inner->base);
                    inner = inner->base;
                    field = NULL;
                }
                isFirst = 0;
            }
            partType = inner;
            expect('=');
        } else if (type->kind == TypeStructure) {
            if (!member) fail(place, "there are more values than members");
            partType = member->type;
            partOffset = member->offset;
            field = member;
        } else {
            if (type->length >= 0 && index >= type->length) fail(place, "there are more values than elements");
            partType = type->base;
            partOffset = index * sizeOf(type->base);
        }
        initialize(partType, offset + partOffset, field, NULL);
        index++;
        if (index > count) count = index;
        if (member) member = type->structure->isUnion ? NULL : member->next;
        if (!take(',')) { expect('}'); break; }
    }
    return count;
}

static int64_t initialize(Type *type, int64_t offset, const Member *field, Node *given) {
    const Token *place = token;
    if (!given && take('{')) return initializeBraced(type, offset);
    if (!given && isLetters(type) && token->kind == TokenText) return addLetters(type, offset);
    if (!given) given = decayed(assignment());
    if (isScalar(type)) { addElement(type, offset, field, suited(given, type, place)); return 1; }
    if (type->kind == TypeStructure && isSame(type, given->type)) { addElement(type, offset, NULL, given); return 1; }
    if (type->kind == TypeArray && type->length < 0) fail(place, "an array's values need braces");
    return initializeParts(type, offset, given);
}

// The values of a variable of that type, now; the type with its length, if it had none.
static Type *readValues(Type *type) {
    int needsLength = type->kind == TypeArray && type->length < 0;
    Element *outerElements = elements, **outerLast = lastElement;
    if (!needsLength) needComplete(type, token); else needComplete(type->base, token);
    Element *own = NULL;
    elements = NULL;
    lastElement = &own;
    int64_t count = initialize(type, 0, NULL, NULL);
    elements = outerElements;
    lastElement = outerLast;
    elements = own;         // for the caller, at once
    return needsLength ? arrayOf(type->base, count) : type;
}

static void writeNumber(uint8_t *to, uint64_t number, uint32_t size) { for (uint32_t index = 0; index < size; index++) to[index] = (uint8_t)(number >> 8 * index); }

static void writeValues(Symbol *symbol, Type *type, uint32_t alignment, const Element *list) {
    uint32_t size = sizeOf(type);
    if (alignment < alignmentOf(type)) alignment = alignmentOf(type);
    char name[300];
    int isAllZero = 1;
    for (const Element *element = list; element; element = element->next) if (!isZero(element->value) && !(element->value->kind == NodeReal && element->value->real == 0 && 1 / element->value->real > 0)) isAllZero = 0;
    SectionKind kind = isAllZero ? SectionZero : isConstantType(type) ? SectionConstant : SectionData;
    snprintf(name, sizeof name, "%s.%s", kind == SectionZero ? ".bss" : kind == SectionConstant ? ".rodata" : ".data", symbol->name);
    Section *section = addSection(object, makeText(name, strlen(name)), kind, alignment);
    symbol->section = section;
    symbol->size = size;
    if (kind == SectionZero) { section->size = size; return; }
    uint8_t *bytes = extendSection(section, size);
    for (const Element *element = list; element; element = element->next) {
        const Node *value = element->value;
        uint8_t *to = bytes + element->offset;
        uint32_t own = sizeOf(element->type);
        Symbol *target;
        int64_t distance;
        for (uint32_t index = 0; index < section->relocationCount; index++) if (section->relocations[index].offset == element->offset) section->relocations[index].kind = 0;  // given twice: the last counts
        if (value->kind == NodeReal) {
            union { double real; uint64_t bits; } wide = { value->real };
            union { float real; uint32_t bits; } narrow = { (float)value->real };
            writeNumber(to, own == 4 ? narrow.bits : wide.bits, own);
        } else if (value->kind == NodeSymbol && element->type->kind == TypeArray) {
            memcpy(to, value->symbol->section->bytes, own);
        } else if (element->field && element->field->bitCount && value->kind == NodeNumber) {
            uint64_t old = 0, mask = (element->field->bitCount == 64 ? ~0ull : (1ull << element->field->bitCount) - 1) << element->field->bitOffset;
            for (uint32_t index = own; index; index--) old = old << 8 | to[index - 1];
            writeNumber(to, (old & ~mask) | ((uint64_t)value->number << element->field->bitOffset & mask), own);
        } else if (isScalar(element->type) && constantAddress(value, &target, &distance)) {
            writeNumber(to, target ? 0 : (uint64_t)distance, own);
            if (target && own != 8) fail(value->token, "an address does not fit into %s", spelling(element->type));
            if (target) addRelocation(section, (uint32_t)element->offset, RelocationWord64, target, distance);
        } else {
            fail(value->token, "this must be known before the program runs");
        }
    }
}

static Local *addLocal(Type *type, Name *name, uint32_t alignment) {
    Local *local = make(sizeof *local), **last = &function->locals;
    while (*last) last = &(*last)->next;
    local->type = type;
    local->name = name;
    local->alignment = alignment > alignmentOf(type) ? alignment : alignmentOf(type);
    local->inRegister = -1;
    *last = local;
    return local;
}

// What puts the values into a local variable, as a list of assignments.
static Node *assignValues(Local *local, const Element *list, const Token *place) {
    Node *first = NULL, **last = &first;
    uint32_t covered = 0;
    for (const Element *element = list; element; element = element->next) covered += element->field && element->field->bitCount ? 0 : sizeOf(element->type);
    if (covered < sizeOf(local->type)) {
        Node *zero = makeNode(NodeZero, &basicTypes[TypeVoid], place);
        zero->left = localNode(local, place);
        *last = zero;
        last = &zero->next;
    }
    for (const Element *element = list; element; element = element->next) {
        Node *part = localNode(local, place);
        if (!isScalar(local->type)) {
            part = makeNode(NodeMember, element->type, place);
            part->left = localNode(local, place);
            part->number = element->offset;
            part->member = element->field ? (Member *)element->field : make(sizeof(Member));
        }
        *last = assignNode(part, element->value, element->value->token);
        last = &(*last)->next;
    }
    return first;
}

static Symbol *hiddenSymbol(const char *base) {
    char name[300];
    snprintf(name, sizeof name, "%s.%u", base, ++nameCount);
    Symbol *symbol = addSymbol(object, makeText(name, strlen(name)));
    symbol->isLocal = 1;
    return symbol;
}

// (type){ values }
static Node *literal(Type *type, const Token *place) {
    type = readValues(type);
    const Element *list = elements;
    if (!function) {
        Symbol *symbol = hiddenSymbol("literal");
        writeValues(symbol, type, 0, list);
        return symbolNode(symbol, type, place);
    }
    Local *local = addLocal(type, NULL, 0);
    Node *node = makeNode(NodeSequence, type, place);
    node->left = assignValues(local, list, place);
    node->right = localNode(local, place);
    node->number = 1;       // it has a place
    return node;
}

// MARK: - Statements

typedef struct Label { Name *name; uint32_t number; int isDefined; const Token *token; struct Label *next; } Label;
static Label *labels;
static Node *currentSwitch;
static int isInLoop;

static Node *statement(void);

static uint32_t labelFor(Name *name, int defines, const Token *place) {
    Label *label = labels;
    while (label && label->name != name) label = label->next;
    if (!label) {
        label = make(sizeof *label);
        *label = (Label){ name, function->labelCount++, 0, place, labels };
        labels = label;
    }
    if (defines && label->isDefined) fail(place, "the label %s is there already", name->text);
    label->isDefined |= defines;
    return label->number;
}

static Node *condition(void) {
    expect('(');
    const Token *place = token;
    Node *node = truth(expression(), place);
    expect(')');
    return node;
}

static Node *evaluation(Node *value, const Token *place) {
    Node *node = makeNode(NodeEvaluate, NULL, place);
    node->left = value;
    return node;
}

static Node *declaration(void);

static Node *loopBody(void) {
    int outerLoop = isInLoop;
    isInLoop = 1;
    Node *body = statement();
    isInLoop = outerLoop;
    return body;
}

static Node *block(void) {
    Node *node = makeNode(NodeBlock, NULL, token), **last = &node->left;
    expect('{');
    enterScope();
    while (!take('}')) {
        if (token->kind == TokenEnd) fail(node->token, "the closing } is missing");
        int isLabel = token->next->kind == TokenMark && token->next->mark == ':';
        Node *next = (isTypeAt(token) && !isLabel) || isAtKey(KeyStaticAssert) ? declaration() : statement();
        for (*last = next; *last;) last = &(*last)->next;
    }
    leaveScope();
    return node;
}

static Node *statement(void) {
    const Token *place = token;
    if (isAt('{')) return block();
    if (take(';')) return makeNode(NodeBlock, NULL, place);
    if (token->kind == TokenName && !token->name->keyword && token->next->kind == TokenMark && token->next->mark == ':') {
        Node *node = makeNode(NodeLabel, NULL, place);
        node->number = labelFor(token->name, 1, place);
        token = token->next->next;
        if (!isAt('}')) node->left = isTypeAt(token) ? declaration() : statement();
        return node;
    }
    switch (token->kind == TokenName ? token->name->keyword : KeyNone) {
    case KeyIf: {
        Node *node = makeNode(NodeIf, NULL, place);
        token = token->next;
        node->left = condition();
        node->right = statement();
        if (takeKey(KeyElse)) node->third = statement();
        return node;
    }
    case KeyWhile: {
        Node *node = makeNode(NodeLoop, NULL, place);
        token = token->next;
        loopDepth++;
        node->left = condition();
        node->right = loopBody();
        loopDepth--;
        return node;
    }
    case KeyDo: {
        Node *node = makeNode(NodeLoopAfter, NULL, place);
        token = token->next;
        loopDepth++;
        node->right = loopBody();
        if (!takeKey(KeyWhile)) fail(token, "while should be here");
        node->left = condition();
        loopDepth--;
        expect(';');
        return node;
    }
    case KeyFor: {
        Node *whole = makeNode(NodeBlock, NULL, place), *node = makeNode(NodeLoop, NULL, place);
        token = token->next;
        expect('(');
        enterScope();
        if (isTypeAt(token)) whole->left = declaration();
        else if (!take(';')) { whole->left = evaluation(expression(), place); expect(';'); }
        loopDepth++;
        if (!isAt(';')) { const Token *at = token; node->left = truth(expression(), at); }
        expect(';');
        if (!isAt(')')) node->third = evaluation(expression(), place);
        expect(')');
        node->right = loopBody();
        loopDepth--;
        leaveScope();
        Node **last = &whole->left;
        while (*last) last = &(*last)->next;
        *last = node;
        return whole;
    }
    case KeySwitch: {
        Node *node = makeNode(NodeSwitch, NULL, place), *outer = currentSwitch;
        token = token->next;
        expect('(');
        node->left = decayed(expression());
        needInteger(node->left, place);
        node->left = promoted(node->left);
        expect(')');
        currentSwitch = node;
        node->right = statement();
        currentSwitch = outer;
        return node;
    }
    case KeyCase: case KeyDefault: {
        Node *node = makeNode(NodeCase, NULL, place);
        if (!currentSwitch) fail(place, "this belongs into a switch");
        node->isNegative = isAtKey(KeyDefault);     // the one for all others
        token = token->next;
        if (!node->isNegative) {
            Node *value = conditional();
            if (value->kind != NodeNumber) fail(place, "this must be a number that is known already");
            node->number = convert(value, currentSwitch->left->type)->number;
        }
        for (const Node *other = currentSwitch->third; other; other = other->third) {
            if (other->isNegative == node->isNegative && other->number == node->number) fail(place, "this case is there already");
        }
        expect(':');
        Node **last = &currentSwitch->third;
        while (*last) last = &(*last)->third;
        *last = node;
        if (!isAt('}')) node->left = isTypeAt(token) ? declaration() : statement();
        return node;
    }
    case KeyBreak: case KeyContinue: {
        int isBreak = isAtKey(KeyBreak);
        if (!isInLoop && !(isBreak && currentSwitch)) fail(place, "there is no loop around this");
        token = token->next;
        expect(';');
        return makeNode(isBreak ? NodeBreak : NodeContinue, NULL, place);
    }
    case KeyReturn: {
        Node *node = makeNode(NodeReturn, NULL, place);
        Type *type = function->type->base;
        token = token->next;
        if (!isAt(';')) {
            Node *value = decayed(expression());
            if (type->kind == TypeVoid) { if (value->type->kind != TypeVoid) fail(place, "this function returns nothing"); }
            else value = suited(value, type, place);
            node->left = value;
        } else if (type->kind != TypeVoid) {
            fail(place, "this function returns %s", spelling(type));
        }
        expect(';');
        return node;
    }
    case KeyGoto: {
        Node *node = makeNode(NodeGoto, NULL, place);
        token = token->next;
        node->number = labelFor(takeName("a label"), 0, place);
        expect(';');
        return node;
    }
    default: {
        Node *node = evaluation(expression(), place);
        expect(';');
        return node;
    }
    }
}

// MARK: - Variables and functions

typedef struct Tentative { Symbol *symbol; Binding *binding; uint32_t alignment; struct Tentative *next; } Tentative;
static Tentative *tentatives;       // without values, which may still come

static Binding *symbolBinding(Name *name, Type *type, const Storage *storage, const Token *place) {
    Binding *known = name->thing;
    while (known && known->depth != 0 && known->kind != BindingSymbol) known = known->outer;
    if (known && known->kind == BindingSymbol && !known->symbol->isLocal && storage->isStatic && scopeDepth == 0 && known->symbol->section) fail(place, "%s was not static before", name->text);
    if (known && known->kind == BindingSymbol && (known->depth == 0 || scopeDepth)) {
        if (!isSame(known->type, type)) fail(place, "%s was %s before", name->text, spelling(known->type));
        if ((type->kind == TypeArray && type->length >= 0) || (type->kind == TypeFunction && !type->hasNoList)) known->type = type;
        if (scopeDepth == 0 || name->thing == known) return known;
        Binding *again = bind(name, BindingSymbol, known->type);
        again->symbol = known->symbol;
        return again;
    }
    if (name->thing && name->thing->depth == scopeDepth) fail(place, "%s is something else already", name->text);
    Binding *binding = bind(name, BindingSymbol, type);
    binding->symbol = addSymbol(object, name->text);
    binding->symbol->isLocal = storage->isStatic;
    binding->symbol->isFunction = type->kind == TypeFunction;
    return binding;
}

static void readFunction(Binding *binding, Type *type, const Token *place) {
    if (binding->isDefined) fail(place, "%s is there already", binding->name->text);
    binding->isDefined = 1;
    Function *made = make(sizeof *made);
    made->object = object;
    made->symbol = binding->symbol;
    made->type = type;
    function = made;
    labels = NULL;
    loopDepth = 0;
    enterScope();
    if (type->base->kind != TypeVoid) needComplete(type->base, place);
    for (const Parameter *parameter = type->parameters; parameter; parameter = parameter->next) {
        needComplete(parameter->type, parameter->token);
        if (parameter->name && parameter->name->thing && parameter->name->thing->depth == scopeDepth) fail(parameter->token, "there are two parameters %s", parameter->name->text);
        Local *local = addLocal(parameter->type, parameter->name, 0);
        if (parameter->name) bind(parameter->name, BindingLocal, parameter->type)->local = local;
    }
    made->parameters = made->locals;
    made->body = block();
    leaveScope();
    for (const Label *label = labels; label; label = label->next) if (!label->isDefined) fail(label->token, "there is no label %s", label->name->text);
    generateFunction(made);
    function = NULL;
}

// One declaration, with all its names. In a function: what it does, a list of statements.
static Node *declaration(void) {
    if (isAtKey(KeyStaticAssert)) { staticAssertion(); return NULL; }
    Storage storage = { 0 };
    Type *base = specifiers(&storage);
    Node *first = NULL, **last = &first;
    if (take(';')) return NULL;     // only a type
    do {
        Name *name = NULL;
        const Token *place = token;
        Type *type = declarator(base, &name, &place);
        uint32_t alignment = storage.alignment;
        if (!name) fail(place, "a name should be here");
        if (takeKey(KeyAssembly)) fail(place, "cc has no assembly language");
        attributes(&alignment, NULL);
        if (storage.isTypedef) {
            Binding *known = name->thing;
            if (known && known->depth == scopeDepth) {
                if (known->kind != BindingType || !isSame(known->type, type)) fail(place, "%s is something else already", name->text);
            } else {
                bind(name, BindingType, type);
            }
            continue;
        }
        if (type->kind == TypeFunction) {
            Binding *binding = symbolBinding(name, type, &storage, place);
            if (isAt('{') && scopeDepth == 0) { readFunction(binding, type, place); return NULL; }
            continue;
        }
        if (type->kind == TypeVoid) fail(place, "a variable cannot be void");
        if (scopeDepth && !storage.isStatic && !storage.isExtern) {
            if (name->thing && name->thing->depth == scopeDepth) fail(place, "%s is there already", name->text);
            if (!isAt('=')) needComplete(type, place);
            // It is known in its own values, though an array's length only after them.
            Local *local = addLocal(type, name, alignment);
            Binding *binding = bind(name, BindingLocal, type);
            binding->local = local;
            if (take('=')) {
                type = readValues(type);
                const Element *list = elements;
                local->type = binding->type = type;
                *last = makeNode(NodeEvaluate, NULL, place);
                (*last)->left = makeNode(NodeSequence, &basicTypes[TypeVoid], place);
                (*last)->left->left = assignValues(local, list, place);
                last = &(*last)->next;
            }
            continue;
        }
        if (scopeDepth && storage.isStatic) {
            Binding *binding = bind(name, BindingSymbol, type);
            binding->symbol = hiddenSymbol(name->text);
            const Element *list = NULL;
            if (take('=')) { binding->type = type = readValues(type); list = elements; }
            needComplete(type, place);
            writeValues(binding->symbol, type, alignment, list);
            continue;
        }
        Binding *binding = symbolBinding(name, type, &storage, place);
        if (take('=')) {
            if (binding->isDefined) fail(place, "%s has its value already", name->text);
            binding->isDefined = 1;
            binding->type = type = readValues(type);
            writeValues(binding->symbol, type, alignment, elements);
        } else if (!storage.isExtern) {
            Tentative *tentative = make(sizeof *tentative);
            *tentative = (Tentative){ binding->symbol, binding, alignment, tentatives };
            tentatives = tentative;
        }
    } while (take(','));
    expect(';');
    return first;
}

static void prepare(void) {
    for (size_t index = 0; index < sizeof keywords / sizeof keywords[0]; index++) nameFor(keywords[index].text, (uint32_t)strlen(keywords[index].text))->keyword = keywords[index].key;
    for (int kind = 0; kind <= TypeDouble; kind++) basicTypes[kind].kind = (TypeKind)kind;
    charPointer = pointerTo(&basicTypes[TypeChar]);
    voidPointer = pointerTo(&basicTypes[TypeVoid]);
    // As every compiler for these processors has it: where the next arguments are, and how many of
    // those that came in registers are left.
    static Member members[5];
    static const char *const names[] = { "stack", "gr_top", "vr_top", "gr_offs", "vr_offs" };
    for (uint32_t index = 0; index < 5; index++) {
        members[index] = (Member){ .name = nameFor(names[index], (uint32_t)strlen(names[index])), .type = index < 3 ? voidPointer : &basicTypes[TypeInt], .offset = index < 3 ? index * 8 : 12 + index * 4 };
        members[index].next = index < 4 ? &members[index + 1] : NULL;
    }
    argumentListType = makeType(TypeStructure, NULL);
    argumentListType->structure = make(sizeof *argumentListType->structure);
    *argumentListType->structure = (Structure){ nameFor("va_list", 7), members, 32, 8, 1, 0 };
}

void parseFile(Token *tokens, ObjectFile *into) {
    if (!argumentListType) prepare();
    object = into;
    token = tokens;
    tentatives = NULL;
    scope = make(sizeof *scope);
    scopeDepth = 0;
    while (token->kind != TokenEnd) if (!take(';')) declaration();
    for (const Tentative *tentative = tentatives; tentative; tentative = tentative->next) {
        if (tentative->symbol->section) continue;
        Type *type = tentative->binding->type;
        if (type->kind == TypeArray && type->length < 0) type = arrayOf(type->base, 1);
        writeValues(tentative->symbol, type, tentative->alignment, NULL);
    }
    for (Binding *binding = scope->bindings; binding; binding = binding->nextInScope) {
        if (binding->kind == BindingTag) binding->name->tag = binding->outer; else binding->name->thing = binding->outer;
    }
    dropUnusedSections(object);
}
