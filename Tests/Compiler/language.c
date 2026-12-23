// What a C compiler has to get right, as numbers and texts on the output. It is compiled by clang
// and by X51's cc, and both programs have to print the same (Tests/Mach5CoreTests/CompilerTests.swift).
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SHOW(value) printf("%d: %ld\n", __LINE__, (long)(value))
#define SHOWREAL(value) printf("%d: %.10g\n", __LINE__, (double)(value))
#define TEXT(x) #x
#define TEXT_OF(x) TEXT(x)
#define JOIN(a, b) a ## b
#define COUNT(...) COUNT_(__VA_ARGS__, 3, 2, 1, 0)
#define COUNT_(a, b, c, n, ...) n
#define SAY(format, ...) printf(format, ##__VA_ARGS__)
#define SELF SELF + 1
#define EMPTY
#define CALL_LATER(f) f

typedef struct { int x, y, width, height; } Rectangle;
typedef struct { char letters[3]; } Three;
typedef struct { double a, b; } Pair;
typedef struct { float a, b, c; } Triple;
typedef struct { long numbers[5]; char tail; } Large;
typedef struct { int number; double real; } Mixed;
typedef union { uint32_t word; uint8_t bytes[4]; float real; } Overlay;
typedef struct Tree { struct Tree *left, *right; int value; } Tree;
struct Fields { unsigned a : 3, b : 5; int c : 7; unsigned : 0; uint64_t d : 40; bool e : 1; };
struct __attribute__((packed)) Packed { char a; int b; short c; };
struct Inner { int kind; union { int number; char *text; }; struct { short p, q; }; };
enum Color { Red, Green = 5, Blue, Last = -1 };
enum Size { Small, Medium, Wide };

int tentative;
int tentative = 7;
extern int later;
static int zeros[100];
const char *const names[] = { "one", "two", [4] = "five", "six" };
static int table[2][3] = { { 1, 2 }, { 4, 5, 6 } };
static int flat[2][2] = { 1, 2, 3 };
static Rectangle frames[] = { { 1, 2, 3, 4 }, [2] = { .width = 9, .x = 7 }, { .y = 1, 5 } };
static int *middle = &table[1][1];
static const char letters[4] = "abcd", more[] = "with \"quotes\" \t\x41\101" " joined";
static struct Inner inner = { 3, { .text = "inside" }, { 4, 5 } };
static double reals[] = { 1, 2.5, -0.25f, 1e3 };
static Tree leaf = { .value = 3 }, root = { &leaf, NULL, 4 };
static size_t distance = offsetof(Large, tail) + sizeof(Mixed);
static int (*operations[2])(int, int);

