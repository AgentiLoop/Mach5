// As much of an M1 Mac as X51 uses of it, on this Mac's processor, to try the image of ./m1.sh without a real one: memory
// where an M1 has it, iBoot's boot arguments, a display of ten bits a color, the interrupt controller, the serial console,
// the watchdog, and the timer as a fast interrupt. Memory that is not X51's is not there, so touching it is found out.
// It cannot show what only a real M1 does: its caches, its own registers (they are named and left out), or how iBoot is.
//
// m1 IMAGE [--level2] [--megabytes N] [--seconds N] [--type TEXT] [--after TEXT] [--until TEXT] [--screenshot FILE.bmp]
#include <Hypervisor/Hypervisor.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MEMORY_BASE 0x801000000ull      // before it is what iBoot keeps
#define IMAGE_ADDRESS 0x803A00000ull
#define PAGE 0x4000ull
#define WIDTH 2560u
#define HEIGHT 1600u
#define ROW (WIDTH * 4 + 256)
#define GLASS_OFFSET 0x434000ull        // behind the end of memory, and at no multiple of 2 MB
#define CHECK(call) do { hv_return_t status = (call); if (status) { fprintf(stderr, "m1: %s: %x\n", #call, status); exit(2); } } while (0)

static uint8_t *memory, *glass;
static uint64_t memoryBytes = 2048ull << 20;
static hv_vcpu_t processor;
static uint32_t held[32], uartControl, uartCauses;
static const char *typed = "";
static char said[1 << 20];
static size_t saidLength;
static int isTyping;

static int inputIsThere(void) { return isTyping && *typed; }
static int uartInterrupts(void) { return inputIsThere() && uartControl & 0x1000; }
static int lineIsUp(void) { return uartInterrupts() && !(held[605 / 32] >> 605 % 32 & 1); }

static uint32_t readRegister(uint64_t address) {
    switch (address) {
    case 0x235200004: return uartControl;
    case 0x235200010: return 6u | (uint32_t)inputIsThere() | uartCauses | (uartInterrupts() ? 0x10u : 0);
    case 0x235200024: return inputIsThere() ? (uint8_t)*typed++ : 0;
    case 0x23B100004: return 896;
    case 0x23B102000: return 0;
    case 0x23B102004: if (!lineIsUp()) return 0; held[605 / 32] |= 1u << 605 % 32; return 1u << 16 | 605;
    default: break;
    }
    if (address >= 0x23B100000 && address < 0x23B108000) return 0;
    if (address == 0x211050000) return 0;
    if (address == 0x210E20020) return 0;       // the slow processors' clock: at no step that is known
    fprintf(stderr, "m1: nothing to read at %llx\n", address);
    exit(3);
}

static int hasRestarted;
static uint32_t watchdogLimit;
static uint64_t watchdogEnd;            // when it bites; 0: it rests
static void writeRegister(uint64_t address, uint32_t value) {
    if (address == 0x235200020) { putchar((int)value); fflush(stdout); if (value != '\r' && saidLength < sizeof said - 1) said[saidLength++] = (char)value; return; }
    if (address == 0x235200004) { uartControl = value; return; }
    if (address == 0x23D2B8008) return;     // the second watchdog, which is switched off
    if (address == 0x211050000) return;     // where the first fast processor begins: there is none, and reading says so
    if (address == 0x235200010) { uartCauses &= ~value; return; }
    if (address >= 0x23B104100 && address < 0x23B104180) { held[(address - 0x23B104100) / 4] |= value; return; }
    if (address >= 0x23B104180 && address < 0x23B104200) { held[(address - 0x23B104180) / 4] &= ~value; return; }
    if (address >= 0x23B100000 && address < 0x23B108000) return;
    if (address >= 0x23D2B0000 && address < 0x23D2B4000) { // it counts to its limit, 24 million a second, as the Mac's time does
        if (address == 0x23D2B0014) watchdogLimit = value;
        if (address == 0x23D2B001C) watchdogEnd = value == 4 ? mach_absolute_time() + watchdogLimit : 0;
        return;
    }
    fprintf(stderr, "m1: nothing to write at %llx\n", address);
    exit(3);
}

