# X51 and the Mach5 boot ROM, built with LLVM: `make` in this directory, for the PowerPC, or
# `make PROCESSOR=Arm64`. `make PROCESSOR=Arm64 BOARD=RaspberryPi5 kernel` makes a kernel for
# that computer (RaspberryPi4 for the one QEMU has, UsbBench to test the USB driver there, AppleM1 for a Mac); the programs are the same on all Arm64 ones.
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
CC := $(LLVM)/clang --target=aarch64-none-elf -march=armv8-a+crc -mtune=cortex-a76
KERNEL_CODE := -mgeneral-regs-only
LINK_FORMAT := aarch64elf
else
$(error PROCESSOR is PowerPC or Arm64)
endif
BOARD := Mach5
RASTER := ../Sources/Mach5Raster
ifeq ($(BOARD),Mach5)
KERNEL_BUILD := $(BUILD)/Kernel
KERNEL_LINK := --defsym=IMAGE_START=0
BOARD_FLAGS := -DMESSAGE_FONT='"$(BUILD)/Fonts/Meridian"'
BOARD_FOLDER := Mach5
else ifeq ($(BOARD),AppleM1)
# Its drawing, its messages on the display and what it does with USB devices are the Raspberry Pi's.
KERNEL_BUILD := $(BUILD)/$(BOARD)/Kernel
KERNEL_LINK := --defsym=IMAGE_START=0x820000000
BOARD_FLAGS := -DAPPLE_SILICON -IKernel/RaspberryPi -I$(RASTER)/include -IControllers/include -DMESSAGE_FONT='"$(BUILD)/Fonts/Meridian"'
BOARD_OBJECTS := $(KERNEL_BUILD)/Mach5Raster.o $(KERNEL_BUILD)/Pads.o $(addprefix $(KERNEL_BUILD)/RaspberryPi/,Display.o Helpers.o Messages.o Font.o Usb.o UsbXhci.o Keyboard.o Mouse.o Controllers.o Radio.o)
BOARD_FOLDER := AppleSilicon
$(KERNEL_BUILD)/RaspberryPi/Font.o: $(BUILD)/Fonts/Meridian
$(KERNEL_BUILD)/AppleSilicon/BootLogo.o: BOARD_FLAGS += -DBOOT_LOGO='"$(BUILD)/BootLogo"'
$(KERNEL_BUILD)/AppleSilicon/BootLogo.o: $(BUILD)/BootLogo
$(BOARD_OBJECTS): $(wildcard Kernel/RaspberryPi/*.h)
else
KERNEL_BUILD := $(BUILD)/$(BOARD)/Kernel
KERNEL_LINK := --defsym=IMAGE_START=0x200000
BOARD_FLAGS := -DRASPBERRY_PI=$(if $(filter UsbBench,$(BOARD)),0,$(patsubst RaspberryPi%,%,$(BOARD:%Radio=%))) $(if $(filter %Radio,$(BOARD)),-DHAS_RADIO) -I$(RASTER)/include -IControllers/include -DMESSAGE_FONT='"$(BUILD)/Fonts/Meridian"'
BOARD_OBJECTS := $(KERNEL_BUILD)/Mach5Raster.o $(KERNEL_BUILD)/Pads.o
BOARD_FOLDER := RaspberryPi
endif
WARNINGS := -Wall -Wextra -Wno-unused-parameter
COMMON := -std=c11 -O2 -ffreestanding -nostdlibinc -fno-pic -fno-common -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections $(WARNINGS) -IShared -IStrata/include -ILibrary/include -IArchive
KERNEL_FLAGS := $(COMMON) -IKernel -IKernel/$(PROCESSOR) -IKernel/$(BOARD_FOLDER) $(BOARD_FLAGS) $(KERNEL_CODE) -fno-builtin -fno-strict-aliasing -fno-omit-frame-pointer
PROGRAM_FLAGS := $(COMMON) -IToolkit -ISpace/include -IFacet3D/include -ILibrary/$(PROCESSOR) -fno-builtin -fno-strict-aliasing
LINK := $(LLVM)/ld.lld -m $(LINK_FORMAT) --gc-sections -z max-page-size=4096 -z noseparate-code

HEADERS := $(wildcard Shared/*.h Controllers/include/*.h Strata/include/*.h Kernel/*.h Kernel/$(PROCESSOR)/*.h Kernel/$(BOARD_FOLDER)/*.h Library/$(PROCESSOR)/*.h Library/*.h Library/include/*.h Library/include/sys/*.h Archive/*.h Toolkit/*.h Space/*.h Space/include/*.h Space/include/GLES3/*.h Space/include/GL/*.h)
KERNEL_SOURCES := $(wildcard Kernel/*.c Kernel/$(PROCESSOR)/*.[cS] Kernel/$(BOARD_FOLDER)/*.[cS] Kernel/$(BOARD_FOLDER)/$(PROCESSOR)/*.[cS])
KERNEL_OBJECTS := $(patsubst Kernel/%,$(KERNEL_BUILD)/%.o,$(basename $(KERNEL_SOURCES))) $(KERNEL_BUILD)/Strata.o $(KERNEL_BUILD)/Versions.o $(BOARD_OBJECTS)
LIBRARY_OBJECTS := $(BUILD)/Library/$(PROCESSOR)/Start.o $(patsubst Library/%.c,$(BUILD)/Library/%.o,$(wildcard Library/*.c)) $(patsubst Archive/%.c,$(BUILD)/Archive/%.o,$(wildcard Archive/*.c))
TOOLKIT_OBJECTS := $(patsubst Toolkit/%.c,$(BUILD)/Toolkit/%.o,$(wildcard Toolkit/*.c))
# Drawing in space for programs (Space/include): the parts of the web pages' WebGL in one object, of which only the functions
# in those headers can be seen, so that no program's own names are in the way.
SPACE_OBJECTS := $(addprefix $(BUILD)/Web/,AgxCard.o AgxCode.o AgxList.o AgxTexture.o CardHost.o FacetShader.o Gl.o GlCard.o GlCompute.o GlDraw.o GlPacked.o GpuCard.o GpuCode.o GpuTexture.o Shader.o ShaderRun.o Text.o Together.o) $(patsubst Space/%.c,$(BUILD)/Space/%.o,$(wildcard Space/*.c))
TOOLKIT_OBJECTS += $(BUILD)/Toolkit/Space.o
# The same for Facet3D, which has nothing of OpenGL.
FACET3D_OBJECTS := $(BUILD)/Facet3D/Facet3D.o $(addprefix $(BUILD)/Web/,AgxCard.o AgxCode.o AgxList.o AgxTexture.o CardHost.o FacetShader.o GpuCard.o GpuCode.o GpuTexture.o Shader.o ShaderRun.o Text.o)
TOOLKIT_OBJECTS += $(BUILD)/Toolkit/Facet3D.o
FONTS := $(addprefix $(BUILD)/Fonts/,Meridian MeridianSmall MeridianBold Meridian2x MeridianSmall2x MeridianBold2x MeridianTiny MeridianTiny2x MeridianFine MeridianFine2x MeridianMiddle MeridianMiddle2x)
APPS := $(patsubst Apps/%.c,$(BUILD)/Apps/%,$(wildcard Apps/*.c))
PROGRAMS := $(patsubst Programs/%.c,$(BUILD)/Programs/%,$(wildcard Programs/*.c))

ifeq ($(PROCESSOR),Arm64)
# X51's own C compiler: as a program of X51, with the headers and the library it needs there, and
# as one for this Mac, which makes the same programs.
COMPILER_SOURCES := $(wildcard Compiler/*.c)
COMPILER_FOLDER := $(BUILD)/Compiler
COMPILER := $(BUILD)/Programs/cc $(BUILD)/cc $(COMPILER_FOLDER)/Headers $(COMPILER_FOLDER)/Library
DRIVERS := $(patsubst Drivers/%.c,$(BUILD)/Drivers/%.driver,$(wildcard Drivers/*.c))
endif

# X51's own web pages, for the Browser.
WEB_OBJECTS := $(patsubst Web/%.c,$(BUILD)/Web/%.o,$(wildcard Web/*.c))
# QuickJS, which runs their scripts, unchanged (MIT; Web/QuickJS/LICENSE). __DJGPP is how it calls
# a small system: one without threads. Its clocks and random numbers come from Web/Machine.c.
SCRIPT_OBJECTS := $(patsubst Web/%.c,$(BUILD)/Web/%.o,$(wildcard Web/QuickJS/*.c))
# libopus 1.5.2, which reads their sounds: the files a decoder needs, unchanged (BSD; Web/Opus/LICENSE).
OPUS_OBJECTS := $(patsubst Web/%.c,$(BUILD)/Web/%.o,$(wildcard Web/Opus/*/*.c))
OPUS_FLAGS := -w -fno-builtin -fno-strict-aliasing -DOPUS_BUILD -DVAR_ARRAYS -DDISABLE_DEBUG_FLOAT -IWeb/Opus/include -IWeb/Opus/celt -IWeb/Opus/silk -IWeb/Opus/src
SCRIPT_FLAGS := $(COMMON) -w -fno-builtin -fno-strict-aliasing -fwrapv -funsigned-char -DNDEBUG -D__DJGPP -DQJS_DISABLE_OS_CLOCK -Dalloca=__builtin_alloca

