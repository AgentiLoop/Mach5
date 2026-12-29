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
clang -std=gnu11 -O2 -g -w -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/sh4 Tests/Dreamcast/sh4.c $work/Sh4.o
$work/sh4 ${1:-100000} ${2:-1}
python3 Tests/Dreamcast/assemble.py Tests/Dreamcast/first.s first > $work/First.h
clang -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Werror -fsanitize=address,undefined -IX51/Dreamcast -I$work -o $work/board Tests/Dreamcast/board.c X51/Dreamcast/Dreamcast.c $work/Sh4.o
$work/board
# The graphics chip by Facet3D, in X51 on an Arm64 Mach5.
X51/Build/Arm64/cc -I X51/Dreamcast -o $work/powervr Tests/Dreamcast/powervr.c X51/Dreamcast/PowerVR.c X51/Dreamcast/Dreamcast.c X51/Dreamcast/Sh4.c
Tests/Dreamcast/run.sh /Home/powervr $work/powervr > $work/said
if grep -a "DIFF\|no GPU" $work/said || ! grep -aq "^powervr done" $work/said || ! grep -aq " 0 commands not done" $work/said; then echo "powervr: not right"; exit 1; else echo "powervr done, 0 not right"; fi