static uint64_t registerValue(uint32_t number) { uint64_t value = 0; if (number < 31) CHECK(hv_vcpu_get_reg(processor, HV_REG_X0 + number, &value)); return value; }
static void setRegister(uint32_t number, uint64_t value) { if (number < 31) CHECK(hv_vcpu_set_reg(processor, HV_REG_X0 + number, value)); }
static void goOn(void) { uint64_t place; hv_vcpu_get_reg(processor, HV_REG_PC, &place); hv_vcpu_set_reg(processor, HV_REG_PC, place + 4); }

// A load or store that also moves its address on, which macOS does not take apart. Only the kernel's, whose memory is in a row.
static int moveAndCount(uint64_t physical) {
    uint64_t place;
    CHECK(hv_vcpu_get_reg(processor, HV_REG_PC, &place));
    place -= 0xFFFFFF8000000000ull;
    if (place < MEMORY_BASE || place >= MEMORY_BASE + memoryBytes) return 0;
    uint32_t instruction = *(uint32_t *)(memory + (place - MEMORY_BASE)), number = instruction & 31, base = instruction >> 5 & 31;
    if ((instruction & 0xFFA00400) != 0xB8000400 || base == 31) return 0;
    int64_t offset = (int64_t)((uint64_t)instruction << 43) >> 55;
    if (instruction >> 22 & 1) setRegister(number, readRegister(physical)); else writeRegister(physical, (uint32_t)registerValue(number));
    setRegister(base, registerValue(base) + (uint64_t)offset);
    return 1;
}

// In level 2 the processor takes a register it does not know to X51's own vectors, of which there are none yet. Only for
// Apple's own (c15): back to behind it.
static int leaveOutOwnRegister(void) {
    uint64_t place, state;
    CHECK(hv_vcpu_get_sys_reg(processor, HV_SYS_REG_ELR_EL2, &place));
    CHECK(hv_vcpu_get_sys_reg(processor, HV_SYS_REG_SPSR_EL2, &state));
    if (place < MEMORY_BASE || place >= MEMORY_BASE + memoryBytes) return 0;
    uint32_t instruction = *(uint32_t *)(memory + (place - MEMORY_BASE));
    // Level 1's registers by the names they have for a host, which an M1 always is in level 2, and a virtual computer never.
    uint32_t name = instruction & ~31u;
    if (name == 0xD51D1000 || name == 0xD51DE100) {
        CHECK(hv_vcpu_set_sys_reg(processor, name == 0xD51D1000 ? HV_SYS_REG_SCTLR_EL1 : HV_SYS_REG_CNTKCTL_EL1, registerValue(instruction & 31)));
        CHECK(hv_vcpu_set_reg(processor, HV_REG_PC, place + 4));
        CHECK(hv_vcpu_set_reg(processor, HV_REG_CPSR, state));
        return 1;
    }
    if ((instruction & 0xFFD0F000) != 0xD510F000) return 0;
    int isRead = instruction >> 21 & 1;
    fprintf(stderr, "m1: %s s3_%u_c15_c%u_%u, which is left out\n", isRead ? "reads" : "writes", instruction >> 16 & 7, instruction >> 8 & 15, instruction >> 5 & 7);
    if (isRead) setRegister(instruction & 31, 0);
    CHECK(hv_vcpu_set_reg(processor, HV_REG_PC, place + 4));
    CHECK(hv_vcpu_set_reg(processor, HV_REG_CPSR, state));
    return 1;
}

static void *kick(void *unused) {       // so that input and the end are seen while a program computes
    (void)unused;
    for (;;) { usleep(20000); hv_vcpus_exit(&processor, 1); }
}

