#!/bin/zsh
# Builds the Mach5 computer, X51, and the volume X51 starts from: X51/Build/BootROM.bin and
# X51/Build/X51.img. Also .build/Mach5.app, which starts them in a window with a volume of
# its own, X51/Build/Desktop.img, made new by every build. Needs Swift 6 and LLVM 18 with lld (brew install llvm@18).
set -euo pipefail
cd "$(dirname "$0")"
swift build -c release
make -C X51 -j8
build=X51/Build root=X51/Build/Root
rm -rf $root
mkdir -p $root/{System/Programs,System/Fonts,Apps,Home,Temporary}
cp -R X51/Files/. $root/
cp $build/Fonts/* $root/System/Fonts/
cp $build/Kernel.elf $root/System/Kernel
for program in X51/Programs/*.c; do cp $build/Programs/${program:t:r} $root/System/Programs/; done
mach5="$(swift build -c release --show-bin-path)/Mach5"
# Made beside the old ones and moved over them: a machine that is running keeps its own.
"$mach5" create-volume --from $root --image $build/New.img
mv $build/New.img $build/X51.img
cp -c $build/X51.img $build/New.img
mv $build/New.img $build/Desktop.img

app=.build/Mach5.app
rm -rf $app
mkdir -p $app/Contents/MacOS
cp "$mach5" $app/Contents/MacOS/Mach5
cat > $app/Contents/Info.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>ai.agentiloop.mach5</string>
<key>CFBundleName</key><string>Mach5</string>
<key>CFBundleExecutable</key><string>Mach5</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>LSMinimumSystemVersion</key><string>13.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>Mach5ROM</key><string>$PWD/$build/BootROM.bin</string>
<key>Mach5Disk</key><string>$PWD/$build/Desktop.img</string>
</dict></plist>
PLIST
codesign --force --sign - $app 2> /dev/null