static int add(int a, int b) { return a + b; }
static int subtract(int a, int b) { return a - b; }
static Rectangle moved(Rectangle r, int dx, int dy) { r.x += dx; r.y += dy; return r; }
static Three three(char a, char b, char c) { return (Three){ { a, b, c } }; }
static Pair swapped(Pair p) { return (Pair){ p.b, p.a }; }
static Triple scaled(Triple t, float by) { t.a *= by; t.b *= by; t.c *= by; return t; }
static Large filled(int from, Large old) { for (int i = 0; i < 5; i++) old.numbers[i] += from + i; old.tail = 'z'; return old; }
static Mixed mixed(Mixed m, int n) { m.number *= n; m.real /= n; return m; }
static long many(char a, short b, int c, long d, unsigned char e, unsigned short f, unsigned g, int h, int i, char j, Rectangle r, Large l, Three t, double x, float y) {
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11 + g * 13 + h * 17 + i * 19 + j * 23 + r.width * 29 + l.numbers[4] * 31 + t.letters[2] * 37 + (long)(x * 41) + (long)(y * 43);
}
static double manyReals(double a, double b, double c, double d, double e, double f, double g, double h, double i, float j, int k) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k; }
static long sum(int count, ...) {
    va_list list, again;
    long total = 0;
    va_start(list, count);
    va_copy(again, list);
    for (int i = 0; i < count; i++) total = total * 3 + va_arg(list, int);
    for (int i = 0; i < count; i++) total += va_arg(again, int);
    va_end(list);
    va_end(again);
    return total;
}
static double mixture(const char *kinds, ...) {
    va_list list;
    double total = 0;
    va_start(list, kinds);
    for (; *kinds; kinds++) {
        switch (*kinds) {
        case 'i': total += va_arg(list, int); break;
        case 'l': total += (double)va_arg(list, long); break;
        case 'd': total *= 2; total += va_arg(list, double); break;
        case 's': total += (double)strlen(va_arg(list, const char *)); break;
        case 'r': { Rectangle r = va_arg(list, Rectangle); total += r.height; break; }
        case 'L': { Large l = va_arg(list, Large); total += (double)l.numbers[3]; break; }
        default: total = -1;
        }
    }
    va_end(list);
    return total;
}
static int fibonacci(int n) { return n < 2 ? n : fibonacci(n - 1) + fibonacci(n - 2); }
static int even(unsigned n);
static int odd(unsigned n) { return n == 0 ? 0 : even(n - 1); }
static int even(unsigned n) { return n == 0 ? 1 : odd(n - 1); }
static int counted(void) { static int calls = 10; return ++calls; }
static int noted, order;
static int note(int value) { noted = noted * 10 + value; order++; return value; }
int (*choose(int which))(int, int) { return which ? add : subtract; }
static int total(const Tree *tree) { return tree ? tree->value + total(tree->left) + total(tree->right) : 0; }
static const char *kindOf(int n) {
    switch (n) {
    case -5000000: return "far below";
    case -3: return "minus three";
    case 0: case 1: return "small";
    case 'a': return "letter";
    case 100000: return "large";
    default: return "other";
    }
}

static void numbers(void) {
    volatile int a = 1000003, b = -17, zero = 0;
    volatile unsigned u = 4000000000u;
    volatile long l = -9000000000l;
    volatile unsigned long ul = 18000000000000000000ul;
    volatile char c = (char)200;
    volatile signed char sc = -100;
    volatile short s = -30000;
    volatile unsigned short us = 65000;
    SHOW(a + b); SHOW(a - b); SHOW(a * b); SHOW(a / b); SHOW(a % b); SHOW(b / 4); SHOW(b % 4); SHOW(b >> 2); SHOW(b << 3);
    SHOW(u + 1000000000u); SHOW(u / 7); SHOW(u % 7); SHOW(u >> 3); SHOW(u * 3); SHOW(u / 8); SHOW(u % 8); SHOW(-u); SHOW(~u);
    SHOW(l + a); SHOW(l * b); SHOW(l / b); SHOW(l % a); SHOW(l >> 5); SHOW(l << 2); SHOW(l + u); SHOW(ul / 10); SHOW(ul % 1000); SHOW(ul >> 60); SHOW(ul > 5);
    SHOW(c); SHOW(sc); SHOW(c + sc); SHOW(s * us); SHOW((char)a); SHOW((signed char)a); SHOW((short)a); SHOW((unsigned short)b); SHOW((long)b); SHOW((unsigned long)(unsigned)b);
    SHOW(b < u); SHOW(b < a); SHOW(l < b); SHOW((unsigned)b > 5); SHOW(sc < c); SHOW(a == 1000003); SHOW(a != 1000003); SHOW(a >= 1000003); SHOW(a <= 1000002);
    SHOW(a & 0xFF0); SHOW(a | 0x10001); SHOW(a ^ -1); SHOW(a & 12345); SHOW(!a); SHOW(!!b); SHOW(!zero); SHOW(-b); SHOW(+c); SHOW(~b);
    SHOW(a && zero); SHOW(a || zero); SHOW(zero && note(1)); SHOW(b || note(2)); SHOW(noted);
    SHOW((a > 5) + (b > 5) * 2); SHOW((a > 5) == (b < 5)); SHOW(a > 5 ? b : l); SHOW(zero ? 1 : u);
    SHOW(INT_MIN); SHOW(INT_MAX); SHOW(LONG_MIN); SHOW(UINT_MAX); SHOW(0x7FFFFFFFFFFFFFFF); SHOW(0xFFFFFFFF); SHOW(4294967296); SHOW(0b101); SHOW(017); SHOW('\n'); SHOW('\377'); SHOW('\x7F');
    SHOW(a + 4095); SHOW(a + 4096); SHOW(a - 4097); SHOW(a + 0x123456); SHOW(l + 0x123456789); SHOW(a * 8); SHOW(a * 10); SHOW(a == -17); SHOW(b == -17); SHOW(b > -4096); SHOW(b > -5000);
    SHOW(sizeof(a + l)); SHOW(sizeof(c + c)); SHOW(sizeof 1.0f); SHOW(sizeof(char)); SHOW(sizeof "four"); SHOW(sizeof(int[7])); SHOW(sizeof(Large)); SHOW(_Alignof(Mixed)); SHOW(sizeof(struct Packed)); SHOW(sizeof(struct Fields));
    a += 5; SHOW(a); a -= b; SHOW(a); a *= 3; SHOW(a); a /= 7; SHOW(a); a %= 1000; SHOW(a); a <<= 3; SHOW(a); a >>= 1; SHOW(a); a &= 0xF0F; SHOW(a); a |= 0x50; SHOW(a); a ^= 0xFFFF; SHOW(a);
    c += 100; SHOW(c); c--; SHOW(c); SHOW(c++); SHOW(++c); us += 1000; SHOW(us); sc -= 100; SHOW(sc); s *= 2; SHOW(s); u -= 5000000; SHOW(u); l /= 2; SHOW(l); a = b = 9; SHOW(a + b);
    c = 7; c *= 1.5; SHOW(c); a = 10; a /= 0.3; SHOW(a);
    SHOW(__builtin_bswap32(u)); SHOW(__builtin_bswap16(us)); SHOW(__builtin_bswap64(ul));
}

