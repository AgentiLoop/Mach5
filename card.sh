#!/bin/zsh
# Makes an SD card's image for the Raspberry Pi 5, X51/Build/Arm64/RaspberryPi5/Card.img, after
# ./build.sh: the kernel for that computer, and the Arm64 volume. `./card.sh RaspberryPi4` makes one
# for the computer QEMU has, UsbBench one to test the USB driver on; `./card.sh RaspberryPi4 run` also starts it there, with the console here, and `window` in place of `run` in a window too.
set -euo pipefail
cd "$(dirname "$0")"
board=${1:-RaspberryPi5} build=X51/Build/Arm64
make -C X51 -j8 PROCESSOR=Arm64 BOARD=$board kernel > /dev/null
boot=$build/$board/Boot
rm -rf $boot
mkdir -p $boot
cp $build/$board/Kernel.img $boot/x51${${board/RaspberryPi/pi}/UsbBench/usb}.img
cp X51/Kernel/RaspberryPi/config.txt $boot/
.build/release/Mach5 create-card --boot $boot --volume $build/X51.img --image $build/$board/Card.img
echo "$PWD/$build/$board/Card.img"
[[ ${2:-} = (run|window) ]] || exit 0
[[ $board = UsbBench ]] && exec qemu-system-aarch64 -M xlnx-zcu102 -m 1G -display none -serial mon:stdio -kernel $build/$board/Kernel.img -drive file=$build/$board/Card.img,if=sd,format=raw -device usb-kbd,bus=usb-bus.0 -device usb-mouse,bus=usb-bus.0
display=none
[[ $2 = run ]] || display=cocoa
exec qemu-system-aarch64 -M raspi4b -name "X51 on Raspberry Pi 4" -display $display -device usb-kbd -device usb-tablet -serial mon:stdio -kernel $build/$board/Kernel.img -drive file=$build/$board/Card.img,if=sd,format=raw
