#!/bin/zsh
# Measures what drawing and doing nothing cost this Mac: X51's desktop at 5120 x 2880 used as a person would, each
# Prism operation by the processors and by the GPU, and half a minute of nothing happening in the window (which
# opens behind the others and closes by itself). After ./build.sh, on a Mac that is doing nothing else. What it
# said the last time is in Docs/Performance.md.
set -euo pipefail
cd "$(dirname "$0")"
measure="$(swift build -c release --show-bin-path)/Measure"
codesign --force --entitlements Mach5.entitlements --sign - "$measure" 2> /dev/null
folder=$(mktemp -d)
trap 'rm -rf $folder' EXIT
echo "$(sw_vers -productName) $(sw_vers -productVersion), $(sysctl -n machdep.cpu.brand_string), load$(uptime | sed 's/.*load averages*://')"
cp X51/Build/Arm64/X51.img $folder/Desktop.img
"$measure" desktop X51/Build/Arm64/BootROM.bin $folder/Desktop.img
echo
"$measure" operations
echo
cp X51/Build/Arm64/X51.img $folder/Window.img
.build/Mach5.app/Contents/MacOS/Mach5 window --rom X51/Build/Arm64/BootROM.bin --disk $folder/Window.img --idle 30 | grep -a -A 12 "Nothing happens in the window"
