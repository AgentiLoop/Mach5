#!/bin/zsh
# X51 started by an M1 Mac mini's own iBoot, with no m1n1 and no cable: makes X51/Build/Arm64/AppleM1/Boot, with the kernel alone
# and a script that makes it the mini's boot object. Its system is the one on the mini's drive, which has to be there already.
# `./m1boot.sh serve` then gives the folder to the mini's recovery over the network until control-C.
# M1N1 names the m1n1.bin for the way back; without one there is none in the folder.
set -euo pipefail
cd "$(dirname "$0")"
build=X51/Build/Arm64/AppleM1 folder=X51/Build/Arm64/AppleM1/Boot port=8051
back=${M1N1:-../m1n1/build/m1n1.bin}
address=$(ipconfig getifaddr en0 || ipconfig getifaddr en1) || { echo "This Mac has no network address" >&2; exit 1; }
make -C X51 -j8 PROCESSOR=Arm64 BOARD=AppleM1 kernel > /dev/null
rm -rf $folder; mkdir -p $folder
cp $build/Kernel.img $folder/x51.bin
printf '\001' | dd of=$folder/x51.bin bs=1 seek=32 conv=notrunc 2> /dev/null     # AppleM1.h START_IS_STARTER: it goes over to the drive's kernel, which updates replace
[[ -f $back ]] && cp $back $folder/m1n1.bin || echo "without a way back: there is no $back" >&2
(cd $folder && for file in *.bin; do echo "$file $(cksum < $file)"; done) > $folder/sums
sed "s|@FROM@|http://$address:$port|" > $folder/install.sh <<'END'
#!/bin/sh
# In the mini's recovery (hold the power button, Options, then Utilities, Terminal):
#   sh install.sh [VOLUME]          X51 is what iBoot starts for that volume
#   sh install.sh back [VOLUME]     m1n1 is, as before
set -eu
from=@FROM@
object=x51.bin
if [ "${1:-}" = back ]; then object=m1n1.bin; shift; fi
fail() { echo "$*. Nothing was changed." >&2; exit 1; }
[ "$(sysctl -n hw.model)" = Macmini9,1 ] || fail "This is not an M1 Mac mini"
volume=${1:-}
if [ -z "$volume" ]; then
    volume=$(diskutil info "$(bless --getboot)" | sed -n 's/^ *Mount Point: *//p')
fi
[ -n "$volume" ] && [ -d "$volume" ] || fail "Say which volume: sh install.sh /Volumes/NAME"
work=$(mktemp -d)
cd "$work"
curl -fsS -O "$from/sums" -O "$from/$object" || fail "$from does not answer"
[ -s "$object" ] && grep -qx "$object $(cksum < "$object")" sums || fail "$object did not arrive whole"
echo
echo "iBoot will start $object for this volume, in place of what it starts for it now:"
echo "    $volume"
echo "It has to be the one m1n1 is installed for. If it is macOS's, macOS no longer starts."
printf 'Type the volume as it is above to go on: '
read -r answer
[ "$answer" = "$volume" ] || fail "That is another one"
kmutil configure-boot -c "$object" --raw --entry-point 2048 --lowest-virtual-address 0 -v "$volume"
echo "Done. 'reboot' starts it."
END
echo "$PWD/$folder"
echo "In the mini's recovery, in Terminal:  cd /tmp && curl -fO http://$address:$port/install.sh && sh install.sh"
[[ ${1:-} = serve ]] || exit 0
exec python3 -m http.server $port --directory $folder
