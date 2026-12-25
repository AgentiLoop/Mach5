#!/bin/zsh
# What ANGLE, the OpenGL ES of browsers, which any Electron app on this Mac has, says to Tests/Compiler/space.c and compute.c. No line may begin with DIFF.
set -euo pipefail
here=${0:A:h} work=$(mktemp -d)
trap 'rm -rf $work' EXIT
found=(/Applications/*.app/Contents/Frameworks/Electron\ Framework.framework/Versions/A/Libraries/libGLESv2.dylib(N) /Applications/Firefox.app/Contents/MacOS/libGLESv2.dylib(N))
[[ $#found -gt 0 ]] || { echo "angle: no app here has it" >&2; exit 2; }
libraries=${found[1]:h}
for name in space compute; do
    clang -w -DUSES_ANGLE -I$here/../X51/Space/include -o $work/$name $here/Compiler/$name.c $here/angle.c "$libraries/libEGL.dylib" "$libraries/libGLESv2.dylib" -Wl,-rpath,"$libraries"
    VK_ICD_FILENAMES="$libraries/vk_swiftshader_icd.json" DYLD_LIBRARY_PATH="$libraries" $work/$name
done
