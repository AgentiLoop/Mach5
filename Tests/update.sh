#!/bin/zsh
# Whether ./update.sh gives a computer another kernel and system, and whether one that nobody keeps goes away again: on
# QEMU's test bench, after ./build.sh. The firmware's part (tryboot.txt) and the watchdog are only on a real Raspberry Pi 5:
# here QEMU is started again with what the firmware would say. Takes 4 minutes, 3 of them for the trial that nobody keeps.
set -euo pipefail
cd ${0:A:h:h}
work=$(mktemp -d) port=$((20000 + $$ % 20000)) build=X51/Build/Arm64/UsbBench computer= bad=0
trap '[[ -z $computer ]] || kill $computer 2> /dev/null; rm -rf $work $build/Root/System/Marker' EXIT
pi() { ./remote.sh -a 127.0.0.1 -p $port "$@"; }
update() { ./update.sh -a 127.0.0.1 -p $port -b UsbBench "$@" > $work/said 2>&1 || { cat $work/said; return 1; }; }
start() { # as usual, or with what the device tree of a trial says
    rm -f $work/console
    qemu-system-aarch64 -M xlnx-zcu102 -m 1G -display none -serial file:$work/console -monitor none -no-reboot -kernel $build/Kernel.img -dtb $work/tree ${1:+-append} ${1:+$1} \
        -drive file=$work/card,if=sd,format=raw -nic user,hostfwd=tcp:127.0.0.1:$port-:5151 2> /dev/null &
    computer=$!
    for turn in {1..300}; do ! grep -q 'this computer is' $work/console 2> /dev/null || break; sleep 0.1; done
}
stop() { pi sync; kill $computer; wait $computer 2> /dev/null || true; computer=; }
check() { local said=$(pi -t 240 "$2" 2>&1) || true; if [[ $said = ${~3} ]]; then echo "ok: $1"; else echo "WRONG: $1: $said"; bad=1; fi; }

./card.sh UsbBench > /dev/null
cp $build/Card.img $work/card
echo '/dts-v1/; / { #address-cells = <2>; #size-cells = <2>; memory@0 { device_type = "memory"; reg = <0 0 0 0x40000000>; }; chosen { }; };' | dtc -q -I dts -O dtb -o $work/tree
start
check "a usual start is no trial" 'update state; update keep' 'usual*no trial*'
head -c 3000 /dev/urandom > $work/junk
if pi -i 'update write' < $work/junk 2> /dev/null; then echo "WRONG: junk was written"; bad=1; fi
pi 'echo mine > /Home/mine'
echo second > $build/Root/System/Marker
update prepare
stop; start
check "nothing changes before a trial" 'cat /System/Marker; cat /System.next/Marker' '*No such file*second'
stop; start x51.trial
check "the trial has the new system" 'update state; cat /System/Marker' 'trial*second'
update finish
check "it is kept" 'update state; cat /Home/mine; ls /' 'usual*mine*Apps.old*System.old*'
stop; start
check "and there at the next start" 'cat /System/Marker; verify' 'second*0 damaged blocks, 0 wrong name counts, 0 bad directory entries'
echo third > $build/Root/System/Marker
update prepare
stop; start x51.trial
check "another trial" 'cat /System/Marker' third
wait $computer || true
computer=
start
check "that nobody kept is over" 'update state; cat /System/Marker; cat /System.failed/Marker; verify' 'usual*second*third*0 damaged blocks, 0 wrong name counts, 0 bad directory entries'
stop
exit $bad