static void registers(void) {
    int a = 5, b = 7, i;
    unsigned char narrow = 250;
    short small = 32760;
    unsigned word = 1;
    long wide = 1;
    double real = 1.5;
    float single = 0.1f;
    for (i = 0; i < 20; i++) { narrow += 3; small += 5; word *= 5; wide = wide * 7 + i; real = real * 1.25 - i; single += 0.1f; a ^= b << i % 5; b = b * 3 - a; }
    SHOW(narrow); SHOW(small); SHOW(word); SHOW(wide); SHOWREAL(real); SHOWREAL(single); SHOW(a); SHOW(b); SHOW(i);
    SHOW(a++ + b--); SHOW(++a - --b); SHOW(a); SHOW(b);
    a = b > 3 ? a + 1 : a - 1; SHOW(a);
    a = a && b; SHOW(a);
    int x = 3; x = x - (x * 2); SHOW(x); x = (x + 1) * (x + 2) - (x + 3) * (x + 4); SHOW(x);
    x = 100; while (x > 50) { if (x % 7 == 0) { x -= 9; continue; } x -= 4; if (x == 77) break; } SHOW(x);
    do x++; while (x < 60); SHOW(x);
    long deep = 1;
    SHOW(deep + (deep + (deep + (deep + (deep + (deep + (deep + (deep + (deep + (deep * 2 + (deep + 3) * (deep + add(4, (int)deep))))))))))));
    SHOW((a + 1) * ((b + 1) * ((a + 2) * ((b + 2) * ((a + 3) * ((b + 3) * ((a + 4) * ((b + 4) * (a + 5)))))))));
    SHOWREAL((real + 1) * ((real + 2) * ((real + 3) * ((real + 4) * ((real + 5) * ((real + 6) * ((real + 7) * ((real + 8) * (real + 9)))))))));
    SHOW(add(add(1, add(2, add(3, 4))), add(add(5, 6), add(7, add(8, add(9, add(10, add(11, add(12, 13)))))))));
}

