#!/bin/zsh
# Builds the Mach5 computer, X51, and the volume X51 starts from: X51/Build/BootROM.bin and
# X51/Build/X51.img, and the same for the Arm64 Mach5 in X51/Build/Arm64.
# Also .build/Mach5.app, which starts either of them in a window with a volume of
# its own, X51/Build/Desktop.img. The app makes that the first time and later gives it each
# new build's system; the files kept on it stay. Needs Swift 6 and LLVM 18 with lld (brew install llvm@18).
set -euo pipefail
cd "$(dirname "$0")"
swift build -c release
mach5="$(swift build -c release --show-bin-path)/Mach5"
for processor in PowerPC Arm64; do
    make -C X51 -j8 PROCESSOR=$processor
    build=X51/Build
    [[ $processor = PowerPC ]] || build=X51/Build/$processor
    root=$build/Root
    rm -rf $root
    mkdir -p $root/{System/Programs,System/Fonts,System/Icons,Apps,Home,Temporary}
    cp -R X51/Files/. $root/
    cp $build/Fonts/* $root/System/Fonts/
    cp $build/Icons/* $root/System/Icons/
    cp $build/Kernel.elf $root/System/Kernel
    for program in X51/Programs/*.c; do cp $build/Programs/${program:t:r} $root/System/Programs/; done
    for app in X51/Apps/*.c; do cp $build/Apps/${app:t:r} $root/Apps/; done
    # Made beside the old ones and moved over them: a machine that is running keeps its own.
    "$mach5" create-volume --from $root --image $build/New.img
    mv $build/New.img $build/X51.img
done
build=X51/Build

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
<key>NSAppTransportSecurity</key><dict><key>NSAllowsArbitraryLoadsInWebContent</key><true/></dict>
<key>Mach5ROM</key><string>$PWD/$build/BootROM.bin</string>
<key>Mach5System</key><string>$PWD/$build/X51.img</string>
<key>Mach5Disk</key><string>$PWD/$build/Desktop.img</string>
<key>Mach5ROMArm64</key><string>$PWD/$build/Arm64/BootROM.bin</string>
<key>Mach5SystemArm64</key><string>$PWD/$build/Arm64/X51.img</string>
<key>Mach5DiskArm64</key><string>$PWD/$build/Arm64/Desktop.img</string>
</dict></plist>
PLIST
codesign --force --entitlements Mach5.entitlements --sign - $app 2> /dev/null
