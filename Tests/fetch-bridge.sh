#!/bin/zsh
# Native fetch negotiation/phase tests, without network or external media.
set -e
setopt extendedglob
cd ${0:A:h}/..
swift build -c release --target WebEngine
build=$(mktemp -d "${TMPDIR:-/tmp}/mach5-fetch-bridge.XXXXXX")
trap 'rm -f "$build/fetch-bridge"; rmdir "$build"' EXIT
# Include Script.c in the fixture to inspect its private native object. Link all
# other host engine sources normally; do not also link WebEngine.o's Script.c.
clang -O2 -Wall -Wno-unused-parameter -IX51/Web/include -IX51/Shared \
    Tests/fetch-bridge.c X51/Web/*.c~X51/Web/(Script|Main|Fetch|Machine|GpuCard|CardHost).c \
    .build/release/QuickJS.o .build/release/OpusDecoder.o -o "$build/fetch-bridge"
"$build/fetch-bridge"
