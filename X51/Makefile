# X51 and the Mach5 boot ROM, built with LLVM's PowerPC compiler: `make` in this directory.
LLVM ?= /opt/homebrew/opt/llvm@18/bin
BUILD := Build
CC := $(LLVM)/clang --target=powerpc-unknown-elf -mcpu=750
WARNINGS := -Wall -Wextra -Wno-unused-parameter
COMMON := -std=c11 -O2 -ffreestanding -nostdlibinc -fno-pic -fno-common -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections $(WARNINGS) -IShared -IStrata/include -ILibrary/include
KERNEL_FLAGS := $(COMMON) -msoft-float -fno-builtin -fno-strict-aliasing -fno-omit-frame-pointer
PROGRAM_FLAGS := $(COMMON) -fno-builtin -fno-strict-aliasing
LINK := $(LLVM)/ld.lld -m elf32ppc --gc-sections -z max-page-size=4096 -z noseparate-code

HEADERS := $(wildcard Shared/*.h Strata/include/*.h Kernel/*.h Library/include/*.h Library/include/sys/*.h)
KERNEL_OBJECTS := $(BUILD)/Kernel/Entry.o $(patsubst Kernel/%.c,$(BUILD)/Kernel/%.o,$(wildcard Kernel/*.c)) $(BUILD)/Kernel/Strata.o
LIBRARY_OBJECTS := $(BUILD)/Library/Start.o $(patsubst Library/%.c,$(BUILD)/Library/%.o,$(wildcard Library/*.c))
PROGRAMS := $(patsubst Programs/%.c,$(BUILD)/Programs/%,$(wildcard Programs/*.c))

all: $(BUILD)/BootROM.bin $(BUILD)/Kernel.elf $(PROGRAMS) $(BUILD)/Fonts/Meridian

# Drawn by a tool that runs on this Mac.
$(BUILD)/buildfont: Tools/buildfont.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/Fonts/Meridian: $(BUILD)/buildfont
	@mkdir -p $(@D)
	$< $@

$(BUILD)/BootROM.elf: $(BUILD)/BootROM/Reset.o $(BUILD)/BootROM/Boot.o BootROM/BootROM.ld
	$(LINK) -T BootROM/BootROM.ld -o $@ $(filter %.o,$^)
$(BUILD)/BootROM.bin: $(BUILD)/BootROM.elf
	$(LLVM)/llvm-objcopy -O binary --remove-section=.bss --pad-to=0x100000000 $< $@
	@test $$(stat -f %z $@) -eq 1048576 || (echo "the boot ROM is not 1 MiB"; rm $@; false)
$(BUILD)/BootROM/%.o: BootROM/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/BootROM/%.o: BootROM/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@

$(BUILD)/Kernel.elf: $(KERNEL_OBJECTS) Kernel/Kernel.ld
	$(LINK) -T Kernel/Kernel.ld -o $@ $(KERNEL_OBJECTS)
$(BUILD)/Kernel/%.o: Kernel/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/Kernel/%.o: Kernel/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@
$(BUILD)/Kernel/Strata.o: Strata/Strata.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@

$(BUILD)/Programs/%: $(BUILD)/Programs/%.o $(LIBRARY_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(LIBRARY_OBJECTS) $<
$(BUILD)/Programs/%.o: Programs/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Library/%.o: Library/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/Library/%.o: Library/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
.SECONDARY:
