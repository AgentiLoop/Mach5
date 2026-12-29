// The SH-4, the Dreamcast's processor, written from Hitachi's description of it. This one does one instruction after the other;
// it is what everything faster has to agree with. Sh4Code.c makes Arm64 machine code of the same programs.
//
// Not here: the translation of addresses (MMU), which only a few programs want, and how long an instruction takes: each counts as one.
// What is no number is Arm's (0x7FC00000), not the SH-4's (0x7FBFFFFF).
#ifndef SH4_H
#define SH4_H

#include <stdint.h>

enum { Sh4T = 1, Sh4S = 2, Sh4Mask = 0xF0, Sh4Q = 0x100, Sh4M = 0x200, Sh4NoFloats = 0x8000, Sh4Blocked = 1 << 28, Sh4Bank = 1 << 29, Sh4Supervisor = 1 << 30 };
enum { Sh4RoundsDown = 1, Sh4Flushes = 1 << 18, Sh4Double = 1 << 19, Sh4Pairs = 1 << 20, Sh4FloatBank = 1 << 21 };

// All that is not main memory. Addresses are as the program has them; size: 1, 2 or 4 bytes. burst: 32 bytes from a store queue, to an
// address of 29 bits.
typedef struct {
    uint32_t (*read)(void *board, uint32_t address, int size);
    void (*write)(void *board, uint32_t address, uint32_t value, int size);
    void (*burst)(void *board, uint32_t address, const uint32_t words[8]);
} Sh4Bus;

typedef struct Sh4Code Sh4Code;
typedef struct Sh4 {
    uint32_t r[16], otherR[8];              // otherR: r0 to r7 of the bank that is not in use
    union { uint32_t bits[32]; float values[32]; } f;       // the bank in use, and the one behind
    uint32_t pc, pr, gbr, vbr, ssr, spc, sgr, dbr, mach, macl, fpul, fpscr;
    uint32_t sr;                            // without T, which is in t
    uint32_t t;
    uint32_t trapNumber, exceptionCode, interruptCode;      // TRA, EXPEVT, INTEVT
    uint32_t queues[2][8], queueAreas[2];   // the store queues, and QACR0 and 1
    uint32_t cacheControl;                  // CCR
    uint8_t cacheMemory[8192];              // half of the operand cache, if CCR makes it memory
    uint32_t line, lineCode;                // the most urgent interrupt that is asked for: 0 none, to 15; and its INTEVT
    int isAsked, isAsleep;                  // isAsked: it is to be taken now
    uint64_t steps;                         // instructions done
    const char *stopped;                    // why it cannot go on, or NULL
    uint32_t stoppedAt;
    uint8_t *ram;                           // 16 MB, and 8 bytes that nobody uses
    // For Sh4Code.c.
    Sh4Code *code;                          // NULL: one instruction after the other
    uint8_t *map;                           // for each 16 bytes of the memory whether there is code made of them
    uint64_t until, site, places;           // when to stop; why it has; and where code begins
    int32_t budget;
    int skipsWaiting;                       // code that only waits for something is done once in each sh4Run, not over and over
    int isTouched;                          // what code was made of has changed
    int (*help)(struct Sh4 *cpu, uint32_t n, uint32_t at, uint32_t left);
    void *board;
    Sh4Bus bus;
} Sh4;

void sh4Reset(Sh4 *cpu, uint8_t *ram, void *board, const Sh4Bus *bus);
void sh4Run(Sh4 *cpu, uint64_t steps);      // so many instructions, or up to 64 more with code; asleep, the time passes without any
Sh4Code *sh4MakeCode(void);                 // NULL: there is no memory, or no code for this computer
void sh4FreeCode(Sh4Code *code);
void sh4UseCode(Sh4 *cpu, Sh4Code *code);   // after sh4Reset; what it had before is forgotten
void sh4Touch(Sh4 *cpu, uint32_t address, uint32_t byteCount);      // main memory was changed by somebody else than the program
void sh4Ask(Sh4 *cpu, uint32_t line, uint32_t code);    // an interrupt, until it is asked for no more (line 0)
uint32_t sh4Status(const Sh4 *cpu);
void sh4SetStatus(Sh4 *cpu, uint32_t value);
void sh4SetFloatStatus(Sh4 *cpu, uint32_t value);
uint32_t sh4Read(Sh4 *cpu, uint32_t address, int size);
void sh4Write(Sh4 *cpu, uint32_t address, uint32_t value, int size);

// Between Sh4.c and Sh4Code.c.
extern float (*sh4Angles)[2];               // sines and cosines of all angles there are
void sh4RunCode(Sh4 *cpu, uint64_t until);
void sh4ForgetCode(Sh4 *cpu, uint32_t place, uint32_t byteCount);
void sh4Next(Sh4 *cpu);                     // one instruction; with a jump also the one behind it
int sh4Interrupt(Sh4 *cpu);                 // takes what is asked for. 1: it is asleep

#endif
