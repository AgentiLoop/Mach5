#!/bin/zsh
# PS2 in X51 on an Arm64 Mach5, with somebody's ROM: Tests/PS2/run.sh ROM FIELDS [FILE]. Needs ./build.sh before.
set -euo pipefail
cd ${0:A:h:h:h}
make -s -C X51 PROCESSOR=Arm64 Build/Arm64/Apps/PS2
work=$(mktemp -d)
trap 'rm -rf $work' EXIT
cp "$1" $work/console.bin
[[ ! -f "${1:r}.NVM" ]] || cp "${1:r}.NVM" $work/console.NVM
files=($work/console.*(N))
command="/Home/PS2 -c /Home/console.bin $2"
if [[ -n ${3:-} ]]; then files+=($3); command+=" /Home/${3:t}"; fi
SECONDS_MOST=${SECONDS_MOST:-60} Tests/Dreamcast/run.sh "$command" X51/Build/Arm64/Apps/PS2 $files