static void floating(void) {
    volatile double a = 3.75, b = -2.5, zero = 0;
    volatile float f = 1.1f;
    volatile int i = -7;
    volatile unsigned u = 3000000000u;
    volatile unsigned long ul = 1ul << 63;
    double none = zero / zero, endless = 1 / zero;
    SHOWREAL(a + b); SHOWREAL(a - b); SHOWREAL(a * b); SHOWREAL(a / b); SHOWREAL(-a); SHOWREAL(f); SHOWREAL(f * f); SHOWREAL(f + a); SHOWREAL((float)a / 3); SHOWREAL(i / 2.0); SHOWREAL(u); SHOWREAL(ul); SHOWREAL(a + i);
    SHOW(a); SHOW(b); SHOW((unsigned)a); SHOW((char)a); SHOW((unsigned long)1e19); SHOW(a > b); SHOW(a < b); SHOW(a >= 3.75); SHOW(a == b); SHOW(a != b); SHOW(!a); SHOW(!zero); SHOW(a && b); SHOW((bool)0.5); SHOW((bool)zero);
    SHOW(none == none); SHOW(none != none); SHOW(none < 1); SHOW(none > 1); SHOW(!(none < 1)); SHOW(endless > 1e300); if (!(none >= 0)) puts("no number");
    a += 1; SHOWREAL(a); a *= 2; SHOWREAL(a); a -= i; SHOWREAL(a); f /= 3; SHOWREAL(f); a++; SHOWREAL(a); SHOWREAL(a--); SHOWREAL(a); i += 2.9; SHOW(i); SHOWREAL(b ? a : 1); SHOWREAL(1 ? 1 : 2.5);
    SHOWREAL(0.1); SHOWREAL(1e-5); SHOWREAL(123456789.125); SHOWREAL(.5e2); SHOWREAL(1.f);
}

static void memory(void) {
    int numbers[10], grid[3][4], *p = numbers;
    char text[20] = "short", copy[sizeof text], *q = copy;
    const char *from = more;
    for (int i = 0; i < 10; i++) numbers[i] = i * i;
    SHOW(*p); SHOW(*(p + 3)); SHOW(p[4]); SHOW(5[p]); SHOW(*++p); SHOW(*p++); SHOW(*p); SHOW(p - numbers); SHOW(&numbers[7] - p); p += 3; SHOW(*p); p -= 2; SHOW(*p); SHOW(p[-1]); SHOW(p > numbers); SHOW(p == &numbers[3]);
    for (int y = 0; y < 3; y++) for (int x = 0; x < 4; x++) grid[y][x] = y * 10 + x;
    SHOW(grid[2][3]); SHOW((*(grid + 1))[2]); SHOW(sizeof grid / sizeof grid[0]); SHOW(&grid[2][0] - &grid[0][0]);
    while ((*q++ = *from++)) {}
    puts(copy); SHOW(strlen(copy)); SHOW(text[4]); SHOW(text[5]); SHOW(text[19]);
    SHOW(table[0][2] + table[1][2]); SHOW(flat[1][0]); SHOW(flat[1][1]); SHOW(*middle); SHOW(middle[1]); SHOW(zeros[99]); SHOW(tentative + later); SHOW(distance);
    SHOW(sizeof names / sizeof *names); puts(names[1]); puts(names[5]); SHOW(names[2] == NULL); SHOW(sizeof frames / sizeof frames[0]); SHOW(frames[2].width + frames[2].x); SHOW(frames[3].width); SHOW(letters[3]);
    SHOW(inner.kind + inner.p + inner.q); puts(inner.text); SHOWREAL(reals[1] + reals[2] + reals[3]); SHOW(total(&root));
    long big = 0; unsigned char *bytes = (unsigned char *)&big; bytes[0] = 1; bytes[7] = 0x80; SHOW(big);
    Overlay overlay = { .real = 1.0f }; SHOW(overlay.word); overlay.bytes[3] = 0; SHOW(overlay.word);
    char large[600] = { [300] = 5, [599] = 6 }; int seen = 0; for (int i = 0; i < 600; i++) seen += large[i] * i; SHOW(seen);
    uintptr_t address = (uintptr_t)numbers; SHOW(address % 4); SHOW((int *)address == numbers); void *any = numbers; SHOW(((int *)any)[2]);
    int index = 2; index[numbers] += 40; SHOW(numbers[2]); SHOW(numbers[index++]++); SHOW(numbers[2]); SHOW(index); short tiny[4] = { 1, -2, 3, -4 }; SHOW(tiny[index]); unsigned at = 1; SHOW(tiny[at]); long far = 3; SHOW(tiny[far] * tiny[at]);
    unsigned int odd12[4][3] = { 0 }; odd12[index][at] = 9; SHOW(odd12[3][1]); SHOW((*(&odd12[index]))[1]);
}

