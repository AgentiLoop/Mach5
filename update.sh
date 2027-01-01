#!/bin/zsh
# Gives the Raspberry Pi 5 with X51 in this network the kernel, the system and the apps that ./build.sh made, without its card:
#   ./update.sh             all of it. /Home stays as it is
#   ./update.sh kernel      only the kernel
#   ./update.sh back        what it had before the last update of all
# The Pi starts them once, on trial. Only if it then answers here are they kept; otherwise it starts again by itself,
# 3 minutes later, as it was. `prepare`, `try` and `finish` are the three parts of it, one by one.
# -a ADDRESS, -p PORT: as for ./remote.sh. -b AppleM1: the same for an M1 Mac mini that ./m1boot.sh has made ready, after
# ./build.sh; its kernel is a file in /System, so it always goes and comes back with that. Other boards are for the tests.
set -euo pipefail
cd "$(dirname "$0")"
board=RaspberryPi5 where=()
while getopts 'a:p:b:' option; do
    case $option in a|p) where+=(-$option $OPTARG);; b) board=$OPTARG;; *) exit 2;; esac
done
shift $((OPTIND - 1))
what=${1:-all} work=$(mktemp -d) tool=X51/Build/bootfiles made=X51/Build/Arm64/$board sectors=8192
trap 'rm -rf $work' EXIT
fail() { echo "update: $*" >&2; exit 1; }
pi() { ./remote.sh $where "$@"; }
if [[ ! -x $tool || X51/Tools/bootfiles.c -nt $tool ]]; then /usr/bin/clang -O2 -o $tool X51/Tools/bootfiles.c; fi

readStart() { # what the firmware starts from, and the names of the kernel in use and of the other one
    pi -t 120 "update read $sectors" > $work/before
    [[ $(stat -f %z $work/before) = $((sectors * 512)) ]] || fail "the Pi did not send all of what it starts from"
    cp $work/before $work/after
    $tool $work/after get config.txt > $work/config
    used=$(sed -n 's/^kernel=//p' $work/config)
    case $used in x51pi5.img) other=x51new.img;; x51new.img) other=x51pi5.img;; *) fail "its config.txt names no kernel of ours";; esac
}
isMac() { [[ $board = AppleM1 ]]; }
writeStart() { $tool $work/after changes $work/before > $work/changes; pi -t 300 -i 'update write' < $work/changes; }
writeTrial() { # the other kernel, once
    { sed "s/^kernel=.*/kernel=$other/" $work/config; echo "cmdline=trial.txt"; } > $work/tryboot
    echo "x51.trial" > $work/trial
    $tool $work/after put tryboot.txt $work/tryboot
    $tool $work/after put trial.txt $work/trial
}

prepare() {
    local state=$(pi 'update state' 2>&1) || true
    [[ $state != trial* ]] || fail "it is on trial already"
    [[ $state = usual* ]] || fail "it cannot be updated from here yet: $state"
    [[ $(pi 'uname -a') = *'Apple M1'* ]] && there=1 || there=0
    isMac && here=1 || here=0
    (( here == there )) || fail "that is another kind of computer: say which with -a ADDRESS"
    if [[ $what = back ]]; then
        pi 'ls /System.old /Apps.old > /dev/null' 2> /dev/null || fail "there is nothing to go back to"
        isMac || { readStart; $tool $work/after get $other > /dev/null; }
        pi -t 300 'rm -rf /System.next /Apps.next && mv /System.old /System.next && mv /Apps.old /Apps.next'
    elif isMac && [[ $what = kernel ]]; then
        pi -t 600 'rm -rf /System.next /Apps.next /System.failed /Apps.failed /System.old /Apps.old && cp -R /System /System.next'
        pi -t 300 -i 'cat > /System.next/Kernel.m1' < $made/Root/System/Kernel.m1
    else
        pi -t 300 'rm -rf /System.next /Apps.next /System.failed /Apps.failed /System.old /Apps.old /System.zip /Apps.zip'
        isMac || {
        readStart
        cmp -s <(sed 's/^kernel=.*//' $work/config) <(sed 's/^kernel=.*//' X51/Kernel/RaspberryPi/config.txt) || echo "update: config.txt has changed here; the Pi keeps its own" >&2
        $tool $work/after put $other $made/Kernel.img
        }
        if [[ $what != kernel ]]; then
            for name in System Apps; do
                (cd $made/Root/$name && /usr/bin/zip -qrX $work/$name.zip .)
                pi -t 900 -i "cat > /$name.zip" < $work/$name.zip
                pi -t 600 "mkdir /$name.next && unzip -q -d /$name.next /$name.zip && rm /$name.zip" || fail "/$name did not get there"
            done
        fi
    fi
    isMac || { writeTrial; writeStart; }
    pi sync
}

finish() {
    local state= limit=$((SECONDS + ${1:-170}))
    while (( SECONDS < limit )); do
        state=$(pi -t 10 'update state' 2> /dev/null) && [[ $state = trial* ]] && break
        [[ $state != usual* || -z ${1:-} ]] || (( SECONDS < limit - 130 )) || fail "it started as before, not the new one: nothing has changed"
        sleep 2
    done
    [[ $state = trial* ]] || fail "it does not answer. It starts again as it was, 3 minutes after its start"
    echo "It has started: $state"
    # What has to be there for the next update, and for whoever sits in front of it.
    for turn in {1..15}; do pi ps > $work/processes && grep -q ' windowserver$' $work/processes && grep -q ' dock$' $work/processes && break; sleep 2; done
    grep -q ' dock$' $work/processes || fail "its desktop does not start. It goes back by itself"
    isMac || { readStart; $tool $work/after swap config.txt "kernel=$used" "kernel=$other"; writeStart; }
    pi 'update keep && sync'
    [[ $(pi 'update state') = usual* ]] || fail "it was not kept"
    pi 'uname -a'
    isMac && echo "Kept: the Mac has the one before it still." || echo "Kept: the Pi starts from $other now, and has $used still."
}

case $what in
    all|kernel|back)
        if [[ $what != back ]]; then if isMac; then ./m1.sh > /dev/null; else ./card.sh $board > /dev/null; fi; fi
        prepare
        pi 'update try'
        echo "It starts again, on trial."
        sleep 8
        finish 175;;
    prepare) prepare;;
    try) pi 'update try';;
    finish) finish 60;;
    *) sed -n '2,8s/^# \{0,1\}//p' $0 >&2; exit 2;;
esac
