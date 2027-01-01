#!/bin/zsh
# X51's volume on an M1 Mac's drive, tried on a pretend drive (Tests/M1Volume/volume.c), after ./build.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d); trap 'rm -rf $work' EXIT
for version in 1 2; do
    mkdir -p $work/$version/{System/Programs,System/Deep/er/folder,Apps,Home,Temporary}
    printf $version > $work/$version/System/version; printf $version > $work/$version/Apps/app
    cp X51/Build/Arm64/Programs/{sh,ls,webpage} $work/$version/System/Programs/; echo hello > $work/$version/System/Deep/er/folder/file
    python3 -c "import sys,zlib; k=bytes(8)+b'X51 for the Apple M1'.ljust(56,b'\0')+bytes([$version])*(0x4000-64); open(sys.argv[1],'wb').write(k+zlib.crc32(k).to_bytes(4,'little'))" $work/$version/System/Kernel.m1
    .build/release/Mach5 create-volume --from $work/$version --image $work/$version.img --fit > /dev/null
done
clang -O2 -Wall -Wextra -fsanitize=address,undefined -ITests/M1Volume -IX51/Strata/include -o $work/volume Tests/M1Volume/volume.c X51/Strata/Strata.c X51/Strata/Versions.c
$work/volume $work/1.img $work/2.img $work/drive "$@"
