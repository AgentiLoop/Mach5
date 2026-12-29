#!/bin/zsh
# Runs programs in a fresh X51 on an Arm64 Mach5 without a window: run.sh "COMMANDS" FILE..., which are in /Home there. Needs ./build.sh before.
set -euo pipefail
here=${0:A:h:h:h} work=$(mktemp -d)
trap 'rm -rf $work' EXIT
cp -Rc $here/X51/Build/Arm64/Root $work/root
for file in ${@:2}; do cp $file $work/root/Home/; chmod 755 $work/root/Home/${file:t}; done
cd $work
cp $here/.build/release/Mach5 mach5
codesign -f -s - --entitlements $here/Mach5.entitlements mach5 2> /dev/null
./mach5 create-volume --from root --image volume.img > /dev/null
perl -e 'alarm 100; exec @ARGV' -- ./mach5 run --rom $here/X51/Build/Arm64/BootROM.bin --disk volume.img --processors 2 --type "$1\n" --seconds ${SECONDS_MOST:-15} ${=EXTRA:-} 2>&1
