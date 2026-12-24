#!/bin/zsh
# Measures what X51 costs this Mac where it costs most: StrataSphere, X51's own browser, fills a display of
# 5120 x 2880 with a page of the real web (https://macxt.xcf.ai, or the address given), which stands, is scrolled down
# and up again, and has the pointer moving over it. First without a window, as fast as this Mac can; then the same
# desktop in the window, which opens behind the others and closes by itself. After ./build.sh, on a Mac that is doing
# nothing else. What it said the last time is in Docs/Performance.md; the picture of what was measured is beside it.
set -euo pipefail
cd "$(dirname "$0")"
address=${1:-https://macxt.xcf.ai}
measure="$(swift build -c release --show-bin-path)/Measure"
codesign --force --entitlements Mach5.entitlements --sign - "$measure" 2> /dev/null
folder=$(mktemp -d)
trap 'rm -rf $folder' EXIT
echo "$(sw_vers -productName) $(sw_vers -productVersion), $(sysctl -n machdep.cpu.brand_string), load$(uptime | sed 's/.*load averages*://'), $(git rev-parse --short HEAD)"
cp X51/Build/Arm64/X51.img $folder/Desktop.img
"$measure" page X51/Build/Arm64/BootROM.bin $folder/Desktop.img "$address" ${MEASURE_PICTURE:-$folder/page.png}
# The volume now starts with that desktop: StrataSphere, filling the screen, with the page.
.build/Mach5.app/Contents/MacOS/Mach5 window --rom X51/Build/Arm64/BootROM.bin --disk $folder/Desktop.img --measure 10 | grep -a -A 200 "^In the window"
