#!/bin/zsh
# The tests of X51 itself, on the Arm64 Mach5 instead of the PowerPC: ./build.sh, then this, with
# the names of test classes or tests if not all are wanted. `swift test` cannot do it: macOS lets
# only a program signed for it have a virtual machine, so here they run in a signed copy of xctest.
set -euo pipefail
cd "$(dirname "$0")/.."
swift test list -c release > /dev/null   # builds them
bundle="$(swift build -c release --show-bin-path)/Mach5CoreTests.xctest"
platform="$(xcrun --sdk macosx --show-sdk-platform-path)/Developer"
runner=.build/xctest-arm64
cp "$(xcrun -f xctest)" $runner
codesign --force --sign - --entitlements Mach5.entitlements $runner 2> /dev/null
[[ $# -gt 0 ]] || set -- TerminalTests SystemTests ScreenTests DisplayTests FilesTests EditorTests LastDesktopTests ConsoleOnGlassTests BrowserTests ArcadeTests ArchiveTests WebEngineTests SecureTests NetworkTests AgentTests
tests=()
for name in "$@"; do tests+=(Mach5CoreTests.$name); done
MACH5_PROCESSOR=Arm64 DYLD_FRAMEWORK_PATH=$platform/Library/Frameworks:$platform/Library/PrivateFrameworks DYLD_LIBRARY_PATH=$platform/usr/lib \
    $runner -XCTest ${(j:,:)tests} $bundle
