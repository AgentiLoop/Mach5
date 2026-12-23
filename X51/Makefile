# X51 and the Mach5 boot ROM, built with LLVM: `make` in this directory, for the PowerPC, or
# `make PROCESSOR=Arm64`.
LLVM ?= /opt/homebrew/opt/llvm@18/bin
# What depends on the processor is in the folder of this name in Kernel, Library and BootROM.
PROCESSOR := PowerPC
ifeq ($(PROCESSOR),PowerPC)
BUILD := Build
CC := $(LLVM)/clang --target=powerpc-unknown-elf -mcpu=750
KERNEL_CODE := -msoft-float
LINK_FORMAT := elf32ppc
else ifeq ($(PROCESSOR),Arm64)
BUILD := Build/Arm64
CC := $(LLVM)/clang --target=aarch64-none-elf -mcpu=cortex-a76
KERNEL_CODE := -mgeneral-regs-only
LINK_FORMAT := aarch64elf
else
$(error PROCESSOR is PowerPC or Arm64)
endif
WARNINGS := -Wall -Wextra -Wno-unused-parameter
COMMON := -std=c11 -O2 -ffreestanding -nostdlibinc -fno-pic -fno-common -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections $(WARNINGS) -IShared -IStrata/include -ILibrary/include
KERNEL_FLAGS := $(COMMON) -IKernel -IKernel/$(PROCESSOR) $(KERNEL_CODE) -fno-builtin -fno-strict-aliasing -fno-omit-frame-pointer
PROGRAM_FLAGS := $(COMMON) -IToolkit -ILibrary/$(PROCESSOR) -fno-builtin -fno-strict-aliasing
LINK := $(LLVM)/ld.lld -m $(LINK_FORMAT) --gc-sections -z max-page-size=4096 -z noseparate-code

HEADERS := $(wildcard Shared/*.h Strata/include/*.h Kernel/*.h Kernel/$(PROCESSOR)/*.h Library/$(PROCESSOR)/*.h Library/include/*.h Library/include/sys/*.h Toolkit/*.h)
KERNEL_OBJECTS := $(BUILD)/Kernel/$(PROCESSOR)/Entry.o $(patsubst Kernel/%.c,$(BUILD)/Kernel/%.o,$(wildcard Kernel/*.c Kernel/$(PROCESSOR)/*.c)) $(BUILD)/Kernel/Strata.o
LIBRARY_OBJECTS := $(BUILD)/Library/$(PROCESSOR)/Start.o $(patsubst Library/%.c,$(BUILD)/Library/%.o,$(wildcard Library/*.c))
TOOLKIT_OBJECTS := $(patsubst Toolkit/%.c,$(BUILD)/Toolkit/%.o,$(wildcard Toolkit/*.c))
FONTS := $(addprefix $(BUILD)/Fonts/,Meridian MeridianSmall MeridianBold Meridian2x MeridianSmall2x MeridianBold2x MeridianFine MeridianFine2x MeridianMiddle MeridianMiddle2x)
APPS := $(patsubst Apps/%.c,$(BUILD)/Apps/%,$(wildcard Apps/*.c))
PROGRAMS := $(patsubst Programs/%.c,$(BUILD)/Programs/%,$(wildcard Programs/*.c))

all: $(BUILD)/BootROM.bin $(BUILD)/Kernel.elf $(PROGRAMS) $(APPS) $(FONTS) $(BUILD)/Icons/Program

# Drawn by a tool that runs on this Mac.
$(BUILD)/buildfont: Tools/buildfont.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/buildicons: Tools/buildicons.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/Icons/Program: $(BUILD)/buildicons
	@rm -rf $(@D) && mkdir -p $(@D)
	$< $(@D)
$(BUILD)/Fonts/Meridian: FONT_SHAPE := 1 1.7 1
$(BUILD)/Fonts/Meridian2x: FONT_SHAPE := 1 1.7 2
$(BUILD)/Fonts/MeridianSmall: FONT_SHAPE := 0.8 1.4 1
$(BUILD)/Fonts/MeridianSmall2x: FONT_SHAPE := 0.8 1.4 2
$(BUILD)/Fonts/MeridianFine: FONT_SHAPE := 0.64 1.15 1
$(BUILD)/Fonts/MeridianFine2x: FONT_SHAPE := 0.64 1.15 2
$(BUILD)/Fonts/MeridianMiddle: FONT_SHAPE := 0.72 1.3 1
$(BUILD)/Fonts/MeridianMiddle2x: FONT_SHAPE := 0.72 1.3 2
$(BUILD)/Fonts/MeridianBold: FONT_SHAPE := 0.8 2.0 1
$(BUILD)/Fonts/MeridianBold2x: FONT_SHAPE := 0.8 2.0 2
$(BUILD)/Fonts/%: $(BUILD)/buildfont
	@mkdir -p $(@D)
	$< $@ $(FONT_SHAPE)

$(BUILD)/BootROM.elf: $(BUILD)/BootROM/$(PROCESSOR)/Reset.o $(BUILD)/BootROM/Boot.o BootROM/$(PROCESSOR)/BootROM.ld
	$(LINK) -T BootROM/$(PROCESSOR)/BootROM.ld -o $@ $(filter %.o,$^)
$(BUILD)/BootROM.bin: $(BUILD)/BootROM.elf
	$(LLVM)/llvm-objcopy -O binary --remove-section=.bss --pad-to=0x100000000 $< $@
	@test $$(stat -f %z $@) -eq 1048576 || (echo "the boot ROM is not 1 MiB"; rm $@; false)
$(BUILD)/BootROM/%.o: BootROM/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/BootROM/%.o: BootROM/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@

$(BUILD)/Kernel.elf: $(KERNEL_OBJECTS) Kernel/$(PROCESSOR)/Kernel.ld
	$(LINK) -T Kernel/$(PROCESSOR)/Kernel.ld -o $@ $(KERNEL_OBJECTS)
$(BUILD)/Kernel/%.o: Kernel/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/Kernel/%.o: Kernel/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@
$(BUILD)/Kernel/Strata.o: Strata/Strata.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@

# What a program does not use of the library and toolkit is left out by the linker.
$(BUILD)/Programs/% $(BUILD)/Apps/%: LINK_PROGRAM = $(LINK) -T Library/Program.ld -o $@ $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) $<
$(BUILD)/Programs/%: $(BUILD)/Programs/%.o $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK_PROGRAM)
$(BUILD)/Apps/%: $(BUILD)/Apps/%.o $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK_PROGRAM)
$(BUILD)/Apps/%.o: Apps/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Toolkit/%.o: Toolkit/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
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