all: $(BUILD)/Programs/webpage $(COMPILER) $(DRIVERS) $(BUILD)/BootROM.bin $(BUILD)/Kernel.elf $(PROGRAMS) $(APPS) $(FONTS) $(BUILD)/Dreamcast/Demo.bin $(BUILD)/Icons/Program $(BUILD)/Sounds/BeepPing.snd $(BUILD)/Certificates/Roots

# Drawn by a tool that runs on this Mac.
$(BUILD)/buildfont: Tools/buildfont.c Web/Meridian.h
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/buildicons: Tools/buildicons.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/buildemblem: Tools/buildemblem.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -framework ImageIO -framework CoreGraphics -framework CoreFoundation -o $@
$(BUILD)/Icons/Program: $(BUILD)/buildicons $(BUILD)/buildemblem
	@rm -rf $(@D) && mkdir -p $(@D)
	$(BUILD)/buildemblem $(@D)/X51 64 47
	$(BUILD)/buildemblem $(@D)/X512x 128 47
	cp $(@D)/X51 $(@D)/Files && cp $(@D)/X512x $(@D)/Files2x
	$< $(@D)
$(BUILD)/BootLogo: $(BUILD)/buildemblem
	$< $@ 384 20 named
# The Mac app's icon, in every size the Mac shows it.
$(BUILD)/Mach5.icns: $(BUILD)/buildemblem
	@rm -rf $(BUILD)/Mach5.iconset && mkdir -p $(BUILD)/Mach5.iconset
	for size in 16 32 128 256 512; do $< $(BUILD)/Mach5.iconset/icon_$${size}x$$size.png $$size 98 && \
	    $< $(BUILD)/Mach5.iconset/icon_$${size}x$$size@2x.png $$((size * 2)) 98 || exit 1; done
	/usr/bin/iconutil -c icns $(BUILD)/Mach5.iconset -o $@
