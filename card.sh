#!/bin/zsh
# Makes an SD card's image for the Raspberry Pi 5, X51/Build/Arm64/RaspberryPi5/Card.img, after
# ./build.sh: the kernel for that computer, and the Arm64 volume. `./card.sh RaspberryPi4` makes one
# for the computer QEMU has, UsbBench one to test the USB driver on; `./card.sh RaspberryPi4 run` also starts it there, with the console here, and `window` in place of `run` in a window too.
# `./card.sh RaspberryPi4Radio window` is that with a made-up Wi-Fi, to see the Wi-Fi tab of Settings; nothing is behind its networks.
set -euo pipefail
cd "$(dirname "$0")"
board=${1:-RaspberryPi5} build=X51/Build/Arm64 exact=
make -C X51 -j8 PROCESSOR=Arm64 BOARD=$board kernel > /dev/null
boot=$build/$board/Boot
rm -rf $boot
mkdir -p $boot
cp $build/$board/Kernel.img $boot/x51${${${board/RaspberryPi/pi}/UsbBench/usb}/Radio/w}.img
cp X51/Kernel/RaspberryPi/config.txt $boot/
if [[ $board = RaspberryPi5 ]]; then    # without its device tree X51 would only find the first gigabyte. Linux's (GPL), so not in this repository
    tree=$build/pi5.dtb
    [[ -s $tree ]] || { curl -sfL -o $tree.new https://raw.githubusercontent.com/raspberrypi/firmware/stable/boot/bcm2712-rpi-5-b.dtb && mv $tree.new $tree; } || { echo "the Pi 5's device tree could not be fetched" >&2; exit 1; }
    cp $tree $boot/
fi
volume=$build/X51.img
if [[ $board = RaspberryPi5 || $board = UsbBench || $board = *Radio ]]; then   # with the program of the Wi-Fi's chip
    firmware=$build/$board/Firmware root=$build/$board/Root volume=$build/$board/Volume.img
    mkdir -p $firmware
    if [[ $board != RaspberryPi5 ]]; then    # whose chip is made up, and only sees that it gets all of it
        [[ -f $firmware/Radio ]] || { head -c 300001 /dev/urandom > $firmware/Radio; printf '# not real\nNVRAMRev=1\r\n\nmacaddr=00:00:00:00:00:00\nboardtype=0x6e4\n' > $firmware/RadioSettings; head -c 2676 /dev/urandom > $firmware/RadioChannels; }
    elif [[ ! -f $firmware/RadioChannels ]]; then
        # Cypress's, for use with its chips only (binary-redist-Cypress in the same place's debian/copyright), so not in this repository.
        # The "minimal" program is the one that can do WPA by itself.
        from=https://raw.githubusercontent.com/RPi-Distro/firmware-nonfree/bookworm/debian/config/brcm80211
        curl -sfL -o $firmware/Radio $from/cypress/cyfmac43455-sdio-minimal.bin && curl -sfL -o $firmware/RadioSettings $from/brcm/brcmfmac43455-sdio.txt &&
            curl -sfL -o $firmware/RadioChannels $from/cypress/cyfmac43455-sdio.clm_blob || { rm -rf $firmware; echo "without Wi-Fi: its chip's program could not be fetched" >&2; }
    fi
    rm -rf $root
    cp -cR $build/Root $root
    [[ ! -d $firmware ]] || cp -R $firmware $root/System/Firmware
    # The GPU's driver, for WebGL: only this computer has that GPU.
    [[ $board != RaspberryPi5 ]] || X51/Build/Arm64/cc -driver -o $root/System/Drivers/gpu.driver X51/Gpu/gpu.c
    # The key for ./remote.sh: whoever has it, or a card with it, can do anything on that computer.
    keys="$HOME/Library/Application Support/Mach5"
    mkdir -p $keys
    [[ -s $keys/remote.key ]] || (umask 077; head -c 32 /dev/urandom > $keys/remote.key)
    install -m 600 $keys/remote.key $root/System/Remote
    # The Wi-Fi a new card joins by itself, if this Mac has the file: the network's name and its password, a line each. The card has them as they are.
    [[ $board != RaspberryPi5 || ! -s $keys/wireless ]] || install -m 600 $keys/wireless $root/System/Wireless
    # The time zone until another is chosen in Settings: this Mac's.
    readlink /etc/localtime | sed 's,.*/zoneinfo/,,' > $root/System/TimeZone
    size=(--megabytes 256)
    [[ $board != RaspberryPi5 ]] || size=(--fit) exact=--exact      # X51 gives it the whole card when it starts
    .build/release/Mach5 create-volume --from $root --image $volume $size > /dev/null
fi
.build/release/Mach5 create-card --boot $boot --volume $volume --image $build/$board/Card.img $exact
echo "$PWD/$build/$board/Card.img"
[[ ${2:-} = (run|window) ]] || exit 0
[[ $board = UsbBench ]] && exec qemu-system-aarch64 -M xlnx-zcu102 -m 1G -display none -serial mon:stdio -kernel $build/$board/Kernel.img -drive file=$build/$board/Card.img,if=sd,format=raw -device usb-kbd,bus=usb-bus.0 -device usb-mouse,bus=usb-bus.0
display=none
[[ $2 = run ]] || display=cocoa
exec qemu-system-aarch64 -M raspi4b -name "X51 on Raspberry Pi 4" -display $display -device usb-kbd -device usb-tablet -serial mon:stdio -kernel $build/$board/Kernel.img -drive file=$build/$board/Card.img,if=sd,format=raw
