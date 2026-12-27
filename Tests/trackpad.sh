#!/bin/zsh
# X51's driver for Apple's trackpads on the Raspberry Pi, on the Mac, with reports made up as such a trackpad sends them.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf $work' EXIT
# With the kernel's own print: what it does not know of a format it must not take for something else.
sed -n '/^static void printNumber/,/^int formatText/p' X51/Kernel/Support.c | sed '$d' > $work/print.h
clang -std=gnu11 -O1 -g -w -D_FORTIFY_SOURCE=0 -fsanitize=address,undefined -fno-sanitize-recover=all -I$work -IX51/Kernel -IX51/Kernel/Arm64 -IX51/Kernel/RaspberryPi -IX51/Shared -IX51/Strata/include -o $work/trackpad Tests/trackpad.c
$work/trackpad