static void structures(void) {
    Rectangle a = { 1, 2, 3, 4 }, b = moved(a, 10, 20), *p = &b, list[3] = { a, b, { .height = 8 } };
    SHOW(b.x + b.y * 100 + b.width * 10000); a = b; SHOW(a.y); SHOW(p->height); SHOW(moved(*p, 1, 1).x); SHOW(moved(moved(a, 1, 2), 3, 4).y); SHOW(list[1].x + list[2].height + list[2].x);
    p->x = p->y = 6; SHOW(b.x * b.y); (*p).width++; SHOW(b.width); p = &(Rectangle){ 5, 6, .height = 7 }; SHOW(p->x + p->y + p->width + p->height);
    Three t = three('x', 'y', 'z'); SHOW(t.letters[0] + t.letters[2]); SHOW(three(1, 2, 3).letters[1]);
    Pair pair = swapped((Pair){ 1.5, 2.5 }); SHOWREAL(pair.a - pair.b); Triple triple = scaled((Triple){ 1, 2, 3 }, 1.5f); SHOWREAL(triple.a + triple.b * 10 + triple.c * 100);
    Large large = { { 1, 2, 3, 4, 5 }, 'a' }, other = filled(10, large); SHOW(large.numbers[2]); SHOW(other.numbers[2] + other.tail); large = filled(1, filled(2, other)); SHOW(large.numbers[4]);
    Mixed m = mixed((Mixed){ 6, 9.0 }, 3); SHOW(m.number); SHOWREAL(m.real);
    struct Fields f = { 5, 17, -3, 0x123456789A, true }; SHOW(f.a); SHOW(f.b); SHOW(f.c); SHOW(f.d); SHOW(f.e); f.a += 4; SHOW(f.a); f.c = 100; SHOW(f.c); f.b--; SHOW(f.b); f.d = ~0ul; SHOW(f.d); f.e = 0; SHOW(f.e); SHOW(f.a == 1 && f.b == 16);
    struct Packed packed = { 1, 0x12345678, 3 }; SHOW(packed.b); SHOW(packed.c); SHOW(offsetof(struct Packed, c)); SHOW(((char *)&packed)[1]);
    struct { int n; struct { char c[3]; Rectangle r; } deep[2]; } nested = { 1, { { "ab", { 1, 2 } }, { { 'x' }, .r.height = 5 } } }; SHOW(nested.deep[1].r.height + nested.deep[0].r.y + nested.deep[0].c[1]);
    SHOW(many(1, -2, 3, -4, 5, 6, 7, 8, 9, 10, a, large, t, 2.5, 1.5f)); SHOWREAL(manyReals(1, 2, 3, 4, 5, 6, 7, 8, 9, 10.5f, 11));
    Rectangle picked = b.x > 100 ? a : list[0]; SHOW(picked.x); SHOW((b.x > 1 ? a : b).y); SHOW((list[0].x, list[1]).y);
}