$(BUILD)/buildsounds: Tools/buildsounds.c
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -Wall -Wextra $< -o $@
$(BUILD)/Sounds/BeepPing.snd: $(BUILD)/buildsounds
	@rm -rf $(@D) && mkdir -p $(@D)
	$< $(@D)
# Whom X51 trusts to say who a server is: whom this Mac trusts. Certificates in their binary form, one after another.
$(BUILD)/Certificates/Roots: /System/Library/Keychains/SystemRootCertificates.keychain
	@mkdir -p $(@D)
	/usr/bin/security find-certificate -a -p $< | sed -e '/-----BEGIN/d' -e 's/-----END.*/./' | while IFS= read -r line; do \
	    if [ "$$line" = . ]; then printf '%s' "$$text" | base64 -D; text=; else text="$$text$$line"; fi; done > $@
	@test -s $@
$(BUILD)/Fonts/Meridian: FONT_SHAPE := 1 1.7 1
$(BUILD)/Fonts/Meridian2x: FONT_SHAPE := 1 1.7 2
$(BUILD)/Fonts/MeridianSmall: FONT_SHAPE := 0.8 1.4 1
$(BUILD)/Fonts/MeridianSmall2x: FONT_SHAPE := 0.8 1.4 2
$(BUILD)/Fonts/MeridianTiny: FONT_SHAPE := 0.5 0.95 1
$(BUILD)/Fonts/MeridianTiny2x: FONT_SHAPE := 0.5 0.95 2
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

kernel: $(KERNEL_BUILD).img
$(KERNEL_BUILD).img: $(KERNEL_BUILD).elf
	$(LLVM)/llvm-objcopy -O binary $< $@
$(KERNEL_BUILD).elf: $(KERNEL_OBJECTS) Kernel/$(PROCESSOR)/Kernel.ld
	$(LINK) $(KERNEL_LINK) -T Kernel/$(PROCESSOR)/Kernel.ld -o $@ $(KERNEL_OBJECTS)
