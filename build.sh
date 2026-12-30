#!/bin/zsh
# Builds the Mach5 computer, X51, and the volume X51 starts from: X51/Build/BootROM.bin and
# X51/Build/X51.img, and the same for the Arm64 Mach5 in X51/Build/Arm64.
# Also .build/Mach5.app, which starts either of them in a window, both with the
# same volume, X51/Build/Desktop.img. The app makes that the first time and later gives it each
# new build's system; the files kept on it stay. Needs Swift 6 and LLVM 18 with lld (brew install llvm@18).
set -euo pipefail
cd "$(dirname "$0")"
# So that X51 is not left behind: if there is a newer QuickJS, it is brought here, tested, and kept if it works.
X51/Tools/updatequickjs.py --automatic || true
swift build -c release
mach5="$(swift build -c release --show-bin-path)/Mach5"
for processor in PowerPC Arm64; do
    make -C X51 -j8 PROCESSOR=$processor
    build=X51/Build
    [[ $processor = PowerPC ]] || build=X51/Build/$processor
    root=$build/Root
    rm -rf $root
    mkdir -p $root/{System/Licenses,System/Programs,System/Fonts,System/Icons,System/Certificates,Apps,Home,Temporary}
    cp -R X51/Files/. $root/
    cp $build/Fonts/* $root/System/Fonts/
    cp $build/Icons/* $root/System/Icons/
    cp $build/Certificates/Roots $root/System/Certificates/
    cp $build/Sounds/* $root/System/Sounds/
    cp $build/Kernel.elf $root/System/Kernel
    cp X51/Web/QuickJS/LICENSE $root/System/Licenses/QuickJS
    cp X51/Web/Opus/LICENSE $root/System/Licenses/Opus
    for program in X51/Programs/*.c; do cp $build/Programs/${program:t:r} $root/System/Programs/; done
    cp $build/Programs/webpage $root/System/Programs/
    for app in X51/Apps/*.c; do cp $build/Apps/${app:t:r} $root/Apps/; done
    mkdir -p $root/System/Dcast
    cp $build/Dreamcast/Demo.bin "$root/System/Dcast/Paper Airplane.bin"
    # The games Arcade knows, and the chips there are on this Mac: they are somebody's, so not in this repository.
    mkdir -p $root/System/Arcade
    cp X51/Arcade/Games $root/System/Arcade/
    [[ ! -d Roms ]] || cp -R Roms $root/System/Arcade/
    chmod -R u+rwX,go+rX $root/System/Arcade      # the desktop's user reads them, whoever may on this Mac
    # The ROMs of somebody's own PlayStation 2, for PS2: not in this repository either.
    if [[ $processor = Arm64 && -d PS2 ]]; then cp -R PS2 $root/System/PS2; chmod -R u+rwX,go+rX $root/System/PS2; fi
    if [[ $processor = Arm64 ]]; then   # cc, with what it needs, and something to compile
        cp $build/Programs/cc $root/System/Programs/
        cp -R $build/Compiler $root/System/
        mkdir -p $root/System/Sources
        cp -R X51/{Programs,Apps,Toolkit,Archive,Arcade,VCS,Dreamcast,PS2,Compiler,Drivers,Web,Space,Facet3D} $root/System/Sources/
        find $root/System/Sources/Web/QuickJS -type f ! -name quickjs.h -delete   # cc does not know all that it uses
        rm -r $root/System/Sources/Web/Opus
        cp -R $build/Drivers $root/System/
    else
        rm -r $root/System/Examples
    fi
    find $root -name .DS_Store -delete      # Finder's
    # Made beside the old ones and moved over them: a machine that is running keeps its own.
    "$mach5" create-volume --from $root --image $build/New.img
    mv $build/New.img $build/X51.img
done
build=X51/Build

app=.build/Mach5.app
rm -rf $app
mkdir -p $app/Contents/{MacOS,Resources}
make -C X51 Build/Mach5.icns
cp $build/Mach5.icns $app/Contents/Resources/
cp "$mach5" $app/Contents/MacOS/Mach5
cat > $app/Contents/Info.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>ai.agentiloop.mach5</string>
<key>CFBundleName</key><string>Mach5</string>
<key>CFBundleExecutable</key><string>Mach5</string>
<key>CFBundleIconFile</key><string>Mach5</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>LSMinimumSystemVersion</key><string>27.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSLocationWhenInUseUsageDescription</key><string>macOS only shows Wi-Fi networks to apps that may know your location. Mach5 uses it for the Wi-Fi tab in X51's Settings, and for nothing else.</string>
<key>NSAppTransportSecurity</key><dict><key>NSAllowsArbitraryLoadsInWebContent</key><true/></dict>
<key>Mach5ROM</key><string>$PWD/$build/BootROM.bin</string>
<key>Mach5System</key><string>$PWD/$build/X51.img</string>
<key>Mach5Disk</key><string>$PWD/$build/Desktop.img</string>
<key>Mach5ROMArm64</key><string>$PWD/$build/Arm64/BootROM.bin</string>
<key>Mach5SystemArm64</key><string>$PWD/$build/Arm64/X51.img</string>
</dict></plist>
PLIST
# Signed with a certificate, if there is one, macOS knows the next build as the same app and keeps
# its permission to use the Documents folder. Ad hoc (-), every build is a new app that asks again.
identity=$(security find-identity -v -p codesigning | awk '/"Apple Development/ && !found { print $2; found = 1 }')
codesign --force --timestamp=none --entitlements Mach5.entitlements --sign "${identity:--}" $app 2> /dev/null
