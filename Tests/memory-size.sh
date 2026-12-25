#!/bin/zsh
# X51's memory on Raspberry Pi 5s of 1 to 32 GB: their device tree, with the memory written into it as the firmware does.
set -euo pipefail
cd "$(dirname "$0")/.."
tree=X51/Build/Arm64/pi5.dtb work=$(mktemp -d)
trap 'rm -rf $work' EXIT
[[ -s $tree ]] && command -v dtc > /dev/null || { echo "needs ./card.sh once, and dtc (brew install dtc)" >&2; exit 1; }
clang -std=gnu11 -O1 -g -w -D_FORTIFY_SOURCE=0 -fsanitize=address,undefined -IX51/Kernel -IX51/Kernel/Arm64 -IX51/Kernel/RaspberryPi -IX51/Shared -IX51/Strata/include -o $work/size Tests/memory-size.c
low='0x0 0x0 0x0 0x3fc00000'                # the firmware keeps the end of the first gigabyte
for one in "1 $low" "2 $low 0x0 0x40000000 0x0 0x40000000" "4 $low 0x0 0x40000000 0x0 0xc0000000" \
           "8 $low 0x0 0x40000000 0x1 0xc0000000" "16 $low 0x0 0x40000000 0x3 0xc0000000" "32 $low 0x0 0x40000000 0x7 0xc0000000" \
           "8 $low 0x0 0x40000000 0x0 0xc0000000 0x1 0x0 0x1 0x0"; do
    cp $tree $work/tree
    fdtput -t x $work/tree /memory@0 reg ${=one#* }
    $work/size ${one%% *} < $work/tree
done