static void put32(uint8_t *place, uint32_t value) { memcpy(place, &value, 4); }
static void saveScreenshot(const char *path) {
    uint8_t head[54] = { 'B', 'M' };
    uint32_t row = (WIDTH * 3 + 3) & ~3u;
    put32(head + 2, 54 + row * HEIGHT); put32(head + 10, 54); put32(head + 14, 40); put32(head + 18, WIDTH); put32(head + 22, (uint32_t)-(int)HEIGHT); put32(head + 26, 24u << 16 | 1);
    FILE *file = fopen(path, "wb");
    if (!file) return;
    fwrite(head, 1, sizeof head, file);
    uint8_t *line = calloc(1, row);
    for (uint32_t y = 0; y < HEIGHT; y++) {
        const uint32_t *pixels = (const uint32_t *)(glass + y * ROW);
        for (uint32_t x = 0; x < WIDTH; x++) for (int color = 0; color < 3; color++) line[x * 3 + (uint32_t)color] = (uint8_t)(pixels[x] >> (color * 10 + 2));
        fwrite(line, 1, row, file);
    }
    free(line);
    fclose(file);
}

int main(int count, char **arguments) {
    int isLevel2 = 0, seconds = 20;
    const char *until = NULL, *screenshot = NULL, *after = "";
    if (count < 2) { fprintf(stderr, "m1 IMAGE ...\n"); return 2; }
    for (int index = 2; index < count; index++) {
        if (!strcmp(arguments[index], "--level2")) { isLevel2 = 1; continue; }
        if (index + 1 == count) return 2;
        const char *name = arguments[index], *value = arguments[++index];
        if (!strcmp(name, "--megabytes")) memoryBytes = strtoull(value, NULL, 10) << 20;
        else if (!strcmp(name, "--seconds")) seconds = atoi(value);
        else if (!strcmp(name, "--type")) typed = value;
        else if (!strcmp(name, "--after")) after = value;
        else if (!strcmp(name, "--until")) until = value;
        else if (!strcmp(name, "--screenshot")) screenshot = value;
    }
    FILE *file = fopen(arguments[1], "rb");
    struct stat information;
    if (!file || fstat(fileno(file), &information)) { perror(arguments[1]); return 2; }
    uint64_t imageBytes = (uint64_t)information.st_size, glassBytes = ((uint64_t)ROW * HEIGHT + PAGE - 1) & ~(PAGE - 1);
    memory = mmap(NULL, memoryBytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    glass = mmap(NULL, glassBytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (fread(memory + (IMAGE_ADDRESS - MEMORY_BASE), 1, imageBytes, file) != imageBytes) return 2;
    fclose(file);

    uint64_t argumentsAddress = (IMAGE_ADDRESS + imageBytes + PAGE - 1) & ~(PAGE - 1), glassAddress = MEMORY_BASE + memoryBytes + GLASS_OFFSET;
    uint64_t *boot = (uint64_t *)(memory + (argumentsAddress - MEMORY_BASE));
    uint64_t given[] = { 3 | 2 << 16, 0, MEMORY_BASE, memoryBytes, argumentsAddress + PAGE, glassAddress, 1, ROW, WIDTH, HEIGHT, 30 | 2 << 16 };
    memcpy(boot, given, sizeof given);

    hv_vm_config_t config = hv_vm_config_create();
    CHECK(hv_vm_config_set_ipa_size(config, 36));
    if (isLevel2) CHECK(hv_vm_config_set_el2_enabled(config, true));
    CHECK(hv_vm_create(config));
    CHECK(hv_vm_map(memory, MEMORY_BASE, memoryBytes, HV_MEMORY_READ | HV_MEMORY_WRITE | HV_MEMORY_EXEC));
    CHECK(hv_vm_map(glass, glassAddress, glassBytes, HV_MEMORY_READ | HV_MEMORY_WRITE));
    hv_vcpu_exit_t *end;
    CHECK(hv_vcpu_create(&processor, &end, NULL));
    CHECK(hv_vcpu_set_reg(processor, HV_REG_PC, IMAGE_ADDRESS + 2048));
    CHECK(hv_vcpu_set_reg(processor, HV_REG_X0, argumentsAddress));
    CHECK(hv_vcpu_set_reg(processor, HV_REG_CPSR, isLevel2 ? 0x3C9 : 0x3C5));
    memset(held, 0, sizeof held);
    pthread_t kicker;
    pthread_create(&kicker, NULL, kick, NULL);

    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    uint64_t limit = mach_absolute_time() + (uint64_t)seconds * 1000000000ull * base.denom / base.numer;
    int result = until ? 1 : 0;
    while (mach_absolute_time() < limit && !hasRestarted) {
        if (watchdogEnd && mach_absolute_time() >= watchdogEnd) { hasRestarted = 1; break; }
        said[saidLength] = 0;
        if (!isTyping && (!*after || strstr(said, after))) isTyping = 1;
        if (until && strstr(said, until)) { result = 0; break; }
        uint64_t timer = 0;
        CHECK(hv_vcpu_get_sys_reg(processor, HV_SYS_REG_CNTV_CTL_EL0, &timer));
        if ((timer & 7) == 5) CHECK(hv_vcpu_set_pending_interrupt(processor, HV_INTERRUPT_TYPE_FIQ, true));
        else CHECK(hv_vcpu_set_vtimer_mask(processor, false));
        if (lineIsUp()) CHECK(hv_vcpu_set_pending_interrupt(processor, HV_INTERRUPT_TYPE_IRQ, true));
        CHECK(hv_vcpu_run(processor));
        if (end->reason != HV_EXIT_REASON_EXCEPTION) continue;
        uint64_t syndrome = end->exception.syndrome;
        uint32_t class = syndrome >> 26 & 63;
        if (class == 0x24 && syndrome >> 24 & 1) {
            uint32_t number = syndrome >> 16 & 31;
            if (syndrome >> 6 & 1) writeRegister(end->exception.physical_address, (uint32_t)registerValue(number));
            else setRegister(number, readRegister(end->exception.physical_address));
            goOn();
        } else if (class == 0x24 && moveAndCount(end->exception.physical_address)) {
            goOn();
        } else if (class == 0x20 && isLevel2 && leaveOutOwnRegister()) {
        } else if (class == 0x01) { usleep(200); goOn(); }
        else if (class == 0x18) {
            uint32_t isRead = syndrome & 1;
            fprintf(stderr, "m1: %s s%llu_%llu_c%llu_c%llu_%llu, which is left out\n", isRead ? "reads" : "writes", syndrome >> 20 & 3, syndrome >> 14 & 7, syndrome >> 10 & 15, syndrome >> 1 & 15, syndrome >> 17 & 7);
            if (isRead) setRegister(syndrome >> 5 & 31, 0);
            goOn();
        } else {
            uint64_t place, state;
            hv_vcpu_get_reg(processor, HV_REG_PC, &place); hv_vcpu_get_reg(processor, HV_REG_CPSR, &state);
            fprintf(stderr, "m1: stopped by %llx at %llx, state %llx, address %llx, physical %llx\n", syndrome, place, state, end->exception.virtual_address, end->exception.physical_address);
            if (isLevel2) {
                uint64_t from, why, host;
                hv_vcpu_get_sys_reg(processor, HV_SYS_REG_ELR_EL2, &from); hv_vcpu_get_sys_reg(processor, HV_SYS_REG_ESR_EL2, &why); hv_vcpu_get_sys_reg(processor, HV_SYS_REG_HCR_EL2, &host);
                fprintf(stderr, "m1: level 2 was told %llx from %llx, its settings are %llx\n", why, from, host);
            }
            result = 3;
            break;
        }
    }
    uint64_t place, state;
    hv_vcpu_get_reg(processor, HV_REG_PC, &place); hv_vcpu_get_reg(processor, HV_REG_CPSR, &state);
    fprintf(stderr, "\nm1: at %llx, state %llx%s\n", place, state, hasRestarted ? ", restarted" : "");
    if (screenshot) saveScreenshot(screenshot);
    exit(result);
}