static void calls(void) {
    SHOW(sum(3, 1, 2, 3)); SHOW(sum(12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12)); SHOWREAL(mixture("idlsd", 1, 2.5, 3l, "four", 5.5));
    SHOWREAL(mixture("dddddddddd", 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0)); SHOWREAL(mixture("irLri", 1, (Rectangle){ 0, 0, 0, 5 }, (Large){ { 0, 0, 0, 7 } }, (Rectangle){ .height = 9 }, 11));
    SHOW(fibonacci(20)); SHOW(even(10) * 2 + odd(7)); SHOW(counted() * counted()); SHOW(counted()); operations[0] = add; operations[1] = &subtract; SHOW(operations[0](5, 3)); SHOW((*operations[1])(5, 3)); SHOW(choose(1)(2, 3) * choose(0)(2, 3));
    noted = 0; note(1), note(2); SHOW(noted); SHOW((note(3), 5)); for (int i = 0, j = 10; i < j; i++, j--) note(j - i); SHOW(noted); SHOW(order); puts(kindOf(-5000000)); puts(kindOf(-3)); puts(kindOf(1)); puts(kindOf('a')); puts(kindOf(100000)); puts(kindOf(7));
    int found = 0; for (int i = 0; i < 5; i++) for (int j = 0; j < 5; j++) if (i * j == 6) { found = i * 10 + j; goto out; } out: SHOW(found);
    int state = 3, steps = 0; switch (state) { case 1: steps++; case 3: steps += 10; case 4: steps += 100; break; default: steps = -1; } SHOW(steps); switch (state) { default: steps++; case 9: steps++; } SHOW(steps);
    int n = 10, duff = 0; switch (n % 4) { case 0: do { duff++; case 3: duff++; case 2: duff++; case 1: duff++; } while ((n -= 4) > 0); } SHOW(duff);
    printf("%s %d %c %5.2f %lx %u %s\n", __func__, -5, 'q', 2.345, 0xABCDEFul, 7u, TEXT_OF(__LINE__));
}

static void macros(void) {
    int JOIN(var, 1) = 4, SELF_ = 2;
    SHOW(var1 + SELF_); puts(TEXT(a + "b\n" 'c')); puts(TEXT_OF(JOIN(x, y))); SHOW(COUNT(a)); SHOW(COUNT(a, b)); SHOW(COUNT(a, b, c)); SAY("plain\n"); SAY("%d %d\n", 1, 2); SHOW(CALL_LATER(add)(1, 2)); puts(TEXT_OF(SELF)); SHOW(EMPTY 5 EMPTY);
#if defined(EMPTY) && !defined NOTHING && (3 > 2 ? 1 : 0) && 'a' == 97
    puts("taken");
#elif 1
    puts("not taken");
#else
#error never
#endif
#ifdef NOTHING
#if 1
#error never
#endif
#elif __STDC_VERSION__ >= 201112L
    puts("modern");
#endif
    SHOW(Red + Green * 10 + Blue * 100 + Last); enum Size size = Wide; SHOW(size); SHOW(sizeof size); _Static_assert(sizeof(int) == 4, "as always"); typedef int Number; Number Red = 5; { typedef char Number; SHOW(sizeof(Number)); } SHOW(sizeof(Number) + Red);
    bool yes = 5; SHOW(yes); yes = 0.0; SHOW(yes); yes += 3; SHOW(yes); yes = (char *)"x"; SHOW(yes); yes = !yes; SHOW(yes);
}

int later = 35;

// The header says these in another way for each of the two compilers.
static void kindsOfReals(void) {
    double values[] = { 0, -0.0, 1.5, -2, INFINITY, -INFINITY, NAN, 1e-310 };
    for (int index = 0; index < 8; index++) SHOW((isnan(values[index]) != 0) | (isinf(values[index]) != 0) << 1 | (isfinite(values[index]) != 0) << 2);
    for (int index = 0; index < 6; index++) SHOW(signbit(values[index]) != 0);
    SHOW(HUGE_VAL == INFINITY);
}

int main(void) {
    kindsOfReals();
    numbers();
    registers();
    floating();
    memory();
    structures();
    calls();
    macros();
    return 0;
}
