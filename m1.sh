#!/bin/zsh
# Makes X51's image for an M1 Mac, X51/Build/Arm64/AppleM1/X51.bin, after ./build.sh: the kernel, and behind it the Arm64
# volume, which X51 has in memory there or brings to the Mac's drive (Volume.c). `./m1.sh kernel` leaves the volume out: only messages on the display.
# `./m1.sh try ...` runs it on what Tests/m1.c has of such a Mac, with that program's arguments.
set -euo pipefail
cd "$(dirname "$0")"
build=X51/Build/Arm64/AppleM1 image=X51/Build/Arm64/AppleM1/X51.bin
make -C X51 -j8 PROCESSOR=Arm64 BOARD=AppleM1 kernel > /dev/null
cp $build/Kernel.img $image.new
if [[ ${1:-} != kernel ]]; then
    # With the program of the Wi-Fi's chip, which every macOS has for the M1 Macs. It is Apple's and Broadcom's, so not in this repository.
    from=/usr/share/firmware/wifi/C-4378__s-B1 root=$build/Root
    rm -rf $root
    cp -cR ${X51_ROOT:-X51/Build/Arm64/Root} $root
    mkdir -p $root/System/Firmware
    cp -L $from/atlantisb.{trx,clmb,txcb} $from/P-atlantisb_M-*.txt $root/System/Firmware/ || echo "without Wi-Fi: this macOS has no program for its chip" >&2
    # The same for Bluetooth, which is in that chip: one for each maker of the board's antenna part, as the chip names them.
    from=/usr/share/firmware/bluetooth
    for maker letter in MUR m USI u; do
        for kind in bin ptb; do
            files=($from/BCM4378B1_*_AtlantisB_OS_${maker}_*.$kind(N))
            (( $#files )) && cp -L $files[-1] $root/System/Firmware/atlantisb-bluetooth-$letter.$kind || echo "without Bluetooth: no $kind for $maker" >&2
        done
    done
    # The key for ./remote.sh and ./update.sh, as ./card.sh has it: whoever has it can do anything on that computer.
    keys="$HOME/Library/Application Support/Mach5"
    mkdir -p $keys
    [[ -s $keys/remote.key ]] || (umask 077; head -c 32 /dev/urandom > $keys/remote.key)
    install -m 600 $keys/remote.key $root/System/Remote
    # And the kernel itself, which the one iBoot starts goes over to (Volume.c), with its sum behind it.
    python3 -c "import sys,zlib; k=open(sys.argv[1],'rb').read(); k+=bytes(-len(k)%4); open(sys.argv[2],'wb').write(k+zlib.crc32(k).to_bytes(4,'little'))" $build/Kernel.img $root/System/Kernel.m1
    .build/release/Mach5 create-volume --from $root --image $build/Volume.img ${=X51_VOLUME_SIZE:---fit} > /dev/null
    python3 - $image.new $build/Volume.img <<'END'
import os, shutil, struct, sys
alignment = 0x4000      # AppleM1.h: a page with the mark and the volume's length, and then the volume
with open(sys.argv[1], "r+b") as image, open(sys.argv[2], "rb") as volume:
    image.seek(0, os.SEEK_END)
    image.write(bytes(-image.tell() % alignment))
    image.write(struct.pack("<8sQ", b"51Volume", os.path.getsize(sys.argv[2])).ljust(alignment, b"\0"))
    shutil.copyfileobj(volume, image)
    image.write(bytes(-image.tell() % alignment))
END
fi
mv $image.new $image
echo "$PWD/$image"
[[ ${1:-} = try ]] || exit 0
clang -O2 -Wall -Wextra -framework Hypervisor -o $build/m1 Tests/m1.c
codesign --force --sign - --entitlements Mach5.entitlements $build/m1 2> /dev/null
exec $build/m1 $image "${@:2}"