$(KERNEL_BUILD)/%.o: Kernel/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -IKernel/$(BOARD_FOLDER) $(BOARD_FLAGS) -c $< -o $@
$(KERNEL_BUILD)/%.o: Kernel/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@
$(KERNEL_BUILD)/$(BOARD_FOLDER)/Font.o: $(BUILD)/Fonts/Meridian
# Prism's drawing, for a kernel that has to do it itself. The only part with floating point.
$(KERNEL_BUILD)/Pads.o: Controllers/Pads.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@
$(KERNEL_BUILD)/Mach5Raster.o: $(RASTER)/Mach5Raster.c $(RASTER)/include/Mach5Raster.h
	@mkdir -p $(@D)
	$(CC) $(COMMON) -O3 -fno-math-errno -fno-strict-aliasing -I$(RASTER)/include -c $< -o $@
$(KERNEL_BUILD)/Strata.o $(KERNEL_BUILD)/Versions.o: $(KERNEL_BUILD)/%.o: Strata/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(KERNEL_FLAGS) -c $< -o $@

# What a program does not use of the library and toolkit is left out by the linker.
$(BUILD)/Programs/% $(BUILD)/Apps/%: LINK_PROGRAM = $(LINK) -T Library/Program.ld -o $@ $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) $<
$(BUILD)/Programs/%: $(BUILD)/Programs/%.o $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK_PROGRAM)
# The agent has its parts in a folder of its own.
AGENT_OBJECTS := $(patsubst Agent/%.c,$(BUILD)/Agent/%.o,$(wildcard Agent/*.c))
$(BUILD)/Agent/%.o: Agent/%.c $(wildcard Agent/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Programs/agent.o: PROGRAM_FLAGS += -IAgent
$(BUILD)/Programs/agent.o: $(wildcard Agent/*.h)
$(BUILD)/Programs/agent: $(BUILD)/Programs/agent.o $(AGENT_OBJECTS) $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
# VCS is an original Atari 2600 implementation, separate from the arcade boards.
$(BUILD)/VCS/VCS.o: VCS/VCS.c VCS/VCS.h $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Apps/VCS.o: VCS/VCS.h
$(BUILD)/Apps/VCS: $(BUILD)/Apps/VCS.o $(BUILD)/VCS/VCS.o $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
# Arcade has its boards in a folder of its own.
ARCADE_OBJECTS := $(patsubst Arcade/%.c,$(BUILD)/Arcade/%.o,$(wildcard Arcade/*.c))
$(BUILD)/Arcade/%.o: Arcade/%.c $(wildcard Arcade/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Apps/Arcade.o: PROGRAM_FLAGS += -IArcade
$(BUILD)/Apps/Arcade.o: $(wildcard Arcade/*.h)
$(BUILD)/Apps/Arcade: $(BUILD)/Apps/Arcade.o $(ARCADE_OBJECTS) $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
# So has Dcast the Dreamcast, whose graphics are drawn by Facet3D.
DREAMCAST_OBJECTS := $(patsubst Dreamcast/%.c,$(BUILD)/Dreamcast/%.o,$(wildcard Dreamcast/*.c))
$(BUILD)/Dreamcast/%.o: Dreamcast/%.c $(wildcard Dreamcast/*.h) Facet3D/include/Facet3D.h $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
# What it has to show without any files.
$(BUILD)/Dreamcast/Demo.bin: Dreamcast/Demo.s Tools/assemblesh4.py
	@mkdir -p $(@D)
	python3 Tools/assemblesh4.py $< -o $@
$(BUILD)/Apps/Dcast.o: PROGRAM_FLAGS += -IDreamcast
$(BUILD)/Apps/Dcast.o: $(wildcard Dreamcast/*.h)
$(BUILD)/Apps/Dcast: $(BUILD)/Apps/Dcast.o $(DREAMCAST_OBJECTS) $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
# And PS2 the PlayStation 2, likewise.
PS2_OBJECTS := $(patsubst PS2/%.c,$(BUILD)/PS2/%.o,$(wildcard PS2/*.c))
$(BUILD)/PS2/%.o: PS2/%.c $(wildcard PS2/*.h) Facet3D/include/Facet3D.h $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Apps/PS2.o: PROGRAM_FLAGS += -IPS2
$(BUILD)/Apps/PS2.o: $(wildcard PS2/*.h)
$(BUILD)/Apps/PS2: $(BUILD)/Apps/PS2.o $(PS2_OBJECTS) $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
$(BUILD)/Programs/webpage: $(WEB_OBJECTS) $(SCRIPT_OBJECTS) $(OPUS_OBJECTS) $(LIBRARY_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
$(BUILD)/Programs/js: $(BUILD)/Programs/js.o $(BUILD)/Web/Machine.o $(SCRIPT_OBJECTS) $(LIBRARY_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
$(BUILD)/Web/QuickJS/%.o: Web/QuickJS/%.c $(wildcard Web/QuickJS/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(SCRIPT_FLAGS) -c $< -o $@
# For Arm64 busy scripts become machine code: Tools/addjit.py makes a copy of quickjs.c with that in it. `make JIT=0`: without.
# If QuickJS is another than before, that takes some minutes: it finds out what still fits (Tools/learnjit.py) and notes it in
# Web/Jit/Known. Should the copy not compile all the same, scripts run without the JIT, not X51 without scripts.
JIT := 1
ifeq ($(PROCESSOR)$(JIT),Arm641)
$(BUILD)/Web/Jit/quickjs.c: Web/QuickJS/quickjs.c Web/QuickJS/quickjs-opcode.h Tools/addjit.py $(wildcard Web/Jit/*)
	Tools/addjit.py Web/QuickJS $(@D)
$(BUILD)/Web/QuickJS/quickjs.o: $(BUILD)/Web/Jit/quickjs.c $(wildcard Web/QuickJS/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(SCRIPT_FLAGS) -IWeb/QuickJS -IWeb/Jit -I$(BUILD)/Web/Jit -c $< -o $@ || \
	    { echo "addjit: the copy with the JIT cannot be compiled; scripts run without it" >&2; $(CC) $(SCRIPT_FLAGS) -c Web/QuickJS/quickjs.c -o $@; }
endif
$(BUILD)/Web/Opus/%.o: Web/Opus/%.c $(wildcard Web/Opus/*/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(COMMON) $(OPUS_FLAGS) -c $< -o $@
# What pages find besides the language, written in it.
Web/PageScript.h: Web/Page.js Tools/buildscript.sh
	Tools/buildscript.sh $< $@
# And what QuickJS makes of that, so that no page waits for it. It has the byte order of this Mac: the PowerPC reads the text.
ifeq ($(PROCESSOR),Arm64)
$(BUILD)/buildpagecode: Tools/buildpagecode.c $(wildcard Web/QuickJS/*.[ch])
	@mkdir -p $(@D)
	/usr/bin/clang -O2 -w -DNDEBUG -D_GNU_SOURCE -fwrapv -funsigned-char $(filter %.c,$^) -o $@
$(BUILD)/Web/PageCode.h: Web/Page.js $(BUILD)/buildpagecode
	@mkdir -p $(@D)
	$(BUILD)/buildpagecode $< $@
$(BUILD)/Web/Script.o: PROGRAM_FLAGS += -DHAS_PAGE_CODE -I$(BUILD)/Web
$(BUILD)/Web/Script.o: $(BUILD)/Web/PageCode.h
endif
$(BUILD)/Web/%.o: Web/%.c Web/PageScript.h $(wildcard Web/*.h Web/include/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -IWeb/include -c $< -o $@
$(BUILD)/Apps/%: $(BUILD)/Apps/%.o $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS) Library/Program.ld
	$(LINK_PROGRAM)
$(BUILD)/Apps/%.o: Apps/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Apps/StrataSphere.o: Apps/Browser.c
$(BUILD)/Space/%.o: Space/%.c $(wildcard Web/*.h Web/include/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -IWeb -IWeb/include -c $< -o $@
$(BUILD)/Facet3D/%.o: Facet3D/%.c Facet3D/include/Facet3D.h $(wildcard Web/*.h Web/include/*.h) $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -IFacet3D/include -IWeb -IWeb/include -c $< -o $@
$(BUILD)/Toolkit/Facet3D.o: $(FACET3D_OBJECTS)
	@mkdir -p $(@D)
	grep -oE '\bf3[A-Z][A-Za-z0-9]*\(' Facet3D/include/Facet3D.h | tr -d '(' | sort -u > $(BUILD)/Facet3D/Names
	$(LLVM)/ld.lld -m $(LINK_FORMAT) -r -o $(BUILD)/Facet3D/All.o $(FACET3D_OBJECTS)
	$(LLVM)/llvm-objcopy --keep-global-symbols=$(BUILD)/Facet3D/Names $(BUILD)/Facet3D/All.o $@
$(BUILD)/Toolkit/Space.o: $(SPACE_OBJECTS)
	@mkdir -p $(@D)
	cat Space/include/Space.h Space/include/GLES3/*.h Space/include/GL/*.h | grep -v '^//' | grep -oE '(glu?[A-Z]|create|use|size|show|release)[A-Za-z0-9_]*\(' | tr -d '(' | sort -u > $(BUILD)/Space/Names
	$(LLVM)/ld.lld -m $(LINK_FORMAT) -r -o $(BUILD)/Space/All.o $(SPACE_OBJECTS)
	$(LLVM)/llvm-objcopy --keep-global-symbols=$(BUILD)/Space/Names $(BUILD)/Space/All.o $@
$(BUILD)/Toolkit/%.o: Toolkit/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Programs/%.o: Programs/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Archive/%.o: Archive/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Library/%.o: Library/%.S $(HEADERS)
	@mkdir -p $(@D)
	$(CC) -IShared -c $< -o $@
$(BUILD)/Library/%.o: Library/%.c $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@

$(BUILD)/cc: $(COMPILER_SOURCES) Compiler/Compiler.h Shared/DriverKernel.h
	@mkdir -p $(@D)
	/usr/bin/clang -std=c11 -O2 -Wall -Wextra -iquote Shared -DCOMPILER_FOLDER='"$(CURDIR)/$(COMPILER_FOLDER)"' $(COMPILER_SOURCES) -o $@
$(BUILD)/CompilerObjects/%.o: Compiler/%.c Compiler/Compiler.h $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_FLAGS) -c $< -o $@
$(BUILD)/Programs/cc: $(patsubst Compiler/%.c,$(BUILD)/CompilerObjects/%.o,$(COMPILER_SOURCES)) $(LIBRARY_OBJECTS) Library/Program.ld
	$(LINK) -T Library/Program.ld -o $@ $(filter %.o,$^)
$(BUILD)/Compiler/Headers: $(wildcard Compiler/include/*.h Facet3D/include/*.h) $(HEADERS)
	@rm -rf $@ && mkdir -p $@
	cp -R Compiler/include/ Library/include/ Shared/X51System.h Shared/X51Controllers.h Shared/Driver.h Shared/DriverKernel.h Shared/Gpu.h Strata/include/X51Errors.h Archive/*.h Toolkit/*.h Space/include/ Facet3D/include/ $@/
# Drivers that are loaded when X51 starts, made by its own compiler.
$(BUILD)/Drivers/%.driver: Drivers/%.c Drivers/Temperature.h $(BUILD)/cc $(BUILD)/Compiler/Headers
	@mkdir -p $(@D)
	$(BUILD)/cc -driver -o $@ $<
$(BUILD)/Compiler/Library: $(LIBRARY_OBJECTS) $(TOOLKIT_OBJECTS)
	@rm -rf $@ && mkdir -p $@
	for object in $(LIBRARY_OBJECTS); do cp $$object $@/Library$$(basename $$object); done
	for object in $(TOOLKIT_OBJECTS); do cp $$object $@/Toolkit$$(basename $$object); done

# The same C program from clang and from cc (Tests/Mach5CoreTests/CompilerTests.swift).
$(BUILD)/Tests/language-clang: ../Tests/Compiler/language.c $(LIBRARY_OBJECTS) $(BUILD)/Compiler/Headers Library/Program.ld
	@mkdir -p $(@D)
	$(CC) -std=gnu11 -O1 -ffreestanding -nostdlibinc -fno-builtin -fwrapv -w -I$(BUILD)/Compiler/Headers -c $< -o $@.o
	$(LINK) -T Library/Program.ld -o $@ $(LIBRARY_OBJECTS) $@.o
$(BUILD)/Tests/language-cc: ../Tests/Compiler/language.c $(BUILD)/cc $(COMPILER_FOLDER)/Library $(COMPILER_FOLDER)/Headers
	@mkdir -p $(@D)
	$(BUILD)/cc -o $@ $<

clean:
	rm -rf $(BUILD)

.PHONY: all kernel clean
.SECONDARY:
