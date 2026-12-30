#!/bin/zsh
# The Dreamcast's parts, on this Mac: Tests/dreamcast.sh [HOW MANY random instructions [SEED]]
set -euo pipefail
cd ${0:A:h:h}
work=$(mktemp -d)
trap 'rm -rf $work' EXIT
sed -n '/^#define IN_RAM/,/^\/\/ Does the next one; with a jump/p' X51/Web/Jit/Sh4.h > $work/Known.h
# The Dreamcast's memory is there four times, one behind the other; the page only knows the first.
sed -i '' 's/^#define IN_RAM.*/#define IN_RAM(a) (((a) \& 0x1C000000u) == 0x0C000000u \&\& (a) < 0xE0000000u)/' $work/Known.h
grep -q '0x1C000000u' $work/Known.h
clang -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Werror -fsanitize=address,undefined -c -IX51/Dreamcast -o $work/Sh4.o X51/Dreamcast/Sh4.c
clang -std=gnu11 -O2 -g -w -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/sh4 Tests/Dreamcast/sh4.c X51/Dreamcast/Sh4Code.c $work/Sh4.o
$work/sh4 ${1:-100000} ${2:-1}
python3 X51/Tools/assemblesh4.py Tests/Dreamcast/first.s first > $work/First.h
python3 X51/Tools/assemblesh4.py X51/Dreamcast/Demo.s demo > $work/Demo.h
clang -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough -Werror -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/board Tests/Dreamcast/board.c X51/Dreamcast/{Aica,Arm7,Disc,Rom,Dreamcast,Sh4Code}.c $work/Sh4.o
$work/board
# The sound chip, with programs for the ARM7 beside it that LLVM makes.
llvm=/opt/homebrew/opt/llvm@18/bin
for name in armcode:armCode.c armtimer:armTimer.s; do
    $llvm/clang --target=armv4-none-eabi -march=armv4 -marm -O2 -fPIC -ffreestanding -fno-builtin -Wno-unused-command-line-argument -c -o $work/arm.o Tests/Dreamcast/${name%%:*}.${name##*.}
    $llvm/llvm-objcopy -O binary -j .text $work/arm.o $work/arm.bin
    python3 -c "import sys; print('static const unsigned char', sys.argv[2] + '[] = {', ', '.join(map(str, open(sys.argv[1], 'rb').read())), '};')" $work/arm.bin ${${name#*:}%.*} >> $work/ArmCode.h
done
clang -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough -Werror -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/aica Tests/Dreamcast/aica.c X51/Dreamcast/{Aica,Arm7}.c
$work/aica
# Discs: one is made of a folder, as three kinds of files.
python3 X51/Tools/assemblesh4.py Tests/Dreamcast/disc.s -o $work/program.bin
python3 X51/Tools/assemblesh4.py Tests/Dreamcast/disc.s program > $work/Program.h
mkdir $work/files
python3 - $work <<'END'
import sys
folder = sys.argv[1] + "/files/"
head = bytearray(b" " * 256 + bytes(32512)); head[0:16] = b"SEGA SEGAKATANA "; head[64:80] = b"MK-51035  V1.004"; head[96:109] = b"1ST_READ.BIN "
open(folder + "IP.BIN", "wb").write(head)
open(folder + "1ST_READ.BIN", "wb").write(open(sys.argv[1] + "/program.bin", "rb").read())
open(folder + "BIG.DAT", "wb").write(bytes((i * 7 + (i >> 8) * 13) & 255 for i in range(70000)))
for i in range(80): open(f"{folder}FILE{i:02}.TXT", "w").write(f"FILE{i:02}")
END
python3 Tests/Dreamcast/makedisc.py $work/files $work/short.gdi
python3 Tests/Dreamcast/makedisc.py $work/files $work/long.gdi 2352
printf 'REM SINGLE-DENSITY AREA\nFILE "long-1.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\nFILE "long-2.raw" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\nREM HIGH-DENSITY AREA\nFILE "long-3.bin" BINARY\n  TRACK 03 MODE1/2352\n    INDEX 01 00:00:00\n' > $work/long.cue
clang -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough -Werror -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/disc Tests/Dreamcast/disc.c X51/Dreamcast/{Aica,Arm7,Disc,Rom,Dreamcast,Sh4Code}.c $work/Sh4.o
$work/disc $work
clang -std=gnu11 -O2 -g -w -IX51/Dreamcast -o $work/code Tests/Dreamcast/code.c X51/Dreamcast/Sh4.c X51/Dreamcast/Sh4Code.c
$work/code 5000 ${2:-1}
# The graphics chip by Facet3D, in X51 on an Arm64 Mach5; and Dcast, with a disc that has the paper airplane.
python3 X51/Tools/assemblesh4.py X51/Dreamcast/Demo.s -o $work/files/1ST_READ.BIN
python3 Tests/Dreamcast/makedisc.py $work/files $work/plane.gdi 2352
make -s -C X51 PROCESSOR=Arm64 Build/Arm64/Apps/Dcast
make -s -C X51 PROCESSOR=Arm64 Build/Arm64/Dreamcast/{Aica,Arm7,Disc,Rom,Sh4,Sh4Code,Dreamcast,PowerVR}.o
X51/Build/Arm64/cc -I X51/Dreamcast -o $work/powervr Tests/Dreamcast/powervr.c X51/Build/Arm64/Dreamcast/{Aica,Arm7,Disc,Rom,Sh4,Sh4Code,Dreamcast,PowerVR}.o
X51/Build/Arm64/cc -I X51/Dreamcast -o $work/code Tests/Dreamcast/code.c X51/Build/Arm64/Dreamcast/{Sh4,Sh4Code}.o
Tests/Dreamcast/run.sh "/Home/powervr; /Home/code 1000 7; /Home/code -s; /Home/Dcast -c /Home/plane.gdi 60" $work/powervr $work/code X51/Build/Arm64/Apps/Dcast $work/plane.gdi $work/plane-{1,3}.bin $work/plane-2.raw > $work/said
grep -a "million steps a second" $work/said
if grep -a "DIFF" $work/said || ! grep -aq "^code done, 0 not right" $work/said; then echo "code in X51: not right"; exit 1; fi
if grep -a "DIFF\|no GPU" $work/said || ! grep -aq "^powervr done" $work/said || ! grep -aq " 0 commands not done" $work/said; then echo "powervr: not right"; exit 1; else echo "powervr done, 0 not right"; fi
grep -a "^Dcast: 60 fields, 60 pictures, 0 failed" $work/said || { echo "Dcast: the disc is not right"; exit 1; }
