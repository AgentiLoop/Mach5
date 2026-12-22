#!/bin/zsh
# Builds the Mach5 computer, X51, and the volume X51 starts from: X51/Build/BootROM.bin and
# X51/Build/X51.img. Needs Swift 6 and LLVM 18 with lld (brew install llvm@18).
set -euo pipefail
cd "$(dirname "$0")"
swift build -c release
make -C X51 -j8
build=X51/Build root=X51/Build/Root
rm -rf $root
mkdir -p $root/{System/Programs,Apps,Home,Temporary}
cp -R X51/Files/. $root/
cp $build/Kernel.elf $root/System/Kernel
for program in X51/Programs/*.c; do cp $build/Programs/${program:t:r} $root/System/Programs/; done
"$(swift build -c release --show-bin-path)/Mach5" create-volume --from $root --image $build/X51.img
